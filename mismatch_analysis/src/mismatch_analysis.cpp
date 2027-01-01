#include "mismatch_analysis.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

#include <nlohmann/json.hpp>

namespace mismatch_analysis {
namespace {

namespace fs = std::filesystem;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kSingularEpsilon = 1e-12;

std::string lowerExtension(const fs::path &path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

std::string defaultLabel(const std::string &path) {
    const fs::path p(path);
    const std::string stem = p.stem().string();
    return stem.empty() ? path : stem;
}

std::string joinLabels(const std::vector<std::string> &labels) {
    std::string joined;
    for (const std::string &label : labels)
        joined += (joined.empty() ? "" : ", ") + label;
    return joined;
}

bool hasParentTraversal(const fs::path &path) {
    for (const fs::path &part : path) {
        if (part == "..")
            return true;
    }
    return false;
}

// Resolves one part-relative data file inside the definition folder. Absolute paths are
// accepted only when they stay inside that folder, mirroring the component library.
std::optional<fs::path> resolveDataFilePath(const fs::path &json_dir, const std::string &input) {
    if (input.empty())
        return std::nullopt;
    const fs::path relative(input);
    if (hasParentTraversal(relative))
        return std::nullopt;

    std::error_code ec;
    const fs::path root = fs::weakly_canonical(fs::absolute(json_dir, ec), ec);
    if (ec)
        return std::nullopt;
    const fs::path candidate = relative.is_absolute() ? relative : (json_dir / relative);
    const fs::path resolved = fs::weakly_canonical(fs::absolute(candidate, ec), ec);
    if (ec)
        return std::nullopt;
    const fs::path inside = fs::relative(resolved, root, ec);
    if (ec || inside.empty())
        return std::nullopt;
    auto first = inside.begin();
    if (first != inside.end() && *first == "..")
        return std::nullopt;
    return resolved;
}

bool readFiniteNumber(const nlohmann::json &object, const char *key, double &out) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_number())
        return false;
    const double value = found->get<double>();
    if (!std::isfinite(value))
        return false;
    out = value;
    return true;
}

// Parses the optional top-level `noise_parameters` array of a part definition. Malformed rows
// are skipped with a block warning so one bad row does not discard a valid S-parameter file.
void parseNoiseParameters(const nlohmann::json &document, Block &block) {
    const auto found = document.find("noise_parameters");
    if (found == document.end() || found->is_null())
        return;
    if (!found->is_array()) {
        block.warnings.push_back("noise_parameters is not an array; noise table ignored.");
        return;
    }
    std::vector<NoiseParameterPoint> parsed;
    for (std::size_t index = 0; index < found->size(); ++index) {
        const auto &row = (*found)[index];
        const std::string base = "noise_parameters[" + std::to_string(index) + "]";
        if (!row.is_object()) {
            block.warnings.push_back(base + " is not an object; row skipped.");
            continue;
        }
        NoiseParameterPoint point;
        const bool ok = readFiniteNumber(row, "frequency_Hz", point.frequency_Hz) &&
                        readFiniteNumber(row, "fmin_dB", point.fmin_dB) &&
                        readFiniteNumber(row, "gamma_opt_mag", point.gamma_opt_magnitude) &&
                        readFiniteNumber(row, "gamma_opt_angle_deg", point.gamma_opt_angle_deg) &&
                        readFiniteNumber(row, "rn_ohm", point.rn_ohm);
        if (!ok) {
            block.warnings.push_back(base + " needs finite frequency_Hz, fmin_dB, gamma_opt_mag, "
                                            "gamma_opt_angle_deg, and rn_ohm; row skipped.");
            continue;
        }
        if (point.frequency_Hz <= 0.0 || point.fmin_dB < 0.0 || point.gamma_opt_magnitude < 0.0 ||
            point.gamma_opt_magnitude >= 1.0 || point.rn_ohm < 0.0) {
            block.warnings.push_back(base +
                                     " is outside the valid range (frequency > 0, fmin_dB >= 0, "
                                     "0 <= gamma_opt_mag < 1, rn_ohm >= 0); row skipped.");
            continue;
        }
        parsed.push_back(point);
    }
    std::stable_sort(parsed.begin(), parsed.end(),
                     [](const NoiseParameterPoint &a, const NoiseParameterPoint &b) {
                         return a.frequency_Hz < b.frequency_Hz;
                     });
    // Duplicate frequencies keep the last declared row.
    for (const NoiseParameterPoint &point : parsed) {
        if (!block.noise_parameters.empty() &&
            block.noise_parameters.back().frequency_Hz == point.frequency_Hz) {
            block.noise_parameters.back() = point;
        } else {
            block.noise_parameters.push_back(point);
        }
    }
}

Block loadPartJsonBlock(const std::string &path, const std::string &label) {
    Block block;
    block.label = label.empty() ? defaultLabel(path) : label;
    block.source_path = path;
    block.from_part_json = true;

    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        block.error = "Could not open part JSON '" + path + "'.";
        return block;
    }
    nlohmann::json document;
    try {
        stream >> document;
    } catch (const std::exception &error) {
        block.error = "Invalid part JSON '" + path + "': " + error.what();
        return block;
    }
    if (!document.is_object()) {
        block.error = "Part JSON '" + path + "' is not an object.";
        return block;
    }
    if (label.empty()) {
        const auto part_number = document.find("part_number");
        if (part_number != document.end() && part_number->is_string() &&
            !part_number->get<std::string>().empty())
            block.label = part_number->get<std::string>();
    }
    parseNoiseParameters(document, block);

