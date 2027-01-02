#include "agent_catalog.h"

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Json = nlohmann::json;

Json properties(std::initializer_list<std::pair<std::string_view, Json>> fields) {
    Json result = Json::object();
    for (const auto &[name, schema] : fields) {
        result[std::string(name)] = schema;
    }
    return result;
}

Json stringSchema(std::string_view description = {}) {
    Json result{{"type", "string"}};
    if (!description.empty()) {
        result["description"] = std::string(description);
    }
    return result;
}

Json integerSchema(std::string_view description = {}, std::optional<int> minimum = std::nullopt,
                   std::optional<int> maximum = std::nullopt) {
    Json result{{"type", "integer"}};
    if (!description.empty()) {
        result["description"] = std::string(description);
    }
    if (minimum.has_value()) {
        result["minimum"] = *minimum;
    }
    if (maximum.has_value()) {
        result["maximum"] = *maximum;
    }
    return result;
}

Json numberSchema(std::string_view description = {}, std::optional<double> minimum = std::nullopt,
                  std::optional<double> maximum = std::nullopt) {
    Json result{{"type", "number"}};
    if (!description.empty()) {
        result["description"] = std::string(description);
    }
    if (minimum.has_value()) {
        result["minimum"] = *minimum;
    }
    if (maximum.has_value()) {
        result["maximum"] = *maximum;
    }
    return result;
}

Json booleanSchema(std::string_view description = {}) {
    Json result{{"type", "boolean"}};
    if (!description.empty()) {
        result["description"] = std::string(description);
    }
    return result;
}

Json withDefault(Json schema, Json value) {
    schema["default"] = std::move(value);
    return schema;
}

Json objectSchema(Json fields, std::initializer_list<std::string_view> required = {}) {
    Json result{
        {"type", "object"}, {"properties", std::move(fields)}, {"additionalProperties", false}};
    if (required.size() != 0) {
        result["required"] = Json::array();
        for (const auto name : required) {
            result["required"].push_back(std::string(name));
        }
    }
    return result;
}

Json inputSchema(Json fields, std::initializer_list<std::string_view> required, Json example) {
    Json result = objectSchema(std::move(fields), required);
    if (!result.contains("required")) {
        result["required"] = Json::array();
    }
    result["examples"] = Json::array({std::move(example)});
    return result;
}

Json arraySchema(Json item, std::optional<int> minimum = std::nullopt,
                 std::optional<int> maximum = std::nullopt) {
    Json result{{"type", "array"}, {"items", std::move(item)}};
    if (minimum.has_value()) {
        result["minItems"] = *minimum;
    }
    if (maximum.has_value()) {
        result["maxItems"] = *maximum;
    }
    return result;
}

Json nullableSchema(Json non_null) {
    return Json{{"anyOf", Json::array({std::move(non_null), Json{{"type", "null"}}})}};
}

Json enumSchema(std::initializer_list<std::string_view> values) {
    Json result{{"type", "string"}, {"enum", Json::array()}};
    for (const auto value : values) {
        result["enum"].push_back(std::string(value));
    }
    return result;
}

Json constString(std::string_view value) {
    return Json{{"type", "string"}, {"const", std::string(value)}};
}

Json paramsSchema() { return Json{{"type", "object"}, {"additionalProperties", true}}; }

Json portLabelSchema() {
    return objectSchema(properties({{"port", integerSchema("Zero-based port index.", 0)},
                                    {"label", stringSchema("Human-readable port label.")}}),
                        {"port", "label"});
}

Json componentPortSchema() {
    return objectSchema(properties({{"component", integerSchema("Component id.", 0)},
                                    {"port", integerSchema("Zero-based port index.", 0)}}),
                        {"component", "port"});
}

Json refPortSchema() {
    return objectSchema(
        properties({{"ref", Json{{"type", "string"}, {"pattern", "^[A-Za-z][A-Za-z0-9_]{0,31}$"}}},
                    {"port", integerSchema("Zero-based port index.", 0)}}),
        {"ref", "port"});
}

Json componentOrRefPortSchema() {
    return Json{{"oneOf", Json::array({componentPortSchema(), refPortSchema()})}};
}

Json positionSchema() {
    return objectSchema(
        properties(
            {{"x",
              numberSchema("ImNodes editor-space x coordinate, including the current canvas pan.")},
             {"y", numberSchema(
                       "ImNodes editor-space y coordinate, including the current canvas pan.")}}),
        {"x", "y"});
}

Json libraryPartInputSchema() {
    return objectSchema(properties({{"part_number", stringSchema("Exact library part number.")},
                                    {"type", stringSchema("Optional component type filter.")}}),
                        {"part_number"});
}
Json libraryCreateInputSchema() {
    Json parameters = paramsSchema();
    parameters["description"] =
        "Component-library authoring fields from component_types {type}. File-path fields are "
        "not supported.";
    return inputSchema(
        properties({{"type", stringSchema("Authorable component type key.")},
                    {"part_number", stringSchema("New reusable library part number.")},
                    {"manufacturer", stringSchema("Optional manufacturer name.")},
                    {"description", stringSchema("Optional component description.")},
                    {"notes", stringSchema("Optional component notes.")},
                    {"parameters", std::move(parameters)},
                    {"scope", withDefault(enumSchema({"project", "global"}), "project")}}),
        {"type", "part_number", "parameters"},
        Json{{"type", "attenuator"},
             {"part_number", "ATT-10"},
             {"manufacturer", "Example"},
             {"parameters", {{"attenuation_dB", 10.0}}},
             {"scope", "project"}});
}

Json addOperationSchema(bool use_library_part) {
    Json fields =
        properties({{"op", constString("add")},
                    {"ref", Json{{"type", "string"}, {"pattern", "^[A-Za-z][A-Za-z0-9_]{0,31}$"}}},
                    {"params", paramsSchema()},
                    {"position", positionSchema()}});
    if (use_library_part) {
        fields["library_part"] = libraryPartInputSchema();
        return objectSchema(std::move(fields), {"op", "library_part"});
    }
    fields["type"] = stringSchema("Built-in component type.");
    return objectSchema(std::move(fields), {"op", "type"});
}

Json removeOperationSchema() {
    return objectSchema(properties({{"op", constString("remove")},
                                    {"component", integerSchema("Component id to remove.", 0)}}),
                        {"op", "component"});
}

Json setParamsOperationSchema(bool use_ref) {
    Json fields = properties({{"op", constString("set_params")}, {"params", paramsSchema()}});
    if (use_ref) {
        fields["ref"] = Json{{"type", "string"}, {"pattern", "^[A-Za-z][A-Za-z0-9_]{0,31}$"}};
        return objectSchema(std::move(fields), {"op", "ref", "params"});
    }
    fields["component"] = integerSchema("Component id to update.", 0);
    return objectSchema(std::move(fields), {"op", "component", "params"});
}
Json moveOperationSchema() {
    return objectSchema(
        properties(
            {{"op", constString("move")},
             {"component",
              integerSchema("Component id of a component that existed before this edit call.", 0)},
             {"position", positionSchema()}}),
        {"op", "component", "position"});
}

Json connectOperationSchema() {
    return objectSchema(properties({{"op", constString("connect")},
                                    {"from", componentOrRefPortSchema()},
                                    {"to", componentOrRefPortSchema()}}),
                        {"op", "from", "to"});
}

Json disconnectOperationSchema() {
    return objectSchema(
        properties({{"op", constString("disconnect")}, {"to", componentOrRefPortSchema()}}),
        {"op", "to"});
}

// A probe endpoint names a port on either side. Reads always carry `direction`. Requests may omit
// it, and an omitted direction means output, which is what v1 probes always addressed.
Json probeEndpointSchema() {
    return objectSchema(properties({{"component", integerSchema("Component id.", 0)},
                                    {"port", integerSchema("Zero-based port index.", 0)},
                                    {"direction", enumSchema({"output", "input"})}}),
                        {"component", "port", "direction"});
}

Json probeTargetSchema() {
    const Json direction = withDefault(enumSchema({"output", "input"}), "output");
    Json component_port =
        objectSchema(properties({{"component", integerSchema("Component id.", 0)},
                                 {"port", integerSchema("Zero-based port index.", 0)},
                                 {"direction", direction}}),
                     {"component", "port"});
    Json ref_port = objectSchema(
        properties({{"ref", Json{{"type", "string"}, {"pattern", "^[A-Za-z][A-Za-z0-9_]{0,31}$"}}},
                    {"port", integerSchema("Zero-based port index.", 0)},
                    {"direction", direction}}),
        {"ref", "port"});
    return Json{{"oneOf", Json::array({std::move(component_port), std::move(ref_port)})}};
}

Json probeOperationSchema(std::string_view operation) {
    return objectSchema(properties({{"op", constString(operation)}, {"at", probeTargetSchema()}}),
                        {"op", "at"});
}

Json editOperationSchema() {
    return Json{
        {"oneOf",
         Json::array({addOperationSchema(false), addOperationSchema(true), removeOperationSchema(),
                      setParamsOperationSchema(false), setParamsOperationSchema(true),
                      connectOperationSchema(), disconnectOperationSchema(), moveOperationSchema(),
                      probeOperationSchema("probe_add"), probeOperationSchema("probe_remove")})}};
}

Json outputEndpointSchema() { return componentPortSchema(); }

Json sourceLinkSchema() { return nullableSchema(componentPortSchema()); }

Json componentInputSchema() {
    return objectSchema(properties({{"port", integerSchema("Zero-based input port.", 0)},
                                    {"label", stringSchema()},
                                    {"source", sourceLinkSchema()}}),
                        {"port", "label", "source"});
}

Json componentOutputSchema() {
    return objectSchema(properties({{"port", integerSchema("Zero-based output port.", 0)},
                                    {"label", stringSchema()},
                                    {"destinations", arraySchema(componentPortSchema())}}),
                        {"port", "label", "destinations"});
}

Json parameterInfoSchema() {
    return objectSchema(properties({{"path", stringSchema()},
                                    {"kind", stringSchema()},
                                    {"unit", stringSchema()},
                                    {"enum_labels", arraySchema(stringSchema())},
                                    {"help", stringSchema()},
                                    {"read_only", booleanSchema()}}),
                        {"path", "kind", "unit", "help", "read_only"});
}

Json libraryFieldSchema() {
    return objectSchema(
        properties({{"key", stringSchema()},
                    {"label", stringSchema()},
                    {"kind", enumSchema({"number", "string", "enum", "file_path", "boolean"})},
                    {"required", booleanSchema()},
                    {"minimum", nullableSchema(numberSchema())},
                    {"maximum", nullableSchema(numberSchema())},
                    {"enum_values", arraySchema(stringSchema())},
                    {"default_value", Json::object()}}),
        {"key", "label", "kind", "required", "minimum", "maximum", "enum_values", "default_value"});
}

Json typeDescriptorSchema() {
    return objectSchema(
        properties({{"type", stringSchema()},
                    {"display_name", stringSchema()},
                    {"label_prefix", stringSchema()},
                    {"authorable", booleanSchema()},
                    {"inputs", arraySchema(portLabelSchema())},
                    {"outputs", arraySchema(portLabelSchema())},
                    {"default_params", paramsSchema()},
                    {"param_info", arraySchema(parameterInfoSchema())},
                    {"library_fields", arraySchema(libraryFieldSchema())}}),
        {"type", "display_name", "label_prefix", "authorable", "inputs", "outputs"});
}

Json circuitComponentSchema(bool include_params) {
    Json fields = properties({{"id", integerSchema("Component id.", 0)},
                              {"type", stringSchema()},
                              {"label", stringSchema()},
                              {"part_number", stringSchema()},
                              {"inputs", arraySchema(componentInputSchema())},
                              {"outputs", arraySchema(componentOutputSchema())},
                              {"position", positionSchema()}});
    if (include_params) {
        fields["params"] = paramsSchema();
    }
    return objectSchema(std::move(fields), {"id", "type", "label", "inputs", "outputs"});
}

Json networkAnalyzerPointsSchema() {
    return objectSchema(properties({{"point_a", nullableSchema(outputEndpointSchema())},
                                    {"point_b", nullableSchema(outputEndpointSchema())},
                                    {"start_Hz", nullableSchema(numberSchema())},
                                    {"stop_Hz", nullableSchema(numberSchema())},
                                    {"points", integerSchema("Sweep point count.")},
                                    {"stimulus_dBm", nullableSchema(numberSchema())}}),
                        {"point_a", "point_b", "start_Hz", "stop_Hz", "points", "stimulus_dBm"});
}

Json parameterChangeSchema() {
    const Json value_schema{{"type", Json::array({"object", "array", "string", "number", "integer",
                                                  "boolean", "null"})}};
    return objectSchema(
        properties(
            {{"path", stringSchema()}, {"old_value", value_schema}, {"new_value", value_schema}}),
        {"path", "old_value", "new_value"});
}

Json appliedOperationSchema() {
    return objectSchema(
        properties({{"op_index", integerSchema("Zero-based operation index.", 0)},
                    {"op", enumSchema({"add", "remove", "set_params", "connect", "disconnect",
                                       "probe_add", "probe_remove", "move"})},
                    {"component", integerSchema("Affected component id.", 0)},
                    {"ref", stringSchema()},
                    {"label", stringSchema()},
                    {"params", paramsSchema()},
                    {"also_changed", arraySchema(parameterChangeSchema())},
                    {"unchanged", booleanSchema()}}),
        {"op_index", "op"});
}

