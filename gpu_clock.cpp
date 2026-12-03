#include "gpu_clock.h"

#include <cfgmgr32.h>
#include <devguid.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <span>
#include <string_view>

namespace
{
constexpr std::string_view usage = R"(Usage:
  gpu-clock list
  gpu-clock count
  gpu-clock name   (--gpu INDEX | --id PNP_INSTANCE_ID)
  gpu-clock status (--gpu INDEX | --id PNP_INSTANCE_ID) --domain core|memory
  gpu-clock set    (--gpu INDEX | --id PNP_INSTANCE_ID) --domain core|memory --reduce 5|10|15|20
  gpu-clock reset  (--gpu INDEX | --id PNP_INSTANCE_ID) --domain core|memory
)";

std::optional<unsigned> RegistryDword(HDEVINFO devices, SP_DEVINFO_DATA& device, DWORD property)
{
    DWORD type = 0, value = 0, size = 0;
    if (SetupDiGetDeviceRegistryPropertyW(devices, &device, property, &type,
            reinterpret_cast<BYTE*>(&value), sizeof(value), &size) &&
        type == REG_DWORD && size == sizeof(value))
        return value;
    return std::nullopt;
}

std::wstring RegistryText(HDEVINFO devices, SP_DEVINFO_DATA& device, DWORD property)
{
    DWORD type = 0, size = 0;
    SetupDiGetDeviceRegistryPropertyW(devices, &device, property, &type, nullptr, 0, &size);
    if (size == 0 || type != REG_SZ)
        return {};
    std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
    if (!SetupDiGetDeviceRegistryPropertyW(devices, &device, property, &type,
            reinterpret_cast<BYTE*>(value.data()), size, nullptr))
        return {};
    value.resize(std::char_traits<wchar_t>::length(value.c_str()));
    return value;
}

std::vector<Gpu> Enumerate()
{
    const auto raw = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (raw == INVALID_HANDLE_VALUE)
        throw Error(ExitCode::device, "Could not enumerate the Windows display device class.");
    const std::unique_ptr<void, decltype(&SetupDiDestroyDeviceInfoList)> devices(
        raw, &SetupDiDestroyDeviceInfoList);
    std::vector<Gpu> result;
    for (DWORD index = 0; ; ++index)
    {
        SP_DEVINFO_DATA device{};
        device.cbSize = sizeof(device);
        if (!SetupDiEnumDeviceInfo(devices.get(), index, &device))
        {
            if (GetLastError() == ERROR_NO_MORE_ITEMS)
                break;
            throw Error(ExitCode::device, "SetupDiEnumDeviceInfo failed.");
        }

        wchar_t instance[MAX_DEVICE_ID_LEN]{};
        if (!SetupDiGetDeviceInstanceIdW(devices.get(), &device, instance, MAX_DEVICE_ID_LEN, nullptr))
            throw Error(ExitCode::device, "Could not read the Windows device instance ID.");
        const std::wstring_view id(instance);
        if (id.size() < 8 || !SameId(id.substr(0, 8), L"PCI\\VEN_"))
            continue;
        const auto vendor = PciField(id, L"VEN_", 4);
        const auto deviceId = PciField(id, L"DEV_", 4);
        if (!vendor || !deviceId)
            continue;

        auto name = RegistryText(devices.get(), device, SPDRP_FRIENDLYNAME);
        if (name.empty())
            name = RegistryText(devices.get(), device, SPDRP_DEVICEDESC);
        if (name.empty())
            name = instance;

        result.push_back({instance, std::move(name), *vendor, *deviceId, PciField(id, L"SUBSYS_", 8),
            RegistryDword(devices.get(), device, SPDRP_BUSNUMBER),
            RegistryDword(devices.get(), device, SPDRP_ADDRESS)});
    }
    std::ranges::sort(result, {}, &Gpu::id);
    const auto duplicates = std::ranges::unique(result, {}, &Gpu::id);
    result.erase(duplicates.begin(), duplicates.end());
    return result;
}