    std::string sparam_path;
    const auto data_files = document.find("data_files");
    if (data_files != document.end() && data_files->is_array()) {
        for (const auto &entry : *data_files) {
            if (!entry.is_object())
                continue;
            const auto type = entry.find("type");
            const auto file = entry.find("path");
            if (type == entry.end() || !type->is_string() ||
                type->get<std::string>() != "s_parameters")
                continue;
            if (file != entry.end() && file->is_string()) {
                sparam_path = file->get<std::string>();
                break;
            }
        }
    }
    if (sparam_path.empty()) {
        block.error = "Part JSON '" + path + "' declares no s_parameters data file.";
        return block;
    }
    const fs::path json_dir = fs::path(path).parent_path();
    const auto resolved =
        resolveDataFilePath(json_dir.empty() ? fs::path(".") : json_dir, sparam_path);
    if (!resolved) {
        block.error = "Part JSON '" + path +
                      "' references an S-parameter file outside its "
                      "folder: '" +
                      sparam_path + "'.";
        return block;
    }
    block.data_path = resolved->string();
    if (!block.data.load(block.data_path)) {
        block.error = "Could not load S-parameter file '" + block.data_path + "' referenced by '" +
                      path + "'.";
        return block;
    }
    block.has_s11 = block.has_s22 = block.has_s12 = !block.data.gainProfile();
    if (block.data.numPorts() != 2) {
        block.error = "S-parameter file '" + block.data_path + "' has " +
                      std::to_string(block.data.numPorts()) +
                      " ports; mismatch cascade needs a 2-port network.";
        return block;
    }
    return block;
}

Block loadTouchstoneBlock(const std::string &path, const std::string &label) {
    Block block;
    block.label = label.empty() ? defaultLabel(path) : label;
    block.source_path = path;
    if (!block.data.load(path)) {
        block.error = "Could not load S-parameter file '" + path + "'.";
        return block;
    }
    block.has_s11 = block.has_s22 = block.has_s12 = !block.data.gainProfile();
    if (block.data.numPorts() != 2) {
        block.error = "S-parameter file '" + path + "' has " +
                      std::to_string(block.data.numPorts()) +
                      " ports; mismatch cascade needs a 2-port network.";
        return block;
    }
    return block;
}

