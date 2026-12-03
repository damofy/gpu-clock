#include "gpu_clock.h"

#include <ADLX.h>
#include <IGPUManualGFXTuning.h>
#include <IGPUManualVRAMTuning.h>
#include <IGPUTuning.h>

#include <algorithm>
#include <string_view>

using namespace adlx;

namespace
{
void Check(ADLX_RESULT result, const char* operation)
{
    if (!ADLX_FAILED(result))
        return;
    const ExitCode code = result == ADLX_NOT_SUPPORTED || result == ADLX_NOT_FOUND
        ? ExitCode::unsupported : ExitCode::driver;
    throw Error(code, std::string(operation) + " failed (ADLX " + std::to_string(result) + ").");
}

class AdlxSession
{
    DriverDll library_{ADLX_DLL_NAMEW};
    ADLXTerminate_Fn terminate_ = library_.Require<ADLXTerminate_Fn>(ADLX_TERMINATE_FUNCTION_NAME);

public:
    IADLXSystem* system = nullptr; // ADLX owns the system interface.

    IADLMapping* mapping = nullptr; // Also owned by ADLX.

    AdlxSession()
    {
        if (const auto init = library_.Find<ADLXInitialize2_Fn>(ADLX_INIT2_FUNCTION_NAME))
        {
            Check(init(ADLX_FULL_VERSION, &system, &mapping), "ADLXInitialize2");
        }
        else
        {
            const auto initLegacy = library_.Require<ADLXInitialize_Fn>(ADLX_INIT_FUNCTION_NAME);
            Check(initLegacy(ADLX_FULL_VERSION, &system), "ADLXInitialize");
        }
        if (!system)
        {
            terminate_();
            throw Error(ExitCode::driver, "ADLX returned no system interface.");
        }
    }

    ~AdlxSession() { terminate_(); }
};

std::wstring_view HardwareId(std::wstring_view id)
{
    const auto separator = id.find(L'\\', 4);
    return id.substr(0, separator);
}

IADLXGPUPtr FindGpu(const AdlxSession& session, const Gpu& gpu, const std::vector<Gpu>& catalog)
{
    if (session.mapping && gpu.bus && gpu.address)
    {
        const auto matches = std::ranges::count_if(catalog, [&](const Gpu& other) {
            return other.bus == gpu.bus && other.address == gpu.address;
        });
        if (matches == 1)
        {
            IADLXGPUPtr pciMatch;
            const auto result = session.mapping->GetADLXGPUFromBdf(static_cast<adlx_int>(*gpu.bus),
                static_cast<adlx_int>(*gpu.address >> 16),
                static_cast<adlx_int>(*gpu.address & 0xffff), &pciMatch);
            if (result == ADLX_OK && pciMatch)
                return pciMatch;
        }
    }

    IADLXGPUListPtr list;
    Check(session.system->GetGPUs(&list), "IADLXSystem::GetGPUs");
    if (!list)
        throw Error(ExitCode::driver, "ADLX returned no GPU list.");

    IADLXGPUPtr exact;
    IADLXGPUPtr onlyHardwareMatch;
    unsigned hardwareMatches = 0;
    for (adlx_uint i = 0; i < list->Size(); ++i)
    {
        IADLXGPUPtr candidate;
        Check(list->At(i, &candidate), "IADLXGPUList::At");
        if (!candidate)
            continue;
        const char* pnp = nullptr;
        if (candidate->PNPString(&pnp) != ADLX_OK || !pnp)
            continue;
        const std::string_view ascii(pnp);
        const std::wstring id(ascii.begin(), ascii.end());
        if (SameId(id, gpu.id))
        {
            if (exact)
                throw Error(ExitCode::device, "More than one ADLX GPU matched the PnP instance ID.");
            exact = candidate;
        }
        if (SameId(HardwareId(id), HardwareId(gpu.id)))
        {
            ++hardwareMatches;
            if (id == HardwareId(id))
                onlyHardwareMatch = candidate;
        }
    }
    if (exact)
        return exact;

    const auto matchingWindowsDevices = std::ranges::count_if(catalog, [&](const Gpu& other) {
        return SameId(HardwareId(other.id), HardwareId(gpu.id));
    });
    if (onlyHardwareMatch && hardwareMatches == 1 && matchingWindowsDevices == 1)
        return onlyHardwareMatch;

    throw Error(ExitCode::device, "Could not uniquely match the Windows GPU to an ADLX PnP ID.");
}

std::string AmdMemoryClock(IADLXGPUTuningServices* tuning, IADLXGPU* device, const Request& request)
{
    adlx_bool supported = false;
    Check(tuning->IsSupportedManualVRAMTuning(device, &supported), "IsSupportedManualVRAMTuning");
    if (!supported)
        throw Error(ExitCode::unsupported, "ADLX manual VRAM tuning is unsupported on this GPU.");

    IADLXInterfacePtr manual;
    Check(tuning->GetManualVRAMTuning(device, &manual), "GetManualVRAMTuning");
    if (!manual)
        throw Error(ExitCode::unsupported, "ADLX returned no manual VRAM tuning interface.");
    IADLXManualVRAMTuning2_1Ptr vram(manual);
    if (!vram)
        throw Error(ExitCode::unsupported, "ADLX ManualVRAMTuning2_1 is required to read the factory VRAM frequency.");

    ADLX_IntRange range{};
    adlx_int factory = 0;
    Check(vram->GetMaxVRAMFrequencyDefault(&factory), "GetMaxVRAMFrequencyDefault");
    Check(vram->GetMaxVRAMFrequencyRange(&range), "GetMaxVRAMFrequencyRange");
    if (factory <= 0 || range.minValue < 0 || factory < range.minValue || factory > range.maxValue)
        throw Error(ExitCode::unsupported, "ADLX did not report a valid factory maximum VRAM frequency.");

    const auto read = [&] {
        adlx_int value = 0;
        Check(vram->GetMaxVRAMFrequency(&value), "GetMaxVRAMFrequency");
        return value;
    };
    const ClockSetting setting{SettingMode::maximum, factory, "adlx-default-vram-max",
        factory, read(), range.minValue, range.maxValue, range.step};
    return ControlClock(request, setting, read, [&](int value) {
        const auto result = vram->SetMaxVRAMFrequency(value);
        if (result == ADLX_RESET_NEEDED)
            throw Error(ExitCode::unsupported, "ADLX requires a full tuning reset before manual VRAM changes. "
                "Check automatic tuning in AMD Software.");
        Check(result, "SetMaxVRAMFrequency");
    });
}
}

