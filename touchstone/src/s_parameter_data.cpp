#include "s_parameter_data.h"
#include "logging_core.h"
#include "sha256.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

namespace {

constexpr double kSystemImpedance = 50.0; // Ohms, the simulator's reference

// Solves M X = R in place for X (both n x n, row-major). M is destroyed and R
// holds X on return. Returns false when M is singular.
bool solveInPlace(std::vector<std::complex<double>> &m, std::vector<std::complex<double>> &r,
                  int n) {
    for (int c = 0; c < n; ++c) {
        int pivot = c;
        for (int row = c + 1; row < n; ++row)
            if (std::abs(m[row * n + c]) > std::abs(m[pivot * n + c]))
                pivot = row;
        if (!(std::abs(m[pivot * n + c]) > 0.0))
            return false;
        if (pivot != c) {
            for (int j = 0; j < n; ++j) {
                std::swap(m[pivot * n + j], m[c * n + j]);
                std::swap(r[pivot * n + j], r[c * n + j]);
            }
        }
        for (int row = 0; row < n; ++row) {
            if (row == c)
                continue;
            std::complex<double> f = m[row * n + c] / m[c * n + c];
            if (f == std::complex<double>(0.0, 0.0))
                continue;
            for (int j = c; j < n; ++j)
                m[row * n + j] -= f * m[c * n + j];
            for (int j = 0; j < n; ++j)
                r[row * n + j] -= f * r[c * n + j];
        }
    }
    for (int row = 0; row < n; ++row) {
        std::complex<double> d = m[row * n + row];
        for (int j = 0; j < n; ++j)
            r[row * n + j] /= d;
    }
    return true;
}

// Renormalises one n-port S matrix (row-major) from a uniform reference R to 50 ohm.
// Z = R (I-S)^-1 (I+S) and S' = (Z-50)(Z+50)^-1. Both factors are polynomials in S,
// so they commute and S' = A B^-1 with A = (R-50) I + (R+50) S and
// B = (R+50) I + (R-50) S. This needs no inverse of (I-S), so S = 1 (open) is fine.
bool renormalizeTo50(std::vector<std::complex<double>> &s, int n, double ref) {
    if (!(ref > 0.0) || !std::isfinite(ref))
        return false;
    using cd = std::complex<double>;
    std::vector<cd> a(s.size()), b(s.size());
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            cd sij = s[i * n + j];
            cd eye = (i == j) ? cd(1.0, 0.0) : cd(0.0, 0.0);
            a[i * n + j] = (ref - kSystemImpedance) * eye + (ref + kSystemImpedance) * sij;
            b[i * n + j] = (ref + kSystemImpedance) * eye + (ref - kSystemImpedance) * sij;
        }
    }
    if (!solveInPlace(b, a, n))
        return false;
    s = std::move(a);
    return true;
}

bool readJsonInt(const nlohmann::json &value, int &out) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            return false;
        out = static_cast<int>(number);
        return true;
    }
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max())
            return false;
        out = static_cast<int>(number);
        return true;
    }
    return false;
}

bool readJsonNumber(const nlohmann::json &value, double &out) {
    if (!value.is_number())
        return false;
    out = value.get<double>();
    return std::isfinite(out);
}

bool readJsonString(const nlohmann::json &object, const char *key, std::string &out) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_string())
        return false;
    out = found->get<std::string>();
    return true;
}

} // namespace

nlohmann::json SParameterData::toJson() const {
    nlohmann::json header = {{"instrument", m_header.instrument},
                             {"device", m_header.device},
                             {"description", m_header.description},
                             {"capture_date", m_header.capture_date}};
    nlohmann::json params = nlohmann::json::array();
    for (const auto &row : m_params) {
        nlohmann::json encoded_row = nlohmann::json::array();
        for (const auto &value : row) {
            encoded_row.push_back(nlohmann::json::array({value.real(), value.imag()}));
        }
        params.push_back(std::move(encoded_row));
    }
    return nlohmann::json{{"num_ports", m_num_ports},
                          {"reference_impedance", m_reference_impedance},
                          {"origin", touchstoneOriginName(m_origin)},
                          {"header", std::move(header)},
                          {"file_sha256", m_file_sha256},
                          {"gain_profile", m_gain_profile},
                          {"freqs", m_freqs},
                          {"params", std::move(params)}};
}