struct ScatteringMatrix {
    std::complex<double> s11{0.0, 0.0};
    std::complex<double> s12{1.0, 0.0};
    std::complex<double> s21{1.0, 0.0};
    std::complex<double> s22{0.0, 0.0};
};

bool finiteScattering(const ScatteringMatrix &s) {
    return std::isfinite(s.s11.real()) && std::isfinite(s.s11.imag()) &&
           std::isfinite(s.s12.real()) && std::isfinite(s.s12.imag()) &&
           std::isfinite(s.s21.real()) && std::isfinite(s.s21.imag()) &&
           std::isfinite(s.s22.real()) && std::isfinite(s.s22.imag());
}

// Redheffer star product: S of network A followed by network B. Does not divide by S21, so a
// stopband block with zero transmission cascades cleanly; only the feedback denominator can be
// singular.
bool cascadeScattering(const ScatteringMatrix &a, const ScatteringMatrix &b,
                       ScatteringMatrix &out) {
    const std::complex<double> denominator = 1.0 - a.s22 * b.s11;
    if (!std::isfinite(denominator.real()) || !std::isfinite(denominator.imag()) ||
        std::abs(denominator) < kSingularEpsilon)
        return false;
    out.s11 = a.s11 + a.s12 * b.s11 * a.s21 / denominator;
    out.s12 = a.s12 * b.s12 / denominator;
    out.s21 = a.s21 * b.s21 / denominator;
    out.s22 = b.s22 + b.s21 * a.s22 * b.s12 / denominator;
    return finiteScattering(out);
}

double returnLossDb(double reflection_magnitude) {
    if (reflection_magnitude <= 0.0)
        return kInf;
    return -20.0 * std::log10(reflection_magnitude);
}

double vswr(double reflection_magnitude) {
    if (reflection_magnitude <= 0.0)
        return 1.0;
    if (reflection_magnitude >= 1.0)
        return kInf;
    return (1.0 + reflection_magnitude) / (1.0 - reflection_magnitude);
}

struct NoiseSample {
    double fmin_linear = 1.0;
    std::complex<double> y_opt{0.0, 0.0};
    double rn_ohm = 0.0;
};

struct NoiseEvaluation {
    bool available = false;
    bool out_of_band = false;
    NoiseSample sample;
};

// Linear interpolation on real/imaginary Gamma_opt (no angle wrap), Fmin in dB, and Rn; edge
// hold outside the table band, matching SParameterData::interpolate().
NoiseEvaluation evaluateNoise(const Block &block, double frequency_Hz) {
    NoiseEvaluation result;
    if (block.noise_parameters.empty())
        return result;
    const auto &table = block.noise_parameters;
    result.out_of_band =
        frequency_Hz < table.front().frequency_Hz || frequency_Hz > table.back().frequency_Hz;
    const double frequency = std::abs(frequency_Hz);
    auto gammaOf = [](const NoiseParameterPoint &point) {
        const double radians = point.gamma_opt_angle_deg * std::numbers::pi / 180.0;
        return std::complex<double>(point.gamma_opt_magnitude * std::cos(radians),
                                    point.gamma_opt_magnitude * std::sin(radians));
    };
    double fmin_dB = table.front().fmin_dB;
    std::complex<double> gamma = gammaOf(table.front());
    double rn = table.front().rn_ohm;
    if (table.size() == 1 || frequency <= table.front().frequency_Hz) {
        // taken from the first row
    } else if (frequency >= table.back().frequency_Hz) {
        fmin_dB = table.back().fmin_dB;
        gamma = gammaOf(table.back());
        rn = table.back().rn_ohm;
    } else {
        for (std::size_t i = 1; i < table.size(); ++i) {
            if (frequency <= table[i].frequency_Hz) {
                const NoiseParameterPoint &lower = table[i - 1];
                const NoiseParameterPoint &upper = table[i];
                const double span = upper.frequency_Hz - lower.frequency_Hz;
                const double t = span > 0.0 ? (frequency - lower.frequency_Hz) / span : 0.0;
                fmin_dB = lower.fmin_dB + t * (upper.fmin_dB - lower.fmin_dB);
                gamma = gammaOf(lower) + t * (gammaOf(upper) - gammaOf(lower));
                rn = lower.rn_ohm + t * (upper.rn_ohm - lower.rn_ohm);
                break;
            }
        }
    }
    const double y0 = 1.0 / kReferenceImpedanceOhm;
    const std::complex<double> denominator = 1.0 + gamma;
    if (std::abs(denominator) < kSingularEpsilon) {
        result.available = false;
        return result;
    }
    result.sample.fmin_linear = std::pow(10.0, fmin_dB / 10.0);
    result.sample.y_opt = y0 * (1.0 - gamma) / denominator;
    result.sample.rn_ohm = rn;
    result.available = true;
    return result;
}