const char* VendorName(unsigned vendor)
{
    if (vendor == nvidiaVendor)
        return "NVIDIA";
    if (vendor == amdVendor)
        return "AMD";
    if (vendor == 0x8086)
        return "Intel";
    return "Other";
}

std::string Tune(const Gpu& gpu, const std::vector<Gpu>& catalog, const Request& request)
{
    if (gpu.vendor == nvidiaVendor)
        return NvidiaClock(gpu, catalog, request);
    if (gpu.vendor == amdVendor)
        return AmdClock(gpu, catalog, request);
    throw Error(ExitCode::unsupported, "Clock tuning is unavailable for this GPU vendor.");
}

size_t ParseUnsigned(std::wstring_view value)
{
    if (value.empty() || !std::ranges::all_of(value, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        throw Error(ExitCode::usage, "Expected a non-negative decimal integer.");
    const auto ascii = Utf8(value);
    size_t number = 0;
    const auto parsed = std::from_chars(ascii.data(), ascii.data() + ascii.size(), number);
    if (parsed.ec != std::errc{})
        throw Error(ExitCode::usage, "Integer is out of range.");
    return number;
}

struct Arguments
{
    std::wstring_view verb;
    std::optional<size_t> index;
    std::wstring_view id;
    std::optional<ClockDomain> domain;
    int reduction = 0;
};

Arguments Parse(std::span<wchar_t*> argv)
{
    Arguments args{};
    args.verb = argv[1];
    if (args.verb == L"list" || args.verb == L"count")
    {
        if (argv.size() != 2)
            throw Error(ExitCode::usage, "list and count take no arguments.");
        return args;
    }
    if (args.verb != L"name" && args.verb != L"status" && args.verb != L"set" && args.verb != L"reset")
        throw Error(ExitCode::usage, "Unknown command.");

    if (argv.size() < 4 || argv.size() % 2 != 0)
        throw Error(ExitCode::usage, "Expected option/value pairs.");
    const bool requiresDomain = args.verb != L"name";
    for (size_t i = 2; i < argv.size(); i += 2)
    {
        const std::wstring_view option(argv[i]), value(argv[i + 1]);
        if (option == L"--gpu" && !args.index && args.id.empty())
            args.index = ParseUnsigned(value);
        else if (option == L"--id" && !args.index && args.id.empty() && !value.empty())
            args.id = value;
        else if (option == L"--domain" && requiresDomain && !args.domain)
        {
            if (value == L"core")
                args.domain = ClockDomain::core;
            else if (value == L"memory")
                args.domain = ClockDomain::memory;
            else
                throw Error(ExitCode::usage, "--domain must be core or memory.");
        }
        else if (option == L"--reduce" && args.verb == L"set" && args.reduction == 0)
        {
            const auto percent = ParseUnsigned(value);
            if (percent != 5 && percent != 10 && percent != 15 && percent != 20)
                throw Error(ExitCode::usage, "--reduce must be 5, 10, 15, or 20.");
            args.reduction = static_cast<int>(percent);
        }
        else
            throw Error(ExitCode::usage, "Unexpected, duplicate, or conflicting argument.");
    }
    if (!args.index && args.id.empty())
        throw Error(ExitCode::usage, "Specify exactly one of --gpu or --id.");
    if (requiresDomain && !args.domain)
        throw Error(ExitCode::usage, "Specify --domain core or --domain memory.");
    if (args.verb == L"set" && args.reduction == 0)
        throw Error(ExitCode::usage, "set requires --reduce.");
    return args;
}

const Gpu& Select(const std::vector<Gpu>& catalog, const Arguments& args)
{
    if (args.index)
    {
        if (*args.index >= catalog.size())
            throw Error(ExitCode::device, "GPU index is out of range. Run gpu-clock list.");
        return catalog[*args.index];
    }
    const auto found = std::ranges::find_if(catalog, [&](const Gpu& gpu) {
        return SameId(gpu.id, args.id);
    });
    if (found == catalog.end())
        throw Error(ExitCode::device, "GPU instance ID is not present. Run gpu-clock list.");
    return *found;
}

void RequireAdministrator()
{
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
        throw Error(ExitCode::permission, "Could not query the process token.");
    const std::unique_ptr<void, decltype(&CloseHandle)> token(raw, &CloseHandle);
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size) ||
        !elevation.TokenIsElevated)
        throw Error(ExitCode::permission, "Run set/reset from an administrator terminal.");
}