Json circuitEditSuccessSchema() {
    Json refs{{"type", "object"}, {"additionalProperties", integerSchema("Component id.", 0)}};
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"revision", integerSchema("Project revision after the call.", 0)},
                    {"applied", arraySchema(appliedOperationSchema())},
                    {"refs", std::move(refs)}}),
        {"epoch", "revision", "applied", "refs"});
}

Json errorDetailValueSchema() {
    return Json{{"type", Json::array({"object", "array", "string", "number", "integer", "boolean",
                                      "null"})}};
}

Json traceInputSchema() {
    return objectSchema(
        properties(
            {{"start_Hz", numberSchema("First trace frequency.")},
             {"stop_Hz", numberSchema("Last trace frequency.")},
             {"points", withDefault(integerSchema("Number of trace intervals.", 2, 401), 201)}}),
        {"start_Hz", "stop_Hz"});
}

Json measurementSnrBasisSchema() {
    Json rbw = objectSchema(
        properties({{"kind", constString("rbw")}, {"rbw_Hz", nullableSchema(numberSchema())}}),
        {"kind", "rbw_Hz"});
    Json pfb = objectSchema(properties({{"kind", constString("pfb_channel")},
                                        {"enbw_Hz", nullableSchema(numberSchema())},
                                        {"channel_noise_dBm", nullableSchema(numberSchema())}}),
                            {"kind", "enbw_Hz", "channel_noise_dBm"});
    return Json{{"oneOf", Json::array({std::move(rbw), std::move(pfb)})}};
}

Json measurementTraceSchema() {
    return objectSchema(
        properties({{"frequencies_Hz", arraySchema(nullableSchema(numberSchema()))},
                    {"noise_dBm_per_Hz", arraySchema(nullableSchema(numberSchema()))}}),
        {"frequencies_Hz", "noise_dBm_per_Hz"});
}

Json networkMetricSummarySchema() {
    return objectSchema(properties({{"min", nullableSchema(numberSchema())},
                                    {"max", nullableSchema(numberSchema())},
                                    {"mean", nullableSchema(numberSchema())},
                                    {"at_start", nullableSchema(numberSchema())},
                                    {"at_center", nullableSchema(numberSchema())},
                                    {"at_stop", nullableSchema(numberSchema())}}),
                        {"min", "max", "mean", "at_start", "at_center", "at_stop"});
}

Json networkAnalyzerSuccessSchema() {
    Json arrays =
        objectSchema(properties({{"frequencies_Hz", arraySchema(nullableSchema(numberSchema()))},
                                 {"gain_dB", arraySchema(nullableSchema(numberSchema()))},
                                 {"nf_dB", arraySchema(nullableSchema(numberSchema()))}}),
                     {"frequencies_Hz", "gain_dB", "nf_dB"});
    Json summary =
        objectSchema(properties({{"valid_points", integerSchema("Valid sweep points.", 0)},
                                 {"gain_dB", networkMetricSummarySchema()},
                                 {"nf_dB", networkMetricSummarySchema()}}),
                     {"valid_points", "gain_dB", "nf_dB"});
    return objectSchema(properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                                    {"settings", networkAnalyzerPointsSchema()},
                                    {"summary", std::move(summary)},
                                    {"arrays", std::move(arrays)}}),
                        {"epoch", "settings", "summary"});
}

Json dataFileReadSuccessSchema() {
    Json range = objectSchema(properties({{"min", numberSchema("Lowest frequency in Hz.")},
                                          {"max", numberSchema("Highest frequency in Hz.")}}),
                              {"min", "max"});
    Json selector = objectSchema(properties({{"row", integerSchema("S-parameter row.", 0, 3)},
                                             {"col", integerSchema("S-parameter column.", 0, 3)}}),
                                 {"row", "col"});
    Json sample = objectSchema(properties({{"freq_Hz", numberSchema("Sample frequency in Hz.")},
                                           {"magnitude_dB", nullableSchema(numberSchema())},
                                           {"phase_deg", nullableSchema(numberSchema())}}),
                               {"freq_Hz", "magnitude_dB", "phase_deg"});
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"source", enumSchema({"component", "library"})},
                    {"type", stringSchema("Component type of the source.")},
                    {"part_number", nullableSchema(stringSchema())},
                    {"file", stringSchema("Data file basename.")},
                    {"ports", integerSchema("Port count of the file.", 1)},
                    {"points", integerSchema("Frequency point count of the file.", 1)},
                    {"reference_impedance_ohm", numberSchema("Reference impedance in ohms.")},
                    {"format", enumSchema({"DB", "MA", "RI"})},
                    {"frequency_range_Hz", std::move(range)},
                    {"s_parameter", std::move(selector)},
                    {"samples", arraySchema(std::move(sample), 1, 401)}}),
        {"epoch", "source", "type", "part_number", "file", "ports", "points",
         "reference_impedance_ohm", "format", "frequency_range_Hz", "s_parameter", "samples"});
}

Json testFlowRunSuccessSchema() {
    Json condition =
        objectSchema(properties({{"component", integerSchema("Swept component id.", 0)},
                                 {"path", stringSchema("Swept parameter path.")},
                                 {"value", numberSchema("Swept value for this row.")}}),
                     {"component", "path", "value"});
    Json metric = objectSchema(
        properties({{"component", integerSchema("Measured component id.", 0)},
                    {"port", integerSchema("Output port index.", 0)},
                    {"name", stringSchema("Metric name.")},
                    {"value", nullableSchema(numberSchema("Metric value; null when not finite."))},
                    {"unit", stringSchema("Unit of the value.")},
                    {"snr_bandwidth_Hz", numberSchema("Configured SNR noise bandwidth in Hz.")},
                    {"snr_basis", stringSchema("SNR basis, e.g. peak_tone_centered_band.")},
                    {"valid", booleanSchema("False when the metric has no reading.")}}),
        {"component", "port", "name", "value", "unit", "valid"});
    Json check = objectSchema(
        properties({{"metric_ref", stringSchema("Measurement the check judged.")},
                    {"value", nullableSchema(numberSchema("Metric value; null when not finite."))},
                    {"unit", stringSchema("Unit of the value.")},
                    {"valid", booleanSchema("False when the metric has no reading.")},
                    {"min", numberSchema("Lower limit, when set.")},
                    {"max", numberSchema("Upper limit, when set.")},
                    {"passed", booleanSchema("True when the value satisfies the limits.")}}),
        {"metric_ref", "value", "unit", "valid", "passed"});
    Json row = objectSchema(
        properties({{"sample",
                     integerSchema("Monte Carlo sample index; omitted for a corner-only row.", 0)},
                    {"conditions", arraySchema(std::move(condition), 0, 4)},
                    {"metrics", arraySchema(std::move(metric), 1, 8)},
                    {"checks", arraySchema(std::move(check), 0, 16)},
                    {"passed", nullableSchema(booleanSchema(
                                   "Row verdict; null when the flow has no checks on this row."))},
                    {"first_failure",
                     nullableSchema(stringSchema("metric_ref of the first failed check."))}}),
        {"conditions", "metrics", "checks", "passed", "first_failure"});
    Json summary = objectSchema(properties({{"passed", integerSchema("Checks that passed.", 0)},
                                            {"failed", integerSchema("Checks that failed.", 0)}}),
                                {"passed", "failed"});
    Json metric_statistics = objectSchema(
        properties({{"metric_ref", stringSchema("component:port:metric.")},
                    {"component", integerSchema("Measured component id.", 0)},
                    {"port", integerSchema("Output port index.", 0)},
                    {"name", stringSchema("Metric name.")},
                    {"unit", stringSchema("Unit of the value.")},
                    {"count", integerSchema("Rows carrying this measurement.", 0)},
                    {"valid_count", integerSchema("Rows with a finite reading.", 0)},
                    {"mean", nullableSchema(numberSchema("Mean of the valid readings."))},
                    {"sd", nullableSchema(numberSchema("Sample standard deviation."))},
                    {"min", nullableSchema(numberSchema("Smallest valid reading."))},
                    {"max", nullableSchema(numberSchema("Largest valid reading."))},
                    {"p1", nullableSchema(numberSchema("1st percentile."))},
                    {"p5", nullableSchema(numberSchema("5th percentile."))},
                    {"p50", nullableSchema(numberSchema("Median."))},
                    {"p95", nullableSchema(numberSchema("95th percentile."))},
                    {"p99", nullableSchema(numberSchema("99th percentile."))},
                    {"has_limits", booleanSchema("True when a check limits this metric.")},
                    {"has_min", booleanSchema("Lower limit present.")},
                    {"min_limit", nullableSchema(numberSchema("Lower limit."))},
                    {"has_max", booleanSchema("Upper limit present.")},
                    {"max_limit", nullableSchema(numberSchema("Upper limit."))},
                    {"checked_rows", integerSchema("Rows with a check on this metric.", 0)},
                    {"passed_rows", integerSchema("Rows whose check passed.", 0)},
                    {"has_yield", booleanSchema("True when this metric has a check.")},
                    {"yield", nullableSchema(numberSchema("Passed rows divided by checked rows."))},
                    {"cpk_valid", booleanSchema("True when Cpk is computable.")},
                    {"cpk", nullableSchema(numberSchema("Process capability index."))}}),
        {"metric_ref", "component", "port", "name", "unit", "count", "valid_count", "has_limits",
         "checked_rows", "passed_rows", "has_yield", "cpk_valid"});
    Json statistics = objectSchema(
        properties(
            {{"rows", integerSchema("Rows in the run.", 0)},
             {"rows_with_checks", integerSchema("Rows carrying checks.", 0)},
             {"passed_rows", integerSchema("Rows whose checks all passed.", 0)},
             {"has_yield", booleanSchema("True when the run has checks.")},
             {"yield", nullableSchema(numberSchema("rows passing all checks / checked rows."))},
             {"metrics", arraySchema(std::move(metric_statistics), 0, 8)}}),
        {"rows", "rows_with_checks", "passed_rows", "has_yield", "metrics"});
    Json monte_carlo =
        objectSchema(properties({{"samples", integerSchema("Number of samples.", 1, 10000)},
                                 {"seed", integerSchema("Deterministic seed.", 0)},
                                 {"sampling", enumSchema({"random", "latin_hypercube"})}}),
                     {"samples", "seed", "sampling"});
    Json parameter_sensitivity = objectSchema(
        properties(
            {{"condition_index", integerSchema("Condition index in the flow.", 0)},
             {"component", integerSchema("Swept component id.", 0)},
             {"path", stringSchema("Swept parameter path.")},
             {"correlation_valid", booleanSchema("True when correlation is computable.")},
             {"correlation", nullableSchema(numberSchema("Pearson correlation with the metric."))},
             {"regression_valid", booleanSchema("True when the standardized regression solved.")},
             {"standardized_coefficient",
              nullableSchema(numberSchema("Standardized OLS coefficient."))},
             {"effect_valid", booleanSchema("True when effect_per_sigma is computable.")},
             {"effect_per_sigma",
              nullableSchema(numberSchema("Metric change per +1 SD of the parameter."))}}),
        {"condition_index", "component", "path", "correlation_valid", "regression_valid",
         "effect_valid"});
    Json metric_sensitivity = objectSchema(
        properties({{"metric_ref", stringSchema("component:port:metric.")},
                    {"component", integerSchema("Measured component id.", 0)},
                    {"port", integerSchema("Output port index.", 0)},
                    {"name", stringSchema("Metric name.")},
                    {"unit", stringSchema("Unit of the value.")},
                    {"sample_count", integerSchema("Rows in the ranking.", 0)},
                    {"ranking_uses_regression",
                     booleanSchema("True when parameters are ranked by regression.")},
                    {"parameters", arraySchema(std::move(parameter_sensitivity), 0, 64)}}),
        {"metric_ref", "component", "port", "name", "unit", "sample_count",
         "ranking_uses_regression", "parameters"});
    Json sensitivity = objectSchema(
        properties({{"metrics", arraySchema(std::move(metric_sensitivity), 0, 8)}}), {"metrics"});
    return objectSchema(properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                                    {"row_count", integerSchema("Rows in the sweep.", 1, 1000)},
                                    {"rows", arraySchema(std::move(row), 1, 1000)},
                                    {"check_summary", std::move(summary)},
                                    {"monte_carlo", std::move(monte_carlo)},
                                    {"statistics", std::move(statistics)},
                                    {"sensitivity", std::move(sensitivity)}}),
                        {"epoch", "row_count", "rows", "check_summary"});
}

Json iip3InputSchema() {
    return objectSchema(
        properties(
            {{"tone_spacing_Hz", numberSchema("Two-tone spacing in Hz; must be positive.")},
             {"input_start_dBm", numberSchema("First input level in dBm.")},
             {"input_stop_dBm", numberSchema("Last input level in dBm; not below the start.")},
             {"input_step_dB", numberSchema("Input level step in dB; must be positive.")}}),
        {"tone_spacing_Hz", "input_start_dBm", "input_stop_dBm", "input_step_dB"});
}

Json p1dbInputSchema() {
    return objectSchema(
        properties(
            {{"input_start_dBm", numberSchema("First input level in dBm.")},
             {"input_stop_dBm", numberSchema("Last input level in dBm; not below the start.")},
             {"input_step_dB", numberSchema("Input level step in dB; must be positive.")}}),
        {"input_start_dBm", "input_stop_dBm", "input_step_dB"});
}

