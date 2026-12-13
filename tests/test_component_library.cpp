#include "adc_engine.h"
#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "circuit_runtime.h"
#include "combiner_engine.h"
#include "component_library.h"
#include "digital_step_attenuator_engine.h"
#include "equalizer_engine.h"
#include "graph_editor_actions.h"
#include "ideal_filter_engine.h"
#include "library_browser_widget.h"
#include "mixer_engine.h"
#include "splitter_engine.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <utility>

using Catch::Approx;

// This file is compiled into the main `tests` binary, so `catch_discover_tests`
// runs each TEST_CASE as its own process: a `static` counter alone would restart
// at 0 and a `random_device` name is only probabilistically unique. The pid tag
// plus the per-process counter is deterministic and collision-free. See
// tests/AGENTS.md.
static std::string write_temp_json(const std::string &content) {
    static int s_temp_counter = 0;
    auto path = std::filesystem::temp_directory_path() /
                ("test_component_" + test_temp_paths::processTag() + "_" +
                 std::to_string(s_temp_counter++) + ".json");
    std::ofstream ofs(path);
    ofs << content;
    ofs.close();
    return path.string();
}

TEST_CASE("ComponentLibrary loads valid amplifier JSON", "[library]") {
    std::string json = R"({
        "schema_version": 1,
        "type": "amplifier",
        "part_number": "TEST-AMP-001",
        "manufacturer": "Test Corp",
        "description": "Test amplifier",
        "parameters": {
            "gain_dB": 20.0,
            "nf_dB": 2.5,
            "oip3_dBm": 30.0,
            "p1db_dBm": 15.0
        }
    })";

    auto path = write_temp_json(json);
    ComponentLibrary lib;
    lib.loadFile(path);

    auto defs = lib.all();
    REQUIRE(defs.size() == 1);
    REQUIRE(defs[0]->type == "amplifier");
    REQUIRE(defs[0]->part_number == "TEST-AMP-001");
    REQUIRE(defs[0]->manufacturer == "Test Corp");
    REQUIRE(defs[0]->parameters["gain_dB"].get<double>() == Approx(20.0));
    REQUIRE(defs[0]->parameters["nf_dB"].get<double>() == Approx(2.5));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary scans directory recursively", "[library]") {
    const auto lib_root =
        std::filesystem::temp_directory_path() / ("test_lib_" + test_temp_paths::processTag());
    std::filesystem::create_directories(lib_root / "amplifiers/test");

    std::string json1 =
        R"({"schema_version":1,"type":"amplifier","part_number":"AMP-001","parameters":{"gain_dB":10.0}})";
    std::string json2 =
        R"({"schema_version":1,"type":"amplifier","part_number":"AMP-002","parameters":{"gain_dB":20.0}})";

    {
        std::ofstream ofs(lib_root / "amplifiers/test/amp1.json");
        ofs << json1;
    }
    {
        std::ofstream ofs(lib_root / "amplifiers/test/amp2.json");
        ofs << json2;
    }

    ComponentLibrary lib;
    lib.scan(lib_root.string());

    auto defs = lib.all();
    REQUIRE(defs.size() == 2);

    auto amps = lib.byType("amplifier");
    REQUIRE(amps.size() == 2);

    std::filesystem::remove_all(lib_root);
}

