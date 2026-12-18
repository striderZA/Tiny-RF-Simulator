#include "adc_engine.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <map>
#include <numbers>

#include "common.h"
#include "logging_core.h"

// ---- Nyquist zone utilities ----

static double alias_frequency(double f_RF, double Fs) {
    double f = std::fmod(f_RF, Fs);
    if (f >= Fs / 2.0)
        f -= Fs;
    if (f < -Fs / 2.0)
        f += Fs;
    return f;
}

// Decimation filter power response |H(g)|^2 on the pre-decimation axis (sampled band ±Fs/2),
// taken at signed g. The passband edge fp = Fs/(2D). Ideal: the half-open band [-fp, fp), the
// same band the base alias window kept, so a tone at +fp is dropped and cannot fold through
// k = 1 onto -fp. Finite: unity to |g| = fp, a raised-cosine amplitude transition over
// `transition_Hz` down to the stopband floor a = 10^(-A/20), held beyond fp + transition.
// Zero-phase magnitude only.
struct DecimatorResponse {
    double passband_edge_Hz = 0.0;
    double transition_Hz = 0.0;
    double stop_amplitude = 0.0;
    bool finite = false;

    double powerGain(double g_Hz) const {
        const double abs_g_Hz = std::abs(g_Hz);
        if (!finite)
            return (g_Hz >= -passband_edge_Hz && g_Hz < passband_edge_Hz) ? 1.0 : 0.0;
        if (abs_g_Hz <= passband_edge_Hz)
            return 1.0;
        if (abs_g_Hz >= passband_edge_Hz + transition_Hz)
            return stop_amplitude * stop_amplitude;
        const double x =
            0.5 *
            (1.0 + std::cos(std::numbers::pi * (abs_g_Hz - passband_edge_Hz) / transition_Hz));
        const double amp = stop_amplitude + (1.0 - stop_amplitude) * x;
        return amp * amp;
    }
};

// Maps tones to the output grid. Each tone is aliased to the sampled band g in ±Fs/2, weighted
// by the decimator power response at g, then placed at every fold f = g - k·Fs/D inside the
// output band ±Fs/(2D). For an ideal filter only k = 0 survives, so the default path is
// unchanged. A fractional D gives a fold count that varies with g.
static std::vector<Spectrum::Tone>
map_tone_components_to_complex(const std::vector<Spectrum::Tone> &source_tones, double Fs,
                               double decimation, double nco_fs_fraction,
                               const DecimatorResponse &response) {
    std::map<double, std::complex<double>> accumulated;
    const double nco_Hz = nco_fs_fraction * Fs;
    const double output_edge = Fs / (2.0 * decimation);
    const double fold_Hz = Fs / decimation;
    // nco_Hz and each alias are rounded separately, so coincident images can differ by a few
    // ulps. Merge keys within a tolerance far below any tone spacing the simulator resolves.
    const double merge_tol_Hz = Fs * 1e-12;
    for (const auto &tone : source_tones) {
        const double g_Hz = alias_frequency(tone.freq_Hz - nco_Hz, Fs);
        const double gain = response.powerGain(g_Hz);
        if (!(gain > 0.0))
            continue;

        const double power_W = 0.001 * std::pow(10.0, tone.power_dBm / 10.0) * gain;
        const double phase_rad = tone.phase_deg * std::numbers::pi / 180.0;
        const std::complex<double> amplitude = std::polar(std::sqrt(power_W), phase_rad);
        const int k_lo = static_cast<int>(std::floor((g_Hz - output_edge) / fold_Hz));
        const int k_hi = static_cast<int>(std::ceil((g_Hz + output_edge) / fold_Hz));
        for (int k = k_lo; k <= k_hi; ++k) {
            const double f_out = g_Hz - k * fold_Hz;
            if (f_out < -output_edge || f_out >= output_edge)
                continue;
            auto it = accumulated.lower_bound(f_out - merge_tol_Hz);
            const double f_complex =
                (it != accumulated.end() && it->first <= f_out + merge_tol_Hz) ? it->first : f_out;
            accumulated[f_complex] += amplitude;
        }
    }

    std::vector<Spectrum::Tone> result;
    result.reserve(accumulated.size());
    for (const auto &[freq_Hz, amplitude] : accumulated) {
        const double power_W = std::norm(amplitude);
        if (power_W <= 0.0)
            continue;
        result.push_back(
            {freq_Hz, 10.0 * std::log10(power_W / 0.001),
             std::atan2(amplitude.imag(), amplitude.real()) * 180.0 / std::numbers::pi});
    }
    return result;
}