Json receiverMeasureSuccessSchema() {
    return objectSchema(
        properties(
            {{"epoch", integerSchema("Current circuit epoch.", 0)},
             {"in_progress", booleanSchema("True while the sweep continues; repeat the call.")},
             {"frequencies_Hz", arraySchema(numberSchema("Sweep frequency in Hz."))},
             {"output_power_dBm", arraySchema(nullableSchema(
                                      numberSchema("Output power in dBm; null if unavailable.")))},
             {"iip3_dBm",
              arraySchema(nullableSchema(numberSchema("IIP3 in dBm; null if unavailable.")))},
             {"input_p1db_dBm",
              arraySchema(nullableSchema(numberSchema("Input P1dB in dBm; null if unavailable.")))},
             {"output_p1db_dBm", arraySchema(nullableSchema(
                                     numberSchema("Output P1dB in dBm; null if unavailable.")))},
             {"unavailable_reason",
              stringSchema("Why the selected transfer is unavailable, when known.")}}),
        {"epoch", "in_progress", "frequencies_Hz", "output_power_dBm", "iip3_dBm", "input_p1db_dBm",
         "output_p1db_dBm"});
}

Json receiverMeasurementConditionsSchema() {
    return objectSchema(properties(
        {{"input_level_dbm",
          numberSchema("Input level the output-power limit is measured at, in dBm; from -174 "
                       "to 10 dBm.")},
         {"iip3",
          objectSchema(
              properties({{"tone_spacing_hz", numberSchema("Two-tone spacing in Hz; positive.")},
                          {"input_start_dbm", numberSchema("First input level in dBm.")},
                          {"input_stop_dbm", numberSchema("Last input level in dBm.")},
                          {"input_step_db", numberSchema("Input level step in dB; positive.")}}),
              {"tone_spacing_hz", "input_start_dbm", "input_stop_dbm", "input_step_db"})},
         {"p1db",
          objectSchema(
              properties({{"input_start_dbm", numberSchema("First input level in dBm.")},
                          {"input_stop_dbm", numberSchema("Last input level in dBm.")},
                          {"input_step_db", numberSchema("Input level step in dB; positive.")}}),
              {"input_start_dbm", "input_stop_dbm", "input_step_db"})}}));
}

Json receiverSNRSchema() {
    return objectSchema(
        properties({{"min_db", numberSchema("Minimum output SNR in dB over the band.")},
                    {"bandwidth_hz", numberSchema("Noise bandwidth in Hz for kTB; positive.")}}),
        {"min_db", "bandwidth_hz"});
}

Json receiverOOBSuppressionPointSchema() {
    return objectSchema(
        properties(
            {{"anchor", enumSchema({"band_start", "band_stop"})},
             {"offset_hz", numberSchema("Signed offset from the anchored edge, in Hz. The resolved "
                                        "frequency must lie outside the band.")},
             {"min_db", numberSchema("Suppression below gain_min_db, in dB; non-negative.")}}),
        {"anchor", "offset_hz", "min_db"});
}

Json receiverOOBSuppressionSchema() {
    Json result = arraySchema(receiverOOBSuppressionPointSchema(), 0, 16);
    result["description"] =
        "Out-of-band suppression points anchored to the band edges. Each requires gain limits; "
        "the cascade gain at a point must be at least min_db below gain_min_db.";
    return result;
}

Json receiverRequirementConfigSchema() {
    return objectSchema(
        properties(
            {{"band_start_hz", numberSchema("Band start frequency in Hz.")},
             {"band_stop_hz", numberSchema("Band stop frequency in Hz; above the start.")},
             {"gain_min_db", numberSchema("Minimum gain in dB; sent together with gain_max_db.")},
             {"gain_max_db", numberSchema("Maximum gain in dB; sent together with gain_min_db.")},
             {"nf_max_db", numberSchema("Maximum noise figure in dB.")},
             {"output_power_min_dbm",
              numberSchema("Minimum output power in dBm; sent with output_power_max_dbm.")},
             {"output_power_max_dbm",
              numberSchema("Maximum output power in dBm; sent with output_power_min_dbm.")},
             {"iip3_min_dbm", numberSchema("Minimum IIP3 in dBm.")},
             {"input_p1db_min_dbm", numberSchema("Minimum input-referred P1dB in dBm.")},
             {"snr", receiverSNRSchema()},
             {"measurement_conditions", receiverMeasurementConditionsSchema()},
             {"oob_suppression", receiverOOBSuppressionSchema()}}),
        {"band_start_hz", "band_stop_hz"});
}

Json receiverRequirementsModeSchema() {
    return objectSchema(
        properties(
            {{"id", integerSchema("Stable mode id from requirements_get; omit to add a mode.", 1)},
             {"name", stringSchema("Unique mode name, up to 64 characters, without '#'.")},
             {"config", nullableSchema(receiverRequirementConfigSchema())}}),
        {"name", "config"});
}

Json receiverRequirementsObjectSchema() {
    return objectSchema(
        properties({{"format", integerSchema("Requirements format: 3, or 2 without mode ids.")},
                    {"selected_mode",
                     integerSchema("Zero-based selected mode; 0 when there are no modes.", 0)},
                    {"modes", arraySchema(receiverRequirementsModeSchema(), 0, 64)}}),
        {"format", "modes"});
}

Json receiverRequirementsSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current project epoch.", 0)},
                    {"revision", integerSchema("Project revision after the call.", 0)},
                    {"dirty", booleanSchema("True while the project has unsaved changes.")},
                    {"requirements", receiverRequirementsObjectSchema()},
                    {"invalid_reason",
                     nullableSchema(stringSchema(
                         "Diagnostic for retained malformed project data; null when the modes are "
                         "valid. When set, `requirements` is the empty format-3 object."))}}),
        {"epoch", "revision", "dirty", "requirements", "invalid_reason"});
}

Json budgetStatusSchema() {
    return enumSchema({"not_configured", "invalid_configuration", "incomplete", "pass", "fail"});
}

// A budget value is a finite number, an infinite value written as a string (JSON has no infinity
// literal), or null when the point has no value.
Json budgetValueSchema(std::string_view description) {
    return Json{
        {"anyOf", Json::array({numberSchema(description), enumSchema({"Infinity", "-Infinity"}),
                               Json{{"type", "null"}}})}};
}

Json budgetMetricSchema() {
    return objectSchema(
        properties({{"status", budgetStatusSchema()},
                    {"min", budgetValueSchema("Smallest observed value; null when none.")},
                    {"max", budgetValueSchema("Largest observed value; null when none.")}}),
        {"status", "min", "max"});
}

Json budgetVerdictSchema() {
    return objectSchema(properties({{"overall", budgetStatusSchema()},
                                    {"gain", budgetMetricSchema()},
                                    {"noise_figure", budgetMetricSchema()},
                                    {"output_power", budgetMetricSchema()},
                                    {"iip3", budgetMetricSchema()},
                                    {"p1db", budgetMetricSchema()},
                                    {"snr", budgetMetricSchema()},
                                    {"oob_suppression", budgetMetricSchema()}}),
                        {"overall", "gain", "noise_figure", "output_power", "iip3", "p1db", "snr",
                         "oob_suppression"});
}

Json budgetFigureRangeSchema() {
    return objectSchema(
        properties({{"min", budgetValueSchema("Smallest finite in-band value; null when none.")},
                    {"max", budgetValueSchema("Largest finite in-band value; null when none.")}}),
        {"min", "max"});
}

Json budgetOutputFiguresSchema() {
    return objectSchema(
        properties(
            {{"noise_floor_dbm", budgetFigureRangeSchema()},
             {"mds_dbm", budgetFigureRangeSchema()},
             {"sfdr_db", budgetFigureRangeSchema()},
             {"dr2_db", budgetFigureRangeSchema()},
             {"dr3_db", budgetFigureRangeSchema()},
             {"oip3_out_dbm", budgetFigureRangeSchema()},
             {"p1db_out_dbm", budgetFigureRangeSchema()},
             {"phase_noise_snr_db", budgetFigureRangeSchema()},
             {"reciprocal_mixing_floor_dbm", budgetFigureRangeSchema()},
             {"gain_ripple_db", budgetValueSchema("In-band peak-to-peak of the cumulative "
                                                  "gain; null with fewer than two points.")}}),
        {"noise_floor_dbm", "mds_dbm", "sfdr_db", "dr2_db", "dr3_db", "oip3_out_dbm",
         "p1db_out_dbm", "phase_noise_snr_db", "reciprocal_mixing_floor_dbm", "gain_ripple_db"});
}

Json budgetModeResultSchema() {
    return objectSchema(
        properties(
            {{"mode_id", integerSchema("Stable requirements mode id.", 1)},
             {"name", stringSchema("Mode name.")},
             {"status", enumSchema({"budgeted", "not_budgeted", "not_configured"})},
             {"outputs", arraySchema(objectSchema(
                             properties({{"output", stringSchema("Budget output name.")},
                                         {"verdict", budgetVerdictSchema()},
                                         {"figures", nullableSchema(budgetOutputFiguresSchema())}}),
                             {"output", "verdict", "figures"}))},
             {"unreached",
              arraySchema(objectSchema(
                  properties({{"output", stringSchema("Budget output name.")},
                              {"reason", stringSchema("Why the output is not reached.")}}),
                  {"output", "reason"}))}}),
        {"mode_id", "name", "status", "outputs", "unreached"});
}

Json budgetSeriesSchema() {
    return objectSchema(
        properties(
            {{"values", arraySchema(budgetValueSchema("Per-point value; null when the "
                                                      "point has no value."))},
             {"reasons", arraySchema(integerSchema("Index into the result's reasons table.", 0))}}),
        {"values", "reasons"});
}

Json budgetStageResultSchema() {
    Json fields = properties({});
    for (const std::string_view name : {"gain_db",
                                        "nf_db",
                                        "oip3_dbm",
                                        "oip2_dbm",
                                        "cumulative_gain_db",
                                        "cumulative_nf_db",
                                        "cumulative_iip3_dbm",
                                        "cumulative_iip2_dbm",
                                        "level_dbm",
                                        "nf_share_percent",
                                        "p1db_headroom_db",
                                        "noise_floor_dbm",
                                        "mds_dbm",
                                        "sfdr_db",
                                        "dr2_db",
                                        "dr3_db",
                                        "oip3_out_dbm",
                                        "p1db_out_dbm",
                                        "input_frequency_hz",
                                        "image_frequency_hz",
                                        "image_noise_db",
                                        "nyquist_zone",
                                        "adc_output_frequency_hz",
                                        "spectral_inversion",
                                        "alias_collision",
                                        "fold_noise_db"}) {
        fields[std::string(name)] = budgetSeriesSchema();
    }
    fields["phase_noise_snr_db"] = budgetSeriesSchema();
    fields["reciprocal_mixing_floor_dbm"] = budgetSeriesSchema();
    fields["stage"] = stringSchema("Stage name.");
    fields["input_port"] = integerSchema("Input port index used on this route.", 0);
    fields["output_port"] = integerSchema("Output port index used on this route.", 0);
    fields["plane"] =
        integerSchema("Input frequency plane: 0 is RF, then IF1, IF2 after each mixer.", 0);
    fields["is_mixer"] = booleanSchema("True for a mixer stage.");
    fields["lo_freq_hz"] = numberSchema("Mixer LO frequency; 0 for a non-mixer.");
    fields["image_rejection_db"] = numberSchema("Mixer image rejection in dB; 0 for a non-mixer.");
    fields["sideband"] = enumSchema({"low", "high"});
    fields["spur_mode"] = booleanSchema("True when the mixer spur mode is enabled.");
    fields["spur_order_limit"] =
        integerSchema("Mixer highest mixing-product order m + n; 0 for a non-mixer.", 0, 15);
    fields["lo_if_isolation_db"] =
        numberSchema("Mixer LO-to-IF isolation in dB; 0 for a non-mixer.");
    fields["rf_if_isolation_db"] =
        numberSchema("Mixer RF-to-IF isolation in dB; 0 for a non-mixer.");
    fields["has_phase_noise_profile"] = booleanSchema(
        "True when this mixer carries an LO phase-noise profile; present with the phase-noise "
        "series when the path has a profile.");
    fields["spur_report_available"] =
        booleanSchema("True when the mixer spur report was evaluated for this mode.");
    fields["has_in_band_spur"] =
        booleanSchema("True when an in-band mixer spurious response was found.");
    fields["in_band_spur_count"] =
        integerSchema("Number of in-band mixer spurious responses; 0 when none.", 0);
    fields["first_spur_order"] =
        integerSchema("Lowest order m + n of the first in-band spur; 0 when none.", 0);
    fields["first_spur_lo_multiple"] =
        integerSchema("LO multiple m of the first in-band spur; 0 when none.", 0);
    fields["first_spur_rf_multiple"] =
        integerSchema("RF multiple n of the first in-band spur; 0 when none.", 0);
    fields["first_spur_rf_hz"] = nullableSchema(
        numberSchema("RF frequency of the first in-band spur on the mixer input plane."));
    fields["first_spur_if_hz"] =
        nullableSchema(numberSchema("IF frequency of the first in-band spur."));
    fields["first_spur_kind"] = nullableSchema(enumSchema({"Wanted", "Image", "Half-IF", "Spur"}));
    fields["spur_summary"] = nullableSchema(
        stringSchema("Mixer spur report text, or why it is unavailable; null when spur mode is "
                     "off or the stage is not a mixer."));
    fields["is_adc"] = booleanSchema("True for an ADC stage.");
    return objectSchema(std::move(fields), {"stage",
                                            "input_port",
                                            "output_port",
                                            "plane",
                                            "is_mixer",
                                            "lo_freq_hz",
                                            "image_rejection_db",
                                            "sideband",
                                            "spur_mode",
                                            "spur_order_limit",
                                            "lo_if_isolation_db",
                                            "rf_if_isolation_db",
                                            "spur_report_available",
                                            "has_in_band_spur",
                                            "in_band_spur_count",
                                            "first_spur_order",
                                            "first_spur_lo_multiple",
                                            "first_spur_rf_multiple",
                                            "first_spur_rf_hz",
                                            "first_spur_if_hz",
                                            "first_spur_kind",
                                            "spur_summary",
                                            "is_adc",
                                            "gain_db",
                                            "nf_db",
                                            "oip3_dbm",
                                            "oip2_dbm",
                                            "cumulative_gain_db",
                                            "cumulative_nf_db",
                                            "cumulative_iip3_dbm",
                                            "cumulative_iip2_dbm",
                                            "level_dbm",
                                            "nf_share_percent",
                                            "p1db_headroom_db",
                                            "noise_floor_dbm",
                                            "mds_dbm",
                                            "sfdr_db",
                                            "dr2_db",
                                            "dr3_db",
                                            "oip3_out_dbm",
                                            "p1db_out_dbm",
                                            "input_frequency_hz",
                                            "image_frequency_hz",
                                            "image_noise_db",
                                            "nyquist_zone",
                                            "adc_output_frequency_hz",
                                            "spectral_inversion",
                                            "alias_collision",
                                            "fold_noise_db"});
}

