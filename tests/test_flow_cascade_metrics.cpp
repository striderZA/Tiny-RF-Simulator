#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "component_engine_base.h"
#include "flow_author.h"
#include "flow_metrics.h"
#include "flow_runner.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <numbers>
#include <string>
#include <vector>

namespace {

class SpectrumSourceEngine final : public ComponentEngineBase {
  public:
    SpectrumSourceEngine(int id, NodeGraphEngine &graph, Spectrum output)
        : ComponentEngineBase(id, graph, "SpectrumSource", 0, 1), m_output(std::move(output)) {}

    std::string_view type_name() const override { return "spectrum_source"; }
    std::string hoverSummary() const override { return "SpectrumSource"; }
    void update(double) override {
        m_node.outputs[0] = m_output;
        m_node.outputs[0].bumpGeneration();
    }
    nlohmann::json serialize() const override { return {}; }
    void deserialize(const nlohmann::json &) override {}

  private:
    Spectrum m_output;
};

Spectrum uniformSpectrum(double start_Hz, double stop_Hz, double step_Hz, double density_W_per_Hz) {
    Spectrum spectrum;
    for (double f = start_Hz; f <= stop_Hz + 0.25 * step_Hz; f += step_Hz)
        spectrum.frequencies.push_back(f);
    spectrum.noise_W.assign(spectrum.frequencies.size(), density_W_per_Hz);
    spectrum.noise_added_W.assign(spectrum.frequencies.size(), 0.0);
    spectrum.noise_total_W.assign(spectrum.frequencies.size(), density_W_per_Hz);
    spectrum.phase_deg.assign(spectrum.frequencies.size(), 0.0);
    spectrum.is_complex_baseband = false;
    return spectrum;
}

void addTone(Spectrum &spectrum, double frequency_Hz, double power_dBm) {
    spectrum.tones.push_back({frequency_Hz, power_dBm, 0.0});
}

Measurement chainMeasurement(int component, int port, const std::string &metric, int source,
                             nlohmann::json settings) {
    Measurement measurement{component, port, metric};
    measurement.source_component = source;
    measurement.source_port = 0;
    measurement.settings = std::move(settings);
    return measurement;
}

const MetricSample *findSample(const FlowResult &result, int component, int port,
                               const std::string &metric) {
    if (result.rows.empty())
        return nullptr;
    for (const MetricSample &sample : result.rows.front().metrics) {
        if (sample.component == component && sample.port == port && sample.name == metric)
            return &sample;
    }
    return nullptr;
}

std::filesystem::path uniquePath(const std::string &stem) {
    return std::filesystem::temp_directory_path() /
           ("rfsim_flow_cascade_" + stem + "_" + test_temp_paths::processTag());
}

void writePhaseLine(const std::filesystem::path &path, double tau_s) {
    std::ofstream out(path, std::ios::trunc);
    out << "# Hz S RI R 50\n";
    const double frequencies[] = {0.999e9, 1.0e9, 1.001e9};
    for (double frequency : frequencies) {
        const double radians = -2.0 * std::numbers::pi * tau_s * frequency;
        const double magnitude = 0.5;
        out << frequency << " 0 0 " << magnitude * std::cos(radians) << " "
            << magnitude * std::sin(radians) << " 0 0 0 0\n";
    }
}

} // namespace