class MutationGuard
{
    std::unique_ptr<void, decltype(&CloseHandle)> mutex_{
        CreateMutexW(nullptr, FALSE, L"Global\\JX3GpuClockCli.Settings"), &CloseHandle};

public:
    MutationGuard()
    {
        if (!mutex_)
            throw Error(ExitCode::busy, "Could not open the GPU clock tool's write lock.");
        const auto wait = WaitForSingleObject(mutex_.get(), 0);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
            throw Error(ExitCode::busy, "Another gpu-clock write is in progress.");
    }

    ~MutationGuard() { ReleaseMutex(mutex_.get()); }
};

void PrintList(const std::vector<Gpu>& catalog)
{
    std::cout << "INDEX\tVENDOR\tNAME\tPNP_INSTANCE_ID\tTUNING\n";
    for (size_t index = 0; index < catalog.size(); ++index)
    {
        const auto& gpu = catalog[index];
        std::string info;
        try
        {
            info = Tune(gpu, catalog, {Action::status, ClockDomain::core});
        }
        catch (const Error& error)
        {
            info = "unavailable(" + std::to_string(static_cast<int>(error.code)) + "): " + error.what();
        }
        std::cout << index << '\t' << VendorName(gpu.vendor) << '\t' << Utf8(gpu.name) << '\t'
            << Utf8(gpu.id) << '\t' << info << '\n';
    }
}
}

std::string Utf8(std::wstring_view value)
{
    if (value.empty())
        return {};
    const auto length = static_cast<int>(value.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length,
        nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
        throw Error(ExitCode::device, "Could not convert Windows device text to UTF-8.");
    std::string utf8(bytes, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length,
            utf8.data(), bytes, nullptr, nullptr) != bytes)
        throw Error(ExitCode::device, "Could not convert Windows device text to UTF-8.");
    return utf8;
}

bool SameId(std::wstring_view left, std::wstring_view right)
{
    if (left.size() != right.size())
        return false;
    if (left.empty())
        return true;
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
        static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

std::optional<unsigned> PciField(std::wstring_view id, std::wstring_view field, size_t digits)
{
    const auto start = id.find(field);
    if (start == std::wstring_view::npos || start + field.size() + digits > id.size())
        return std::nullopt;
    const auto hex = id.substr(start + field.size(), digits);
    const auto ascii = Utf8(hex);
    unsigned value = 0;
    const auto parsed = std::from_chars(ascii.data(), ascii.data() + digits, value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != ascii.data() + digits)
        return std::nullopt;
    return value;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 1 || (argc == 2 && std::wstring_view(argv[1]) == L"--help"))
    {
        std::cout << usage;
        return 0;
    }
    try
    {
        const auto args = Parse({argv, static_cast<size_t>(argc)});
        const auto catalog = Enumerate();
        if (args.verb == L"count")
            std::cout << catalog.size() << '\n';
        else if (args.verb == L"list")
            PrintList(catalog);
        else
        {
            const auto& gpu = Select(catalog, args);
            if (args.verb == L"name")
                std::cout << Utf8(gpu.name) << '\n';
            else if (args.verb == L"status")
                std::cout << Tune(gpu, catalog, {Action::status, *args.domain}) << '\n';
            else
            {
                RequireAdministrator();
                const MutationGuard guard;
                const Request request{args.verb == L"set" ? Action::set : Action::reset,
                    *args.domain, args.reduction};
                std::cout << Tune(gpu, catalog, request) << '\n';
            }
        }
        return 0;
    }
    catch (const Error& error)
    {
        std::cerr << error.what() << '\n';
        if (error.code == ExitCode::usage)
            std::cerr << usage;
        return static_cast<int>(error.code);
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return static_cast<int>(ExitCode::driver);
    }
}