Json budgetFeedSchema() {
    return nullableSchema(objectSchema(
        properties({{"from", enumSchema({"input", "stage"})},
                    {"stage", stringSchema("Source stage name; omitted for the budget input.")},
                    {"port", integerSchema("Source stage output port.", 0)}}),
        {"from"}));
}

Json budgetStageSchema() {
    return objectSchema(
        properties(
            {{"name", stringSchema("Unique stage name.")},
             {"type", stringSchema("Supported budget stage type: amplifier, attenuator, filter, "
                                   "coax, equalizer, splitter, splitter_1to4, combiner, "
                                   "combiner_4to1, s21_profile, rf_switch_spdt, "
                                   "rf_switch_spdt_2to1, rf_switch_sp3t_1to3, "
                                   "rf_switch_sp3t_3to1, rf_switch_sp4t_1to4, "
                                   "rf_switch_sp4t_4to1, digital_step_attenuator, mixer, adc, "
                                   "antenna.")},
             {"source", enumSchema({"idealized", "library"})},
             {"part_number", stringSchema("Library part number; library stages only.")},
             {"params",
              Json{{"type", "object"},
                   {"description",
                    "Idealized engine parameters, plus the budget-only mixer setting iip3_dBm. A "
                    "mixer also accepts image_rejection_dB, sideband (0 low side, 1 high side), "
                    "spur_mode (a boolean in params; 0/1 in numeric mode overrides), "
                    "spur_order_limit (2..15), lo_if_isolation_dB, rf_if_isolation_dB, and the "
                    "optional LO phase-noise profile phase_noise_mask (offset_Hz and "
                    "level_dBcPerHz points), phase_noise_low_Hz, and phase_noise_high_Hz. A "
                    "library mixer may carry only those mixer settings; its LO, gain, NF, and "
                    "phase-noise profile come from the part."}}},
             {"inputs", arraySchema(budgetFeedSchema(), 1, 4)}}),
        {"name", "type", "inputs"});
}

Json budgetOutputSchema() {
    return objectSchema(properties({{"name", stringSchema("Unique output name.")},
                                    {"stage", stringSchema("Stage that feeds the output.")},
                                    {"port", integerSchema("Stage output port.", 0)}}),
                        {"name", "stage", "port"});
}

Json budgetModeRecordSchema() {
    return objectSchema(
        properties(
            {{"mode_id", integerSchema("Stable requirements mode id.", 1)},
             {"overrides", Json{{"type", "object"},
                                {"description",
                                 "Stage name to numeric parameter overrides, applied for this mode "
                                 "only. A boolean mixer setting such as spur_mode uses 1 (on) or 0 "
                                 "(off)."}}}}),
        {"mode_id", "overrides"});
}

Json budgetBlockerSchema() {
    return objectSchema(
        properties(
            {{"offset_Hz", numberSchema("Blocker offset from the wanted channel in Hz; positive.")},
             {"level_dBm", numberSchema("Blocker power at the budget input in dBm.")}}),
        {"offset_Hz", "level_dBm"});
}

Json rfBudgetObjectSchema() {
    return objectSchema(
        properties({{"format", integerSchema("Budget format: 1.")},
                    {"point_count", integerSchema("Measured points per sweep.", 2, 401)},
                    {"stages", arraySchema(budgetStageSchema(), 0, 32)},
                    {"outputs", arraySchema(budgetOutputSchema(), 0, 8)},
                    {"modes", arraySchema(budgetModeRecordSchema(), 0, 64)},
                    {"blockers", arraySchema(budgetBlockerSchema(), 0, 16)}}),
        {"format", "point_count", "stages", "outputs", "modes"});
}

Json rfBudgetSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current project epoch.", 0)},
                    {"revision", integerSchema("Project revision after the call.", 0)},
                    {"dirty", booleanSchema("True while the project has unsaved changes.")},
                    {"budget", rfBudgetObjectSchema()},
                    {"invalid_reason",
                     nullableSchema(stringSchema(
                         "Diagnostic for retained malformed project data; null when the budget is "
                         "valid. When set, `budget` is the empty format-1 object."))},
                    {"not_evaluated_reason",
                     nullableSchema(stringSchema(
                         "Why no mode could be evaluated; null when the modes were evaluated."))},
                    {"modes", arraySchema(budgetModeResultSchema())},
                    {"orphaned_mode_ids", arraySchema(integerSchema(
                                              "Budget record id with no requirements mode.", 1))}}),
        {"epoch", "revision", "dirty", "budget", "invalid_reason", "not_evaluated_reason", "modes",
         "orphaned_mode_ids"});
}

Json budgetCascadeSuccessSchema() {
    return objectSchema(
        properties(
            {{"epoch", integerSchema("Current project epoch.", 0)},
             {"mode_id", integerSchema("Evaluated requirements mode id.", 1)},
             {"mode_name", stringSchema("Evaluated mode name.")},
             {"output", stringSchema("Evaluated budget output name.")},
             {"point_count", integerSchema("Measured points on the whole grid.", 0)},
             {"start_index", integerSchema("First point in this page.", 0)},
             {"next_index", nullableSchema(integerSchema(
                                "First point of the next page; null on the last page.", 0))},
             {"frequencies_Hz", arraySchema(numberSchema("Sweep frequency in Hz."))},
             {"reasons", arraySchema(stringSchema("Interned refusal sentence; index 0 is empty."))},
             {"stages", arraySchema(budgetStageResultSchema())},
             {"warnings", arraySchema(stringSchema("Model warning for this reached path."))},
             {"verdict", budgetVerdictSchema()}}),
        {"epoch", "mode_id", "mode_name", "output", "point_count", "start_index", "next_index",
         "frequencies_Hz", "reasons", "stages", "warnings", "verdict"});
}

Json budgetMismatchSuccessSchema() {
    const Json flags = objectSchema(
        properties(
            {{"missing_s11", booleanSchema("True when any stage lacks S11.")},
             {"missing_s22", booleanSchema("True when any stage lacks S22.")},
             {"out_of_band", booleanSchema("True when any stage's S band misses the point.")},
             {"noise_parameters_missing",
              booleanSchema("True when any stage lacks noise parameters.")},
             {"noise_out_of_band", booleanSchema("True when any noise table misses the point.")},
             {"noise_unavailable",
              booleanSchema("True when noise figure is unavailable for this point.")},
             {"unstable", booleanSchema("True when |S11| or |S22| is at least 1.")},
             {"cascade_singular",
              booleanSchema("True when a star-product denominator vanished.")}}),
        {"missing_s11", "missing_s22", "out_of_band", "noise_parameters_missing",
         "noise_out_of_band", "noise_unavailable", "unstable", "cascade_singular"});
    const Json point = objectSchema(
        properties(
            {{"frequency_Hz", numberSchema("Sweep frequency in Hz.")},
             {"transducer_gain_db", budgetValueSchema("50-ohm source/load transducer gain in dB.")},
             {"available_gain_db",
              budgetValueSchema("Available gain with conjugate output match in dB.")},
             {"mismatch_loss_db", budgetValueSchema("Available minus transducer gain in dB.")},
             {"forward_gain_sum_db", budgetValueSchema("Sum of individual stage S21 gains in dB.")},
             {"interstage_mismatch_db",
              budgetValueSchema("Transducer gain minus forward gain sum in dB.")},
             {"input_return_loss_db", budgetValueSchema("Input return loss in dB.")},
             {"output_return_loss_db", budgetValueSchema("Output return loss in dB.")},
             {"input_vswr", budgetValueSchema("Input VSWR.")},
             {"output_vswr", budgetValueSchema("Output VSWR.")},
             {"noise_figure_db",
              budgetValueSchema("Cascade noise figure at the source impedance in dB.")},
             {"flags", flags}}),
        {"frequency_Hz", "transducer_gain_db", "available_gain_db", "mismatch_loss_db",
         "forward_gain_sum_db", "interstage_mismatch_db", "input_return_loss_db",
         "output_return_loss_db", "input_vswr", "output_vswr", "noise_figure_db", "flags"});
    const Json stage = objectSchema(
        properties(
            {{"stage", stringSchema("Budget stage name.")},
             {"type", stringSchema("Budget stage type.")},
             {"part_number", stringSchema("Library part number; empty for idealized.")},
             {"source", stringSchema("S-parameter source path or model label.")},
             {"used_two_port_data",
              booleanSchema("True when the complete 2-port S matrix was used.")},
             {"has_s11", booleanSchema("True when S11 data is present.")},
             {"has_s22", booleanSchema("True when S22 data is present.")},
             {"has_noise_parameters", booleanSchema("True when the part carries a noise table.")},
             {"frequency_min_hz", numberSchema("Lowest S-parameter frequency in Hz.")},
             {"frequency_max_hz", numberSchema("Highest S-parameter frequency in Hz.")},
             {"status", stringSchema("How the stage was modeled.")}}),
        {"stage", "type", "part_number", "source", "used_two_port_data", "has_s11", "has_s22",
         "has_noise_parameters", "frequency_min_hz", "frequency_max_hz", "status"});
    return objectSchema(
        properties({{"epoch", integerSchema("Current project epoch.", 0)},
                    {"mode_id", integerSchema("Evaluated requirements mode id.", 1)},
                    {"mode_name", stringSchema("Evaluated mode name.")},
                    {"output", stringSchema("Evaluated budget output name.")},
                    {"point_count", integerSchema("Measured points on the whole grid.", 0)},
                    {"start_index", integerSchema("First point in this page.", 0)},
                    {"next_index", nullableSchema(integerSchema(
                                       "First point of the next page; null on the last page.", 0))},
                    {"source_resistance_ohm", numberSchema("Noise-figure source resistance.")},
                    {"source_reactance_ohm", numberSchema("Noise-figure source reactance.")},
                    {"frequencies_Hz", arraySchema(numberSchema("Sweep frequency in Hz."))},
                    {"points", arraySchema(point)},
                    {"stages", arraySchema(stage)},
                    {"warnings", arraySchema(stringSchema("Model warning for this path."))}}),
        {"epoch", "mode_id", "mode_name", "output", "point_count", "start_index", "next_index",
         "source_resistance_ohm", "source_reactance_ohm", "frequencies_Hz", "points", "stages",
         "warnings"});
}

Json projectFileSuccessSchema(bool include_copied_data_files = false) {
    if (include_copied_data_files) {
        return objectSchema(
            properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                        {"path", stringSchema("Absolute path of the project file.")},
                        {"name", stringSchema("Project name, the file stem.")},
                        {"copied_data_files",
                         arraySchema(stringSchema("Project-relative RF data file copied during "
                                                  "this save."))}}),
            {"epoch", "path", "name", "copied_data_files"});
    }
    return objectSchema(properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                                    {"path", stringSchema("Absolute path of the project file.")},
                                    {"name", stringSchema("Project name, the file stem.")}}),
                        {"epoch", "path", "name"});
}

Json libraryCreateSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"scope", enumSchema({"project", "global"})},
                    {"library_path", stringSchema("Path relative to the selected library root.")},
                    {"part_number", stringSchema()},
                    {"type", stringSchema()},
                    {"manufacturer", stringSchema()}}),
        {"epoch", "scope", "library_path", "part_number", "type", "manufacturer"});
}

Json nullableNumberSchema(std::string_view description = {}) {
    return nullableSchema(numberSchema(description));
}

Json frequencyBandSchema() {
    return objectSchema(properties({{"start_Hz", nullableNumberSchema("Band lower edge in Hz.")},
                                    {"stop_Hz", nullableNumberSchema("Band upper edge in Hz.")}}),
                        {"start_Hz", "stop_Hz"});
}