TEST_CASE("flow cascade: gain, noise figure and group delay read the isolated chain",
          "[test_flow][cascade]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator{100, graph};
    AttenuatorEngine attenuator{101, graph};
    AmplifierEngine amplifier{102, graph};
    attenuator.setAttenuation(6.0);
    amplifier.setGain_dB(20.0);
    amplifier.setNF_dB(3.0);
    graph.addLink(generator.outputPinId(), attenuator.inputPinId());
    graph.addLink(attenuator.outputPinId(), amplifier.inputPinId());

    FlowSpec spec;
    spec.name = "cascade";
    spec.measure = {
        chainMeasurement(102, 0, "gain_dB", 100, {{"frequency_Hz", 1.0e9}}),
        chainMeasurement(102, 0, "noise_figure_dB", 100, {{"frequency_Hz", 1.0e9}}),
        chainMeasurement(102, 0, "group_delay_s", 100, {{"frequency_Hz", 1.0e9}}),
    };
    std::vector<IComponentEngine *> components{&generator, &attenuator, &amplifier};
    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE(result.ok);
    REQUIRE(result.rows.size() == 1);

    const MetricSample *gain = findSample(result, 102, 0, "gain_dB");
    const MetricSample *nf = findSample(result, 102, 0, "noise_figure_dB");
    const MetricSample *delay = findSample(result, 102, 0, "group_delay_s");
    REQUIRE(gain != nullptr);
    REQUIRE(nf != nullptr);
    REQUIRE(delay != nullptr);
    REQUIRE(gain->valid);
    REQUIRE(nf->valid);
    REQUIRE(delay->valid);
    CHECK(gain->unit == "dB");
    CHECK(nf->unit == "dB");
    CHECK(delay->unit == "s");
    CHECK(gain->value == Catch::Approx(14.0).margin(0.05));
    CHECK(nf->value == Catch::Approx(9.0).margin(0.1));
    CHECK(delay->value == Catch::Approx(0.0).margin(1e-9));

    FlowSpec y_factor = spec;
    y_factor.measure = {chainMeasurement(
        102, 0, "noise_figure_dB", 100,
        {{"frequency_Hz", 1.0e9}, {"noise_figure_mode", "yfactor"}, {"source_enr_dB", 15.0}})};
    const FlowResult y_result = RunFlow(y_factor, components, graph);
    REQUIRE(y_result.ok);
    const MetricSample *y_nf = findSample(y_result, 102, 0, "noise_figure_dB");
    REQUIRE(y_nf != nullptr);
    REQUIRE(y_nf->valid);
    CHECK(y_nf->value == Catch::Approx(9.0).margin(0.1));
}

TEST_CASE("flow cascade: group delay follows a phase-slope S-parameter and clones its file",
          "[test_flow][cascade]") {
    const auto path = uniquePath("phase_line.s2p");
    const double tau = 1.0e-9;
    writePhaseLine(path, tau);

    NodeGraphEngine graph;
    SignalGeneratorEngine generator{100, graph};
    AttenuatorEngine attenuator{101, graph};
    attenuator.setSParamFilepath(path.string());
    attenuator.setSParamMode(true);
    graph.addLink(generator.outputPinId(), attenuator.inputPinId());

    FlowSpec spec;
    spec.measure = {
        chainMeasurement(101, 0, "gain_dB", 100, {{"frequency_Hz", 1.0e9}}),
        chainMeasurement(101, 0, "group_delay_s", 100, {{"frequency_Hz", 1.0e9}}),
    };
    std::vector<IComponentEngine *> components{&generator, &attenuator};
    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE(result.ok);
    const MetricSample *gain = findSample(result, 101, 0, "gain_dB");
    const MetricSample *delay = findSample(result, 101, 0, "group_delay_s");
    REQUIRE(gain != nullptr);
    REQUIRE(delay != nullptr);
    REQUIRE(gain->valid);
    REQUIRE(delay->valid);
    CHECK(gain->value == Catch::Approx(-6.0206).margin(0.05));
    CHECK(delay->value == Catch::Approx(tau).margin(0.02e-9));
    std::filesystem::remove(path);
}

