#include "component_interface.h"
#include "flow_author.h"
#include "flow_monte_carlo.h"
#include "flow_runner.h"
#include "node_graph_engine.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct ScopedFlowFile {
    fs::path path;
    ~ScopedFlowFile() {
        std::error_code error;
        fs::remove(path, error);
    }
};

ScopedFlowFile writeFlow(const std::string &tag, const nlohmann::json &document) {
    ScopedFlowFile file{fs::temp_directory_path() /
                        ("rfsim_mc_schema_" + tag + "_" + test_temp_paths::processTag() + ".json")};
    std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << document.dump(2);
    return file;
}

nlohmann::json baseFlow(const nlohmann::json &condition,
                        const nlohmann::json &monte_carlo = nlohmann::json()) {
    nlohmann::json flow = {
        {"version", 1},
        {"conditions", nlohmann::json::array({condition})},
        {"measure", nlohmann::json::array({nlohmann::json{
                        {"component", 101}, {"port", 0}, {"metric", "power_dBm"}}})}};
    if (!monte_carlo.is_null())
        flow["monte_carlo"] = monte_carlo;
    return flow;
}

class FakeEngine final : public IComponentEngine {
  public:
    FakeEngine(int id, NodeGraphEngine &graph) : m_id(id), m_graph(&graph) {
        m_graph_node_id = graph.addNode("Fake", &m_node, 0, 1);
        m_node.outputs.resize(1);
    }
    int id() const override { return m_id; }
    int graphNodeId() const override { return m_graph_node_id; }
    int outputPinId() const override { return m_graph->outputPinId(m_graph_node_id); }
    std::string hoverSummary() const override { return "Fake"; }
    SignalNode &node() override { return m_node; }
    const SignalNode &node() const override { return m_node; }
    void update(double) override {}
    std::string_view type_name() const override { return "fake"; }
    nlohmann::json serialize() const override { return {{"gain_dB", 20.0}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        gain = snapshot.at("gain_dB").get<double>();
    }
    double gain = 20.0;

  private:
    int m_id;
    int m_graph_node_id = -1;
    SignalNode m_node;
    NodeGraphEngine *m_graph = nullptr;
};

} // namespace

TEST_CASE("monte carlo schema: authoring writes a document that loads back",
          "[monte_carlo][schema]") {
    FlowSpec spec;
    spec.name = "mc round trip";
    spec.monte_carlo = {true, 32, 12345, MonteCarloSampling::LatinHypercube};
    Condition condition;
    condition.component = 100;
    condition.path = "gain_dB";
    condition.distribution.kind = DistributionKind::LogNormal;
    condition.distribution.mean = 3.0;
    condition.distribution.sigma = 0.1;
    condition.distribution.has_min = true;
    condition.distribution.min = 10.0;
    spec.conditions.push_back(condition);
    spec.measure.push_back(Measurement{101, 0, "power_dBm"});

    const auto file = writeFlow("round_trip", buildFlowDocument(spec));
    const FlowLoadResult loaded = LoadFlowFile(file.path.string());
    REQUIRE(loaded.ok);
    REQUIRE(loaded.spec.conditions.size() == 1);
    CHECK(loaded.spec.monte_carlo.samples == 32);
    CHECK(loaded.spec.monte_carlo.seed == 12345);
    CHECK(loaded.spec.monte_carlo.sampling == MonteCarloSampling::LatinHypercube);
    CHECK(loaded.spec.conditions[0].distribution.kind == DistributionKind::LogNormal);
    CHECK(loaded.spec.conditions[0].distribution.has_min);
}

TEST_CASE("monte carlo schema: ValidateFlow resolves a sampled path", "[monte_carlo][schema]") {
    NodeGraphEngine graph;
    FakeEngine engine(100, graph);
    std::vector<IComponentEngine *> components{&engine};

    FlowSpec spec;
    spec.monte_carlo = {true, 10, 1, MonteCarloSampling::Random};
    Condition condition;
    condition.component = 100;
    condition.path = "gain_dB";
    condition.distribution.kind = DistributionKind::Gaussian;
    condition.distribution.mean = 20.0;
    condition.distribution.sigma = 1.0;
    spec.conditions.push_back(condition);
    spec.measure.push_back(Measurement{100, 0, "power_dBm"});
    CHECK(ValidateFlow(spec, components).empty());

    spec.conditions[0].path = "not_a_key";
    CHECK_FALSE(ValidateFlow(spec, components).empty());

    spec.conditions[0].path = "gain_dB";
    spec.monte_carlo.enabled = false;
    spec.monte_carlo.samples = 0;
    CHECK_FALSE(ValidateFlow(spec, components).empty());

    // The pre-flight also refuses the flow-level shapes, so an in-memory spec
    // cannot preview as runnable and then fail when the rows are built.
    spec.monte_carlo = {true, 10, 1, MonteCarloSampling::Random};
    spec.conditions[0].values = {1.0};
    CHECK_FALSE(ValidateFlow(spec, components).empty());

    spec.conditions[0].values.clear();
    spec.monte_carlo.samples = 0;
    CHECK_FALSE(ValidateFlow(spec, components).empty());
}