// Nearest-bin input noise PSD at |f_Hz|. Real-domain noise is conjugate-symmetric, so
// S(f) = S(|f|). Requires |f_Hz| <= the grid's largest magnitude; the grid is sorted ascending.
static double nearest_noise_psd(const Spectrum &input, size_t n, double f_Hz) {
    const auto first = input.frequencies.begin();
    const auto last = first + static_cast<std::ptrdiff_t>(n);
    const double t = std::abs(f_Hz);
    const auto it = std::lower_bound(first, last, t);
    size_t j = n - 1;
    if (it == first) {
        j = 0;
    } else if (it != last) {
        const size_t hi = static_cast<size_t>(it - first);
        j = (t - *(it - 1) <= *it - t) ? hi - 1 : hi;
    }
    return input.noise_total_W[j];
}

// Pre-decimation input noise PSD at the sampled-band frequency g, where f_base = g + NCO.
// Noise folds from every Nyquist zone exactly as tones do: each integer zone m contributes the
// input PSD at f_base + m*Fs, and zero beyond the input grid span.
static double folded_noise_psd(const Spectrum &input, double f_base_Hz, double Fs) {
    const size_t n = std::min(input.frequencies.size(), input.noise_total_W.size());
    if (n == 0)
        return 0.0;
    const double f_limit =
        std::max(std::abs(input.frequencies.front()), std::abs(input.frequencies[n - 1]));
    const int m_max = static_cast<int>(std::ceil((f_limit + std::abs(f_base_Hz)) / Fs));
    double sum = 0.0;
    for (int m = -m_max; m <= m_max; ++m) {
        const double f_real = f_base_Hz + m * Fs;
        if (std::abs(f_real) <= f_limit)
            sum += nearest_noise_psd(input, n, f_real);
    }
    return sum;
}

// ---- Engine methods ----

AdcEngine::AdcEngine(int id, NodeGraphEngine &graph) : ComponentEngineBase(id, graph, "ADC", 1, 1) {
    LOG_INFO("ADC [adc%d] added.", id);
}