TEST_CASE("flow cascade: receiver output power, IIP3 and P1dB reuse the receiver engines",
          "[test_flow][cascade]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator{100, graph};
    AttenuatorEngine attenuator{101, graph};
    AmplifierEngine amplifier{102, graph};
    attenuator.setAttenuation(6.0);
    amplifier.setGain_dB(20.0);
    amplifier.setNF_dB(3.0);
    amplifier.setEnableNonlinear(true);
    amplifier.setOIP3_dBm(30.0);
    amplifier.setP1dB_dBm(90.0);
    graph.addLink(generator.outputPinId(), attenuator.inputPinId());
    graph.addLink(attenuator.outputPinId(), amplifier.inputPinId());

    const nlohmann::json iip3_settings{{"frequency_Hz", 1.0e9},
                                       {"tone_spacing_Hz", 2.0e6},
                                       {"input_start_dBm", -80.0},
                                       {"input_stop_dBm", -50.0},
                                       {"input_step_dB", 2.0}};
    const nlohmann::json p1db_settings{{"frequency_Hz", 1.0e9},
                                       {"input_start_dBm", -20.0},
                                       {"input_stop_dBm", 15.0},
                                       {"input_step_dB", 0.5}};
    FlowSpec spec;
    spec.measure = {
        chainMeasurement(102, 0, "output_power_dBm", 100,
                         {{"frequency_Hz", 1.0e9}, {"input_level_dBm", -10.0}}),
        chainMeasurement(102, 0, "iip3_dBm", 100, iip3_settings),
        chainMeasurement(102, 0, "input_p1db_dBm", 100, p1db_settings),
        chainMeasurement(102, 0, "output_p1db_dBm", 100, p1db_settings),
    };
    std::vector<IComponentEngine *> components{&generator, &attenuator, &amplifier};
    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE(result.ok);

    const MetricSample *power = findSample(result, 102, 0, "output_power_dBm");
    const MetricSample *iip3 = findSample(result, 102, 0, "iip3_dBm");
    const MetricSample *input_p1db = findSample(result, 102, 0, "input_p1db_dBm");
    const MetricSample *output_p1db = findSample(result, 102, 0, "output_p1db_dBm");
    REQUIRE(power != nullptr);
    REQUIRE(iip3 != nullptr);
    REQUIRE(input_p1db != nullptr);
    REQUIRE(output_p1db != nullptr);
    REQUIRE(power->valid);
    REQUIRE(iip3->valid);
    REQUIRE(input_p1db->valid);
    REQUIRE(output_p1db->valid);
    CHECK(power->value == Catch::Approx(4.0).margin(0.05));
    CHECK(iip3->value == Catch::Approx(16.0).margin(2.0));
    const double expected_output = NonlinearModel::outputLevelForCompression_dBm(30.0, 1.0);
    CHECK(output_p1db->value == Catch::Approx(expected_output).margin(0.05));
    CHECK(input_p1db->value == Catch::Approx(expected_output - 14.0).margin(0.05));

    // Without an explicit input level the receiver engine reads the generator's sole tone.
    generator.addTone(1.0e9, -10.0);
    FlowSpec tone_spec;
    tone_spec.measure = {
        chainMeasurement(102, 0, "output_power_dBm", 100, {{"frequency_Hz", 1.0e9}})};
    const FlowResult tone_result = RunFlow(tone_spec, components, graph);
    REQUIRE(tone_result.ok);
    const MetricSample *tone_power = findSample(tone_result, 102, 0, "output_power_dBm");
    REQUIRE(tone_power != nullptr);
    REQUIRE(tone_power->valid);
    CHECK(tone_power->value == Catch::Approx(4.0).margin(0.05));
}