TEST_CASE("ComponentLibrary instantiates amplifier from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"amplifier","part_number":"TEST-AMP","parameters":{"gain_dB":25.0,"nf_dB":3.0,"oip3_dBm":35.0,"p1db_dBm":20.0}})";

    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();
    REQUIRE(defs.size() == 1);

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);

    auto *amp = dynamic_cast<AmplifierEngine *>(engine);
    REQUIRE(amp != nullptr);
    REQUIRE(amp->gain_dB() == Approx(25.0));
    REQUIRE(amp->nf_dB() == Approx(3.0));
    REQUIRE(amp->oip3_dBm() == Approx(35.0));
    REQUIRE(amp->p1db_dBm() == Approx(20.0));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates attenuator from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"attenuator","part_number":"TEST-ATT","parameters":{"attenuation_dB":10.0}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();
    REQUIRE(defs.size() == 1);

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *att = dynamic_cast<AttenuatorEngine *>(engine);
    REQUIRE(att != nullptr);
    REQUIRE(att->attenuation() == Approx(10.0));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates splitter from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"splitter","part_number":"TEST-SPL","parameters":{}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *spl = dynamic_cast<SplitterEngine *>(engine);
    REQUIRE(spl != nullptr);

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates filter from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"filter","part_number":"TEST-FLT","parameters":{"filter_type":"BPF","fc_low_Hz":100e6,"fc_high_Hz":200e6}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *flt = dynamic_cast<IdealFilterEngine *>(engine);
    REQUIRE(flt != nullptr);
    REQUIRE(flt->filterType() == FilterType::BPF);
    REQUIRE(flt->fcLow_Hz() == Approx(100e6));
    REQUIRE(flt->fcHigh_Hz() == Approx(200e6));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates mixer from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"mixer","part_number":"TEST-MIX","parameters":{"lo_freq_Hz":500e6,"conversion_gain_dB":-7.0,"nf_dB":8.0}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *mix = dynamic_cast<MixerEngine *>(engine);
    REQUIRE(mix != nullptr);
    REQUIRE(mix->loFreq_Hz() == Approx(500e6));
    REQUIRE(mix->conversionGain_dB() == Approx(-7.0));
    REQUIRE(mix->nf_dB() == Approx(8.0));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates equalizer from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"equalizer","part_number":"TEST-EQ","parameters":{"ref_gain_dB":0.0,"ref_freq_Hz":1e9,"slope_dB_per_decade":-12.0}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *eq = dynamic_cast<EqualizerEngine *>(engine);
    REQUIRE(eq != nullptr);
    REQUIRE(eq->refGain_dB() == Approx(0.0));
    REQUIRE(eq->refFreq_Hz() == Approx(1e9));
    REQUIRE(eq->slope_dBPerDecade() == Approx(-12.0));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates combiner from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"combiner","part_number":"TEST-COMB","parameters":{"manual_mode":true}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *comb = dynamic_cast<CombinerEngine *>(engine);
    REQUIRE(comb != nullptr);
    REQUIRE(comb->manualMode() == true);

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates adc from definition", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"adc","part_number":"TEST-ADC","parameters":{"fs_Hz":65e6,"nsd_dBm_per_Hz":-153.0}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *adc = dynamic_cast<AdcEngine *>(engine);
    REQUIRE(adc != nullptr);
    REQUIRE(adc->fs_Hz() == Approx(65e6));
    REQUIRE(adc->nsd_dBm_per_Hz() == Approx(-153.0));

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary sets part_number on graph node", "[library]") {
    std::string json =
        R"({"schema_version":1,"type":"amplifier","part_number":"ZX60-33LN+","manufacturer":"Mini-Circuits","parameters":{"gain_dB":28.0,"nf_dB":1.1}})";
    auto path = write_temp_json(json);

    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();
    REQUIRE(defs.size() == 1);
    REQUIRE(defs[0]->part_number == "ZX60-33LN+");

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    const auto &graph = runtime.graph();

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);

    // Verify part_number was set on the graph node
    bool found = false;
    for (const auto &gn : graph.nodes()) {
        if (gn.node_id == engine->graphNodeId()) {
            REQUIRE(gn.part_number == "ZX60-33LN+");
            found = true;
            break;
        }
    }
    REQUIRE(found);

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary parses data_files array from v2 JSON", "[library]") {
    std::string json = R"({
        "schema_version": 2,
        "type": "amplifier",
        "part_number": "TEST-DATA-001",
        "manufacturer": "Test Corp",
        "parameters": {
            "gain_dB": 20.0,
            "nf_dB": 1.0
        },
        "data_files": [
            {"type": "s_parameters", "path": "TEST001.s2p"}
        ]
    })";

    auto path = write_temp_json(json);
    ComponentLibrary lib;
    lib.loadFile(path);

    auto defs = lib.all();
    REQUIRE(defs.size() == 1);

    const auto &def = *defs[0];
    REQUIRE(def.schema_version == 2);
    REQUIRE(def.part_number == "TEST-DATA-001");
    REQUIRE(def.data_files.size() == 1);
    REQUIRE(def.data_files[0].type == "s_parameters");
    REQUIRE(def.data_files[0].path == "TEST001.s2p");

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary handles v1 JSON without data_files", "[library]") {
    std::string json = R"({
        "schema_version": 1,
        "type": "amplifier",
        "part_number": "V1PART",
        "parameters": {
            "gain_dB": 15.0
        }
    })";

    auto path = write_temp_json(json);
    ComponentLibrary lib;
    lib.loadFile(path);

    auto defs = lib.all();
    REQUIRE(defs.size() == 1);

    const auto &def = *defs[0];
    REQUIRE(def.schema_version == 1);
    REQUIRE(def.data_files.empty());

    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary instantiates amplifier with S-param file", "[library]") {
    // Create a temporary directory with JSON and S-param file
    std::string tmpdir = (std::filesystem::temp_directory_path() / "sparam_test").string();
    std::filesystem::create_directories(tmpdir);

    std::string sparam_path_str = tmpdir + "/amp.s2p";
    std::string json_path_str = tmpdir + "/amp_with_sparam.json";

    // Create minimal valid .s2p file
    {
        std::ofstream ofs(sparam_path_str);
        ofs << "! Test S-param file\n";
        ofs << "# GHz S MA R 50\n";
        ofs << "1.0 0.5 0.0 2.0 90.0 0.1 180.0 0.3 -45.0\n";
    }

    // Create JSON referencing the S-param file
    std::string json = R"({
        "schema_version": 2,
        "type": "amplifier",
        "part_number": "AMP_SPARAM",
        "parameters": {
            "gain_dB": 20.0,
            "nf_dB": 1.0
        },
        "data_files": [
            {"type": "s_parameters", "path": "amp.s2p"}
        ]
    })";
    {
        std::ofstream ofs(json_path_str);
        ofs << json;
    }

    ComponentLibrary lib;
    lib.loadFile(json_path_str);

    auto defs = lib.all();
    REQUIRE(defs.size() == 1);

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);

    auto *amp = dynamic_cast<AmplifierEngine *>(engine);
    REQUIRE(amp != nullptr);
    REQUIRE(amp->sparamMode() == true);
    REQUIRE(amp->sparamLoaded() == true);

    std::filesystem::remove_all(tmpdir);
}