void AdcEngine::update(double /*dt*/) {
    const Spectrum *input = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(input))
        return;

    auto &out = m_node.outputs[0];

    const double output_fs = outputSampleRate_Hz();
    const double output_edge = output_fs / 2.0;

    // Empty input -> empty output
    if (!input || input->frequencies.empty()) {
        out.frequencies.clear();
        out.tones.clear();
        out.noise_W.clear();
        out.noise_added_W.clear();
        out.noise_total_W.clear();
        out.phase_deg.clear();
        out.fs_Hz = output_fs;
        out.is_complex_baseband = true;
        m_last_clipped = false;
        m_last_input_dBm = std::numeric_limits<double>::quiet_NaN();
        m_last_input_Hz = std::numeric_limits<double>::quiet_NaN();
        m_fundamentals.clear();
        out.bumpGeneration();
        return;
    }

    // -- Output grid: N bins of width df_out. Labels are bin centres, so bin k covers
    // [label - df/2, label + df/2) and the lower output edge -Fs/(2D) lies in bin 0. The
    // analyzer maps tones with the same cell rule. For even N, DC (0 Hz) is a half-bin
    // tie and the analyzer puts it on the bin above (+df/2). --
    int N = 201;
    if (input->frequencies.size() >= 2) {
        double span = input->frequencies.back() - input->frequencies.front();
        double df_in = span / (input->frequencies.size() - 1);
        N = std::max(2, static_cast<int>(std::ceil(output_fs / df_in)));
    }
    double df_out = output_fs / N;
    out.frequencies.resize(N);
    for (int i = 0; i < N; ++i)
        out.frequencies[i] = -output_edge + (i + 0.5) * df_out;
    out.fs_Hz = output_fs;
    out.is_complex_baseband = true;

    // -- Input level, clipping, and tone-derived non-idealities --
    // Clipping is opt-in, so a project that never enables it passes every tone unchanged.
    // When enabled, a tone above full scale is clamped before any mapping; the readouts keep
    // the pre-clamp level so the backoff reports how far over range the input was.
    const bool real_input = !input->is_complex_baseband;
    std::vector<Spectrum::Tone> physical = input->tones;
    m_last_clipped = false;
    m_last_input_dBm = std::numeric_limits<double>::quiet_NaN();
    m_last_input_Hz = std::numeric_limits<double>::quiet_NaN();
    for (auto &tone : physical) {
        if (!std::isfinite(tone.power_dBm))
            continue;
        if (!std::isfinite(m_last_input_dBm) || tone.power_dBm > m_last_input_dBm) {
            m_last_input_dBm = tone.power_dBm;
            m_last_input_Hz = std::abs(tone.freq_Hz);
        }
        if (m_enable_clipping && tone.power_dBm > m_full_scale_dBm) {
            tone.power_dBm = m_full_scale_dBm;
            m_last_clipped = true;
        }
    }

    // Aperture jitter: each input tone contributes (2*pi*f*t_j)^2 times its power. The sum
    // is spread one-sided across the real Nyquist band like quantization noise.
    double jitter_noise_W = 0.0;
    const double jitter_s = m_aperture_jitter_fs * 1e-15;
    if (jitter_s > 0.0) {
        for (const auto &tone : physical) {
            const double f_Hz = std::abs(tone.freq_Hz);
            if (!(f_Hz > 0.0))
                continue;
            const double omega_t = 2.0 * std::numbers::pi * f_Hz * jitter_s;
            jitter_noise_W += 0.001 * dbToLinear(tone.power_dBm) * omega_t * omega_t;
        }
    }

    // SFDR: one harmonic spur per input tone, at the configured order and SFDR below the
    // fundamental. It is a real tone like the fundamental, so it is expanded and aliased by
    // the same path.
    std::vector<Spectrum::Tone> with_spurs = physical;
    if (m_sfdr_dBc > 0.0 && !physical.empty()) {
        with_spurs.reserve(physical.size() * 2);
        const double order = static_cast<double>(m_spur_order);
        for (const auto &tone : physical) {
            with_spurs.push_back(
                {tone.freq_Hz * order, tone.power_dBm - m_sfdr_dBc, tone.phase_deg * order, false});
        }
    }
    const std::vector<Spectrum::Tone> &source_tones =
        real_input ? conjugateSymmetricExpand(with_spurs) : with_spurs;

    // -- Decimator response, shared by the tone and noise folds --
    DecimatorResponse response;
    response.passband_edge_Hz = output_edge;
    response.transition_Hz = m_decimation_transition_Hz;
    response.stop_amplitude = std::pow(10.0, -m_decimation_stopband_dB / 20.0);
    response.finite = m_decimation_filter;

    // -- Per-fundamental output for the band readouts (SFDR spurs excluded). Each fundamental is
    // mapped alone through the output path, so its in-band power carries the same NCO and
    // decimation as the output. --
    m_fundamentals.clear();
    m_fundamentals.reserve(physical.size());
    for (const auto &tone : physical) {
        if (!std::isfinite(tone.power_dBm))
            continue;
        const std::vector<Spectrum::Tone> single{tone};
        const std::vector<Spectrum::Tone> expanded =
            real_input ? conjugateSymmetricExpand(single) : single;
        m_fundamentals.push_back(
            {tone.power_dBm, map_tone_components_to_complex(expanded, m_fs_Hz, m_decimation,
                                                            m_nco_fs_fraction, response)});
    }

    // -- Noise mapping + NSD + quantization + jitter --
    const double nsd_W_per_Hz = 0.001 * dbToLinear(m_nsd_dBm_per_Hz);
    const double real_input_noise_scale = real_input ? 0.5 : 1.0;
    // Ideal quantization noise: total noise power over the real Nyquist band Fs/2 is the
    // full-scale sine power reduced by 6.02*ENOB + 1.76 dB.
    const double quantization_nsd_W_per_Hz = quantizationNoiseNsd_W_per_Hz();
    const double jitter_nsd_W_per_Hz = jitterNoiseNsd_W_per_Hz(jitter_noise_W);
    // The sampler quantizes a real voltage and its aperture error is a real mechanism, so
    // their one-sided density is halved into each complex output bin regardless of the
    // input domain. Only input-referred noise and the configured NSD follow the domain.
    constexpr double sampler_noise_scale = 0.5;
    // Flat pre-decimation density of the ADC's own noise over the sampled band. It is weighted
    // by the decimator's fold sum per output bin, so the ideal filter reproduces the flat density.
    const double added_density_W_per_Hz =
        nsd_W_per_Hz * real_input_noise_scale +
        (quantization_nsd_W_per_Hz + jitter_nsd_W_per_Hz) * sampler_noise_scale;

    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N, 0.0);
    out.phase_deg.assign(N, 0.0);

    // Each output bin sums the pre-decimation band at g = f + k·Fs/D for every integer fold k
    // that lands inside the sampled band (-Fs/2, Fs/2). This is the decimation fold; for an
    // ideal filter only k = 0 contributes.
    const double nco_Hz = m_nco_fs_fraction * m_fs_Hz;
    const double fold_Hz = m_fs_Hz / m_decimation;
    const double half_fs_Hz = m_fs_Hz / 2.0;
    for (int i = 0; i < N; ++i) {
        const double f_out = out.frequencies[i];
        const int k_lo = static_cast<int>(std::floor((-half_fs_Hz - f_out) / fold_Hz));
        const int k_hi = static_cast<int>(std::ceil((half_fs_Hz - f_out) / fold_Hz));
        double input_sum_W = 0.0;
        double weight_sum = 0.0;
        for (int k = k_lo; k <= k_hi; ++k) {
            const double g_Hz = f_out + k * fold_Hz;
            if (std::abs(g_Hz) >= half_fs_Hz)
                continue;
            const double gain = response.powerGain(g_Hz);
            if (!(gain > 0.0))
                continue;
            input_sum_W += folded_noise_psd(*input, g_Hz + nco_Hz, m_fs_Hz) * gain;
            weight_sum += gain;
        }
        out.noise_W[i] = input_sum_W * real_input_noise_scale;
        out.noise_added_W[i] = added_density_W_per_Hz * weight_sum;
    }

    out.computeTotalNoise();

    // -- Tone mapping: real-domain conjugate expansion -> signed alias -> DDC -> filter fold --
    out.tones = map_tone_components_to_complex(source_tones, m_fs_Hz, m_decimation,
                                               m_nco_fs_fraction, response);

    out.bumpGeneration();
}