bool SParameterData::fromJson(const nlohmann::json &j) {
    if (!j.is_object())
        return false;

    const auto num_ports_it = j.find("num_ports");
    int num_ports = 0;
    if (num_ports_it == j.end() || !readJsonInt(*num_ports_it, num_ports) || num_ports < 0)
        return false;

    const auto reference_it = j.find("reference_impedance");
    double reference = 0.0;
    if (reference_it == j.end() || !readJsonNumber(*reference_it, reference) || !(reference > 0.0))
        return false;

    const auto origin_it = j.find("origin");
    if (origin_it == j.end() || !origin_it->is_string())
        return false;
    const auto origin = parseTouchstoneOriginName(origin_it->get<std::string>());
    if (!origin)
        return false;

    const auto header_it = j.find("header");
    if (header_it == j.end() || !header_it->is_object())
        return false;
    TouchstoneHeaderMetadata header;
    if (!readJsonString(*header_it, "instrument", header.instrument) ||
        !readJsonString(*header_it, "device", header.device) ||
        !readJsonString(*header_it, "description", header.description) ||
        !readJsonString(*header_it, "capture_date", header.capture_date))
        return false;

    std::string file_sha256;
    if (!readJsonString(j, "file_sha256", file_sha256))
        return false;

    const auto gain_profile_it = j.find("gain_profile");
    if (gain_profile_it == j.end() || !gain_profile_it->is_boolean())
        return false;
    const bool gain_profile = gain_profile_it->get<bool>();

    const auto freqs_it = j.find("freqs");
    if (freqs_it == j.end() || !freqs_it->is_array())
        return false;
    std::vector<double> freqs;
    freqs.reserve(freqs_it->size());
    for (const auto &value : *freqs_it) {
        double frequency = 0.0;
        if (!readJsonNumber(value, frequency) || frequency < 0.0 ||
            (!freqs.empty() && frequency <= freqs.back()))
            return false;
        freqs.push_back(frequency);
    }

    const std::uint64_t port_count = static_cast<std::uint64_t>(num_ports);
    const std::uint64_t parameter_count = port_count * port_count;
    if (port_count > std::numeric_limits<std::uint32_t>::max() ||
        parameter_count > std::numeric_limits<std::uint32_t>::max())
        return false;

    const auto params_it = j.find("params");
    if (params_it == j.end() || !params_it->is_array() || params_it->size() != freqs.size())
        return false;
    std::vector<std::vector<std::complex<double>>> params;
    params.reserve(params_it->size());
    for (const auto &row_it : *params_it) {
        if (!row_it.is_array() || row_it.size() != static_cast<std::size_t>(parameter_count))
            return false;
        std::vector<std::complex<double>> row;
        row.reserve(row_it.size());
        for (const auto &pair : row_it) {
            if (!pair.is_array() || pair.size() != 2)
                return false;
            double real = 0.0;
            double imag = 0.0;
            if (!readJsonNumber(pair[0], real) || !readJsonNumber(pair[1], imag))
                return false;
            row.emplace_back(real, imag);
        }
        params.push_back(std::move(row));
    }
    if (!freqs.empty() && (num_ports == 0 || params.empty()))
        return false;

    m_num_ports = num_ports;
    m_reference_impedance = reference;
    m_origin = *origin;
    m_header = std::move(header);
    m_file_sha256 = std::move(file_sha256);
    m_gain_profile = gain_profile;
    m_freqs = std::move(freqs);
    m_params = std::move(params);
    return true;
}

bool SParameterData::load(const std::string &filepath) {
    std::string digest;
    auto data = TouchstoneParser::parseWithDigest(filepath, digest);
    return install(std::move(data), std::move(digest), filepath);
}

bool SParameterData::loadBytes(const std::string &bytes, const std::string &filename) {
    return install(TouchstoneParser::parseBytes(bytes, filename), simulator::sha256::hex(bytes),
                   filename);
}

bool SParameterData::install(std::optional<TouchstoneData> data, std::string digest,
                             const std::string &filepath) {
    m_freqs.clear();
    m_params.clear();
    m_num_ports = 0;
    m_reference_impedance = 50.0;
    m_origin = TouchstoneOrigin::Undeclared;
    m_header = {};
    m_file_sha256.clear();
    m_gain_profile = false;

    if (!data.has_value()) {
        LOG_WARN("Failed to load S-parameter file: %s", filepath.c_str());
        return false;
    }
    if (data->parameter != TouchstoneData::Parameter::S) {
        LOG_WARN("Touchstone file does not contain S-parameters: %s", filepath.c_str());
        return false;
    }
    if (data->reference_impedance != kSystemImpedance) {
        for (auto &point : data->parameters) {
            if (!renormalizeTo50(point, data->num_ports, data->reference_impedance)) {
                LOG_WARN("Cannot renormalise S-parameters from %g ohm to 50 ohm: %s",
                         data->reference_impedance, filepath.c_str());
                return false;
            }
        }
    }
    m_num_ports = data->num_ports;
    m_reference_impedance = data->reference_impedance;
    m_origin = data->origin;
    m_header = std::move(data->metadata);
    m_file_sha256 = std::move(digest);
    m_freqs = std::move(data->frequencies);
    m_params = std::move(data->parameters);
    LOG_INFO("Loaded S-parameter data from %s (%zu points, %d ports)", filepath.c_str(),
             m_freqs.size(), m_num_ports);
    return true;
}