TEST_CASE("flow cascade: channel power, ACLR and occupied bandwidth reuse the analyzer models",
          "[test_flow][cascade]") {
    Spectrum channel_spectrum = uniformSpectrum(0.0, 60.0e6, 1.0e6, 1.0e-21);
    addTone(channel_spectrum, 20.0e6, -10.0);
    addTone(channel_spectrum, 30.0e6, -30.0);

    NodeGraphEngine graph;
    SpectrumSourceEngine source{100, graph, channel_spectrum};
    const nlohmann::json channel_settings{{"main_bandwidth_Hz", 10.0e6},
                                          {"adjacent_bandwidth_Hz", 10.0e6},
                                          {"channel_spacing_Hz", 10.0e6}};
    FlowSpec spec;
    Measurement channel{100, 0, "channel_power_dBm"};
    channel.settings = channel_settings;
    Measurement aclr{100, 0, "aclr_dBc"};
    aclr.settings = channel_settings;
    spec.measure = {channel, aclr};
    std::vector<IComponentEngine *> components{&source};
    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE(result.ok);
    const MetricSample *power = findSample(result, 100, 0, "channel_power_dBm");
    const MetricSample *aclr_sample = findSample(result, 100, 0, "aclr_dBc");
    REQUIRE(power != nullptr);
    REQUIRE(aclr_sample != nullptr);
    REQUIRE(power->valid);
    REQUIRE(aclr_sample->valid);
    CHECK(power->value == Catch::Approx(-10.0).margin(1e-3));
    CHECK(aclr_sample->value == Catch::Approx(-20.0).margin(1e-3));

    Spectrum obw_spectrum = uniformSpectrum(0.0, 60.0e6, 1.0e6, 1.0e-21);
    addTone(obw_spectrum, 20.0e6, -10.0);
    addTone(obw_spectrum, 24.0e6, -10.0);
    NodeGraphEngine obw_graph;
    SpectrumSourceEngine obw_source{101, obw_graph, obw_spectrum};
    FlowSpec obw_spec;
    Measurement obw{101, 0, "occupied_bandwidth_Hz"};
    obw.settings = {{"occupied_fraction", 0.99}};
    obw_spec.measure = {obw};
    std::vector<IComponentEngine *> obw_components{&obw_source};
    const FlowResult obw_result = RunFlow(obw_spec, obw_components, obw_graph);
    REQUIRE(obw_result.ok);
    const MetricSample *bandwidth = findSample(obw_result, 101, 0, "occupied_bandwidth_Hz");
    REQUIRE(bandwidth != nullptr);
    REQUIRE(bandwidth->valid);
    CHECK(bandwidth->value == Catch::Approx(4.0e6).margin(1.0));
}

TEST_CASE("flow cascade: harmonic and IM3 metrics reuse the analyzer models",
          "[test_flow][cascade]") {
    Spectrum spectrum = uniformSpectrum(0.0, 200.0e6, 2.0e6, 5.0e-21);
    addTone(spectrum, 50.0e6, -10.0); // fundamental
    addTone(spectrum, 70.0e6, -12.0); // second IM3 tone
    addTone(spectrum, 100.0e6, -40.0);
    addTone(spectrum, 150.0e6, -50.0);
    addTone(spectrum, 30.0e6, -60.0); // 2*f1 - f2
    addTone(spectrum, 90.0e6, -62.0); // 2*f2 - f1

    NodeGraphEngine graph;
    SpectrumSourceEngine source{100, graph, spectrum};
    FlowSpec spec;
    spec.measure = {
        Measurement{100, 0, "harmonic_2_dBc"},
        Measurement{100, 0, "harmonic_3_dBc"},
        Measurement{100, 0, "im3_dBc"},
    };
    std::vector<IComponentEngine *> components{&source};
    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE(result.ok);
    const MetricSample *second = findSample(result, 100, 0, "harmonic_2_dBc");
    const MetricSample *third = findSample(result, 100, 0, "harmonic_3_dBc");
    const MetricSample *im3 = findSample(result, 100, 0, "im3_dBc");
    REQUIRE(second != nullptr);
    REQUIRE(third != nullptr);
    REQUIRE(im3 != nullptr);
    REQUIRE(second->valid);
    REQUIRE(third->valid);
    REQUIRE(im3->valid);
    CHECK(second->value == Catch::Approx(-30.0).margin(0.05));
    CHECK(third->value == Catch::Approx(-40.0).margin(0.05));
    CHECK(im3->value == Catch::Approx(-50.0).margin(0.05));

    // Explicit tone selection reaches the same product ratio.
    FlowSpec explicit_spec;
    Measurement explicit_im3{100, 0, "im3_dBc"};
    explicit_im3.settings = {{"tone1_Hz", 50.0e6}, {"tone2_Hz", 70.0e6}, {"rbw_Hz", 2.0e6}};
    explicit_spec.measure = {explicit_im3};
    const FlowResult explicit_result = RunFlow(explicit_spec, components, graph);
    REQUIRE(explicit_result.ok);
    const MetricSample *selected = findSample(explicit_result, 100, 0, "im3_dBc");
    REQUIRE(selected != nullptr);
    REQUIRE(selected->valid);
    CHECK(selected->value == Catch::Approx(-50.0).margin(0.05));
}