TEST_CASE("ComponentLibrary falls back when S-param file missing", "[library]") {
    std::string tmpdir = (std::filesystem::temp_directory_path() / "fallback_test").string();
    std::filesystem::create_directories(tmpdir);

    std::string json_path_str = tmpdir + "/amp_missing_sparam.json";

    // Create JSON referencing non-existent S-param file
    std::string json = R"({
        "schema_version": 2,
        "type": "amplifier",
        "part_number": "AMP_MISSING",
        "parameters": {
            "gain_dB": 20.0,
            "nf_dB": 1.0
        },
        "data_files": [
            {"type": "s_parameters", "path": "nonexistent.s2p"}
        ]
    })";
    {
        std::ofstream ofs(json_path_str);
        ofs << json;
    }

    ComponentLibrary lib;
    lib.loadFile(json_path_str);

    auto defs = lib.all();
    REQUIRE(defs.size() == 1);

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);

    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);

    auto *amp = dynamic_cast<AmplifierEngine *>(engine);
    REQUIRE(amp != nullptr);
    REQUIRE(amp->sparamMode() == false);     // Should NOT be in S-param mode
    REQUIRE(amp->gain_dB() == Approx(20.0)); // Should use single-point params
    REQUIRE(amp->nf_dB() == Approx(1.0));

    std::filesystem::remove_all(tmpdir);
}

TEST_CASE("Built-in component library catalogue is complete and loadable", "[library][catalogue]") {
    ComponentLibrary library;
    library.scan(std::string(PROJECT_SOURCE_DIR) + "/component_data/library");
    const auto definitions = library.all();

    // The shipped starter catalogue: filters, amplifiers, attenuators,
    // splitters, combiners, mixers, equalizers, and ADCs.
    REQUIRE(definitions.size() == 62);

    std::set<std::pair<std::string, std::string>> parts;
    std::set<std::string> filter_shapes;
    int sparam_parts = 0;
    for (const ComponentDefinition *definition : definitions) {
        REQUIRE(definition != nullptr);
        INFO(definition->type << " " << definition->part_number);
        CHECK(definition->issues.empty());
        CHECK(parts.insert({definition->type, definition->part_number}).second);
        CHECK_FALSE(definition->manufacturer.empty());
        CHECK_FALSE(definition->description.empty());
        if (definition->type == "filter")
            filter_shapes.insert(definition->parameters.value("filter_type", ""));

        bool declares_sparam = false;
        for (const auto &data_file : definition->data_files) {
            if (data_file.type != "s_parameters")
                continue;
            declares_sparam = true;
            const auto path = componentDataFilePath(*definition, "s_parameters");
            REQUIRE(path.has_value());
            CHECK(std::filesystem::exists(*path));
        }

        CircuitRuntime runtime;
        GraphEditorActions actions(runtime);
        IComponentEngine *engine = library.instantiate(*definition, runtime, actions);
        REQUIRE(engine != nullptr);
        const nlohmann::json state = engine->serialize();
        if (declares_sparam) {
            ++sparam_parts;
            CHECK(state.value("sparam_mode", false));
        } else if (state.contains("sparam_mode")) {
            CHECK_FALSE(state.value("sparam_mode", true));
        }
    }

    CHECK(sparam_parts == 1); // Only AM1143 ships a redistributable Touchstone file.
    CHECK(filter_shapes == std::set<std::string>{"LPF", "HPF", "BPF", "BSF"});
    CHECK(library.byType("filter").size() == 18);
    CHECK(library.byType("amplifier").size() == 11);
    CHECK(library.byType("attenuator").size() == 6);
    CHECK(library.byType("digital_step_attenuator").size() == 2);
    CHECK(library.byType("splitter").size() == 5);
    CHECK(library.byType("combiner").size() == 4);
    CHECK(library.byType("mixer").size() == 6);
    CHECK(library.byType("equalizer").size() == 4);
    CHECK(library.byType("adc").size() == 6);
}
TEST_CASE("ComponentLibrary records the definition source at scan", "[library][source]") {
    // Valid amplifier definition written to a temp file, scanned with an
    // explicit source; a second loadFile call with no source defaults to
    // Global (the pre-existing behaviour for direct callers).
    const std::string json = R"({
        "schema_version": 1,
        "type": "amplifier",
        "part_number": "SOURCE-AMP-001",
        "manufacturer": "Source Corp",
        "parameters": {
            "gain_dB": 20.0,
            "nf_dB": 2.5,
            "oip3_dBm": 30.0,
            "p1db_dBm": 15.0
        }
    })";
    const auto path = write_temp_json(json);

    ComponentLibrary scanned;
    scanned.scan(std::filesystem::path(path).parent_path().string(), DefinitionSource::Team);
    REQUIRE(scanned.all().size() == 1);
    CHECK(scanned.all().front()->source == DefinitionSource::Team);
    CHECK(scanned.all().front()->source_path == path);

    ComponentLibrary loaded;
    loaded.loadFile(path);
    REQUIRE(loaded.all().size() == 1);
    CHECK(loaded.all().front()->source == DefinitionSource::Global);
}

