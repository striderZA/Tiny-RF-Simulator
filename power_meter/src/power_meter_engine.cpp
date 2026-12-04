#include "power_meter_engine.h"
#include "band_power.h"
#include <cmath>
#include <limits>

namespace {
PowerMeasurement invalid(PowerMeterError error) {
    return {false, std::numeric_limits<double>::quiet_NaN(), error};
}
} // namespace

const char *powerMeterErrorMessage(PowerMeterError error) {
    switch (error) {
    case PowerMeterError::None:
        return "none";
    case PowerMeterError::MissingSource:
        return "no source selected";
    case PowerMeterError::InvalidFrequencyGrid:
        return "invalid frequency grid";
    case PowerMeterError::InvalidNoise:
        return "invalid noise data";
    case PowerMeterError::InvalidTone:
        return "invalid tone data";
    }
    return "invalid measurement";
}

PowerMeasurement PowerMeterEngine::measure(const Spectrum *source) const {
    if (!source)
        return invalid(PowerMeterError::MissingSource);

    // Whole-grid total from the one band-power path. The error reason keeps the meter's
    // distinct messages; the math is shared with the analyzer measurements and flow metrics.
    const rf_power::BandPower total = rf_power::bandPower(*source, {});
    switch (total.error) {
    case rf_power::BandPower::Error::InvalidGrid:
        return invalid(PowerMeterError::InvalidFrequencyGrid);
    case rf_power::BandPower::Error::InvalidNoise:
        return invalid(PowerMeterError::InvalidNoise);
    case rf_power::BandPower::Error::InvalidTone:
        return invalid(PowerMeterError::InvalidTone);
    case rf_power::BandPower::Error::None:
        break;
    }
    if (!total.valid)
        return invalid(PowerMeterError::InvalidFrequencyGrid);

    if (total.total_W == 0.0)
        return {true, -std::numeric_limits<double>::infinity(), PowerMeterError::None};
    return {true, 10.0 * std::log10(total.total_W) + 30.0, PowerMeterError::None};
}