TEST_CASE("flow cascade: unavailable cascade metrics report a reason and remain invalid",
          "[test_flow][cascade]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator{100, graph};
    AmplifierEngine amplifier{102, graph};
    // Deliberately unlinked: no chain path exists from Point A to Point B.
    FlowSpec spec;
    spec.measure = {chainMeasurement(102, 0, "gain_dB", 100, {{"frequency_Hz", 1.0e9}})};
    std::vector<IComponentEngine *> components{&generator, &amplifier};
    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE(result.ok);
    const MetricSample *gain = findSample(result, 102, 0, "gain_dB");
    REQUIRE(gain != nullptr);
    CHECK_FALSE(gain->valid);
    CHECK(gain->unavailable_reason.find("not measurable") != std::string::npos);

    NodeGraphEngine harmonic_graph;
    Spectrum silent = uniformSpectrum(0.0, 60.0e6, 1.0e6, 0.0);
    SpectrumSourceEngine source{100, harmonic_graph, silent};
    FlowSpec harmonic_spec;
    harmonic_spec.measure = {Measurement{100, 0, "harmonic_2_dBc"}};
    std::vector<IComponentEngine *> harmonic_components{&source};
    const FlowResult harmonic_result = RunFlow(harmonic_spec, harmonic_components, harmonic_graph);
    REQUIRE(harmonic_result.ok);
    const MetricSample *harmonic = findSample(harmonic_result, 100, 0, "harmonic_2_dBc");
    REQUIRE(harmonic != nullptr);
    CHECK_FALSE(harmonic->valid);
    CHECK(harmonic->unavailable_reason.find("fundamental") != std::string::npos);
}

TEST_CASE("flow cascade schema: source and settings round-trip and existing flows still load",
          "[test_flow][cascade][schema]") {
    const auto path = uniquePath("schema.flow.json");
    const nlohmann::json document = {
        {"version", 1},
        {"name", "cascade schema"},
        {"measure",
         nlohmann::json::array(
             {nlohmann::json{
                  {"component", 102},
                  {"port", 0},
                  {"metric", "gain_dB"},
                  {"source_component", 100},
                  {"source_port", 0},
                  {"settings", {{"frequency_Hz", 1.0e9}, {"stimulus_power_dBm", -20.0}}}},
              nlohmann::json{{"component", 100}, {"port", 0}, {"metric", "power_dBm"}}})}};
    {
        std::ofstream out(path, std::ios::trunc);
        out << document.dump(2);
    }

    const FlowLoadResult loaded = LoadFlowFile(path.string());
    REQUIRE(loaded.ok);
    REQUIRE(loaded.spec.measure.size() == 2);
    CHECK(loaded.spec.measure[0].source_component == 100);
    CHECK(loaded.spec.measure[0].source_port == 0);
    CHECK(loaded.spec.measure[0].settings["frequency_Hz"] == 1.0e9);
    CHECK(loaded.spec.measure[0].settings["stimulus_power_dBm"] == -20.0);
    CHECK(loaded.spec.measure[1].source_component == -1);

    const nlohmann::json rebuilt = buildFlowDocument(loaded.spec);
    CHECK(rebuilt["measure"][0]["source_component"] == 100);
    CHECK(rebuilt["measure"][0]["source_port"] == 0);
    CHECK(rebuilt["measure"][0]["settings"]["frequency_Hz"] == 1.0e9);
    CHECK_FALSE(rebuilt["measure"][1].contains("source_component"));
    CHECK_FALSE(rebuilt["measure"][1].contains("settings"));
    std::filesystem::remove(path);

    // Existing flow fixtures (no source or settings) stay loadable.
    const std::string fixture_root = std::string(PROJECT_SOURCE_DIR) + "/tests/flows/";
    CHECK(LoadFlowFile(fixture_root + "amp_power_sweep.flow.json").ok);
    CHECK(LoadFlowFile(fixture_root + "gen_atten_power.flow.json").ok);
}