TEST_CASE("ComponentLibrary marks the lower-precedence duplicate shadowed", "[library][source]") {
    // The same (type, part_number) defined in two roots: the earlier
    // (higher-precedence) scan wins and stays unmarked; the later copy is
    // flagged shadowed and both stay visible through byType().
    const auto make_json = [](const std::string &part) {
        return "{\n    \"schema_version\": 1,\n    \"type\": \"amplifier\",\n    \"part_number\": "
               "\"" +
               part +
               "\",\n    \"manufacturer\": \"Dup Corp\",\n    \"parameters\": {\n"
               "        \"gain_dB\": 20.0,\n        \"nf_dB\": 2.5,\n"
               "        \"oip3_dBm\": 30.0,\n        \"p1db_dBm\": 15.0\n    }\n}";
    };

    const auto dir_a =
        std::filesystem::temp_directory_path() / ("test_dup_a_" + test_temp_paths::processTag());
    const auto dir_b =
        std::filesystem::temp_directory_path() / ("test_dup_b_" + test_temp_paths::processTag());
    std::filesystem::create_directories(dir_a);
    std::filesystem::create_directories(dir_b);
    {
        std::ofstream a(dir_a / "dup.json");
        a << make_json("DUP-AMP-001");
        std::ofstream b(dir_b / "dup.json");
        b << make_json("DUP-AMP-001");
    }

    ComponentLibrary lib;
    lib.scan(dir_a.string(), DefinitionSource::Project);
    lib.scan(dir_b.string(), DefinitionSource::Global);

    auto defs = lib.byType("amplifier");
    REQUIRE(defs.size() == 2);
    CHECK(defs[0]->source == DefinitionSource::Project);
    CHECK(defs[0]->shadowed == false);
    CHECK(defs[1]->source == DefinitionSource::Global);
    CHECK(defs[1]->shadowed == true);

    std::filesystem::remove_all(dir_a);
    std::filesystem::remove_all(dir_b);
}

namespace library_delete_test {

struct TempRoot {
    std::filesystem::path path;
    explicit TempRoot(const std::string &name)
        : path(std::filesystem::temp_directory_path() /
               ("test_del_" + name + "_" + test_temp_paths::processTag())) {
        std::filesystem::create_directories(path);
    }
    ~TempRoot() { std::filesystem::remove_all(path); }
};

std::filesystem::path writePart(const std::filesystem::path &root, const std::string &type_dir,
                                const std::string &file, const std::string &part_number) {
    const auto dir = root / type_dir;
    std::filesystem::create_directories(dir);
    const auto path = dir / file;
    std::ofstream out(path);
    out << "{\n"
        << "  \"schema_version\": 2,\n"
        << "  \"type\": \"attenuator\",\n"
        << "  \"part_number\": \"" << part_number << "\",\n"
        << "  \"manufacturer\": \"Delete Corp\",\n"
        << "  \"parameters\": { \"attenuation_dB\": 6.0 }\n"
        << "}\n";
    return path;
}

} // namespace library_delete_test

TEST_CASE("removeEntry deletes a project part and its in-root data file", "[library][delete]") {
    using namespace library_delete_test;
    TempRoot root{"proj"};
    const auto json = writePart(root.path, "attenuator", "del-part.json", "DEL-ATT-001");
    // In-root data file declared by the JSON.
    {
        std::ofstream data(root.path / "attenuator" / "DEL-ATT-001.s2p");
        data << "# touchstone stub\n";
    }
    {
        // Rewrite the JSON with a data_files entry.
        std::ofstream out(json);
        out << "{\n"
            << "  \"schema_version\": 2,\n"
            << "  \"type\": \"attenuator\",\n"
            << "  \"part_number\": \"DEL-ATT-001\",\n"
            << "  \"manufacturer\": \"Delete Corp\",\n"
            << "  \"parameters\": { \"attenuation_dB\": 6.0 },\n"
            << "  \"data_files\": [ {\"type\": \"s_parameters\", \"path\": \"DEL-ATT-001.s2p\"} ]\n"
            << "}\n";
    }

    ComponentLibrary lib;
    lib.scan((root.path / "attenuator").string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(root.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json));
    CHECK_FALSE(std::filesystem::exists(root.path / "attenuator" / "DEL-ATT-001.s2p"));
    CHECK(lib.all().empty());
}

TEST_CASE("removeEntry refuses a definition outside the writable roots", "[library][delete]") {
    using namespace library_delete_test;
    TempRoot team{"team"};
    TempRoot project{"proj2"};
    const auto json = writePart(team.path, "attenuator", "team-part.json", "TEAM-ATT-001");

    ComponentLibrary lib;
    lib.scan((team.path / "attenuator").string(), DefinitionSource::Team);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(project.path)});
    CHECK(result.status == ComponentLibraryDeleteStatus::NotDeletable);
    CHECK_FALSE(result.message.empty());
    CHECK(std::filesystem::exists(json));
    CHECK(lib.all().size() == 1);
}

TEST_CASE("removeEntry refuses when a data file escapes the writable root", "[library][delete]") {
    using namespace library_delete_test;
    TempRoot root{"proj3"};
    TempRoot outside{"outside"};
    const auto json = writePart(root.path, "attenuator", "esc-part.json", "ESC-ATT-001");
    const auto external = writePart(outside.path, "attenuator", "shared.s2p", "OTHER");
    // Point the part's data file at the file outside the writable root (an
    // absolute path is accepted by the loader when it stays inside the JSON's
    // directory tree; here it escapes, so the delete must refuse).
    {
        std::ofstream out(json);
        out << "{\n"
            << "  \"schema_version\": 2,\n"
            << "  \"type\": \"attenuator\",\n"
            << "  \"part_number\": \"ESC-ATT-001\",\n"
            << "  \"manufacturer\": \"Delete Corp\",\n"
            << "  \"parameters\": { \"attenuation_dB\": 6.0 },\n"
            << "  \"data_files\": [ {\"type\": \"s_parameters\", \"path\": \""
            << external.generic_string() << "\"} ]\n"
            << "}\n";
    }

    ComponentLibrary lib;
    lib.scan((root.path / "attenuator").string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(root.path)});
    CHECK(result.status == ComponentLibraryDeleteStatus::NotDeletable);
    CHECK(std::filesystem::exists(json));
    CHECK(std::filesystem::exists(external));
}