rf_power::BandPower AdcEngine::outputBandPower(const rf_power::Band &band) const {
    return rf_power::bandPower(m_node.outputs[0], band);
}

bool AdcEngine::strongestFundamental(const rf_power::Band &band, double &signal_W,
                                     double &fullscale_W) const {
    bool found = false;
    signal_W = 0.0;
    fullscale_W = 0.0;
    for (const auto &fundamental : m_fundamentals) {
        // A real fundamental's two images are one tone; both in band are summed here.
        double in_band_W = 0.0;
        for (const auto &tone : fundamental.output)
            if (band.contains(tone.freq_Hz))
                in_band_W += 0.001 * std::pow(10.0, tone.power_dBm / 10.0);
        if (!(in_band_W > 0.0))
            continue;
        if (!found || in_band_W > signal_W) {
            found = true;
            signal_W = in_band_W;
            // Same tone at full scale: the output power scales with input power, so this is the
            // reference that makes DR - SNR equal the tone's backoff.
            fullscale_W =
                in_band_W * std::pow(10.0, (m_full_scale_dBm - fundamental.input_dBm) / 10.0);
        }
    }
    return found;
}

bool AdcEngine::hasFundamentalInBand(const rf_power::Band &band) const {
    double signal_W = 0.0;
    double fullscale_W = 0.0;
    return strongestFundamental(band, signal_W, fullscale_W);
}

double AdcEngine::dynamicRange_dB(const rf_power::Band &band) const {
    const rf_power::BandPower power = outputBandPower(band);
    if (!power.valid)
        return std::numeric_limits<double>::quiet_NaN();
    if (!(power.noise_W > 0.0))
        return std::numeric_limits<double>::infinity();
    double signal_W = 0.0;
    double fullscale_W = 0.0;
    // No in-band fundamental: the real full-scale sine reference, P_FS, with both images counted.
    if (!strongestFundamental(band, signal_W, fullscale_W))
        fullscale_W = 0.001 * std::pow(10.0, m_full_scale_dBm / 10.0);
    return 10.0 * std::log10(fullscale_W / power.noise_W);
}