struct ChainMatrix {
    std::complex<double> m[2][2] = {{{1.0, 0.0}, {0.0, 0.0}}, {{0.0, 0.0}, {1.0, 0.0}}};
};

struct CorrelationMatrix {
    std::complex<double> m[2][2] = {{{0.0, 0.0}, {0.0, 0.0}}, {{0.0, 0.0}, {0.0, 0.0}}};
};

// [V1; I1] = ABCD [V2; I2_out] with I2_out leaving port 2 into the load.
bool abcdFromScattering(const ScatteringMatrix &s, double z0, ChainMatrix &matrix) {
    if (std::abs(s.s21) < kSingularEpsilon)
        return false;
    const std::complex<double> two_s21 = 2.0 * s.s21;
    const std::complex<double> one_plus_11 = 1.0 + s.s11;
    const std::complex<double> one_minus_11 = 1.0 - s.s11;
    const std::complex<double> one_plus_22 = 1.0 + s.s22;
    const std::complex<double> one_minus_22 = 1.0 - s.s22;
    const std::complex<double> product = s.s12 * s.s21;
    matrix.m[0][0] = (one_plus_11 * one_minus_22 + product) / two_s21;
    matrix.m[0][1] = z0 * (one_plus_11 * one_plus_22 - product) / two_s21;
    matrix.m[1][0] = (one_minus_11 * one_minus_22 - product) / (two_s21 * z0);
    matrix.m[1][1] = (one_minus_11 * one_plus_22 + product) / two_s21;
    for (const auto &row : matrix.m) {
        for (const auto &value : row) {
            if (!std::isfinite(value.real()) || !std::isfinite(value.imag()))
                return false;
        }
    }
    return true;
}

ChainMatrix multiply(const ChainMatrix &a, const ChainMatrix &b) {
    ChainMatrix out;
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            out.m[row][column] = a.m[row][0] * b.m[0][column] + a.m[row][1] * b.m[1][column];
        }
    }
    return out;
}

// Adds prefix * c * prefix^dagger into total.
void accumulateCorrelation(CorrelationMatrix &total, const ChainMatrix &prefix,
                           const CorrelationMatrix &c) {
    std::complex<double> temp[2][2] = {};
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            temp[row][column] =
                prefix.m[row][0] * c.m[0][column] + prefix.m[row][1] * c.m[1][column];
        }
    }
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            const std::complex<double> conjugate_p0 = std::conj(prefix.m[column][0]);
            const std::complex<double> conjugate_p1 = std::conj(prefix.m[column][1]);
            total.m[row][column] += temp[row][0] * conjugate_p0 + temp[row][1] * conjugate_p1;
        }
    }
}

