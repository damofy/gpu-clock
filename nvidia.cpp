#include "gpu_clock.h"

#include <nvapi.h>
#include <nvml.h>

#include <algorithm>
#include <string_view>

namespace
{
// Public NVML ABI for clock offsets, added after the project's CUDA 11.1 headers.
struct ClockOffsetV1
{
    unsigned version;
    nvmlClockType_t type;
    nvmlPstates_t pstate;
    int value;
    int minimum;
    int maximum;
};
static_assert(sizeof(ClockOffsetV1) == 24);
constexpr unsigned offsetVersion = sizeof(ClockOffsetV1) | (1u << 24);
using OffsetFn = nvmlReturn_t(__cdecl*)(nvmlDevice_t, ClockOffsetV1*);

class NvmlSession
{
    DriverDll library_{L"nvml.dll"};
    decltype(&nvmlErrorString) errorString_ = library_.Require<decltype(errorString_)>("nvmlErrorString");
    decltype(&nvmlShutdown) shutdown_ = library_.Require<decltype(shutdown_)>("nvmlShutdown");

public:
    NvmlSession()
    {
        Check(library_.Require<decltype(&nvmlInit_v2)>("nvmlInit_v2")(), "nvmlInit_v2");
    }

    ~NvmlSession() { shutdown_(); }

    void Check(nvmlReturn_t result, const char* operation) const
    {
        if (result == NVML_SUCCESS)
            return;
        ExitCode code = ExitCode::driver;
        if (result == NVML_ERROR_NO_PERMISSION)
            code = ExitCode::permission;
        if (result == NVML_ERROR_NOT_SUPPORTED)
            code = ExitCode::unsupported;
        throw Error(code, std::string(operation) + ": " + errorString_(result) +
            " (NVML " + std::to_string(result) + ')');
    }

    template<class Fn>
    Fn Function(const char* name) const { return library_.Require<Fn>(name); }

    nvmlDevice_t FindGpu(const Gpu& gpu, const std::vector<Gpu>& catalog) const
    {
        if (!gpu.bus || !gpu.address || !gpu.subsystem)
            throw Error(ExitCode::device, "Windows did not expose the GPU PCI address and subsystem.");

        const auto sameLocation = [&](const Gpu& other) {
            return other.vendor == gpu.vendor && other.device == gpu.device &&
                other.bus == gpu.bus && other.address == gpu.address && other.subsystem == gpu.subsystem;
        };
        if (std::ranges::count_if(catalog, sameLocation) != 1)
            throw Error(ExitCode::device, "The Windows PCI address is ambiguous.");

        const auto count = Function<decltype(&nvmlDeviceGetCount_v2)>("nvmlDeviceGetCount_v2");
        const auto handle = Function<decltype(&nvmlDeviceGetHandleByIndex_v2)>("nvmlDeviceGetHandleByIndex_v2");
        const auto pciInfo = Function<decltype(&nvmlDeviceGetPciInfo_v3)>("nvmlDeviceGetPciInfo_v3");

        unsigned size = 0;
        Check(count(&size), "nvmlDeviceGetCount_v2");
        nvmlDevice_t match = nullptr;
        for (unsigned i = 0; i < size; ++i)
        {
            nvmlDevice_t candidate = nullptr;
            Check(handle(i, &candidate), "nvmlDeviceGetHandleByIndex_v2");
            nvmlPciInfo_t pci{};
            Check(pciInfo(candidate, &pci), "nvmlDeviceGetPciInfo_v3");

            const std::string_view busId(pci.busId);
            const auto dot = busId.rfind('.');
            if (dot == std::string_view::npos || dot + 2 != busId.size())
                continue;
            const unsigned function = static_cast<unsigned>(busId[dot + 1] - '0');
            const unsigned pciId = (gpu.device << 16) | gpu.vendor;
            if (pci.pciDeviceId == pciId && pci.pciSubSystemId == *gpu.subsystem &&
                pci.bus == *gpu.bus && pci.device == (*gpu.address >> 16) &&
                function == (*gpu.address & 0xffff))
            {
                if (match)
                    throw Error(ExitCode::device, "More than one NVML GPU matched the PCI address.");
                match = candidate;
            }
        }
        if (!match)
            throw Error(ExitCode::device, "Could not match the Windows device to an NVML GPU.");
        return match;
    }
};

class NvapiSession
{
public:
    NvapiSession() : active_(NvAPI_Initialize() == NVAPI_OK) {}
    ~NvapiSession() { if (active_) NvAPI_Unload(); }