std::string AmdClock(const Gpu& gpu, const std::vector<Gpu>& catalog, const Request& request)
{
    const AdlxSession adlxSession;
    const auto device = FindGpu(adlxSession, gpu, catalog);
    IADLXGPUTuningServicesPtr tuning;
    Check(adlxSession.system->GetGPUTuningServices(&tuning), "IADLXSystem::GetGPUTuningServices");
    if (!tuning)
        throw Error(ExitCode::unsupported, "ADLX returned no GPU tuning service.");

    if (request.domain == ClockDomain::memory)
        return AmdMemoryClock(tuning, device, request);

    adlx_bool supported = false;
    Check(tuning->IsSupportedManualGFXTuning(device, &supported), "IsSupportedManualGFXTuning");
    if (!supported)
        throw Error(ExitCode::unsupported, "ADLX manual graphics tuning is unsupported on this GPU.");

    IADLXInterfacePtr manual;
    Check(tuning->GetManualGFXTuning(device, &manual), "GetManualGFXTuning");
    if (!manual)
        throw Error(ExitCode::unsupported, "ADLX returned no manual graphics tuning interface.");
    IADLXManualGraphicsTuning2_1Ptr gfx(manual);
    if (!gfx)
        throw Error(ExitCode::unsupported, "ADLX ManualGraphicsTuning2_1 is required for a core-only reset.");

    ADLX_IntRange range{};
    adlx_int factory = 0;
    Check(gfx->GetGPUMaxFrequencyDefault(&factory), "GetGPUMaxFrequencyDefault");
    Check(gfx->GetGPUMaxFrequencyRange(&range), "GetGPUMaxFrequencyRange");
    const auto read = [&] {
        adlx_int value = 0;
        Check(gfx->GetGPUMaxFrequency(&value), "GetGPUMaxFrequency");
        return value;
    };

    // Navi4+ can report a default offset of zero. This is enough to restore
    // that offset, but cannot serve as a factory MHz reference for a percentage.
    const bool absolute = factory > 0 && range.minValue >= 0 && factory >= range.minValue && factory <= range.maxValue;
    const bool offset = range.minValue <= 0 && range.maxValue >= 0 && factory == 0;
    if (!absolute && !offset)
        throw Error(ExitCode::unsupported, "ADLX reported an unrecognized maximum-frequency range/default.");

    int minimum = range.minValue;
    if (absolute)
    {
        adlx_int minimumFrequency = 0;
        if (gfx->GetGPUMinFrequency(&minimumFrequency) == ADLX_OK && minimumFrequency > minimum)
        {
            // Preserve the manufacturer's step grid while respecting the current minimum setting.
            const auto diff = static_cast<long long>(minimumFrequency) - minimum;
            if (range.step > 0)
            {
                const auto aligned = minimum + ((diff + range.step - 1) / range.step) * range.step;
                if (aligned > range.maxValue)
                    throw Error(ExitCode::unsupported, "The current minimum leaves no supported maximum frequency.");
                minimum = static_cast<int>(aligned);
            }
        }
    }
    const ClockSetting setting{absolute ? SettingMode::maximum : SettingMode::offset,
        absolute ? std::optional<int>(factory) : std::nullopt, "adlx-default-max",
        factory, read(), minimum, range.maxValue, range.step};
    return ControlClock(request, setting, read, [&](int value) {
        Check(gfx->SetGPUMaxFrequency(value), "SetGPUMaxFrequency");
    });
}