CorrelationMatrix stageCorrelation(const NoiseSample &noise) {
    const double fmin_minus_one = noise.fmin_linear - 1.0;
    CorrelationMatrix c;
    // Normalised by 4 k T0 B: c_vv = Rn, c_ii = Rn |Yopt|^2,
    // c_iv = <i v*> = (Fmin - 1)/2 - Rn Yopt, c_vi = conj(c_iv).
    c.m[0][0] = {noise.rn_ohm, 0.0};
    c.m[1][1] = {noise.rn_ohm * std::norm(noise.y_opt), 0.0};
    c.m[1][0] = std::complex<double>(0.5 * fmin_minus_one, 0.0) - noise.rn_ohm * noise.y_opt;
    c.m[0][1] = std::conj(c.m[1][0]);
    return c;
}

// Evaluates the cascaded noise factor at source admittance Ys from the total chain noise
// correlation matrix. Returns false when the source admittance or result is not physical.
bool noiseFactorFromCorrelation(const CorrelationMatrix &total, std::complex<double> ys,
                                double &factor) {
    const double gs = ys.real();
    if (!(gs > 0.0) || !std::isfinite(gs))
        return false;
    const std::complex<double> c_vv = total.m[0][0];
    const std::complex<double> c_iv = total.m[1][0];
    const std::complex<double> c_ii = total.m[1][1];
    const double numerator =
        c_ii.real() + std::norm(ys) * c_vv.real() + 2.0 * std::real(std::conj(ys) * c_iv);
    if (!std::isfinite(numerator))
        return false;
    const double value = 1.0 + numerator / gs;
    if (!std::isfinite(value) || value <= 0.0)
        return false;
    factor = std::max(1.0, value);
    return true;
}

} // namespace

std::vector<double> linearGrid(double start_Hz, double stop_Hz, int points) {
    if (!std::isfinite(start_Hz) || !std::isfinite(stop_Hz) || stop_Hz <= start_Hz)
        return {};
    const int count = std::max(2, points);
    std::vector<double> frequencies;
    frequencies.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const double fraction = static_cast<double>(i) / static_cast<double>(count - 1);
        frequencies.push_back(start_Hz + fraction * (stop_Hz - start_Hz));
    }
    return frequencies;
}

Block loadBlock(const std::string &path, const std::string &label) {
    if (lowerExtension(path) == ".json")
        return loadPartJsonBlock(path, label);
    return loadTouchstoneBlock(path, label);
}

Block makeBlock(const std::string &label, const std::string &source_path,
                const SParameterData &data, bool has_reflection_data,
                std::vector<NoiseParameterPoint> noise_parameters,
                std::vector<std::string> warnings) {
    Block block;
    block.label = label.empty() ? defaultLabel(source_path) : label;
    block.source_path = source_path;
    block.data = data;
    block.has_s11 = block.has_s22 = block.has_s12 = has_reflection_data;
    block.noise_parameters = std::move(noise_parameters);
    block.warnings = std::move(warnings);
    if (!block.data.loaded()) {
        block.error = "S-parameter data is not loaded.";
        return block;
    }
    if (block.data.numPorts() != 2) {
        block.error = "S-parameter data has " + std::to_string(block.data.numPorts()) +
                      " ports; mismatch cascade needs a 2-port network.";
        return block;
    }
    std::stable_sort(block.noise_parameters.begin(), block.noise_parameters.end(),
                     [](const NoiseParameterPoint &a, const NoiseParameterPoint &b) {
                         return a.frequency_Hz < b.frequency_Hz;
                     });
    return block;
}

Block makeGainBlock(const std::string &label, const std::string &source_path,
                    const std::vector<double> &frequencies_Hz,
                    const std::vector<double> &gains_linear) {
    Block block;
    block.label = label.empty() ? defaultLabel(source_path) : label;
    block.source_path = source_path;
    block.has_s11 = block.has_s22 = block.has_s12 = false;
    if (frequencies_Hz.empty() || frequencies_Hz.size() != gains_linear.size()) {
        block.error = "Gain block needs one finite frequency per gain.";
        return block;
    }
    for (std::size_t i = 0; i < frequencies_Hz.size(); ++i) {
        if (!std::isfinite(frequencies_Hz[i]) || frequencies_Hz[i] <= 0.0 ||
            (i > 0 && frequencies_Hz[i] <= frequencies_Hz[i - 1])) {
            block.error = "Gain block frequencies must be positive and strictly ascending.";
            return block;
        }
    }
    std::vector<double> sanitized = gains_linear;
    for (double &gain : sanitized) {
        if (!std::isfinite(gain) || gain < 0.0)
            gain = 0.0;
    }
    if (!block.data.installGainProfile(frequencies_Hz, sanitized)) {
        block.error = "Could not install the gain-only S-parameter profile.";
        return block;
    }
    return block;
}

