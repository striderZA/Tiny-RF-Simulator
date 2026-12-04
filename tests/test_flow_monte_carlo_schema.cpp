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

TEST_CASE("monte carlo schema: distribution conditions and settings load",
          "[monte_carlo][schema]") {
    const auto file = writeFlow(
        "load", baseFlow({{"component", 100},
                          {"path", "gain_dB"},
                          {"distribution", "gaussian"},
                          {"mean", 20.0},
                          {"sigma", 2.0},
                          {"min", 10.0},
                          {"max", 30.0}},
                         {{"samples", 250}, {"seed", 77}, {"sampling", "latin_hypercube"}}));
    const FlowLoadResult loaded = LoadFlowFile(file.path.string());
    REQUIRE(loaded.ok);
    REQUIRE(loaded.spec.monte_carlo.enabled);
    CHECK(loaded.spec.monte_carlo.samples == 250);
    CHECK(loaded.spec.monte_carlo.seed == 77);
    CHECK(loaded.spec.monte_carlo.sampling == MonteCarloSampling::LatinHypercube);
    REQUIRE(loaded.spec.conditions.size() == 1);
    const Condition &condition = loaded.spec.conditions[0];
    CHECK(condition.sampled());
    CHECK(condition.distribution.kind == DistributionKind::Gaussian);
    CHECK(condition.distribution.mean == Catch::Approx(20.0));
    CHECK(condition.distribution.sigma == Catch::Approx(2.0));
    CHECK(condition.distribution.has_min);
    CHECK(condition.distribution.min == Catch::Approx(10.0));
    CHECK(condition.distribution.has_max);
    CHECK(condition.distribution.max == Catch::Approx(30.0));
}

TEST_CASE("monte carlo schema: sampling and seed defaults are stable", "[monte_carlo][schema]") {
    const auto file = writeFlow("defaults", baseFlow({{"component", 100},
                                                      {"path", "gain_dB"},
                                                      {"distribution", "uniform"},
                                                      {"min", 10.0},
                                                      {"max", 30.0}},
                                                     {{"samples", 10}}));
    const FlowLoadResult loaded = LoadFlowFile(file.path.string());
    REQUIRE(loaded.ok);
    CHECK(loaded.spec.monte_carlo.seed == 0);
    CHECK(loaded.spec.monte_carlo.sampling == MonteCarloSampling::Random);
}

TEST_CASE("monte carlo schema: a condition needs exactly one of values and distribution",
          "[monte_carlo][schema]") {
    const auto neither = writeFlow(
        "neither", baseFlow({{"component", 100}, {"path", "gain_dB"}}, {{"samples", 10}}));
    CHECK_FALSE(LoadFlowFile(neither.path.string()).ok);

    const auto both = writeFlow("both", baseFlow({{"component", 100},
                                                  {"path", "gain_dB"},
                                                  {"values", nlohmann::json::array({1.0})},
                                                  {"distribution", "uniform"},
                                                  {"min", 0.0},
                                                  {"max", 1.0}},
                                                 {{"samples", 10}}));
    CHECK_FALSE(LoadFlowFile(both.path.string()).ok);
}

TEST_CASE("monte carlo schema: bad distribution shapes and settings are refused",
          "[monte_carlo][schema]") {
    const auto bad_type = writeFlow("bad_type", baseFlow({{"component", 100},
                                                          {"path", "gain_dB"},
                                                          {"distribution", "cauchy"},
                                                          {"mean", 1.0},
                                                          {"sigma", 1.0}},
                                                         {{"samples", 10}}));
    CHECK_FALSE(LoadFlowFile(bad_type.path.string()).ok);

    const auto bad_sigma = writeFlow("bad_sigma", baseFlow({{"component", 100},
                                                            {"path", "gain_dB"},
                                                            {"distribution", "gaussian"},
                                                            {"mean", 1.0},
                                                            {"sigma", 0.0}},
                                                           {{"samples", 10}}));
    CHECK_FALSE(LoadFlowFile(bad_sigma.path.string()).ok);

    const auto no_mc = writeFlow("no_mc", baseFlow({{"component", 100},
                                                    {"path", "gain_dB"},
                                                    {"distribution", "uniform"},
                                                    {"min", 0.0},
                                                    {"max", 1.0}}));
    CHECK_FALSE(LoadFlowFile(no_mc.path.string()).ok);

    const auto zero_samples = writeFlow("zero_samples", baseFlow({{"component", 100},
                                                                  {"path", "gain_dB"},
                                                                  {"distribution", "uniform"},
                                                                  {"min", 0.0},
                                                                  {"max", 1.0}},
                                                                 {{"samples", 0}}));
    CHECK_FALSE(LoadFlowFile(zero_samples.path.string()).ok);

    const auto too_many = writeFlow("too_many", baseFlow({{"component", 100},
                                                          {"path", "gain_dB"},
                                                          {"distribution", "uniform"},
                                                          {"min", 0.0},
                                                          {"max", 1.0}},
                                                         {{"samples", kMaxMonteCarloSamples + 1}}));
    CHECK_FALSE(LoadFlowFile(too_many.path.string()).ok);

    const auto bad_sampling =
        writeFlow("bad_sampling", baseFlow({{"component", 100},
                                            {"path", "gain_dB"},
                                            {"distribution", "uniform"},
                                            {"min", 0.0},
                                            {"max", 1.0}},
                                           {{"samples", 10}, {"sampling", "sobol"}}));
    CHECK_FALSE(LoadFlowFile(bad_sampling.path.string()).ok);
}
