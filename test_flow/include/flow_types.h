#pragma once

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
    }
    return "unknown";
}

struct FlowError {
    FlowErrorCode code = FlowErrorCode::None;
    std::string message;
};

// One swept input. `path` addresses the target engine's serialize() object
// (e.g. "gain_dB", "tones[0].power_dBm"); one run happens per entry in `values`.
struct Condition {
    int component = -1;
    std::string path;
    std::vector<double> values;
};

// One output reading, from `component`'s output port `port`. Metrics that take a
// band (integrated_power_dBm, in_band_noise_dBm, peak_to_noise_dB) use
// [band_start_Hz, band_stop_Hz], inclusive at both ends; both are absent for a
// whole-grid reading.
struct Measurement {
    int component = -1;
    int port = 0;
    std::string metric;
    bool has_band = false;
    double band_start_Hz = 0.0;
    double band_stop_Hz = 0.0;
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
};