Result cascade(const std::vector<Block> &blocks, const std::vector<double> &frequencies_Hz,
               double source_resistance_ohm, double source_reactance_ohm) {
    Result result;
    result.frequencies_Hz = frequencies_Hz;
    if (blocks.empty()) {
        result.warnings.push_back("No S-parameter stages were selected.");
        return result;
    }
    bool all_usable = true;
    for (const Block &block : blocks) {
        StageInfo info;
        info.label = block.label;
        info.source_path = block.source_path;
        info.data_path = block.data_path;
        info.from_part_json = block.from_part_json;
        info.has_s11 = block.has_s11;
        info.has_s22 = block.has_s22;
        info.has_noise_parameters = !block.noise_parameters.empty();
        info.num_ports = block.data.numPorts();
        if (block.data.loaded() && !block.data.freqs().empty()) {
            info.frequency_min_Hz = block.data.freqs().front();
            info.frequency_max_Hz = block.data.freqs().back();
        }
        if (!block.noise_parameters.empty()) {
            info.noise_min_Hz = block.noise_parameters.front().frequency_Hz;
            info.noise_max_Hz = block.noise_parameters.back().frequency_Hz;
        }
        info.warnings = block.warnings;
        if (!block.loaded()) {
            info.error = block.error.empty() ? "S-parameter block is not loaded." : block.error;
            result.warnings.push_back("Stage '" + block.label + "': " + info.error);
            all_usable = false;
        } else if (block.data.numPorts() != 2) {
            info.error = "S-parameter block is not a 2-port network.";
            result.warnings.push_back("Stage '" + block.label + "': " + info.error);
            all_usable = false;
        }
        for (const std::string &warning : block.warnings)
            result.warnings.push_back("Stage '" + block.label + "': " + warning);
        result.stages.push_back(std::move(info));
    }
    if (!all_usable)
        return result;
    if (frequencies_Hz.empty()) {
        result.warnings.push_back("The analysis frequency grid is empty.");
        return result;
    }
    for (double frequency : frequencies_Hz) {
        if (!std::isfinite(frequency) || frequency <= 0.0) {
            result.warnings.push_back(
                "The analysis frequency grid contains a non-positive or non-finite frequency.");
            return result;
        }
    }

    std::vector<std::string> missing_s11;
    std::vector<std::string> missing_s22;
    std::vector<std::string> missing_noise;
    for (const Block &block : blocks) {
        if (!block.has_s11)
            missing_s11.push_back(block.label);
        if (!block.has_s22)
            missing_s22.push_back(block.label);
        if (block.noise_parameters.empty())
            missing_noise.push_back(block.label);
    }
    const bool source_valid = std::isfinite(source_resistance_ohm) &&
                              std::isfinite(source_reactance_ohm) && source_resistance_ohm > 0.0;
    const std::complex<double> source_impedance(source_resistance_ohm, source_reactance_ohm);
    const std::complex<double> source_admittance =
        source_valid ? 1.0 / source_impedance : std::complex<double>(0.0, 0.0);

    std::size_t out_of_band_count = 0;
    std::size_t noise_out_of_band_count = 0;
    std::size_t unstable_count = 0;
    std::size_t singular_count = 0;
    std::size_t noise_unavailable_count = 0;

    result.computable = true;
    result.points.reserve(frequencies_Hz.size());
    std::vector<ScatteringMatrix> stage_scattering(blocks.size());

    for (const double frequency : frequencies_Hz) {
        PointResult point;
        point.flags.missing_s11 = !missing_s11.empty();
        point.flags.missing_s22 = !missing_s22.empty();
        point.flags.noise_parameters_missing = !missing_noise.empty();

        ScatteringMatrix total; // identity through connection
        bool singular = false;
        bool forward_zero = false;
        double forward_sum_dB = 0.0;

        for (std::size_t i = 0; i < blocks.size(); ++i) {
            const Block &block = blocks[i];
            if (!block.data.inBand(frequency))
                point.flags.out_of_band = true;
            ScatteringMatrix s;
            s.s11 =
                block.has_s11 ? block.data.interpolate(frequency, 0) : std::complex<double>(0, 0);
            s.s12 =
                block.has_s12 ? block.data.interpolate(frequency, 1) : std::complex<double>(0, 0);
            s.s21 = block.data.interpolate(frequency, 2);
            s.s22 =
                block.has_s22 ? block.data.interpolate(frequency, 3) : std::complex<double>(0, 0);
            stage_scattering[i] = s;
            const double magnitude_s21 = std::abs(s.s21);
            if (magnitude_s21 <= 0.0) {
                forward_zero = true;
            } else {
                forward_sum_dB += 20.0 * std::log10(magnitude_s21);
            }
            ScatteringMatrix combined;
            if (!cascadeScattering(total, s, combined)) {
                singular = true;
                break;
            }
            total = combined;
        }

        if (singular) {
            point.flags.cascade_singular = true;
            point.transducer_gain_dB = kNaN;
            point.available_gain_dB = kNaN;
            point.mismatch_loss_dB = kNaN;
            point.forward_gain_sum_dB = kNaN;
            point.interstage_mismatch_dB = kNaN;
            point.input_return_loss_dB = kNaN;
            point.output_return_loss_dB = kNaN;
            point.input_vswr = kNaN;
            point.output_vswr = kNaN;
            point.noise_figure_dB = kNaN;
            point.flags.noise_unavailable = missing_noise.empty();
            ++singular_count;
            result.points.push_back(point);
            continue;
        }

        if (point.flags.out_of_band)
            ++out_of_band_count;

        const double gain_linear = std::norm(total.s21);
        if (std::isfinite(gain_linear) && gain_linear > 0.0) {
            point.transducer_gain_dB = 10.0 * std::log10(gain_linear);
        } else if (gain_linear == 0.0) {
            point.transducer_gain_dB = -kInf;
        } else {
            point.transducer_gain_dB = kNaN;
        }

        const double s11_mag = std::abs(total.s11);
        const double s22_mag = std::abs(total.s22);
        point.input_return_loss_dB = returnLossDb(s11_mag);
        point.output_return_loss_dB = returnLossDb(s22_mag);
        point.input_vswr = vswr(s11_mag);
        point.output_vswr = vswr(s22_mag);
        bool unstable = s11_mag >= 1.0 || s22_mag >= 1.0;

        if (s22_mag < 1.0) {
            const double mismatch_ratio = 1.0 - s22_mag * s22_mag;
            point.mismatch_loss_dB = -10.0 * std::log10(mismatch_ratio);
            point.available_gain_dB = point.transducer_gain_dB + point.mismatch_loss_dB;
        } else {
            point.available_gain_dB = kNaN;
            point.mismatch_loss_dB = kNaN;
            unstable = true;
        }

        if (forward_zero) {
            point.forward_gain_sum_dB = -kInf;
            point.interstage_mismatch_dB = kNaN;
        } else {
            point.forward_gain_sum_dB = forward_sum_dB;
            point.interstage_mismatch_dB = std::isfinite(point.transducer_gain_dB)
                                               ? point.transducer_gain_dB - forward_sum_dB
                                               : kNaN;
        }
        point.flags.unstable = unstable;
        if (unstable)
            ++unstable_count;

        // Noise figure from Fmin / Gamma_opt / Rn tables on every block.
        if (!missing_noise.empty()) {
            point.noise_figure_dB = kNaN;
        } else if (!source_valid) {
            point.flags.noise_unavailable = true;
            point.noise_figure_dB = kNaN;
            ++noise_unavailable_count;
        } else {
            std::vector<NoiseSample> samples(blocks.size());
            bool noise_ok = true;
            bool noise_oob = false;
            for (std::size_t i = 0; i < blocks.size(); ++i) {
                const NoiseEvaluation evaluated = evaluateNoise(blocks[i], frequency);
                if (!evaluated.available) {
                    noise_ok = false;
                    break;
                }
                samples[i] = evaluated.sample;
                noise_oob = noise_oob || evaluated.out_of_band;
            }
            point.flags.noise_out_of_band = noise_oob;
            if (noise_oob)
                ++noise_out_of_band_count;

            ChainMatrix prefix; // identity
            CorrelationMatrix total_correlation;
            std::vector<ChainMatrix> matrices(blocks.size());
            for (std::size_t i = 0; i < blocks.size() && noise_ok; ++i) {
                if (!abcdFromScattering(stage_scattering[i], kReferenceImpedanceOhm, matrices[i])) {
                    noise_ok = false;
                    break;
                }
                accumulateCorrelation(total_correlation, prefix, stageCorrelation(samples[i]));
                prefix = multiply(prefix, matrices[i]);
            }
            double factor = 0.0;
            if (noise_ok &&
                noiseFactorFromCorrelation(total_correlation, source_admittance, factor)) {
                point.noise_figure_dB = 10.0 * std::log10(factor);
            } else {
                point.flags.noise_unavailable = true;
                point.noise_figure_dB = kNaN;
                ++noise_unavailable_count;
            }
        }
        result.points.push_back(point);
    }

    const std::string point_count = std::to_string(frequencies_Hz.size());
    if (!missing_s11.empty())
        result.warnings.push_back(
            "S11 is missing on stage(s): " + joinLabels(missing_s11) +
            ". Missing reflection coefficients are treated as an ideal 50-ohm match and the "
            "input return loss/VSWR points are flagged.");
    if (!missing_s22.empty())
        result.warnings.push_back(
            "S22 is missing on stage(s): " + joinLabels(missing_s22) +
            ". Missing reflection coefficients are treated as an ideal 50-ohm match and the "
            "output return loss/VSWR points are flagged.");
    if (!missing_noise.empty())
        result.warnings.push_back(
            "Noise parameters are missing on stage(s): " + joinLabels(missing_noise) +
            ". Noise figure needs Fmin, Gamma_opt, and Rn on every stage.");
    if (out_of_band_count > 0)
        result.warnings.push_back(
            std::to_string(out_of_band_count) + " of " + point_count +
            " point(s) are outside at least one stage's S-parameter band; those points use "
            "edge-held values and are flagged.");
    if (noise_out_of_band_count > 0)
        result.warnings.push_back(
            std::to_string(noise_out_of_band_count) + " of " + point_count +
            " point(s) are outside at least one stage's noise-parameter table; those noise "
            "figures use edge-held values and are flagged.");
    if (singular_count > 0)
        result.warnings.push_back(std::to_string(singular_count) +
                                  " point(s) have a singular cascade denominator; metrics are "
                                  "unavailable there.");
    if (unstable_count > 0)
        result.warnings.push_back(
            std::to_string(unstable_count) +
            " point(s) have |S11| or |S22| >= 1; VSWR (and available gain when |S22| >= 1) are "
            "unavailable there.");
    if (noise_unavailable_count > 0 && missing_noise.empty() && source_valid)
        result.warnings.push_back(std::to_string(noise_unavailable_count) +
                                  " point(s) have unavailable noise figure (zero transmission or "
                                  "singular noise cascade).");
    return result;
}

} // namespace mismatch_analysis