bool SParameterData::installGainProfile(const std::vector<double> &freqs_Hz,
                                        const std::vector<double> &gains_linear) {
    if (freqs_Hz.size() != gains_linear.size() || freqs_Hz.empty())
        return false;
    for (size_t i = 0; i < freqs_Hz.size(); ++i) {
        if (!std::isfinite(freqs_Hz[i]) || !std::isfinite(gains_linear[i]))
            return false;
    }
    // Keep the previous table on refusal.
    m_num_ports = 2;
    m_reference_impedance = kSystemImpedance;
    m_origin = TouchstoneOrigin::Calculated;
    m_header = {};
    m_file_sha256.clear();
    m_freqs = freqs_Hz;
    m_params.assign(freqs_Hz.size(), std::vector<std::complex<double>>(4, {0.0, 0.0}));
    for (size_t i = 0; i < freqs_Hz.size(); ++i)
        m_params[i][2] = {gains_linear[i], 0.0};
    m_gain_profile = true;
    return true;
}

TouchstoneFileInfo SParameterData::fileInfo() const {
    TouchstoneFileInfo info;
    info.loaded = loaded();
    info.num_ports = m_num_ports;
    info.reference_impedance_ohm = m_reference_impedance;
    info.point_count = m_freqs.size();
    info.frequency_min_Hz = m_freqs.empty() ? 0.0 : m_freqs.front();
    info.frequency_max_Hz = m_freqs.empty() ? 0.0 : m_freqs.back();
    info.origin = m_origin;
    info.header = m_header;
    return info;
}

std::complex<double> SParameterData::interpolate(double freq_Hz, int param_idx) const {
    if (m_freqs.empty() || m_params.empty())
        return {1.0, 0.0};
    int total = m_num_ports * m_num_ports;
    if (param_idx < 0 || param_idx >= total)
        return {1.0, 0.0};
    const bool negative_frequency = freq_Hz < 0.0;
    freq_Hz = std::abs(freq_Hz);
    if (freq_Hz <= m_freqs.front()) {
        auto response = m_params.front()[param_idx];
        return negative_frequency ? std::conj(response) : response;
    }
    if (freq_Hz >= m_freqs.back()) {
        auto response = m_params.back()[param_idx];
        return negative_frequency ? std::conj(response) : response;
    }

    auto it = std::lower_bound(m_freqs.begin(), m_freqs.end(), freq_Hz);
    size_t i =
        (it == m_freqs.begin()) ? 0 : static_cast<size_t>(std::distance(m_freqs.begin(), it) - 1);
    double f0 = m_freqs[i], f1 = m_freqs[i + 1];
    double t = (freq_Hz - f0) / (f1 - f0);
    auto p0 = m_params[i][param_idx];
    auto p1 = m_params[i + 1][param_idx];
    auto response = p0 + t * (p1 - p0);
    return negative_frequency ? std::conj(response) : response;
}

void SParameterData::applyToTone(Spectrum::Tone &tone, int param_idx) const {
    const auto S = interpolate(tone.freq_Hz, param_idx);
    const double magnitude = std::max(std::abs(S), std::numeric_limits<double>::min());
    tone.power_dBm += 20.0 * std::log10(magnitude);
    tone.phase_deg += std::arg(S) * 180.0 / std::numbers::pi;
}

void SParameterData::applyPhaseToTone(Spectrum::Tone &tone, int param_idx) const {
    tone.phase_deg += std::arg(interpolate(tone.freq_Hz, param_idx)) * 180.0 / std::numbers::pi;
}

void SParameterData::applyToBinPhase(const Spectrum *in, Spectrum &out, int param_idx) const {
    const std::size_t count = out.frequencies.size();
    out.phase_deg.assign(count, 0.0);
    for (std::size_t i = 0; i < count; ++i) {
        const double base = (in && i < in->phase_deg.size()) ? in->phase_deg[i] : 0.0;
        out.phase_deg[i] =
            base + std::arg(interpolate(out.frequencies[i], param_idx)) * 180.0 / std::numbers::pi;
    }
}

void SParameterData::markOutOfBand(const Spectrum *in, Spectrum &out) const {
    const size_t N = out.frequencies.size();
    std::vector<bool> flags(N, false);
    if (in && in->out_of_band.size() == N)
        flags = in->out_of_band;
    for (size_t i = 0; i < N; ++i)
        flags[i] = flags[i] || !inBand(out.frequencies[i]);
    for (auto &t : out.tones)
        t.out_of_band = t.out_of_band || !inBand(t.freq_Hz);
    out.out_of_band = std::move(flags);
}