TEST_CASE("removeEntry refuses a parent-traversal source path", "[library][delete]") {
    using namespace library_delete_test;
    TempRoot root{"proj4"};
    // Hand-built definition with a traversal path: never came from scan().
    ComponentDefinition def{};
    def.schema_version = 2;
    def.type = "attenuator";
    def.part_number = "TRAVERSAL-ATT";
    def.source = DefinitionSource::Project;
    def.source_path = (root.path / ".." / "escape.json").string();

    ComponentLibrary lib;
    const auto result = lib.removeEntry(def, {std::filesystem::weakly_canonical(root.path)});
    CHECK(result.status == ComponentLibraryDeleteStatus::NotDeletable);
    CHECK(lib.all().empty());
}

TEST_CASE("removeEntry keeps the entry and reports IoError when the JSON cannot be removed",
          "[library][delete]") {
    using namespace library_delete_test;
    TempRoot root{"proj5"};
    const auto json = writePart(root.path, "attenuator", "stuck.json", "STUCK-ATT-001");

    ComponentLibrary lib;
    lib.scan((root.path / "attenuator").string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);
    // Replace the JSON with a non-empty directory after loading: the
    // in-memory definition keeps the path, but fs::remove cannot delete a
    // directory that still holds a file.
    std::filesystem::remove(json);
    std::filesystem::create_directories(json / "blocking");
    {
        std::ofstream keep(json / "blocking" / "held.txt");
        keep << "x";
    }

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(root.path)});
    CHECK(result.status == ComponentLibraryDeleteStatus::IoError);
    CHECK(lib.all().size() == 1);
    CHECK(std::filesystem::exists(json));
}

TEST_CASE("winner resolves shadowed rows to the highest-precedence source", "[library][source]") {
    // The enum order BuiltIn < Global < Team < Project is the precedence
    // order, independent of the order entries were indexed in: a Project
    // copy saved (upserted) after Global and Built-in copies scanned is the
    // winner, and the row inserted last can be the winner.
    const auto make_def = [](DefinitionSource source, const char *root_name, const char *pn,
                             const char *gain) {
        ComponentDefinition def{};
        def.schema_version = 2;
        def.type = "amplifier";
        def.part_number = pn;
        def.manufacturer = "Dup Corp";
        def.source = source;
        def.source_path = std::string(root_name) + "/WIN-AMP.json";
        def.parameters = {
            {"gain_dB", std::stod(gain)}, {"nf_dB", 2.5}, {"oip3_dBm", 30.0}, {"p1db_dBm", 15.0}};
        return def;
    };

    ComponentLibrary lib;
    lib.upsert(make_def(DefinitionSource::Global, "global", "WIN-AMP", "10"));
    lib.upsert(make_def(DefinitionSource::BuiltIn, "builtin", "WIN-AMP", "20"));
    lib.upsert(make_def(DefinitionSource::Project, "project", "WIN-AMP", "30"));
    lib.upsert(make_def(DefinitionSource::Global, "global2", "WIN-AMP", "40"));

    auto defs = lib.byType("amplifier");
    REQUIRE(defs.size() == 4);
    CHECK(defs[3]->source == DefinitionSource::Global);
    CHECK(defs[3]->shadowed == true);
    // Global and Built-in lost their winner status to the Project copy; the
    // earliest same-source copy stays the winner within one source.
    const ComponentDefinition *project_copy = nullptr;
    for (const auto *def : defs)
        if (def->source == DefinitionSource::Project)
            project_copy = def;
    REQUIRE(project_copy != nullptr);
    CHECK(project_copy->shadowed == false);
    CHECK(lib.winner(*project_copy) == project_copy);
    for (const auto *def : defs) {
        if (def == project_copy)
            continue;
        CHECK(def->shadowed == true);
        CHECK(lib.winner(*def) == project_copy);
        CHECK(def->parameters.at("gain_dB") != 30.0);
    }
    CHECK(lib.winner(*project_copy)->parameters.at("gain_dB") == 30.0);
}

TEST_CASE("earliest same-source copy wins a same-source duplicate tie", "[library][source]") {
    // With no higher-precedence source present, two copies from the same
    // source shadow the later one and the earliest copy is the winner.
    const auto make_def = [](const char *root_name, const char *gain) {
        ComponentDefinition def{};
        def.schema_version = 2;
        def.type = "amplifier";
        def.part_number = "TIE-AMP";
        def.manufacturer = "Dup Corp";
        def.source = DefinitionSource::Global;
        def.source_path = std::string(root_name) + "/TIE-AMP.json";
        def.parameters = {
            {"gain_dB", std::stod(gain)}, {"nf_dB", 2.5}, {"oip3_dBm", 30.0}, {"p1db_dBm", 15.0}};
        return def;
    };

    ComponentLibrary lib;
    lib.upsert(make_def("g1", "10"));
    lib.upsert(make_def("g2", "20"));

    auto defs = lib.byType("amplifier");
    REQUIRE(defs.size() == 2);
    CHECK(defs[0]->shadowed == false);
    CHECK(defs[1]->shadowed == true);
    CHECK(lib.winner(*defs[0]) == defs[0]);
    CHECK(lib.winner(*defs[1]) == defs[0]);
    CHECK(lib.winner(*defs[0])->parameters.at("gain_dB") == 10.0);
}