TEST_CASE("flow cascade schema: invalid source and settings measurements are refused",
          "[test_flow][cascade][schema]") {
    auto loaded_error = [](const nlohmann::json &measurement) {
        const auto path = uniquePath("invalid.flow.json");
        std::ofstream out(path, std::ios::trunc);
        out << nlohmann::json{{"version", 1}, {"measure", nlohmann::json::array({measurement})}}
                   .dump(2);
        out.close();
        const FlowLoadResult loaded = LoadFlowFile(path.string());
        std::filesystem::remove(path);
        return loaded;
    };

    FlowLoadResult missing_source = loaded_error({{"component", 102},
                                                  {"port", 0},
                                                  {"metric", "gain_dB"},
                                                  {"settings", {{"frequency_Hz", 1e9}}}});
    REQUIRE_FALSE(missing_source.ok);
    CHECK(missing_source.error.code == FlowErrorCode::InvalidMeasurement);
    CHECK(missing_source.error.message.find("source_component") != std::string::npos);

    FlowLoadResult unknown_setting =
        loaded_error({{"component", 102},
                      {"port", 0},
                      {"metric", "gain_dB"},
                      {"source_component", 100},
                      {"settings", {{"frequency_Hz", 1e9}, {"bogus", 1.0}}}});
    REQUIRE_FALSE(unknown_setting.ok);
    CHECK(unknown_setting.error.code == FlowErrorCode::InvalidMeasurement);
    CHECK(unknown_setting.error.message.find("bogus") != std::string::npos);

    FlowLoadResult bad_settings_type = loaded_error(
        {{"component", 100}, {"port", 0}, {"metric", "channel_power_dBm"}, {"settings", 5}});
    REQUIRE_FALSE(bad_settings_type.ok);
    CHECK(bad_settings_type.error.code == FlowErrorCode::BadFieldType);

    FlowLoadResult source_without_component = loaded_error(
        {{"component", 100}, {"port", 0}, {"metric", "channel_power_dBm"}, {"source_port", 0}});
    REQUIRE_FALSE(source_without_component.ok);
    CHECK(source_without_component.error.code == FlowErrorCode::InvalidMeasurement);

    FlowLoadResult source_on_port_metric = loaded_error({{"component", 100},
                                                         {"port", 0},
                                                         {"metric", "channel_power_dBm"},
                                                         {"source_component", 101},
                                                         {"settings",
                                                          {{"main_bandwidth_Hz", 10e6},
                                                           {"adjacent_bandwidth_Hz", 10e6},
                                                           {"channel_spacing_Hz", 10e6}}}});
    REQUIRE_FALSE(source_on_port_metric.ok);
    CHECK(source_on_port_metric.error.code == FlowErrorCode::InvalidMeasurement);

    FlowLoadResult band_on_gain = loaded_error({{"component", 102},
                                                {"port", 0},
                                                {"metric", "gain_dB"},
                                                {"source_component", 100},
                                                {"band_start_Hz", 1e9},
                                                {"band_stop_Hz", 2e9},
                                                {"settings", {{"frequency_Hz", 1e9}}}});
    REQUIRE_FALSE(band_on_gain.ok);
    CHECK(band_on_gain.error.code == FlowErrorCode::InvalidBand);

    FlowLoadResult missing_channel_settings =
        loaded_error({{"component", 100}, {"port", 0}, {"metric", "channel_power_dBm"}});
    REQUIRE_FALSE(missing_channel_settings.ok);
    CHECK(missing_channel_settings.error.code == FlowErrorCode::InvalidMeasurement);

    NodeGraphEngine graph;
    SignalGeneratorEngine generator{100, graph};
    AttenuatorEngine attenuator{101, graph};
    AmplifierEngine amplifier{102, graph};
    graph.addLink(generator.outputPinId(), attenuator.inputPinId());
    graph.addLink(attenuator.outputPinId(), amplifier.inputPinId());
    std::vector<IComponentEngine *> components{&generator, &attenuator, &amplifier};

    FlowSpec unknown_source;
    unknown_source.measure = {chainMeasurement(102, 0, "gain_dB", 999, {{"frequency_Hz", 1e9}})};
    const std::vector<FlowError> source_issues = ValidateFlow(unknown_source, components);
    REQUIRE_FALSE(source_issues.empty());
    CHECK(source_issues.front().code == FlowErrorCode::ComponentNotFound);

    FlowSpec source_port_range;
    source_port_range.measure = {chainMeasurement(102, 0, "gain_dB", 100, {{"frequency_Hz", 1e9}})};
    source_port_range.measure[0].source_port = 3;
    const std::vector<FlowError> port_issues = ValidateFlow(source_port_range, components);
    REQUIRE_FALSE(port_issues.empty());
    CHECK(port_issues.front().code == FlowErrorCode::PortOutOfRange);

    FlowSpec same_component;
    same_component.measure = {chainMeasurement(100, 0, "gain_dB", 100, {{"frequency_Hz", 1e9}})};
    const std::vector<FlowError> same_issues = ValidateFlow(same_component, components);
    REQUIRE_FALSE(same_issues.empty());
    CHECK(same_issues.front().code == FlowErrorCode::InvalidMeasurement);

    FlowSpec bad_iip3_sweep;
    bad_iip3_sweep.measure = {chainMeasurement(102, 0, "iip3_dBm", 100,
                                               {{"frequency_Hz", 1e9},
                                                {"tone_spacing_Hz", 2e6},
                                                {"input_start_dBm", -80},
                                                {"input_stop_dBm", -78},
                                                {"input_step_dB", 2}})};
    const std::vector<FlowError> sweep_issues = ValidateFlow(bad_iip3_sweep, components);
    REQUIRE_FALSE(sweep_issues.empty());
    CHECK(sweep_issues.front().code == FlowErrorCode::InvalidMeasurement);

    FlowSpec missing_frequency;
    missing_frequency.measure = {
        chainMeasurement(102, 0, "gain_dB", 100, nlohmann::json::object())};
    const std::vector<FlowError> frequency_issues = ValidateFlow(missing_frequency, components);
    REQUIRE_FALSE(frequency_issues.empty());
    CHECK(frequency_issues.front().code == FlowErrorCode::InvalidMeasurement);

    FlowSpec valid = source_port_range;
    valid.measure[0].source_port = 0;
    CHECK(ValidateFlow(valid, components).empty());

    // The run applies the same pre-flight, so an invalid measurement fails without rows.
    FlowSpec invalid_load;
    invalid_load.measure = {chainMeasurement(102, 0, "gain_dB", 100, nlohmann::json::object())};
    const FlowResult failed = RunFlow(invalid_load, components, graph);
    CHECK_FALSE(failed.ok);
    CHECK(failed.error.code == FlowErrorCode::InvalidMeasurement);
    CHECK(failed.rows.empty());
}