Json frequencyPlanObjectSchema() {
    Json mask_point = objectSchema(
        properties({{"offset_Hz", numberSchema("Offset from the carrier in Hz.")},
                    {"level_dBcPerHz", numberSchema("Single-sideband phase noise in dBc/Hz.")}}),
        {"offset_Hz", "level_dBcPerHz"});
    Json blocker = objectSchema(
        properties({{"offset_Hz", numberSchema("Offset from the wanted channel in Hz.")},
                    {"level_dBm", numberSchema("Blocker level in dBm.")}}),
        {"offset_Hz", "level_dBm"});
    Json phase_noise = objectSchema(
        properties({{"mask", arraySchema(std::move(mask_point), 0, 64)},
                    {"blockers", arraySchema(std::move(blocker), 0, 64)},
                    {"integration_low_Hz", numberSchema("Integration band start in Hz.")},
                    {"integration_high_Hz", numberSchema("Integration band stop in Hz.")},
                    {"spot_offset_Hz", numberSchema("Spot offset in Hz.")}}));
    Json search = objectSchema(properties(
        {{"lo_start_Hz", numberSchema("LO sweep start in Hz.")},
         {"lo_stop_Hz", numberSchema("LO sweep stop in Hz.")},
         {"lo_step_Hz", numberSchema("LO sweep step in Hz.")},
         {"if_center_start_Hz", numberSchema("IF-centre sweep start in Hz.")},
         {"if_center_stop_Hz", numberSchema("IF-centre sweep stop in Hz.")},
         {"if_center_step_Hz", numberSchema("IF-centre sweep step in Hz.")},
         {"max_evaluations", integerSchema("Maximum sweep grid points visited.", 1, 10000)}}));
    Json second =
        objectSchema(properties({{"lo_Hz", numberSchema("Second LO in Hz.")},
                                 {"side", enumSchema({"low", "high"})},
                                 {"if_center_Hz", numberSchema("Second IF centre in Hz.")},
                                 {"if_bandwidth_Hz", numberSchema("Second IF bandwidth in Hz.")}}));
    Json rf = objectSchema(properties({{"start_Hz", numberSchema("RF band start in Hz.")},
                                       {"stop_Hz", numberSchema("RF band stop in Hz.")}}));
    return objectSchema(
        properties({{"format", integerSchema("Plan object format: 1.", 1, 1)},
                    {"rf", std::move(rf)},
                    {"lo_Hz", numberSchema("First LO in Hz.")},
                    {"side", enumSchema({"low", "high"})},
                    {"if_center_Hz", numberSchema("First IF centre in Hz.")},
                    {"if_bandwidth_Hz", numberSchema("First IF bandwidth in Hz.")},
                    {"max_order", integerSchema("Highest product order m + n, 1 to 15.", 1, 15)},
                    {"two_conversions", booleanSchema("Evaluate the second conversion chain.")},
                    {"second_conversion", std::move(second)},
                    {"search", std::move(search)},
                    {"phase_noise", std::move(phase_noise)}}),
        {"format"});
}

Json spurResponseSchema() {
    return objectSchema(
        properties(
            {{"kind", enumSchema({"wanted", "image", "half_if", "spur"})},
             {"order", integerSchema("Product order m + n.", 1)},
             {"lo_multiple", integerSchema("LO multiple m.", 1)},
             {"rf_multiple", integerSchema("RF multiple n.", 1)},
             {"rf_Hz", nullableNumberSchema("RF frequency in Hz.")},
             {"if_Hz", nullableNumberSchema("IF frequency in Hz.")},
             {"if_offset_Hz", nullableNumberSchema("Offset from the wanted IF in Hz.")},
             {"lo_Hz", nullableNumberSchema("LO frequency in Hz.")},
             {"difference", booleanSchema("True for a difference product.")},
             {"in_band", booleanSchema("True when the product reaches the IF passband.")},
             {"rf_in_band", booleanSchema("True when the product RF is inside the RF band.")},
             {"rf_start_Hz", nullableNumberSchema("RF response band start in Hz.")},
             {"rf_stop_Hz", nullableNumberSchema("RF response band stop in Hz.")},
             {"if_start_Hz", nullableNumberSchema("IF response band start in Hz.")},
             {"if_stop_Hz", nullableNumberSchema("IF response band stop in Hz.")}}),
        {"kind", "order", "lo_multiple", "rf_multiple", "rf_Hz", "if_Hz", "if_offset_Hz", "lo_Hz",
         "difference", "in_band", "rf_in_band", "rf_start_Hz", "rf_stop_Hz", "if_start_Hz",
         "if_stop_Hz"});
}

Json chainResponseSchema() {
    return objectSchema(
        properties(
            {{"kind", enumSchema({"wanted", "image", "half_if", "spur"})},
             {"total_order", integerSchema("Sum of the stage orders.", 1)},
             {"spurious", booleanSchema("True when any stage is not the wanted conversion.")},
             {"rf_Hz", nullableNumberSchema("Original RF frequency in Hz.")},
             {"rf_start_Hz", nullableNumberSchema("Original RF band start in Hz.")},
             {"rf_stop_Hz", nullableNumberSchema("Original RF band stop in Hz.")},
             {"final_if_Hz", nullableNumberSchema("Final IF frequency in Hz.")},
             {"stages", arraySchema(spurResponseSchema())}}),
        {"kind", "total_order", "spurious", "rf_Hz", "rf_start_Hz", "rf_stop_Hz", "final_if_Hz",
         "stages"});
}

Json chainAnalysisSchema() {
    return objectSchema(
        properties({{"valid", booleanSchema()},
                    {"error", stringSchema()},
                    {"summary", stringSchema()},
                    {"has_spurious", booleanSchema()},
                    {"total_count", integerSchema("Total chain responses.", 0)},
                    {"start_index", integerSchema("First returned chain response.", 0)},
                    {"next_index", nullableSchema(integerSchema(
                                       "First index of the next page; null on the last page.", 0))},
                    {"responses", arraySchema(chainResponseSchema())}}),
        {"valid", "error", "summary", "has_spurious", "total_count", "start_index", "next_index",
         "responses"});
}

Json frequencyPlanSearchResultSchema() {
    Json candidate = objectSchema(
        properties({{"rank", integerSchema("One-based ranking position.", 1)},
                    {"lo_Hz", nullableNumberSchema("Candidate LO in Hz.")},
                    {"side", enumSchema({"low", "high"})},
                    {"if_center_Hz", nullableNumberSchema("Candidate IF centre in Hz.")},
                    {"in_band_spurs", integerSchema("In-band spurious responses.", 0)},
                    {"lowest_spur_order",
                     integerSchema("Lowest order among in-band spurs; 0 when spur-free.", 0)},
                    {"image_distance_Hz",
                     nullableNumberSchema("Clear gap between the image and RF bands in Hz.")}}),
        {"rank", "lo_Hz", "side", "if_center_Hz", "in_band_spurs", "lowest_spur_order",
         "image_distance_Hz"});
    return objectSchema(
        properties({{"valid", booleanSchema()},
                    {"error", stringSchema()},
                    {"cancelled", booleanSchema()},
                    {"truncated", booleanSchema()},
                    {"evaluated", integerSchema("Valid grid points analysed.", 0)},
                    {"candidate_count", integerSchema("Total ranked candidates.", 0)},
                    {"candidates", arraySchema(std::move(candidate))}}),
        {"valid", "error", "cancelled", "truncated", "evaluated", "candidate_count", "candidates"});
}

Json phaseNoiseResultSchema() {
    Json contribution =
        objectSchema(properties({{"offset_Hz", nullableNumberSchema()},
                                 {"level_dBm", nullableNumberSchema()},
                                 {"phase_noise_dBcPerHz", nullableNumberSchema()},
                                 {"noise_dBm", nullableNumberSchema()}}),
                     {"offset_Hz", "level_dBm", "phase_noise_dBcPerHz", "noise_dBm"});
    return objectSchema(
        properties(
            {{"valid", booleanSchema()},
             {"error", stringSchema()},
             {"carrier_Hz", nullableNumberSchema()},
             {"channel_bandwidth_Hz", nullableNumberSchema()},
             {"spot_dBcPerHz", nullableNumberSchema()},
             {"integrated_noise_dBc", nullableNumberSchema()},
             {"integrated_phase_deg", nullableNumberSchema()},
             {"jitter_s", nullableNumberSchema()},
             {"snr_dB", nullableNumberSchema()},
             {"reciprocal",
              objectSchema(
                  properties({{"has_blockers", booleanSchema()},
                              {"noise_dBm", nullableNumberSchema(
                                                "Reciprocal mixing floor; null without blockers.")},
                              {"contributions", arraySchema(std::move(contribution))}}),
                  {"has_blockers", "noise_dBm", "contributions"})}}),
        {"valid", "error", "carrier_Hz", "channel_bandwidth_Hz", "spot_dBcPerHz",
         "integrated_noise_dBc", "integrated_phase_deg", "jitter_s", "snr_dB", "reciprocal"});
}

Json frequencyPlanSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"revision", integerSchema("Project revision.", 0)},
                    {"dirty", booleanSchema("True while the project has unsaved changes.")},
                    {"plan", frequencyPlanObjectSchema()},
                    {"valid", booleanSchema()},
                    {"error", stringSchema()},
                    {"summary", stringSchema()},
                    {"wanted_rf_Hz", nullableNumberSchema()},
                    {"image_rf_Hz", nullableNumberSchema()},
                    {"if_center_Hz", nullableNumberSchema()},
                    {"wanted_in_band", booleanSchema()},
                    {"has_spurious", booleanSchema()},
                    {"wanted_rf_band", frequencyBandSchema()},
                    {"image_rf_band", frequencyBandSchema()},
                    {"responses", arraySchema(spurResponseSchema())},
                    {"products", arraySchema(spurResponseSchema())},
                    {"chain", nullableSchema(chainAnalysisSchema())},
                    {"search", nullableSchema(frequencyPlanSearchResultSchema())},
                    {"phase_noise", phaseNoiseResultSchema()}}),
        {"epoch", "revision", "dirty", "plan", "valid", "error", "summary", "wanted_rf_Hz",
         "image_rf_Hz", "if_center_Hz", "wanted_in_band", "has_spurious", "wanted_rf_band",
         "image_rf_band", "responses", "products", "chain", "search", "phase_noise"});
}

Json frequencyPlanEditSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"revision", integerSchema("Project revision after the call.", 0)},
                    {"dirty", booleanSchema("True while the project has unsaved changes.")},
                    {"plan", frequencyPlanObjectSchema()}}),
        {"epoch", "revision", "dirty", "plan"});
}

Json frequencyPlanExportSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"path", stringSchema("Absolute path of the written CSV file.")},
                    {"table", enumSchema({"responses", "chain"})},
                    {"bytes", integerSchema("CSV size in bytes.", 0)}}),
        {"epoch", "path", "table", "bytes"});
}

Json filterDesignRequestFields() {
    return properties(
        {{"family", withDefault(enumSchema({"butterworth", "chebyshev", "bessel", "elliptic"}),
                                "butterworth")},
         {"response", withDefault(enumSchema({"lowpass", "highpass", "bandpass"}), "lowpass")},
         {"order", withDefault(integerSchema("Filter order, 1 to 10.", 1, 10), 5)},
         {"cutoff_Hz",
          withDefault(
              numberSchema("Lowpass/highpass cutoff in Hz, above 0 and at most 20 GHz.", 0.0, 20e9),
              100e6)},
         {"low_cutoff_Hz",
          withDefault(numberSchema("Bandpass lower passband edge in Hz.", 0.0, 20e9), 100e6)},
         {"high_cutoff_Hz",
          withDefault(numberSchema("Bandpass upper passband edge in Hz.", 0.0, 20e9), 200e6)},
         {"passband_ripple_dB",
          withDefault(
              numberSchema("Chebyshev/elliptic passband ripple in dB, 0.01 to 3.", 0.01, 3.0),
              0.5)},
         {"stopband_attenuation_dB",
          withDefault(numberSchema("Elliptic stopband attenuation in dB, at most 80.", 0.0, 80.0),
                      40.0)},
         {"impedance_ohm", withDefault(numberSchema("Port impedance in ohm.", 0.0), 50.0)},
         {"stopband_Hz",
          numberSchema("Optional stopband frequency in Hz for the rejection reading.", 0.0)},
         {"rejection_dB",
          numberSchema("Rejection target in dB for the minimum-order hint; needs stopband_Hz.",
                       0.0)}});
}

Json filterMetricsSchema() {
    return objectSchema(properties({{"dc_loss_db", nullableNumberSchema()},
                                    {"insertion_loss_db", nullableNumberSchema()},
                                    {"passband_ripple_db", nullableNumberSchema()},
                                    {"passband_variation_db", nullableNumberSchema()},
                                    {"min_return_loss_db", nullableNumberSchema()},
                                    {"group_delay_s", nullableNumberSchema()},
                                    {"group_delay_frequency_Hz", nullableNumberSchema()},
                                    {"has_stopband", booleanSchema()},
                                    {"stopband_rejection_db", nullableNumberSchema()}}),
                        {"dc_loss_db", "insertion_loss_db", "passband_ripple_db",
                         "passband_variation_db", "min_return_loss_db", "group_delay_s",
                         "group_delay_frequency_Hz", "has_stopband", "stopband_rejection_db"});
}

Json filterDesignSchema() {
    Json element = objectSchema(
        properties({{"kind", enumSchema({"series_inductor", "shunt_capacitor", "series_capacitor",
                                         "shunt_inductor", "series_resonator", "shunt_resonator",
                                         "series_parallel_trap", "transformer"})},
                    {"normalized_value", nullableNumberSchema()},
                    {"value", nullableNumberSchema()},
                    {"secondary_value", nullableNumberSchema()}}),
        {"kind", "normalized_value", "value", "secondary_value"});
    return objectSchema(
        properties({{"family", enumSchema({"butterworth", "chebyshev", "bessel", "elliptic"})},
                    {"response", enumSchema({"lowpass", "highpass", "bandpass"})},
                    {"requested_order", integerSchema("Requested order.", 0)},
                    {"order", integerSchema("Realized order; 0 when invalid.", 0)},
                    {"cutoff_Hz", nullableNumberSchema()},
                    {"low_cutoff_Hz", nullableNumberSchema()},
                    {"high_cutoff_Hz", nullableNumberSchema()},
                    {"impedance_ohm", nullableNumberSchema()},
                    {"passband_ripple_dB", nullableNumberSchema()},
                    {"stopband_attenuation_dB", nullableNumberSchema()},
                    {"note", stringSchema()},
                    {"elements", arraySchema(std::move(element))}}),
        {"family", "response", "requested_order", "order", "cutoff_Hz", "low_cutoff_Hz",
         "high_cutoff_Hz", "impedance_ohm", "passband_ripple_dB", "stopband_attenuation_dB", "note",
         "elements"});
}