TEST_CASE("libraryRowLabel uses single-letter scope markers and no description",
          "[library][label]") {
    using DefinitionSource = ::DefinitionSource;
    ComponentDefinition def{};
    def.part_number = "AM1143";
    def.description = "Low noise amplifier";
    def.source_path = "C:/lib/AM1143.json";

    SECTION("built-in carries no marker") {
        def.source = DefinitionSource::BuiltIn;
        CHECK(libraryRowLabel(def) == "AM1143###C:/lib/AM1143.json");
    }
    SECTION("project, team, and global markers") {
        def.source = DefinitionSource::Project;
        CHECK(libraryRowLabel(def) == "[P] AM1143###C:/lib/AM1143.json");
        def.source = DefinitionSource::Team;
        CHECK(libraryRowLabel(def) == "[T] AM1143###C:/lib/AM1143.json");
        def.source = DefinitionSource::Global;
        CHECK(libraryRowLabel(def) == "[G] AM1143###C:/lib/AM1143.json");
    }
    SECTION("description is never in the label") {
        def.source = DefinitionSource::Project;
        CHECK(libraryRowLabel(def).find("Low noise") == std::string::npos);
    }
    SECTION("state markers never enter the label") {
        def.source = DefinitionSource::Project;
        def.data_files.push_back({"s_parameters", "C:/lib/AM1143.s2p"});
        def.shadowed = true;
        def.issues.push_back({"gain_dB", "out of range"});
        CHECK(libraryRowLabel(def) == "[P] AM1143###C:/lib/AM1143.json");
        CHECK(libraryRowLabel(def).find("[DUP]") == std::string::npos);
        CHECK(libraryRowLabel(def).find("[DATA]") == std::string::npos);
        CHECK(libraryRowLabel(def).find("[!]") == std::string::npos);
    }
}

namespace {

// Minimal 2-port Touchstone file, enough for the engine to load a per-state response.
void writeTwoPortTouchstone(const std::filesystem::path &path) {
    std::ofstream ofs(path);
    ofs << "# GHz S MA R 50\n1.0 0.5 0.0 2.0 90.0 0.1 180.0 0.3 -45.0\n";
}

// Scratch directory per test process, removed on scope exit.
struct StateTempDir {
    std::filesystem::path path;
    StateTempDir()
        : path(std::filesystem::temp_directory_path() /
               ("dsa_states_" + test_temp_paths::processTag())) {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~StateTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Writes a digital step attenuator library JSON whose sparam_states entries are `states`.
std::filesystem::path writeDsaDefinition(const std::filesystem::path &dir,
                                         const nlohmann::json &states) {
    const auto json_path = dir / "ZX76.json";
    nlohmann::json j = {
        {"schema_version", 2},
        {"type", "digital_step_attenuator"},
        {"part_number", "ZX76"},
        {"parameters",
         {{"bit_depth", 6}, {"step_dB", 0.5}, {"ref_loss_dB", 1.4}, {"sparam_states", states}}}};
    std::ofstream ofs(json_path);
    ofs << j.dump(2);
    return json_path;
}

} // namespace

TEST_CASE("Digital step attenuator part places and loads its per-state files beside its JSON",
          "[library][digital_step_attenuator]") {
    StateTempDir dir;
    const auto lib_dir = dir.path / "dsa";
    std::filesystem::create_directories(lib_dir);
    writeTwoPortTouchstone(lib_dir / "ZX76_0.s2p");
    writeTwoPortTouchstone(lib_dir / "ZX76_5.s2p");
    const auto json_path =
        writeDsaDefinition(lib_dir, {{{"code", 0}, {"sparam_filepath", "ZX76_0.s2p"}},
                                     {{"code", 5}, {"sparam_filepath", "ZX76_5.s2p"}}});

    ComponentLibrary lib;
    lib.loadFile(json_path.string());
    REQUIRE(lib.all().size() == 1);

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    auto *engine = dynamic_cast<DigitalStepAttenuatorEngine *>(
        lib.instantiate(*lib.all().front(), runtime, actions));
    REQUIRE(engine != nullptr);

    // Both mapped states resolve to their files beside the JSON, in the declared order.
    const auto files = engine->sparamStateFiles();
    REQUIRE(files.size() == 2);
    CHECK(files[0].first == 0);
    CHECK(std::filesystem::equivalent(files[0].second, lib_dir / "ZX76_0.s2p"));
    CHECK(files[1].first == 5);
    CHECK(std::filesystem::equivalent(files[1].second, lib_dir / "ZX76_5.s2p"));
    CHECK(engine->sparamStateStatus() == SparamStateStatus::Active);
}

TEST_CASE(
    "Digital step attenuator state file outside the library folder is reported and fails closed",
    "[library][digital_step_attenuator]") {
    StateTempDir dir;
    const auto lib_dir = dir.path / "dsa";
    std::filesystem::create_directories(lib_dir);
    writeTwoPortTouchstone(dir.path / "outside.s2p");
    writeTwoPortTouchstone(lib_dir / "ZX76_0.s2p");
    const auto json_path =
        writeDsaDefinition(lib_dir, {{{"code", 0}, {"sparam_filepath", "ZX76_0.s2p"}},
                                     {{"code", 1}, {"sparam_filepath", "../outside.s2p"}}});

    ComponentLibrary lib;
    lib.loadFile(json_path.string());
    REQUIRE(lib.all().size() == 1);
    const auto &def = *lib.all().front();

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    auto *engine =
        dynamic_cast<DigitalStepAttenuatorEngine *>(lib.instantiate(def, runtime, actions));
    REQUIRE(engine != nullptr);

    // The escaping file is never loaded, and applyDefinition names it in a sentence.
    const auto sentences = lib.applyDefinition(def, *engine);
    const bool reported = std::any_of(sentences.begin(), sentences.end(), [](const std::string &s) {
        return s.find("outside the library folder") != std::string::npos;
    });
    CHECK(reported);
    for (const auto &[code, path] : engine->sparamStateFiles())
        if (code == 1)
            CHECK(path.empty());

    // Code 1 is mapped but failed, so it fails closed instead of using ideal or code 0's file.
    engine->setCode(1);
    CHECK(engine->sparamStateStatus() == SparamStateStatus::Failed);
    CHECK_FALSE(engine->sparamStateErrors().empty());
}

TEST_CASE("removeEntry keeps a digital step attenuator's per-state files",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(project_dir / "ZX76_0.s2p");
    writeTwoPortTouchstone(project_dir / "ZX76_5.s2p");
    const auto json_path =
        writeDsaDefinition(project_dir, {{{"code", 0}, {"sparam_filepath", "ZX76_0.s2p"}},
                                         {{"code", 5}, {"sparam_filepath", "ZX76_5.s2p"}}});

    ComponentLibrary lib;
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_path));
    CHECK(std::filesystem::exists(project_dir / "ZX76_0.s2p"));
    CHECK(std::filesystem::exists(project_dir / "ZX76_5.s2p"));
}

