#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Canonical error codes for the test-flow harness. Any code other than None
// means the flow produced no rows at all: the harness fails loudly rather than
// emitting partial or NaN-filled results.
enum class FlowErrorCode {
    None,
    FileUnreadable,
    InvalidJson,
    UnsupportedVersion,
    WrongShape,
    BadFieldType,
    EmptyMeasurement,
    UnknownMetric,
    ComponentNotFound,
    PortOutOfRange,
    PathNotApplicable,
    DuplicateConditionTarget,
    DuplicateMeasurement,
    CyclicGraph,
    DeserializeFailed,
    SerializeFailed,
    UnknownCheckTarget,
    DuplicateCheckTarget,
    InvalidCheckLimits,
    InvalidBand,
    InvalidDistribution,
    InvalidMonteCarlo,
    InvalidMeasurement,
};

inline const char *flowErrorCodeName(FlowErrorCode code) {
    switch (code) {
    case FlowErrorCode::None:
        return "none";
    case FlowErrorCode::FileUnreadable:
        return "file_unreadable";
    case FlowErrorCode::InvalidJson:
        return "invalid_json";
    case FlowErrorCode::UnsupportedVersion:
        return "unsupported_version";
    case FlowErrorCode::WrongShape:
        return "wrong_shape";
    case FlowErrorCode::BadFieldType:
        return "bad_field_type";
    case FlowErrorCode::EmptyMeasurement:
        return "empty_measurement";
    case FlowErrorCode::UnknownMetric:
        return "unknown_metric";
    case FlowErrorCode::ComponentNotFound:
        return "component_not_found";
    case FlowErrorCode::PortOutOfRange:
        return "port_out_of_range";
    case FlowErrorCode::PathNotApplicable:
        return "path_not_applicable";
    case FlowErrorCode::DuplicateConditionTarget:
        return "duplicate_condition_target";
    case FlowErrorCode::DuplicateMeasurement:
        return "duplicate_measurement";
    case FlowErrorCode::CyclicGraph:
        return "cyclic_graph";
    case FlowErrorCode::DeserializeFailed:
        return "deserialize_failed";
    case FlowErrorCode::SerializeFailed:
        return "serialize_failed";
    case FlowErrorCode::UnknownCheckTarget:
        return "unknown_check_target";
    case FlowErrorCode::DuplicateCheckTarget:
        return "duplicate_check_target";
    case FlowErrorCode::InvalidCheckLimits:
        return "invalid_check_limits";
    case FlowErrorCode::InvalidBand:
        return "invalid_band";
    case FlowErrorCode::InvalidDistribution:
        return "invalid_distribution";
    case FlowErrorCode::InvalidMonteCarlo:
        return "invalid_monte_carlo";
    case FlowErrorCode::InvalidMeasurement:
        return "invalid_measurement";
    }
    return "unknown";
}

struct FlowError {
    FlowErrorCode code = FlowErrorCode::None;
    std::string message;
};

// A random distribution for a swept parameter. `mean`/`sigma` describe the
// underlying Gaussian for Gaussian and log-normal draws (for log-normal, the
// log of the value). `min`/`max` are hard bounds: the bounds of a uniform draw
// and optional clamps on the others.
enum class DistributionKind { None, Uniform, Gaussian, LogNormal };

struct Distribution {
    DistributionKind kind = DistributionKind::None;
    double mean = 0.0;
    double sigma = 0.0;
    bool has_min = false;
    double min = 0.0;
    bool has_max = false;
    double max = 0.0;

    bool active() const { return kind != DistributionKind::None; }
};

// How a Monte Carlo run draws its samples. `Random` is independent sampling;
// `LatinHypercube` stratifies every sampled dimension so each stratum is used
// exactly once.
enum class MonteCarloSampling { Random, LatinHypercube };

// Flow-level Monte Carlo settings. `enabled` is false for every flow without a
// `monte_carlo` section, so existing corner/case flows keep their exact
// behaviour. `samples` is bounded by kMaxMonteCarloSamples (10000).
struct MonteCarloConfig {
    bool enabled = false;
    std::size_t samples = 0;
    std::uint64_t seed = 0;
    MonteCarloSampling sampling = MonteCarloSampling::Random;
};

// One swept input. `path` addresses the target engine's serialize() object
// (e.g. "gain_dB", "tones[0].power_dBm"). A condition is exactly one of:
//   * deterministic corner/case mode: one run per entry in `values`, or
//   * Monte Carlo mode: `distribution` supplies one sampled value per sample.
// Mixing the two on the same condition is refused.
struct Condition {
    int component = -1;
    std::string path;
    std::vector<double> values;
    Distribution distribution;

    bool sampled() const { return distribution.active(); }
};

// One output reading. Static-band metrics use [band_start_Hz, band_stop_Hz], inclusive. An
// optional snr_bandwidth_Hz centers the noise integration band on the strongest output tone for
// each row. Cross-point cascade metrics measure from Point A (`source_component`,
// `source_port`) to this measurement's component and port; metric-specific options such as
// `frequency_Hz` live in `settings`.
struct Measurement {
    int component = -1;
    int port = 0;
    std::string metric;
    bool has_band = false;
    double band_start_Hz = 0.0;
    double band_stop_Hz = 0.0;
    bool has_snr_bandwidth = false;
    double snr_bandwidth_Hz = 0.0;
    int source_component = -1;
    int source_port = 0;
    nlohmann::json settings = nlohmann::json::object();
};

// "component:port:metric" — the key a measurement's metric is stored under in a
// row and in the exported JSON, and the reference a Check names.
inline std::string metricRef(int component, int port, const std::string &metric) {
    return std::to_string(component) + ":" + std::to_string(port) + ":" + metric;
}

// One acceptance limit on a measurement's value. `metric_ref` is metricRef() of
// a measurement in the same flow; at least one of the limits is present. A value
// exactly on a limit passes.
struct Check {
    std::string metric_ref;
    bool has_min = false;
    double min = 0.0;
    bool has_max = false;
    double max = 0.0;
};

struct FlowSpec {
    int version = 1;
    std::string name;
    std::vector<Condition> conditions;
    std::vector<Measurement> measure;
    std::vector<Check> checks;
    MonteCarloConfig monte_carlo;
};
