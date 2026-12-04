// Project-library export of a synthesized filter: the S2P beside its JSON definition, a
// refusal to overwrite an existing part, and a rescan that finds the new part with a data
// file the Touchstone reader loads.
#include "filter_library_export.h"

#include "component_library.h"
#include "ideal_filter_engine.h"
#include "node_graph_engine.h"
#include "s_parameter_data.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

using Catch::Approx;
namespace fs = std::filesystem;

namespace {

filter_library_export::FilterLibraryExportResult
makeExport(const fs::path &root, const std::string &part = "LPF-100M",
           const std::string &manufacturer = "Acme RF") {
    filter_library_export::FilterLibraryExportRequest request;
    filter_synthesis::DesignRequest design_request;
    design_request.family = filter_synthesis::FilterFamily::Butterworth;
    design_request.order = 5;
    design_request.cutoff_Hz = 100e6;
    request.design = filter_synthesis::synthesize(design_request);
    request.part_number = part;
    request.manufacturer = manufacturer;
    request.description = "Fifth-order Butterworth lowpass";
    request.library_root = root;
    return filter_library_export::exportFilterToLibrary(request);
}

} // namespace

TEST_CASE("a synthesized filter exports as a library part and reloads", "[filter_library_export]") {
    const fs::path root = test_temp_paths::kProcessTempRoot.root() / "project-lib";
    const auto result = makeExport(root);
    REQUIRE(result.ok);
    CHECK(fs::exists(result.definition_path));
    CHECK(fs::exists(result.data_path));
    CHECK(result.data_path.extension() == ".s2p");

    SParameterData data;
    REQUIRE(data.load(result.data_path.string()));
    CHECK(data.numPorts() == 2);
    CHECK(data.freqs().size() == 601);
    CHECK(data.freqs().back() == Approx(20e9).margin(1.0));
    CHECK(std::abs(data.interpolate(100e6, 2)) == Approx(0.70795).margin(1e-3));

    std::ifstream in(result.definition_path);
    REQUIRE(in.good());
    nlohmann::json definition;
    in >> definition;
    CHECK(definition["type"] == "filter");
    CHECK(definition["part_number"] == "LPF-100M");
    CHECK(definition["manufacturer"] == "Acme RF");
    CHECK(definition["parameters"]["filter_type"] == "LPF");
    CHECK(definition["parameters"]["fc_low_Hz"].get<double>() == Approx(100e6));
    REQUIRE(definition["data_files"].size() == 1);
    CHECK(definition["data_files"][0]["type"] == "s_parameters");
    CHECK(definition["data_files"][0]["path"] == result.data_path.filename().string());

    ComponentLibrary library;
    library.scan(root.string(), DefinitionSource::Project);
    const auto filters = library.byType("filter");
    REQUIRE(filters.size() == 1);
    CHECK(filters.front()->part_number == "LPF-100M");
    CHECK(filters.front()->source == DefinitionSource::Project);
    const auto data_path = componentDataFilePath(*filters.front(), "s_parameters");
    REQUIRE(data_path.has_value());
    CHECK(fs::exists(*data_path));

    // The library applies the exported part to a real filter engine: the data file loads and
    // switches the engine into S-parameter mode, so the placed part uses the designed ladder.
    NodeGraphEngine graph;
    IdealFilterEngine engine(1, graph);
    const auto issues = library.applyDefinition(*filters.front(), engine);
    CHECK(issues.empty());
    CHECK(engine.sparamMode());
    CHECK(engine.sparamLoaded());
    CHECK(engine.sparamData().numPorts() == 2);
}

TEST_CASE("exporting the same part twice is refused without touching the files",
          "[filter_library_export]") {
    const fs::path root = test_temp_paths::kProcessTempRoot.root() / "project-lib-duplicate";
    const auto first = makeExport(root);
    REQUIRE(first.ok);
    const auto second = makeExport(root);
    CHECK_FALSE(second.ok);
    CHECK(second.error.find("already exists") != std::string::npos);
    CHECK(fs::exists(first.definition_path));
    CHECK(fs::exists(first.data_path));
}

TEST_CASE("the same part number under another manufacturer is refused", "[filter_library_export]") {
    const fs::path root =
        test_temp_paths::kProcessTempRoot.root() / "project-lib-cross-manufacturer";
    const auto first = makeExport(root, "LPF-X", "Acme RF");
    REQUIRE(first.ok);
    const auto second = makeExport(root, "LPF-X", "Other Corp");
    CHECK_FALSE(second.ok);
    CHECK(second.error.find("already exists") != std::string::npos);

    ComponentLibrary library;
    library.scan(root.string(), DefinitionSource::Project);
    const auto filters = library.byType("filter");
    CHECK(filters.size() == 1);
    CHECK(filters.front()->part_number == "LPF-X");
}

TEST_CASE("an invalid design or an empty part number is refused", "[filter_library_export]") {
    const fs::path root = test_temp_paths::kProcessTempRoot.root() / "project-lib-invalid";

    filter_library_export::FilterLibraryExportRequest request;
    request.library_root = root;
    request.part_number = "BAD";
    const auto no_design = filter_library_export::exportFilterToLibrary(request);
    CHECK_FALSE(no_design.ok);
    CHECK_FALSE(no_design.error.empty());

    request = filter_library_export::FilterLibraryExportRequest{};
    request.library_root = root;
    filter_synthesis::DesignRequest design_request;
    design_request.cutoff_Hz = 100e6;
    request.design = filter_synthesis::synthesize(design_request);
    const auto no_part = filter_library_export::exportFilterToLibrary(request);
    CHECK_FALSE(no_part.ok);
    CHECK(no_part.error.find("part number") != std::string::npos);
    CHECK_FALSE(fs::exists(root / "filters"));
}
