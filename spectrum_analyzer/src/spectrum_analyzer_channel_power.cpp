#include "spectrum_analyzer_channel_power.h"
#include "band_power.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace {

double toDbm(double watts) {
    if (!(watts > 0.0))
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(watts) + 30.0;
}

// Strongest coherent tone group inside the span, or a negative frequency flag when none is
// usable. Copies at one frequency are summed by coherentToneWatts() first.
bool strongestToneInside(const std::vector<const Spectrum *> &specs, double span_start_Hz,
                         double span_stop_Hz, double &frequency_Hz) {
    bool found = false;
    double best_W = 0.0;
    for (const Spectrum *spec : specs) {
        if (!spec || !rf_power::validFrequencyGrid(spec->frequencies))
            continue;
        for (const auto &[tone_Hz, watts] : coherentToneWatts(spec->tones)) {
            if (tone_Hz < span_start_Hz || tone_Hz > span_stop_Hz)
                continue;
            if (!found || watts > best_W || (watts == best_W && tone_Hz < frequency_Hz)) {
                found = true;
                best_W = watts;
                frequency_Hz = tone_Hz;
            }
        }
    }
    return found;
}

struct BandSum {
    double watts = 0.0;
    bool any_valid = false;
};

BandSum sumBandPower(const std::vector<const Spectrum *> &specs, const rf_power::Band &band) {
    BandSum sum;
    for (const Spectrum *spec : specs) {
        if (!spec)
            continue;
        const rf_power::BandPower power = rf_power::bandPower(*spec, band);
        if (!power.valid)
            continue;
        sum.watts += power.total_W;
        sum.any_valid = true;
    }
    return sum;
}

bool insideSpan(double start_Hz, double stop_Hz, double span_start_Hz, double span_stop_Hz) {
    return std::isfinite(start_Hz) && std::isfinite(stop_Hz) && start_Hz >= span_start_Hz &&
           stop_Hz <= span_stop_Hz;
}

ChannelPowerModel::Channel makeChannel(double centre_Hz, double bandwidth_Hz, double watts,
                                       bool valid) {
    ChannelPowerModel::Channel channel;
    channel.start_Hz = centre_Hz - 0.5 * bandwidth_Hz;
    channel.stop_Hz = centre_Hz + 0.5 * bandwidth_Hz;
    channel.power_dBm = toDbm(watts);
    channel.valid = valid;
    return channel;
}

} // namespace

void ChannelPowerModel::measure(const std::vector<const Spectrum *> &specs, double span_start_Hz,
                                double span_stop_Hz) {
    m_result = {};

    const bool any_spectrum = std::any_of(specs.begin(), specs.end(), [](const Spectrum *spec) {
        return spec && !spec->frequencies.empty();
    });
    if (!any_spectrum) {
        m_result.status = Status::NeedSpectrum;
        return;
    }
    if (!(span_stop_Hz > span_start_Hz)) {
        m_result.status = Status::OutOfSpan;
        return;
    }

    double centre = m_centre_Hz;
    if (m_auto_centre) {
        if (!strongestToneInside(specs, span_start_Hz, span_stop_Hz, centre)) {
            m_result.status = Status::NoCentre;
            return;
        }
    }
    m_result.centre_Hz = centre;

    if (!std::isfinite(centre) || !std::isfinite(m_main_bandwidth_Hz) ||
        !std::isfinite(m_adjacent_bandwidth_Hz) || !std::isfinite(m_channel_spacing_Hz) ||
        m_main_bandwidth_Hz <= 0.0 || m_adjacent_bandwidth_Hz <= 0.0 ||
        m_channel_spacing_Hz <= 0.0 ||
        m_channel_spacing_Hz < 0.5 * (m_main_bandwidth_Hz + m_adjacent_bandwidth_Hz)) {
        m_result.status = Status::InvalidBands;
        return;
    }

    const ChannelPowerModel::Channel main = makeChannel(centre, m_main_bandwidth_Hz, 0.0, true);
    const ChannelPowerModel::Channel lower =
        makeChannel(centre - m_channel_spacing_Hz, m_adjacent_bandwidth_Hz, 0.0, true);
    const ChannelPowerModel::Channel upper =
        makeChannel(centre + m_channel_spacing_Hz, m_adjacent_bandwidth_Hz, 0.0, true);

    if (!insideSpan(main.start_Hz, main.stop_Hz, span_start_Hz, span_stop_Hz) ||
        !insideSpan(lower.start_Hz, lower.stop_Hz, span_start_Hz, span_stop_Hz) ||
        !insideSpan(upper.start_Hz, upper.stop_Hz, span_start_Hz, span_stop_Hz)) {
        m_result.status = Status::OutOfSpan;
        return;
    }

    const BandSum main_sum = sumBandPower(specs, {true, main.start_Hz, main.stop_Hz});
    if (!main_sum.any_valid) {
        m_result.status = Status::NeedSpectrum;
        return;
    }
    m_result.main = makeChannel(centre, m_main_bandwidth_Hz, main_sum.watts, true);
    if (!(main_sum.watts > 0.0)) {
        m_result.status = Status::NoPower;
        return;
    }

    const BandSum lower_sum = sumBandPower(specs, {true, lower.start_Hz, lower.stop_Hz});
    const BandSum upper_sum = sumBandPower(specs, {true, upper.start_Hz, upper.stop_Hz});
    m_result.lower = makeChannel(centre - m_channel_spacing_Hz, m_adjacent_bandwidth_Hz,
                                 lower_sum.watts, lower_sum.any_valid);
    m_result.upper = makeChannel(centre + m_channel_spacing_Hz, m_adjacent_bandwidth_Hz,
                                 upper_sum.watts, upper_sum.any_valid);

    m_result.aclr_lower_dBc = m_result.lower.power_dBm - m_result.main.power_dBm;
    m_result.aclr_upper_dBc = m_result.upper.power_dBm - m_result.main.power_dBm;
    m_result.aclr_worst_dBc = std::max(m_result.aclr_lower_dBc, m_result.aclr_upper_dBc);
    m_result.aclr_valid = true;
    m_result.status = Status::Measured;
}