TEST_CASE("removeEntry keeps a per-state file the part also lists in data_files",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(project_dir / "ZX76_0.s2p");
    const auto json_path = project_dir / "ZX76.json";
    std::ofstream(json_path) << R"({"schema_version":2,"type":"digital_step_attenuator",)"
                                R"("part_number":"ZX76","parameters":{"bit_depth":6,)"
                                R"("step_dB":0.5,"ref_loss_dB":1.4,"sparam_states":)"
                                R"([{"code":0,"sparam_filepath":"ZX76_0.s2p"}]},)"
                                R"("data_files":[{"type":"s_parameters","path":"ZX76_0.s2p"}]})";

    ComponentLibrary lib;
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_path));
    CHECK(std::filesystem::exists(project_dir / "ZX76_0.s2p"));
}

TEST_CASE("removeEntry never deletes a JSON a state mapping names, even when unindexed",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(project_dir / "ZX76_0.s2p");
    const auto victim = project_dir / "Victim.json";
    std::ofstream(victim)
        << R"({"schema_version":1,"type":"amplifier","part_number":"VICTIM",)"
        << R"("parameters":{"gain_dB":10.0,"nf_dB":3.0,"oip3_dBm":30.0,"p1db_dBm":15.0}})";
    const auto json_path =
        writeDsaDefinition(project_dir, {{{"code", 0}, {"sparam_filepath", "ZX76_0.s2p"}},
                                         {{"code", 1}, {"sparam_filepath", "Victim.json"}}});

    ComponentLibrary lib;
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_path));
    CHECK(std::filesystem::exists(project_dir / "ZX76_0.s2p"));
    CHECK(std::filesystem::exists(victim));
}

TEST_CASE("removeEntry keeps an indexed JSON that a state mapping names",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    const auto victim = project_dir / "Victim.json";
    std::ofstream(victim)
        << R"({"schema_version":1,"type":"amplifier","part_number":"VICTIM",)"
        << R"("parameters":{"gain_dB":10.0,"nf_dB":3.0,"oip3_dBm":30.0,"p1db_dBm":15.0}})";
    const auto json_path =
        writeDsaDefinition(project_dir, {{{"code", 0}, {"sparam_filepath", "Victim.json"}}});

    ComponentLibrary lib;
    lib.loadFile(victim.string(), DefinitionSource::Project);
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 2);
    const ComponentDefinition *dsa = nullptr;
    for (const auto *def : lib.all())
        if (def->type == "digital_step_attenuator")
            dsa = def;
    REQUIRE(dsa != nullptr);

    const auto result = lib.removeEntry(*dsa, {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_path));
    CHECK(std::filesystem::exists(victim));
}

TEST_CASE("digital step attenuator state codes are bounded by the configured bit depth",
          "[library][validate][digital_step_attenuator]") {
    const ComponentLibrary lib;
    const auto validateCode = [&lib](int bit_depth, int code) {
        const nlohmann::json params = {
            {"bit_depth", bit_depth},
            {"step_dB", 0.5},
            {"ref_loss_dB", 1.4},
            {"sparam_states",
             nlohmann::json::array({{{"code", code}, {"sparam_filepath", "a.s2p"}}})}};
        return lib.validate("digital_step_attenuator", params);
    };
    CHECK(validateCode(6, 63).empty());
    CHECK_FALSE(validateCode(6, 64).empty());
    CHECK(validateCode(1, 1).empty());
    CHECK_FALSE(validateCode(1, 2).empty());
    CHECK(validateCode(16, 65535).empty());
}