Json filterSynthesisSuccessSchema() {
    return objectSchema(
        properties(
            {{"epoch", integerSchema("Current circuit epoch.", 0)},
             {"valid", booleanSchema()},
             {"error", stringSchema()},
             {"design", filterDesignSchema()},
             {"metrics", nullableSchema(filterMetricsSchema())},
             {"order_for_rejection",
              nullableSchema(integerSchema(
                  "Smallest order reaching rejection_dB at stopband_Hz; 0 when none does.", 0))}}),
        {"epoch", "valid", "error", "design", "metrics", "order_for_rejection"});
}

Json filterSynthesisExportSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"part_number", stringSchema()},
                    {"manufacturer", stringSchema()},
                    {"library_path",
                     stringSchema("Project-library JSON path relative to the library root.")},
                    {"data_path",
                     stringSchema("Project-library S2P path relative to the library root.")}}),
        {"epoch", "part_number", "manufacturer", "library_path", "data_path"});
}

Json pfbMetricsSchema() {
    return objectSchema(properties({{"passband_halfwidth_ch", nullableNumberSchema()},
                                    {"edge_loss_db", nullableNumberSchema()},
                                    {"adjacent_rejection_db", nullableNumberSchema()},
                                    {"far_floor_db", nullableNumberSchema()},
                                    {"total_taps", integerSchema("Total taps M * K.", 0)},
                                    {"flat_noise_tilt_db", nullableNumberSchema()},
                                    {"enbw_channels", nullableNumberSchema()},
                                    {"dc_gain_db", nullableNumberSchema()}}),
                        {"passband_halfwidth_ch", "edge_loss_db", "adjacent_rejection_db",
                         "far_floor_db", "total_taps", "flat_noise_tilt_db", "enbw_channels",
                         "dc_gain_db"});
}

Json pfbFilterDesignSuccessSchema() {
    return objectSchema(
        properties(
            {{"epoch", integerSchema("Current circuit epoch.", 0)},
             {"channels_M", integerSchema("Channel count M.", 2)},
             {"taps_per_branch_K", integerSchema("Taps per branch K.", 1)},
             {"kaiser_beta", nullableNumberSchema()},
             {"target_rejection_db", nullableNumberSchema()},
             {"format", enumSchema({"float64", "int16", "uint32"})},
             {"total_taps", integerSchema("Total taps M * K.", 0)},
             {"metrics", pfbMetricsSchema()},
             {"verdict", enumSchema({"meets", "within_10db", "misses"})},
             {"guidance", stringSchema()},
             {"recommendation",
              objectSchema(
                  properties({{"searched", booleanSchema()},
                              {"taps_per_branch", nullableSchema(integerSchema("Suggested K.", 1))},
                              {"beta", nullableNumberSchema()}}),
                  {"searched", "taps_per_branch", "beta"})},
             {"quantization",
              objectSchema(properties({{"format", enumSchema({"float64", "int16", "uint32"})},
                                       {"valid", booleanSchema()},
                                       {"error", stringSchema()},
                                       {"metrics", nullableSchema(pfbMetricsSchema())}}),
                           {"format", "valid", "error", "metrics"})}}),
        {"epoch", "channels_M", "taps_per_branch_K", "kaiser_beta", "target_rejection_db", "format",
         "total_taps", "metrics", "verdict", "guidance", "recommendation", "quantization"});
}

Json pfbExportSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"path", stringSchema("Absolute path of the written coefficient file.")},
                    {"format", enumSchema({"float64", "int16", "uint32"})},
                    {"tap_count", integerSchema("Exported tap count.", 0)},
                    {"bytes", integerSchema("File size in bytes.", 0)}}),
        {"epoch", "path", "format", "tap_count", "bytes"});
}

Json designReportExportSuccessSchema() {
    return objectSchema(
        properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                    {"path", stringSchema("Absolute path of the written HTML report.")},
                    {"csv_path", stringSchema("Absolute path of the CSV companion.")},
                    {"dependencies_path",
                     stringSchema("Absolute path of the dependency manifest companion.")}}),
        {"epoch", "path", "csv_path", "dependencies_path"});
}

Json filterSynthesisInputSchema() {
    return inputSchema(filterDesignRequestFields(), {},
                       Json{{"family", "butterworth"},
                            {"response", "lowpass"},
                            {"order", 5},
                            {"cutoff_Hz", 100e6},
                            {"stopband_Hz", 200e6},
                            {"rejection_dB", 40.0}});
}

Json filterSynthesisExportInputSchema() {
    Json fields = filterDesignRequestFields();
    fields["part_number"] = stringSchema("New project-library part number.");
    fields["manufacturer"] = stringSchema("Optional manufacturer name.");
    fields["description"] = stringSchema("Optional part description.");
    return inputSchema(std::move(fields), {"part_number"},
                       Json{{"family", "butterworth"},
                            {"response", "lowpass"},
                            {"order", 5},
                            {"cutoff_Hz", 100e6},
                            {"part_number", "LPF-100M"},
                            {"manufacturer", "Example"},
                            {"description", "Synthesized lowpass filter"}});
}

Json pfbFilterDesignInputSchema() {
    Json fields = properties(
        {{"channels_M", withDefault(integerSchema("Channel count M, 2 to 2048.", 2, 2048), 32)},
         {"taps_per_branch_K", withDefault(integerSchema("Taps per branch K, 1 to 64.", 1, 64), 8)},
         {"kaiser_beta", withDefault(numberSchema("Kaiser window beta, 0 to 20.", 0.0, 20.0), 8.0)},
         {"target_rejection_db",
          withDefault(numberSchema("Rejection target in dB, 20 to 140.", 20.0, 140.0), 80.0)},
         {"format", withDefault(enumSchema({"float64", "int16", "uint32"}), "float64")}});
    return inputSchema(std::move(fields), {},
                       Json{{"channels_M", 32},
                            {"taps_per_branch_K", 8},
                            {"kaiser_beta", 8.0},
                            {"target_rejection_db", 80.0},
                            {"format", "float64"}});
}

Json pfbExportInputSchema() {
    Json fields = properties(
        {{"channels_M", withDefault(integerSchema("Channel count M, 2 to 2048.", 2, 2048), 32)},
         {"taps_per_branch_K", withDefault(integerSchema("Taps per branch K, 1 to 64.", 1, 64), 8)},
         {"kaiser_beta", withDefault(numberSchema("Kaiser window beta, 0 to 20.", 0.0, 20.0), 8.0)},
         {"format", withDefault(enumSchema({"float64", "int16", "uint32"}), "float64")},
         {"path", stringSchema("Absolute path of the .txt coefficient file to write.")},
         {"overwrite", withDefault(booleanSchema("Allow replacing an existing file."), false)}});
    return inputSchema(std::move(fields), {"path"},
                       Json{{"channels_M", 32},
                            {"taps_per_branch_K", 8},
                            {"kaiser_beta", 8.0},
                            {"format", "float64"},
                            {"path", "C:/Reports/pfb-coefficients.txt"},
                            {"overwrite", false}});
}

Json outputSchema(Json success) {
    return Json{{"type", "object"},
                {"anyOf", Json::array({std::move(success), agentErrorSchema()})}};
}

AgentToolDefinition tool(std::string name, std::string title, std::string description, Json input,
                         Json success, Json annotations) {
    return {std::move(name),
            std::move(title),
            std::move(description),
            std::move(input),
            outputSchema(std::move(success)),
            std::move(annotations)};
}

Json readOnlyAnnotations() { return Json{{"readOnlyHint", true}, {"openWorldHint", false}}; }

Json destructiveAnnotations() { return Json{{"destructiveHint", true}, {"openWorldHint", false}}; }

Json idempotentAnnotations() { return Json{{"idempotentHint", true}, {"openWorldHint", false}}; }

} // namespace

nlohmann::json agentErrorSchema() {
    Json error = objectSchema(
        properties(
            {{"code", enumSchema({"INVALID_ARGUMENT", "NOT_FOUND", "STALE_EPOCH", "UNKNOWN_TYPE",
                                  "UNKNOWN_PART", "AMBIGUOUS_PART", "PARAM_REJECTED",
                                  "PATH_PARAMS_UNSUPPORTED", "LINK_REJECTED", "NO_MEASUREMENT",
                                  "UNSAVED_CHANGES", "BUSY", "OVERLOADED", "SIMULATOR_UNAVAILABLE",
                                  "VERSION_MISMATCH", "INTERNAL"})},
             {"message", stringSchema("Problem description and recommended next step.")},
             {"hint", stringSchema("Optional recovery guidance.")},
             {"op_index", integerSchema("Zero-based failing operation index.", 0)},
             {"details",
              objectSchema(properties(
                  {{"path", stringSchema("Invalid argument path.")},
                   {"epoch", integerSchema("Current circuit epoch.", 0)},
                   {"cause", enumSchema({"new_project", "opened_project", "tutorial", "reverted"})},
                   {"undone", arraySchema(stringSchema())},
                   {"suggestions", arraySchema(stringSchema(), std::nullopt, 5)},
                   {"expected", stringSchema()},
                   {"existing_source", componentPortSchema()},
                   {"candidates", arraySchema(errorDetailValueSchema())},
                   {"reason",
                    enumSchema({"UNKNOWN_KEY", "TYPE_MISMATCH", "READ_ONLY", "ENGINE_ADJUSTED",
                                "DESERIALIZE_FAILED", "RESTORE_FAILED", "INPUT_OCCUPIED", "CYCLE",
                                "ADC_TO_PFB_ONLY", "POLICY", "NO_PATH", "NO_VALID_POINTS",
                                "UNAVAILABLE_TRANSFER", "NOT_EVALUATED", "NOT_BUDGETED",
                                "NOT_CONFIGURED", "NOT_REACHED"})},
                   {"requested", errorDetailValueSchema()},
                   {"stored", errorDetailValueSchema()},
                   {"limit", integerSchema("Maximum allowed value.", 0)}}))}}),
        {"code", "message"});
    Json refs{{"type", "object"}, {"additionalProperties", integerSchema("Component id.", 0)}};
    return objectSchema(properties({{"epoch", nullableSchema(integerSchema("Circuit epoch.", 0))},
                                    {"error", std::move(error)},
                                    {"applied", arraySchema(appliedOperationSchema())},
                                    {"refs", std::move(refs)}}),
                        {"epoch", "error"});
}

