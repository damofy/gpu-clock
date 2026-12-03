#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <bit>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

constexpr unsigned nvidiaVendor = 0x10DE;
constexpr unsigned amdVendor = 0x1002;

enum class ExitCode : int
{
    usage = 2,
    device = 3,
    unsupported = 4,
    permission = 5,
    driver = 6,
    verification = 7,
    busy = 8,
};

class Error : public std::runtime_error
{
public:
    Error(ExitCode code, std::string message) : std::runtime_error(std::move(message)), code(code) {}
    const ExitCode code;
};

struct Gpu
{
    std::wstring id;
    std::wstring name;
    unsigned vendor;
    unsigned device;
    std::optional<unsigned> subsystem;
    std::optional<unsigned> bus;
    std::optional<unsigned> address; // PCI device in the high word, function in the low word.
};

enum class Action { status, set, reset };
enum class ClockDomain { core, memory };

struct Request
{
    Action action;
    ClockDomain domain;
    int reduction = 0;
};

enum class SettingMode { offset, maximum };

struct ClockSetting
{
    SettingMode mode;
    std::optional<int> referenceMHz;
    const char* referenceSource;
    int defaultValue;
    int currentValue;
    int minimum;
    int maximum;
    int step;
    int offsetUnitsPerMHz = 1;
};

std::string Utf8(std::wstring_view value);
bool SameId(std::wstring_view left, std::wstring_view right);
std::optional<unsigned> PciField(std::wstring_view id, std::wstring_view field, size_t digits);

std::string NvidiaClock(const Gpu& gpu, const std::vector<Gpu>& catalog, const Request& request);
std::string AmdClock(const Gpu& gpu, const std::vector<Gpu>& catalog, const Request& request);

class DriverDll
{
public:
    explicit DriverDll(const wchar_t* filename)
        : module_(LoadLibraryExW(filename, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), &FreeLibrary)
    {
        if (!module_)
            throw Error(ExitCode::unsupported, "Could not load driver DLL from System32: " + Utf8(filename));
    }

    template<class Fn>
    Fn Find(const char* name) const
    {
        return std::bit_cast<Fn>(GetProcAddress(module_.get(), name));
    }

    template<class Fn>
    Fn Require(const char* name) const
    {
        if (auto fn = Find<Fn>(name))
            return fn;
        throw Error(ExitCode::unsupported, std::string("Driver does not export ") + name);
    }

private:
    std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> module_;
};

#include "clock_setting.inl"