double AdcEngine::bandNoise_dBm(const rf_power::Band &band) const {
    const rf_power::BandPower power = outputBandPower(band);
    if (!power.valid)
        return std::numeric_limits<double>::quiet_NaN();
    if (!(power.noise_W > 0.0))
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(power.noise_W / 0.001);
}

double AdcEngine::measuredSnr_dB(const rf_power::Band &band) const {
    const rf_power::BandPower power = outputBandPower(band);
    if (!power.valid)
        return std::numeric_limits<double>::quiet_NaN();
    double signal_W = 0.0;
    double fullscale_W = 0.0;
    if (!strongestFundamental(band, signal_W, fullscale_W))
        return std::numeric_limits<double>::quiet_NaN();
    if (!(power.noise_W > 0.0))
        return std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(signal_W / power.noise_W);
}

nlohmann::json AdcEngine::conditionSnapshot() const {
    nlohmann::json state = serialize();
    // Fractional D is a real slot, so it is a float even at an integral value.
    state["decimation"] = m_decimation;
    return state;
}

nlohmann::json AdcEngine::serialize() const {
    // Integral ratios keep the integer encoding of earlier projects; only fractional D is a float.
    const nlohmann::json decimation = (m_decimation == std::floor(m_decimation))
                                          ? nlohmann::json(static_cast<int>(m_decimation))
                                          : nlohmann::json(m_decimation);
    return {{"sample_rate_Hz", m_fs_Hz},
            {"nsd_dBm_per_Hz", m_nsd_dBm_per_Hz},
            {"decimation", decimation},
            {"decimation_filter", m_decimation_filter},
            {"decimation_stopband_dB", m_decimation_stopband_dB},
            {"decimation_transition_Hz", m_decimation_transition_Hz},
            {"nco_fs_fraction", m_nco_fs_fraction},
            {"full_scale_dBm", m_full_scale_dBm},
            {"enable_clipping", m_enable_clipping},
            {"bits", m_bits},
            {"enob", m_enob},
            {"aperture_jitter_fs", m_aperture_jitter_fs},
            {"sfdr_dBc", m_sfdr_dBc},
            {"spur_order", m_spur_order}};
}

void AdcEngine::deserialize(const nlohmann::json &j) {
    const double fs =
        j.contains("sample_rate_Hz") ? j["sample_rate_Hz"].get<double>() : j.value("fs_Hz", 1e9);
    setFs_Hz(fs);
    m_nsd_dBm_per_Hz = j.value("nsd_dBm_per_Hz", -155.0);
    setDecimation(j.value("decimation", 2.0));
    setDecimationFilterEnabled(j.value("decimation_filter", false));
    setDecimationStopband_dB(j.value("decimation_stopband_dB", 60.0));
    setDecimationTransition_Hz(j.value("decimation_transition_Hz", 50e6));
    setNcoFsFraction(j.value("nco_fs_fraction", 0.25));
    setFullScale_dBm(j.value("full_scale_dBm", 10.0));
    setClippingEnabled(j.value("enable_clipping", false));
    setBits(j.value("bits", 0));
    setEnob(j.value("enob", 0.0));
    setApertureJitter_fs(j.value("aperture_jitter_fs", 0.0));
    setSfdr_dBc(j.value("sfdr_dBc", 0.0));
    setSpurOrder(j.value("spur_order", 2));
    m_dirty = true;
}

std::string AdcEngine::hoverSummary() const {
    std::string summary = "Fs: " + std::to_string(m_fs_Hz / 1e6) +
                          " MHz | D: " + std::to_string(m_decimation) +
                          " | Fs/D: " + std::to_string(outputSampleRate_Hz() / 1e6) + " MHz" +
                          " | NSD: " + std::to_string(m_nsd_dBm_per_Hz) + " dBm/Hz" +
                          " | FS: " + std::to_string(m_full_scale_dBm) + " dBm";
    if (m_last_clipped)
        summary += " | CLIP";
    else if (std::isfinite(m_last_input_dBm))
        summary += " | backoff: " + std::to_string(inputBackoff_dB()) + " dB";
    return summary;
}
