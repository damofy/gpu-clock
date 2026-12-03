#include <array>
#include <sstream>

inline constexpr std::array reductions{5, 10, 15, 20};

inline std::optional<int> PresetValue(const ClockSetting& setting, int percent)
{
    if (!setting.referenceMHz)
        return std::nullopt;

    const auto reference = *setting.referenceMHz;
    const long long reduction = (static_cast<long long>(reference) * percent + 50) / 100;
    const long long target = setting.mode == SettingMode::offset
        ? setting.defaultValue - reduction * setting.offsetUnitsPerMHz
        : reference - reduction;
    if (target < setting.minimum || target > setting.maximum)
        return std::nullopt;

    const long long steps = (target - setting.minimum + setting.step / 2) / setting.step;
    const long long aligned = setting.minimum + steps * setting.step;
    if (aligned > setting.maximum || aligned >= setting.defaultValue)
        return std::nullopt;
    return static_cast<int>(aligned);
}

inline std::string DescribeClock(const ClockSetting& setting)
{
    std::ostringstream out;
    out << "mode=" << (setting.mode == SettingMode::offset ? "offset" : "maximum")
        << " current_mhz=" << setting.currentValue << " default_mhz=" << setting.defaultValue;
    if (setting.offsetUnitsPerMHz != 1)
        out << " offset_units_per_mhz=" << setting.offsetUnitsPerMHz;
    if (setting.referenceMHz)
        out << " reference_mhz=" << *setting.referenceMHz << " source=" << setting.referenceSource;
    else
        out << " reference_mhz=unavailable";
    out << " presets=";
    const char* separator = "";
    for (const int percent : reductions)
    {
        if (PresetValue(setting, percent))
        {
            out << separator << percent;
            separator = ",";
        }
    }
    if (*separator == '\0')
        out << "none";
    return out.str();
}

inline std::string ControlClock(const Request& request, const ClockSetting& setting,
    const auto& read, const auto& write)
{
    if (setting.step <= 0 || setting.offsetUnitsPerMHz <= 0 || setting.minimum > setting.maximum ||
        (setting.referenceMHz && *setting.referenceMHz <= 0))
        throw Error(ExitCode::driver, "The driver returned an invalid clock range or reference.");

    if (request.action == Action::status)
        return DescribeClock(setting);

    int desired = setting.defaultValue;
    if (request.action == Action::set)
    {
        if (!setting.referenceMHz)
            throw Error(ExitCode::unsupported, "The driver did not expose a reliable default clock reference.");
        auto value = PresetValue(setting, request.reduction);
        if (!value)
            throw Error(ExitCode::unsupported, "The preset is outside this GPU's supported range or step.");
        desired = *value;
    }

    if (desired != setting.currentValue)
    {
        if (desired < setting.minimum || desired > setting.maximum)
            throw Error(ExitCode::unsupported, "The requested default is outside the current driver range.");
        try
        {
            write(desired);
            const int observed = read();
            if (observed != desired)
                throw Error(ExitCode::verification, "Clock readback was " + std::to_string(observed) +
                    " MHz, expected " + std::to_string(desired) + " MHz.");
        }
        catch (const Error& error)
        {
            try
            {
                if (read() != setting.currentValue)
                {
                    write(setting.currentValue);
                    if (read() != setting.currentValue)
                        throw Error(ExitCode::verification, "Rollback readback mismatch.");
                }
            }
            catch (const Error& rollback)
            {
                throw Error(ExitCode::verification, std::string(error.what()) +
                    " Previous setting could not be verified or recovered: " + rollback.what());
            }
            throw;
        }
    }

    auto result = setting;
    result.currentValue = desired;
    return DescribeClock(result);
}