    std::optional<int> DefaultBoost(const Gpu& gpu, NV_GPU_PUBLIC_CLOCK_ID domain) const
    {
        if (!active_ || !gpu.bus || !gpu.address || !gpu.subsystem)
            return std::nullopt;

        NvPhysicalGpuHandle handles[NVAPI_MAX_PHYSICAL_GPUS]{};
        NvU32 count = 0;
        if (NvAPI_EnumPhysicalGPUs(handles, &count) != NVAPI_OK)
            return std::nullopt;

        NvPhysicalGpuHandle match = nullptr;
        for (NvU32 i = 0; i < count; ++i)
        {
            NvU32 bus = 0, slot = 0, device = 0, subsystem = 0, revision = 0, external = 0;
            if (NvAPI_GPU_GetBusId(handles[i], &bus) != NVAPI_OK ||
                NvAPI_GPU_GetBusSlotId(handles[i], &slot) != NVAPI_OK ||
                NvAPI_GPU_GetPCIIdentifiers(handles[i], &device, &subsystem, &revision, &external) != NVAPI_OK)
                continue;

            if (bus == *gpu.bus && slot == (*gpu.address >> 16) &&
                device == ((gpu.device << 16) | gpu.vendor) && subsystem == *gpu.subsystem)
            {
                if (match)
                    return std::nullopt;
                match = handles[i];
            }
        }

        if (!match)
            return std::nullopt;
        NV_GPU_CLOCK_FREQUENCIES clocks{};
        clocks.version = NV_GPU_CLOCK_FREQUENCIES_VER;
        clocks.ClockType = NV_GPU_CLOCK_FREQUENCIES_BOOST_CLOCK;
        if (NvAPI_GPU_GetAllClockFrequencies(match, &clocks) != NVAPI_OK)
            return std::nullopt;
        const auto& clock = clocks.domain[domain];
        if (!clock.bIsPresent || clock.frequency < 1000)
            return std::nullopt;
        return (clock.frequency + 500) / 1000;
    }

private:
    bool active_;
};
}

std::string NvidiaClock(const Gpu& gpu, const std::vector<Gpu>& catalog, const Request& request)
{
    const NvmlSession nvml;
    const auto device = nvml.FindGpu(gpu, catalog);
    const auto get = nvml.Function<OffsetFn>("nvmlDeviceGetClockOffsets");
    const auto set = nvml.Function<OffsetFn>("nvmlDeviceSetClockOffsets");
    const bool memory = request.domain == ClockDomain::memory;
    const auto nvmlDomain = memory ? NVML_CLOCK_MEM : NVML_CLOCK_GRAPHICS;
    const auto nvapiDomain = memory ? NVAPI_GPU_PUBLIC_CLOCK_MEMORY : NVAPI_GPU_PUBLIC_CLOCK_GRAPHICS;
    const auto read = [&] {
        ClockOffsetV1 offset{offsetVersion, nvmlDomain, NVML_PSTATE_0, 0, 0, 0};
        nvml.Check(get(device, &offset), "nvmlDeviceGetClockOffsets");
        return offset;
    };
    const auto original = read();
    const NvapiSession nvapi;
    const auto reference = nvapi.DefaultBoost(gpu, nvapiDomain);
    // The NVIDIA memory offset uses the DDR transfer rate. NVAPI reports the
    // memory clock, so a 1 MHz memory clock reduction takes 2 offset units.
    constexpr int memoryOffsetUnitsPerMHz = 2;
    const ClockSetting setting{SettingMode::offset, reference, "nvapi-boost-p0",
        0, original.value, original.minimum, original.maximum, 1, memory ? memoryOffsetUnitsPerMHz : 1};

    return ControlClock(request, setting, [&] { return read().value; }, [&](int value) {
        ClockOffsetV1 offset{offsetVersion, nvmlDomain, NVML_PSTATE_0, value, 0, 0};
        nvml.Check(set(device, &offset), "nvmlDeviceSetClockOffsets");
        if (request.action == Action::set && value != original.value && nvapi.DefaultBoost(gpu, nvapiDomain) != reference)
            throw Error(ExitCode::unsupported, "The driver-reported Boost reference changed after tuning.");
    });
}