TEST_CASE("removeEntry refuses when a per-state file escapes the part's folder",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(dir.path / "outside.s2p");
    const auto json_path =
        writeDsaDefinition(project_dir, {{{"code", 1}, {"sparam_filepath", "../outside.s2p"}}});

    ComponentLibrary lib;
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 1);

    const auto result =
        lib.removeEntry(*lib.all().front(), {std::filesystem::weakly_canonical(dir.path)});
    CHECK(result.status == ComponentLibraryDeleteStatus::NotDeletable);
    CHECK(std::filesystem::exists(dir.path / "outside.s2p"));
    CHECK(std::filesystem::exists(json_path));
}

TEST_CASE("removeEntry keeps a per-state file another part still maps",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(project_dir / "ZX76_0.s2p");
    writeTwoPortTouchstone(project_dir / "ZX76_5.s2p");
    const auto json_path =
        writeDsaDefinition(project_dir, {{{"code", 0}, {"sparam_filepath", "ZX76_0.s2p"}},
                                         {{"code", 5}, {"sparam_filepath", "ZX76_5.s2p"}}});
    const auto other_path = project_dir / "ZX76B.json";
    std::ofstream(other_path) << R"({"schema_version":2,"type":"digital_step_attenuator",)"
                                 R"("part_number":"ZX76B","parameters":{"bit_depth":6,)"
                                 R"("step_dB":0.5,"ref_loss_dB":1.4,"sparam_states":)"
                                 R"([{"code":0,"sparam_filepath":"ZX76_0.s2p"}]}})";

    ComponentLibrary lib;
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    lib.loadFile(other_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 2);

    const auto defs = lib.all();
    const auto found = std::find_if(defs.begin(), defs.end(), [](const ComponentDefinition *d) {
        return d->part_number == "ZX76";
    });
    REQUIRE(found != defs.end());
    const auto result = lib.removeEntry(**found, {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_path));
    CHECK(std::filesystem::exists(project_dir / "ZX76_0.s2p"));
    CHECK(std::filesystem::exists(project_dir / "ZX76_5.s2p"));
    CHECK(std::filesystem::exists(other_path));
}

TEST_CASE("removeEntry keeps a data file another part references in data_files",
          "[library][delete]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(project_dir / "SHARED.s2p");
    const auto json_a = project_dir / "a.json";
    const auto json_b = project_dir / "b.json";
    std::ofstream(json_a) << R"({"schema_version":2,"type":"attenuator","part_number":"SHR-A",)"
                             R"("parameters":{"attenuation_dB":6.0},)"
                             R"("data_files":[{"type":"s_parameters","path":"SHARED.s2p"}]})";
    std::ofstream(json_b) << R"({"schema_version":2,"type":"attenuator","part_number":"SHR-B",)"
                             R"("parameters":{"attenuation_dB":6.0},)"
                             R"("data_files":[{"type":"s_parameters","path":"SHARED.s2p"}]})";

    ComponentLibrary lib;
    lib.loadFile(json_a.string(), DefinitionSource::Project);
    lib.loadFile(json_b.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 2);

    const auto defs = lib.all();
    const auto found = std::find_if(defs.begin(), defs.end(), [](const ComponentDefinition *d) {
        return d->part_number == "SHR-A";
    });
    REQUIRE(found != defs.end());
    const auto result = lib.removeEntry(**found, {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_a));
    CHECK(std::filesystem::exists(project_dir / "SHARED.s2p"));
    CHECK(std::filesystem::exists(json_b));
}

TEST_CASE("removeEntry keeps a per-state file another part names as a scalar parameter",
          "[library][delete][digital_step_attenuator]") {
    StateTempDir dir;
    const auto project_dir = dir.path / "project";
    std::filesystem::create_directories(project_dir);
    writeTwoPortTouchstone(project_dir / "ZX76_0.s2p");
    const auto json_path =
        writeDsaDefinition(project_dir, {{{"code", 0}, {"sparam_filepath", "ZX76_0.s2p"}}});
    const auto other_path = project_dir / "ZX76S.json";
    std::ofstream(other_path) << R"({"schema_version":2,"type":"digital_step_attenuator",)"
                                 R"("part_number":"ZX76S","parameters":{"bit_depth":6,)"
                                 R"("step_dB":0.5,"ref_loss_dB":1.4,)"
                                 R"("sparam_filepath":"ZX76_0.s2p"}})";

    ComponentLibrary lib;
    lib.loadFile(json_path.string(), DefinitionSource::Project);
    lib.loadFile(other_path.string(), DefinitionSource::Project);
    REQUIRE(lib.all().size() == 2);

    const auto defs = lib.all();
    const auto found = std::find_if(defs.begin(), defs.end(), [](const ComponentDefinition *d) {
        return d->part_number == "ZX76";
    });
    REQUIRE(found != defs.end());
    const auto result = lib.removeEntry(**found, {std::filesystem::weakly_canonical(dir.path)});
    REQUIRE(result.status == ComponentLibraryDeleteStatus::Deleted);
    CHECK_FALSE(std::filesystem::exists(json_path));
    CHECK(std::filesystem::exists(project_dir / "ZX76_0.s2p"));
    CHECK(std::filesystem::exists(other_path));
}