const std::vector<AgentToolDefinition> &agentToolCatalog() {
    static const std::vector<AgentToolDefinition> catalog{
        tool(
            "component_types", "Component Types",
            "List registered component types and their ports. With a selected type, include "
            "runtime parameter metadata, authorability, and library authoring fields.",
            inputSchema(properties({{"type", stringSchema("Optional component type to inspect.")}}),
                        {}, Json::object()),
            objectSchema(properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                                     {"types", arraySchema(typeDescriptorSchema())}}),
                         {"epoch", "types"}),
            readOnlyAnnotations()),
        tool(
            "library_search", "Library Search",
            "Search loaded component-library definitions by part number, manufacturer, and "
            "description.",
            inputSchema(
                properties({{"query", stringSchema("Case-insensitive substring query.")},
                            {"type", stringSchema("Optional component type filter.")},
                            {"limit",
                             withDefault(integerSchema("Maximum number of matches.", 1, 50), 20)}}),
                {}, Json{{"query", "LNA"}, {"type", "amplifier"}, {"limit", 10}}),
            objectSchema(
                properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                            {"parts", arraySchema(objectSchema(
                                          properties({{"part_number", stringSchema()},
                                                      {"type", stringSchema()},
                                                      {"manufacturer", stringSchema()},
                                                      {"description", stringSchema()},
                                                      {"parameters", paramsSchema()},
                                                      {"has_data_files", booleanSchema()}}),
                                          {"part_number", "type", "manufacturer", "description",
                                           "parameters", "has_data_files"}))},
                            {"total", integerSchema("Total matching loaded definitions.", 0)}}),
                {"epoch", "parts", "total"}),
            readOnlyAnnotations()),
        tool(
            "library_create", "Create Library Entry",
            "Create a reusable JSON component-library definition in the existing Project or Global "
            "user library. The Project root is the default. Uses authoring fields from "
            "component_types; rejects invalid definitions and never overwrites an entry. This "
            "does not add or move a circuit component. File-path parameters, asset uploads, "
            "arbitrary paths, and .rflib import/export are not supported.",
            libraryCreateInputSchema(), libraryCreateSuccessSchema(), destructiveAnnotations()),
        tool(
            "circuit_get", "Get Circuit",
            "Read the current project circuit, component ids, topology, and editor-space positions "
            "including the current canvas pan, probes, network-analyzer settings, and the "
            "project's graph records.",
            inputSchema(
                properties({{"include_params", Json{{"type", "boolean"}, {"default", false}}}}), {},
                Json{{"include_params", true}}),
            objectSchema(
                properties(
                    {{"epoch", integerSchema("Circuit epoch.", 0)},
                     {"revision", integerSchema("Project revision.", 0)},
                     {"dirty", booleanSchema()},
                     {"project_name",
                      nullableSchema(stringSchema("Project file stem, or null when untitled."))},
                     {"components", arraySchema(circuitComponentSchema(true))},
                     {"probes", arraySchema(probeEndpointSchema())},
                     {"network_analyzer", networkAnalyzerPointsSchema()},
                     {"graphs", nullableSchema(arraySchema(stringSchema("Graph record name."), 0))},
                     {"active_graph",
                      nullableSchema(integerSchema("Index of the active graph in graphs.", 0))}}),
                {"epoch", "revision", "dirty", "project_name", "components", "probes",
                 "network_analyzer", "graphs", "active_graph"}),
            readOnlyAnnotations()),
        tool("component_get", "Get Component",
             "Read one component's parameters, ports, parameter metadata, and hover summary using "
             "its current id and epoch.",
             inputSchema(
                 properties({{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                             {"component", integerSchema("Component id.", 0)}}),
                 {"epoch", "component"}, Json{{"epoch", 3}, {"component", 103}}),
             objectSchema(
                 properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                             {"id", integerSchema("Component id.", 0)},
                             {"type", stringSchema()},
                             {"label", stringSchema()},
                             {"part_number", stringSchema()},
                             {"params", paramsSchema()},
                             {"param_info", arraySchema(parameterInfoSchema())},
                             {"inputs", arraySchema(componentInputSchema())},
                             {"outputs", arraySchema(componentOutputSchema())},
                             {"summary", stringSchema("ComponentRegistry hover-summary text.")}}),
                 {"epoch", "id", "type", "label", "params", "param_info", "inputs", "outputs",
                  "summary"}),
             readOnlyAnnotations()),
        tool("circuit_switch_graph", "Switch Graph",
             "Switch the live circuit to another stored graph record, using the epoch from the "
             "latest circuit read. A switch advances the epoch and clears agent checkpoints. The "
             "switch is refused while a test flow run is in progress (BUSY), or when the target "
             "graph is already active (INVALID_ARGUMENT). Use circuit_get's graphs and "
             "active_graph to pick the index.",
             inputSchema(
                 properties(
                     {{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                      {"graph", integerSchema("Index into the graphs list from the latest circuit "
                                              "read.",
                                              0)}}),
                 {"epoch", "graph"}, Json{{"epoch", 3}, {"graph", 1}}),
             objectSchema(
                 properties({{"epoch", integerSchema("Current circuit epoch.", 0)},
                             {"active_graph", integerSchema("The now-active graph index.", 0)}}),
                 {"epoch", "active_graph"}),
             destructiveAnnotations()),
        tool("circuit_edit", "Edit Circuit",
             "Apply an ordered list of circuit operations using the epoch from the latest circuit "
             "read.",
             inputSchema(
                 properties({{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                             {"ops", arraySchema(editOperationSchema(), 1, 64)}}),
                 {"epoch", "ops"},
                 Json{{"epoch", 3},
                      {"ops",
                       Json::array({Json{{"op", "add"}, {"type", "amplifier"}, {"ref", "amp"}}})}}),
             circuitEditSuccessSchema(), destructiveAnnotations()),
        tool(
            "measure_port", "Measure Port",
            "Measure an output port's power, tones, noise, SNR, and optional trace. For "
            "real-domain signals, the reported single-sided tone power is 3.01 dB above the "
            "spectrum analyzer's displayed peak. On a PFB channel output (port 1) tone and "
            "peak frequencies are offsets from the active channel centre.",
            inputSchema(
                properties(
                    {{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                     {"at", outputEndpointSchema()},
                     {"max_tones", withDefault(integerSchema("Maximum returned tones.", 1, 32), 8)},
                     {"trace", traceInputSchema()}}),
                {"epoch", "at"},
                Json{
                    {"epoch", 3}, {"at", Json{{"component", 103}, {"port", 0}}}, {"max_tones", 8}}),
            objectSchema(
                properties(
                    {{"epoch", integerSchema("Current circuit epoch.", 0)},
                     {"total_power_dBm", nullableSchema(numberSchema())},
                     {"peak",
                      objectSchema(properties({{"freq_Hz", nullableSchema(numberSchema())},
                                               {"power_dBm", nullableSchema(numberSchema())}}),
                                   {"freq_Hz", "power_dBm"})},
                     {"noise_floor_dBm_per_Hz", nullableSchema(numberSchema())},
                     {"tones", arraySchema(objectSchema(
                                   properties({{"freq_Hz", nullableSchema(numberSchema())},
                                               {"power_dBm", nullableSchema(numberSchema())},
                                               {"phase_deg", nullableSchema(numberSchema())}}),
                                   {"freq_Hz", "power_dBm", "phase_deg"}))},
                     {"tone_count", integerSchema("Number of stored tones.", 0)},
                     {"snr_dB", nullableSchema(numberSchema())},
                     {"snr_basis", measurementSnrBasisSchema()},
                     {"fs_Hz", nullableSchema(numberSchema())},
                     {"is_complex_baseband", booleanSchema()},
                     {"trace", measurementTraceSchema()}}),
                {"epoch", "total_power_dBm", "peak", "noise_floor_dBm_per_Hz", "tones",
                 "tone_count", "snr_dB", "snr_basis", "fs_Hz", "is_complex_baseband"}),
            readOnlyAnnotations()),
        tool("network_analyzer_sweep", "Network Analyzer Sweep",
             "Set network-analyzer sweep settings at two output ports and return gain/noise-figure "
             "summary data, with optional sampled arrays.",
             inputSchema(
                 properties(
                     {{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                      {"point_a", outputEndpointSchema()},
                      {"point_b", outputEndpointSchema()},
                      {"start_Hz", numberSchema("Sweep start frequency.")},
                      {"stop_Hz", numberSchema("Sweep stop frequency.")},
                      {"points", integerSchema("Sweep point count.")},
                      {"stimulus_dBm", numberSchema("Analyzer stimulus power.")},
                      {"arrays",
                       objectSchema(
                           properties({{"max_points",
                                        integerSchema("Maximum sampled array points.", 2, 401)}}),
                           {"max_points"})}}),
                 {"epoch", "point_a", "point_b"},
                 Json{{"epoch", 3},
                      {"point_a", Json{{"component", 103}, {"port", 0}}},
                      {"point_b", Json{{"component", 104}, {"port", 0}}},
                      {"start_Hz", 1.0e6},
                      {"stop_Hz", 1.0e9},
                      {"points", 201},
                      {"arrays", Json{{"max_points", 101}}}}),
             networkAnalyzerSuccessSchema(), idempotentAnnotations()),
        tool("data_file_read", "Read Data File",
             "Summarize the S-parameter file behind a circuit component or library part. Takes "
             "no file paths and never writes.",
             inputSchema(
                 properties(
                     {{"epoch", integerSchema("Epoch from the latest circuit read; required with "
                                              "component.",
                                              0)},
                      {"component",
                       integerSchema("Component id whose S-parameter file to read.", 0)},
                      {"part_number", stringSchema("Exact library part number.")},
                      {"type",
                       stringSchema("Optional component type that disambiguates part_number.")},
                      {"s_row", withDefault(integerSchema("S-parameter row, 0 to 3.", 0, 3), 1)},
                      {"s_col", withDefault(integerSchema("S-parameter column, 0 to 3.", 0, 3), 0)},
                      {"max_points",
                       withDefault(integerSchema("Maximum number of samples, 2 to 401.", 2, 401),
                                   201)}}),
                 {}, Json{{"part_number", "AM1143"}}),
             dataFileReadSuccessSchema(), readOnlyAnnotations()),
        tool(
            "test_flow_run", "Run Test Flow",
            "Run a parametric sweep of component parameters in one call. Each row sets the "
            "swept values, measures the output ports, and restores the circuit, so the project "
            "is left unchanged. Returns at most 1000 rows.",
            inputSchema(
                properties(
                    {{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                     {"conditions",
                      arraySchema(
                          objectSchema(
                              properties({{"component", integerSchema("Swept component id.", 0)},
                                          {"path", stringSchema(
                                                       "Parameter path, e.g. tones[0].power_dBm.")},
                                          {"values", arraySchema(numberSchema("Swept value."), 1)},
                                          {"distribution",
                                           enumSchema({"uniform", "gaussian", "log_normal"})},
                                          {"mean", numberSchema("Gaussian/log-normal mean.")},
                                          {"sigma", numberSchema("Gaussian/log-normal sigma.")},
                                          {"min", numberSchema("Uniform lower bound or clamp.")},
                                          {"max", numberSchema("Uniform upper bound or clamp.")}}),
                              {"component", "path"}),
                          0, 4)},
                     {"monte_carlo",
                      objectSchema(
                          properties({{"samples", integerSchema("Samples to draw.", 1, 10000)},
                                      {"seed", integerSchema("Deterministic seed.", 0)},
                                      {"sampling", enumSchema({"random", "latin_hypercube"})}}),
                          {"samples"})},
                     {"measure",
                      arraySchema(
                          objectSchema(
                              properties(
                                  {{"component", integerSchema("Measured component id.", 0)},
                                   {"port", integerSchema("Output port index.", 0)},
                                   {"metric", stringSchema("Metric name, e.g. power_dBm.")},
                                   {"band_start_Hz",
                                    numberSchema("Band start in Hz for a banded metric.")},
                                   {"band_stop_Hz",
                                    numberSchema("Band stop in Hz, above band_start_Hz.")},
                                   {"snr_bandwidth_Hz",
                                    numberSchema(
                                        "Positive SNR noise bandwidth in Hz; follows the strongest "
                                        "measured output tone at every sweep point.")},
                                   {"source_component",
                                    integerSchema(
                                        "Upstream source component id for a cross-point cascade "
                                        "metric.",
                                        0)},
                                   {"source_port",
                                    integerSchema("Source component output port index; "
                                                  "defaults to 0.",
                                                  0)},
                                   {"settings",
                                    Json{{"type", "object"},
                                         {"description",
                                          "Metric-specific options such as frequency_Hz, "
                                          "stimulus_power_dBm, tone_spacing_Hz, channel "
                                          "bandwidths or fundamental_Hz. See the metric table in "
                                          "docs/test-flows.md."}}}}),
                              {"component", "port", "metric"}),
                          1, 8)},
                     {"checks",
                      arraySchema(
                          objectSchema(
                              properties(
                                  {{"metric_ref",
                                    stringSchema("component:port:metric of a measurement.")},
                                   {"min", numberSchema("Lower limit; a value on it passes.")},
                                   {"max", numberSchema("Upper limit; a value on it passes.")}}),
                              {"metric_ref"}),
                          0, 16)}}),
                {"epoch", "measure"},
                Json{{"epoch", 0},
                     {"measure", Json::array({Json{
                                     {"component", 1}, {"port", 0}, {"metric", "power_dBm"}}})}}),
            testFlowRunSuccessSchema(), idempotentAnnotations()),
        tool(
            "receiver_measure", "Receiver Measure",
            "Measure a receiver chain's output power, IIP3, and input/output P1dB over a frequency "
            "sweep between two output ports. Each call advances the sweep by up to 4 ms, so "
            "repeat the call while in_progress is true. Unavailable points are null.",
            inputSchema(
                properties(
                    {{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                     {"point_a", outputEndpointSchema()},
                     {"point_b", outputEndpointSchema()},
                     {"start_Hz", numberSchema("Sweep start frequency in Hz; below stop_Hz.")},
                     {"stop_Hz", numberSchema("Sweep stop frequency in Hz.")},
                     {"points", withDefault(integerSchema("Sweep point count.", 2, 401), 201)},
                     {"output_power", withDefault(booleanSchema("Measure output power."), true)},
                     {"reference_tone_Hz",
                      numberSchema("Engaged reference tone in Hz; omit to use the sole generator "
                                   "tone.")},
                     {"iip3", iip3InputSchema()},
                     {"p1db", p1dbInputSchema()}}),
                {"epoch", "point_a", "point_b", "start_Hz", "stop_Hz"},
                Json{{"epoch", 0},
                     {"point_a", {{"component", 1}, {"port", 0}}},
                     {"point_b", {{"component", 2}, {"port", 0}}},
                     {"start_Hz", 1e9},
                     {"stop_Hz", 2e9}}),
            receiverMeasureSuccessSchema(), readOnlyAnnotations()),
        tool("project_save", "Save Project",
             "Save the open project as an absolute .rfsim file, or to its current file when path "
             "is omitted. Replacing a different existing file needs overwrite true. Saving does "
             "not change the circuit or epoch.",
             inputSchema(
                 properties(
                     {{"path", stringSchema("Absolute path ending in .rfsim. Omit to save "
                                            "to the current project file.")},
                      {"overwrite",
                       withDefault(booleanSchema("Replace a different existing file."), false)}}),
                 {}, Json{{"path", "C:/Projects/amp-chain.rfsim"}}),
             projectFileSuccessSchema(true), destructiveAnnotations()),
        tool("project_load", "Load Project",
             "Replace the open circuit with an absolute .rfsim project file. Requires the epoch "
             "from the latest circuit read and no unsaved changes. A successful load advances "
             "the epoch and clears agent checkpoints.",
             inputSchema(
                 properties({{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                             {"path", stringSchema("Absolute path of an existing .rfsim file.")}}),
                 {"epoch", "path"}, Json{{"epoch", 3}, {"path", "C:/Projects/amp-chain.rfsim"}}),
             projectFileSuccessSchema(), destructiveAnnotations()),
        tool("requirements_get", "Get Receiver Requirements",
             "Read the receiver requirement modes and the selected mode. Results carry the project "
             "epoch, revision, and dirty state; edits never change the epoch.",
             inputSchema(properties({}), {}, Json::object()), receiverRequirementsSuccessSchema(),
             readOnlyAnnotations()),
        tool("requirements_edit", "Edit Receiver Requirements",
             "Replace every receiver requirement mode and the selection with a complete format-3 "
             "object. An edit that matches the stored set changes nothing and opens no checkpoint. "
             "Use requirements_get first. Send each mode's id back to keep it, so a renamed mode "
             "keeps its budget; omit id to add a mode. Send the edited object with the current "
             "epoch. "
             "Pass its revision too, so a project change since that read returns BUSY.",
             inputSchema(
                 properties({{"epoch", integerSchema("Epoch from the latest requirements_get.", 0)},
                             {"revision",
                              integerSchema("Revision from the latest requirements_get; optional. "
                                            "A project change since that read returns BUSY.",
                                            0)},
                             {"requirements", receiverRequirementsObjectSchema()}}),
                 {"epoch", "requirements"},
                 Json{{"epoch", 0},
                      {"requirements",
                       {{"format", 3},
                        {"selected_mode", 0},
                        {"modes", Json::array({Json{{"name", "Default"},
                                                    {"config",
                                                     {{"band_start_hz", 1.0e9},
                                                      {"band_stop_hz", 2.0e9},
                                                      {"gain_min_db", 10.0},
                                                      {"gain_max_db", 20.0}}}}})}}}}),
             receiverRequirementsSuccessSchema(), destructiveAnnotations()),
        tool("budget_get", "Get RF Budget",
             "Read the RF budget, its mode records, and each requirements mode's predicted "
             "cascade verdict. A pass is a prediction, not a verification. Results carry the "
             "project epoch, revision, and dirty state; edits never change the epoch. Use "
             "requirements_get for mode ids.",
             inputSchema(properties({}), {}, Json::object()), rfBudgetSuccessSchema(),
             readOnlyAnnotations()),
        tool("budget_cascade", "Read RF Budget Cascade",
             "Read one mode's per-frequency cascade through one budget output. Series values are "
             "numbers; an infinite value is the string \"Infinity\" or \"-Infinity\", and null "
             "means the point has no value; the reasons table explains null and infinite points. "
             "Page with start_index and count (at most 50 points). Takes no epoch.",
             inputSchema(
                 properties(
                     {{"mode_id", integerSchema("Stable requirements mode id from budget_get.", 1)},
                      {"output", stringSchema("Budget output name.")},
                      {"start_index", withDefault(integerSchema("First point to return.", 0), 0)},
                      {"count",
                       withDefault(integerSchema("Maximum points to return.", 1, 50), 50)}}),
                 {"mode_id", "output"},
                 Json{{"mode_id", 1}, {"output", "RX"}, {"start_index", 0}, {"count", 50}}),
             budgetCascadeSuccessSchema(), readOnlyAnnotations()),
        tool("budget_edit", "Edit RF Budget",
             "Replace the whole RF budget with a complete format-1 object. An edit that matches "
             "the stored budget changes nothing and opens no checkpoint. Use budget_get first; "
             "send each mode record's id back to keep it, and send the current epoch with its "
             "revision so a project change since that read returns BUSY.",
             inputSchema(
                 properties(
                     {{"epoch", integerSchema("Epoch from the latest budget_get.", 0)},
                      {"revision", integerSchema("Revision from the latest budget_get; optional. "
                                                 "A project change since that read returns BUSY.",
                                                 0)},
                      {"budget", rfBudgetObjectSchema()}}),
                 {"epoch", "budget"},
                 Json{{"epoch", 0},
                      {"budget",
                       {{"format", 1},
                        {"point_count", 201},
                        {"stages",
                         Json::array({Json{{"name", "LNA"},
                                           {"type", "amplifier"},
                                           {"source", "idealized"},
                                           {"params", {{"gain_dB", 20.0}}},
                                           {"inputs", Json::array({Json{{"from", "input"}}})}}})},
                        {"outputs",
                         Json::array({Json{{"name", "RX"}, {"stage", "LNA"}, {"port", 0}}})},
                        {"modes", Json::array()}}}}),
             rfBudgetSuccessSchema(), destructiveAnnotations()),
        tool("budget_mismatch", "Read Mismatch-Aware RF Budget Cascade",
             "Read one mode's mismatch-aware 2-port S-parameter cascade through one budget "
             "output. This is separate from the power-budget cascade and never changes its "
             "numbers. Library stages with a 2-port s_parameters file use the full matrix and "
             "part-JSON noise parameters; other same-frequency stages are gain-only and flagged; "
             "mixers and frequency-plane changes are refused. Values are numbers, an infinite "
             "value is \"Infinity\" or \"-Infinity\", and null means unavailable. Page with "
             "start_index and count (at most 50 points). Takes no epoch.",
             inputSchema(
                 properties(
                     {{"mode_id", integerSchema("Stable requirements mode id from budget_get.", 1)},
                      {"output", stringSchema("Budget output name.")},
                      {"source_resistance_ohm",
                       withDefault(numberSchema("Noise-figure source resistance in ohms."), 50.0)},
                      {"source_reactance_ohm",
                       withDefault(numberSchema("Noise-figure source reactance in ohms."), 0.0)},
                      {"start_index", withDefault(integerSchema("First point to return.", 0), 0)},
                      {"count",
                       withDefault(integerSchema("Maximum points to return.", 1, 50), 50)}}),
                 {"mode_id", "output"},
                 Json{{"mode_id", 1},
                      {"output", "RX"},
                      {"start_index", 0},
                      {"count", 50},
                      {"source_resistance_ohm", 50.0},
                      {"source_reactance_ohm", 0.0}}),
             budgetMismatchSuccessSchema(), readOnlyAnnotations()),
        tool(
            "frequency_plan", "Frequency Plan",
            "Evaluate a format-1 frequency plan: wanted, image, half-IF, and m*LO +/- n*RF "
            "responses, the IF products at the wanted RF, the optional two-conversion chain, "
            "phase-noise and reciprocal-mixing figures from the planner LO and IF bandwidth, "
            "and an optional bounded candidate search. Without plan it evaluates the plan "
            "saved with the project. Omitted plan fields keep the planner defaults. Chain "
            "responses page with chain_start_index and chain_count (at most 100). Takes no "
            "epoch.",
            inputSchema(
                properties(
                    {{"plan", frequencyPlanObjectSchema()},
                     {"run_search",
                      withDefault(
                          booleanSchema("Run the bounded LO/IF-centre candidate search."), false)},
                     {"candidate_limit",
                      withDefault(integerSchema("Maximum ranked candidates returned.", 1, 50), 20)},
                     {"chain_start_index",
                      withDefault(
                          integerSchema("First two-conversion chain response to return.", 0), 0)},
                     {"chain_count",
                      withDefault(integerSchema("Maximum chain responses to return.", 1, 100),
                                  50)}}),
                {},
                Json{{"plan",
                      {{"format", 1},
                       {"rf", {{"start_Hz", 1.5e9}, {"stop_Hz", 2.5e9}}},
                       {"lo_Hz", 2.0e9},
                       {"side", "low"},
                       {"if_center_Hz", 400e6},
                       {"if_bandwidth_Hz", 10e6},
                       {"max_order", 5}}},
                     {"run_search", false}}),
            frequencyPlanSuccessSchema(), readOnlyAnnotations()),
        tool("frequency_plan_edit", "Edit Frequency Plan",
             "Replace the Frequency Planner inputs saved with the project with a format-1 plan "
             "object. Omitted plan fields keep the planner defaults. An edit that matches the "
             "stored inputs changes nothing and opens no checkpoint. Send the current epoch; pass "
             "revision from frequency_plan so a project change since that read returns BUSY.",
             inputSchema(
                 properties(
                     {{"epoch", integerSchema("Epoch from the latest circuit read.", 0)},
                      {"revision",
                       integerSchema("Revision from the latest frequency_plan; optional.", 0)},
                      {"plan", frequencyPlanObjectSchema()}}),
                 {"epoch", "plan"},
                 Json{{"epoch", 0},
                      {"plan",
                       {{"format", 1},
                        {"rf", {{"start_Hz", 1.5e9}, {"stop_Hz", 2.5e9}}},
                        {"lo_Hz", 2.0e9},
                        {"side", "low"},
                        {"if_center_Hz", 400e6},
                        {"if_bandwidth_Hz", 10e6},
                        {"max_order", 5}}}}),
             frequencyPlanEditSuccessSchema(), destructiveAnnotations()),
        tool("frequency_plan_export", "Export Frequency Plan CSV",
             "Write the response and product table (single conversion) or chain table (two "
             "conversions) for a plan as CSV. Uses the optional plan object, or the saved planner "
             "inputs when omitted. The path must be absolute and end in .csv, with an existing "
             "parent folder; replacing an existing file needs overwrite true. Takes no epoch.",
             inputSchema(
                 properties(
                     {{"plan", frequencyPlanObjectSchema()},
                      {"path", stringSchema("Absolute path of the .csv file to write.")},
                      {"overwrite",
                       withDefault(booleanSchema("Allow replacing an existing file."), false)}}),
                 {"path"},
                 Json{{"plan",
                       {{"format", 1},
                        {"rf", {{"start_Hz", 1.5e9}, {"stop_Hz", 2.5e9}}},
                        {"lo_Hz", 2.0e9},
                        {"side", "low"},
                        {"if_center_Hz", 400e6},
                        {"if_bandwidth_Hz", 10e6},
                        {"max_order", 5}}},
                      {"path", "C:/Reports/frequency-plan.csv"},
                      {"overwrite", false}}),
             frequencyPlanExportSuccessSchema(), destructiveAnnotations()),
        tool("filter_synthesis", "Synthesize Filter",
             "Synthesize a lowpass, highpass, or bandpass LC ladder (Butterworth, Chebyshev, "
             "Bessel, or elliptic; orders 1 to 10) and return its elements, response metrics, and "
             "the minimum order for an optional stopband rejection target. Omitted design fields "
             "use the Filter Designer defaults. An invalid specification returns valid false with "
             "a reason and null metrics. Takes no epoch.",
             filterSynthesisInputSchema(), filterSynthesisSuccessSchema(), readOnlyAnnotations()),
        tool("filter_synthesis_export", "Export Filter to Project Library",
             "Synthesize a filter and write it as a project-library part: a Touchstone S2P data "
             "file and a filter JSON definition under rf-sim-libraries/filters/<manufacturer>/. "
             "The part is rescanned into the Component Library immediately. Refuses an invalid "
             "design, a blank or too-long part number, and an existing part; never overwrites. "
             "Does not change the circuit, epoch, or dirty state. Takes no epoch.",
             filterSynthesisExportInputSchema(), filterSynthesisExportSuccessSchema(),
             destructiveAnnotations()),
        tool("pfb_filter_design", "Design PFB Prototype",
             "Design the windowed-sinc polyphase channelizer prototype for channels M, taps per "
             "branch K, and Kaiser beta, and return its achieved metrics, rejection verdict for "
             "the target, guidance, recommendation, and the metrics of the taps the selected "
             "coefficient format writes. Takes no epoch.",
             pfbFilterDesignInputSchema(), pfbFilterDesignSuccessSchema(), readOnlyAnnotations()),
        tool("pfb_export_coefficients", "Export PFB Coefficients",
             "Write the PFB prototype taps in Float64, Signed int16, or Unsigned uint32 format "
             "as an indexed text file. The path must be absolute and end in .txt, with an "
             "existing parent folder; replacing an existing file needs overwrite true. Integer "
             "formats reject taps outside [-1, 1] rather than clipping. Takes no epoch.",
             pfbExportInputSchema(), pfbExportSuccessSchema(), destructiveAnnotations()),
        tool("design_report_export", "Export Design Report",
             "Write the self-contained design review HTML report, its CSV companion, and its "
             ".dependencies.json manifest through the open project's export path. The path must "
             "be absolute and end in .html, with an existing parent folder; replacing existing "
             "output files needs overwrite true. The export is a snapshot: it does not change the "
             "circuit, epoch, revision, dirty state, or undo history. Takes no epoch.",
             inputSchema(
                 properties(
                     {{"path", stringSchema("Absolute path of the .html report file to write.")},
                      {"overwrite",
                       withDefault(booleanSchema("Allow replacing existing output files."),
                                   false)}}),
                 {"path"}, Json{{"path", "C:/Reports/design-report.html"}, {"overwrite", false}}),
             designReportExportSuccessSchema(), destructiveAnnotations())};
    return catalog;
}

const AgentToolDefinition *findAgentTool(std::string_view name) {
    const auto &catalog = agentToolCatalog();
    for (const auto &definition : catalog) {
        if (std::string_view{definition.name} == name) {
            return &definition;
        }
    }
    return nullptr;
}

const std::string &agentServerInstructions() {
    static const std::string instructions =
        "RF Simulator tools act on the project open in the user's RF Simulator window. Start with "
        "circuit_get. Component ids are the numbers in node labels (\"Amplifier 103\" is 103). "
        "Send the epoch from your latest read with every call that takes component ids; on "
        "STALE_EPOCH, call circuit_get again. Positions include the current canvas pan; after "
        "panning, call circuit_get again before moving a component. Use add.position for a new "
        "component; move only targets components that existed before the current edit call. "
        "Use component_types {type} to read authorable and library_fields before library_create. "
        "Library creation writes validated JSON to the existing Project or Global user-library "
        "root "
        "(Project default), never changes the circuit, and accepts no file paths. Save and load "
        "projects with project_save and project_load; loads need no unsaved changes. Use "
        "frequency_plan, filter_synthesis, and pfb_filter_design to plan and synthesize; exports "
        "write only validated .csv/.txt/.html files or project-library filter parts, as the "
        "export tools describe. The project may hold several named graph records; circuit_get "
        "reports them in graphs with active_graph, and circuit_switch_graph switches the live "
        "circuit to another record (it advances the epoch and clears agent checkpoints).";
    return instructions;
}
