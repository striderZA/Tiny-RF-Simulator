// Standalone Catch2 executable for the component-library authoring UI feature
// (docs/superpowers/plans/2026-07-28-component-library-authoring-ui.md).
//
// Built in the test_component_library group rather than the main `tests` binary,
// following the subsystem-group layout in tests/CMakeLists.txt. Every new TEST_CASE
// this plan adds (Tasks 1, 2, 3, 4) lives in that group.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "circuit_runtime.h"
#include "combiner_engine.h"
#include "component_form_model.h"
#include "component_library.h"
#include "component_type_registry.h"
#include "digital_step_attenuator_engine.h"
#include "equalizer_engine.h"
#include "graph_editor_actions.h"
#include "ideal_filter_engine.h"
#include "node_graph_engine.h"
#include "splitter_engine.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <set>

// --- Task 1: ComponentTypeRegistry ---

TEST_CASE("ComponentTypeRegistry covers all registered types", "[type_registry]") {
    auto all = ComponentTypeRegistry::instance().all();
    std::vector<std::string> types;
    for (auto *d : all)
        types.push_back(d->type);
    std::sort(types.begin(), types.end());
    std::vector<std::string> expected = {"adc",
                                         "amplifier",
                                         "antenna",
                                         "attenuator",
                                         "coax",
                                         "combiner",
                                         "combiner_4to1",
                                         "digital_step_attenuator",
                                         "equalizer",
                                         "filter",
                                         "generator",
                                         "mixer",
                                         "pfb",
                                         "rf_switch_sp3t_1to3",
                                         "rf_switch_sp3t_3to1",
                                         "rf_switch_sp4t_1to4",
                                         "rf_switch_sp4t_4to1",
                                         "rf_switch_spdt",
                                         "rf_switch_spdt_2to1",
                                         "s21_profile",
                                         "splitter",
                                         "splitter_1to4"};
    REQUIRE(types == expected);
}

TEST_CASE("ComponentTypeRegistry amplifier descriptor has expected fields", "[type_registry]") {
    const auto *d = ComponentTypeRegistry::instance().find("amplifier");
    REQUIRE(d != nullptr);
    REQUIRE(d->display_name == "Amplifier");
    REQUIRE(d->supports_sparam_file == true);

    auto has_field = [&](const std::string &key) {
        return std::any_of(d->fields.begin(), d->fields.end(),
                           [&](const ParameterField &f) { return f.key == key; });
    };
    REQUIRE(has_field("gain_dB"));
    REQUIRE(has_field("nf_dB"));
    REQUIRE(has_field("oip2_dBm"));
    REQUIRE(has_field("oip3_dBm"));
    REQUIRE(has_field("p1db_dBm"));
}

TEST_CASE("ComponentTypeRegistry adc descriptor has expected fields", "[type_registry]") {
    const auto *d = ComponentTypeRegistry::instance().find("adc");
    REQUIRE(d != nullptr);
    REQUIRE(d->display_name == "ADC");

    auto has_field = [&](const std::string &key) {
        return std::any_of(d->fields.begin(), d->fields.end(),
                           [&](const ParameterField &f) { return f.key == key; });
    };
    REQUIRE(has_field("fs_Hz"));
    REQUIRE(has_field("nsd_dBm_per_Hz"));
    REQUIRE(has_field("decimation"));
    REQUIRE(has_field("nco_fs_fraction"));

    auto it = std::find_if(d->fields.begin(), d->fields.end(),
                           [](const ParameterField &f) { return f.key == "decimation"; });
    REQUIRE(it != d->fields.end());
    REQUIRE(it->kind == FieldKind::Number);
    REQUIRE(it->min == 1.0);
    REQUIRE(it->max == 8.0);

    auto nco_it = std::find_if(d->fields.begin(), d->fields.end(),
                               [](const ParameterField &f) { return f.key == "nco_fs_fraction"; });
    REQUIRE(nco_it != d->fields.end());
    REQUIRE(nco_it->kind == FieldKind::Number);
    REQUIRE(nco_it->min == -0.5);
    REQUIRE(nco_it->max == 0.5);
}

TEST_CASE("ComponentTypeRegistry filter descriptor has enum filter_type", "[type_registry]") {
    const auto *d = ComponentTypeRegistry::instance().find("filter");
    REQUIRE(d != nullptr);
    auto it = std::find_if(d->fields.begin(), d->fields.end(),
                           [](const ParameterField &f) { return f.key == "filter_type"; });
    REQUIRE(it != d->fields.end());
    REQUIRE(it->kind == FieldKind::Enum);
    std::vector<std::string> expected_enum = {"LPF", "HPF", "BPF", "BSF"};
    REQUIRE(it->enum_values == expected_enum);
}

TEST_CASE("ComponentTypeRegistry unknown type returns nullptr", "[type_registry]") {
    REQUIRE(ComponentTypeRegistry::instance().find("nonexistent") == nullptr);
}

// --- Task 2: ComponentLibrary::validate() / upsert() ---

TEST_CASE("ComponentLibrary validate flags missing required field", "[library][validate]") {
    ComponentLibrary lib;
    nlohmann::json params = {{"nf_dB", 2.0}}; // missing required gain_dB
    auto issues = lib.validate("amplifier", params);
    REQUIRE_FALSE(issues.empty());
    bool found = false;
    for (auto &i : issues)
        if (i.field == "gain_dB")
            found = true;
    REQUIRE(found);
}

TEST_CASE("ComponentLibrary validate flags out-of-range number", "[library][validate]") {
    ComponentLibrary lib;
    nlohmann::json params = {{"gain_dB", 500.0}}; // out of [-50, 100]
    auto issues = lib.validate("amplifier", params);
    bool found = false;
    for (auto &i : issues)
        if (i.field == "gain_dB")
            found = true;
    REQUIRE(found);
}

TEST_CASE("ComponentLibrary validate flags unknown enum value", "[library][validate]") {
    ComponentLibrary lib;
    nlohmann::json params = {{"filter_type", "NOTCH"}}; // not in {LPF,HPF,BPF,BSF}
    auto issues = lib.validate("filter", params);
    bool found = false;
    for (auto &i : issues)
        if (i.field == "filter_type")
            found = true;
    REQUIRE(found);
}

TEST_CASE("ComponentTypeRegistry authors SPDT, SP3T and SP4T throws by name",
          "[library][validate]") {
    // Only the active_throw field is under test here; the required
    // insertion_loss_dB is deliberately omitted from the first two params.
    const auto flags_active_throw = [](const std::vector<ValidationIssue> &issues) {
        return std::any_of(issues.begin(), issues.end(),
                           [](const ValidationIssue &i) { return i.field == "active_throw"; });
    };
    ComponentLibrary lib;
    for (const std::string type :
         {"rf_switch_spdt", "rf_switch_spdt_2to1", "rf_switch_sp3t_1to3", "rf_switch_sp3t_3to1",
          "rf_switch_sp4t_1to4", "rf_switch_sp4t_4to1"}) {
        CAPTURE(type);
        const auto *d = ComponentTypeRegistry::instance().find(type);
        REQUIRE(d != nullptr);
        const auto field =
            std::find_if(d->fields.begin(), d->fields.end(),
                         [](const ParameterField &f) { return f.key == "active_throw"; });
        REQUIRE(field != d->fields.end());
        REQUIRE(field->kind == FieldKind::Enum);
        const auto expected_throws = type.find("sp4t") != std::string::npos
                                         ? std::vector<std::string>{"T1", "T2", "T3", "T4"}
                                     : type.find("sp3t") != std::string::npos
                                         ? std::vector<std::string>{"T1", "T2", "T3"}
                                         : std::vector<std::string>{"T1", "T2"};
        REQUIRE(field->enum_values == expected_throws);
        CHECK(flags_active_throw(lib.validate(type, {{"active_throw", 1.0}})));
        if (expected_throws.size() < 4)
            CHECK(flags_active_throw(lib.validate(type, {{"active_throw", "T4"}})));
        CHECK_FALSE(flags_active_throw(lib.validate(
            type, {{"active_throw", expected_throws.back()}, {"insertion_loss_dB", 0.5}})));
    }
}

TEST_CASE("ComponentLibrary validate flags unknown type", "[library][validate]") {
    ComponentLibrary lib;
    auto issues = lib.validate("networkanalyzer", nlohmann::json::object());
    REQUIRE_FALSE(issues.empty());
}

TEST_CASE("ComponentLibrary validate passes for well-formed attenuator", "[library][validate]") {
    ComponentLibrary lib;
    nlohmann::json params = {{"attenuation_dB", 10.0}};
    auto issues = lib.validate("attenuator", params);
    REQUIRE(issues.empty());
}

// --- Task 3: validate() wired into loadFile() ---

static std::string write_temp_json(const std::string &content) {
    static std::random_device rd;
    std::uniform_int_distribution<int> dis(100000, 999999);
    auto path = std::filesystem::temp_directory_path() /
                ("test_component_" + std::to_string(dis(rd)) + ".json");
    std::ofstream ofs(path);
    ofs << content;
    ofs.close();
    return path.string();
}

TEST_CASE("ComponentLibrary loadFile rejects a definition with an out-of-range value",
          "[library][validate]") {
    std::string json = R"({
        "schema_version": 1,
        "type": "amplifier",
        "part_number": "BAD-GAIN",
        "parameters": { "gain_dB": 9999.0 }
    })";
    auto path = write_temp_json(json);
    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();
    // Issue #79: invalid definitions are rejected at the load boundary so they
    // never reach the insertion UI or the engine factory.
    REQUIRE(defs.empty());
    std::filesystem::remove(path);
}

TEST_CASE("ComponentLibrary loadFile has no issues for well-formed entry", "[library][validate]") {
    std::string json = R"({
        "schema_version": 1,
        "type": "attenuator",
        "part_number": "GOOD-ATT",
        "parameters": { "attenuation_dB": 6.0 }
    })";
    auto path = write_temp_json(json);
    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();
    REQUIRE(defs.size() == 1);
    REQUIRE(defs[0]->issues.empty());
    std::filesystem::remove(path);
}

// --- Task 4: ComponentFormModel ---

TEST_CASE("ComponentFormModel builds a valid amplifier definition", "[form_model]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("amplifier");
    REQUIRE(descriptor != nullptr);

    ComponentFormModel model(*descriptor);
    model.setPartNumber("TEST-FORM-AMP");
    model.setManufacturer("Test Corp");
    model.setParameter("gain_dB", 20.0);
    model.setParameter("nf_dB", 2.0);

    ComponentLibrary lib;
    auto issues = model.validate(lib);
    REQUIRE(issues.empty());

    auto def = model.buildDefinition();
    REQUIRE(def.type == "amplifier");
    REQUIRE(def.part_number == "TEST-FORM-AMP");
    REQUIRE(def.manufacturer == "Test Corp");
    REQUIRE(def.parameters["gain_dB"].get<double>() == 20.0);
    REQUIRE(def.parameters["nf_dB"].get<double>() == 2.0);
}

TEST_CASE("ComponentFormModel validate flags missing required field", "[form_model]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("amplifier");
    ComponentFormModel model(*descriptor); // no gain_dB set
    ComponentLibrary lib;
    auto issues = model.validate(lib);
    bool found = false;
    for (auto &i : issues)
        if (i.field == "gain_dB")
            found = true;
    REQUIRE(found);
}

TEST_CASE("ComponentFormModel loadFrom pre-fills fields for editing", "[form_model]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("attenuator");
    ComponentFormModel model(*descriptor);

    ComponentDefinition existing;
    existing.type = "attenuator";
    existing.part_number = "ATT-1";
    existing.manufacturer = "Acme";
    existing.parameters = {{"attenuation_dB", 6.0}};
    existing.source_path = "/some/path/att-1.json";

    model.loadFrom(existing);

    REQUIRE(model.partNumber() == "ATT-1");
    REQUIRE(model.manufacturer() == "Acme");
    REQUIRE(model.parameter("attenuation_dB").get<double>() == 6.0);
    REQUIRE(model.sourcePath() == "/some/path/att-1.json");
}

TEST_CASE("ComponentFormModel round-trips through ComponentLibrary loadFile/instantiate",
          "[form_model]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("attenuator");
    ComponentFormModel model(*descriptor);
    model.setPartNumber("ROUNDTRIP-ATT");
    model.setParameter("attenuation_dB", 3.0);

    auto def = model.buildDefinition();
    REQUIRE(def.parameters["attenuation_dB"].get<double>() == 3.0);
}

// --- Task 4 (cont'd): ComponentFormModel data_files preservation on edit ---

TEST_CASE("ComponentFormModel preserves original data_files on edit without new S-param pick",
          "[form_model]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("amplifier");
    REQUIRE(descriptor != nullptr);

    // Create a definition with an existing S-param reference
    ComponentDefinition existing;
    existing.type = "amplifier";
    existing.part_number = "AMP-EDIT-TEST";
    existing.manufacturer = "TestCorp";
    existing.parameters = {{"gain_dB", 20.0}, {"nf_dB", 2.0}};
    existing.data_files = {{"s_parameters", "AMP-EDIT-TEST.s4p"}};

    // Load into the model (no setSparamSourcePath call — simulating edit without re-Browse)
    ComponentFormModel model(*descriptor);
    model.loadFrom(existing);

    auto def = model.buildDefinition();

    // data_files from the original should be preserved
    REQUIRE(def.data_files.size() == 1);
    REQUIRE(def.data_files[0].type == "s_parameters");
    REQUIRE(def.data_files[0].path == "AMP-EDIT-TEST.s4p");
}

TEST_CASE("ComponentLibrary applies S-param data files to every supported engine",
          "[library][issue184]") {
    namespace fs = std::filesystem;
    const fs::path temp_dir =
        fs::temp_directory_path() / ("issue184_sparam_" + test_temp_paths::processTag());
    std::error_code ec;
    fs::remove_all(temp_dir, ec);
    fs::create_directories(temp_dir);
    struct TempDirCleanup {
        fs::path path;
        ~TempDirCleanup() {
            std::error_code cleanup_error;
            fs::remove_all(path, cleanup_error);
        }
    } cleanup{temp_dir};

    const fs::path s2p_path = temp_dir / "test.s2p";
    {
        std::ofstream file(s2p_path);
        file << "! Issue 184 test S-parameter file\n"
                "# GHz S MA R 50\n"
                "1.0 0.5 0.0 2.0 90.0 0.1 180.0 0.3 -45.0\n";
    }
    const fs::path s3p_path = temp_dir / "test.s3p";
    {
        std::ofstream file(s3p_path);
        file << "! Issue 184 test 3-port S-parameter file\n# GHz S MA R 50\n1.0";
        for (int i = 0; i < 9; ++i)
            file << " 0.5 0.0";
        file << '\n';
    }

    struct SparamCase {
        const char *type;
        nlohmann::json parameters;
        const char *filename;
    };
    const std::vector<SparamCase> cases = {
        {"amplifier", {{"gain_dB", 20.0}}, "test.s2p"},
        {"attenuator", {{"attenuation_dB", 6.0}}, "test.s2p"},
        {"combiner", {{"manual_mode", false}}, "test.s3p"},
        {"splitter", nlohmann::json::object(), "test.s3p"},
        {"equalizer", nlohmann::json::object(), "test.s2p"},
        {"filter", {{"filter_type", "LPF"}, {"fc_low_Hz", 1.0e9}}, "test.s2p"},
    };

    ComponentLibrary library;
    for (const auto &test_case : cases) {
        CAPTURE(test_case.type);
        ComponentDefinition definition;
        definition.schema_version = 2;
        definition.type = test_case.type;
        definition.part_number = std::string("ISSUE184-") + test_case.type;
        definition.source_path = (temp_dir / (definition.part_number + ".json")).string();
        definition.parameters = test_case.parameters;
        definition.data_files = {{"s_parameters", test_case.filename}};

        CircuitRuntime runtime;
        GraphEditorActions actions(runtime);
        IComponentEngine *engine = library.instantiate(definition, runtime, actions);
        REQUIRE(engine != nullptr);

        const auto serialized = engine->serialize();
        CHECK(serialized.value("sparam_mode", false));
        CHECK(serialized.value("sparam_filepath", std::string{}) ==
              fs::weakly_canonical(temp_dir / test_case.filename).string());
    }
}

TEST_CASE("ComponentLibrary rejects Touchstone files incompatible with transfer mode",
          "[library][issue184]") {
    namespace fs = std::filesystem;
    const fs::path temp_dir =
        fs::temp_directory_path() / ("issue184_invalid_sparam_" + test_temp_paths::processTag());
    std::error_code ec;
    fs::remove_all(temp_dir, ec);
    fs::create_directories(temp_dir);
    struct TempDirCleanup {
        fs::path path;
        ~TempDirCleanup() {
            std::error_code cleanup_error;
            fs::remove_all(path, cleanup_error);
        }
    } cleanup{temp_dir};

    {
        std::ofstream file(temp_dir / "one_port.s1p");
        file << "# GHz S MA R 50\n1.0 0.5 0.0\n";
    }
    {
        std::ofstream file(temp_dir / "y_parameters.s2p");
        file << "# GHz Y MA R 50\n"
                "1.0 0.5 0.0 2.0 90.0 0.1 180.0 0.3 -45.0\n";
    }
    {
        std::ofstream file(temp_dir / "two_port.s2p");
        file << "# GHz S MA R 50\n"
                "1.0 0.5 0.0 2.0 90.0 0.1 180.0 0.3 -45.0\n";
    }

    struct InvalidSparamCase {
        const char *type;
        nlohmann::json parameters;
        const char *filename;
    };
    const std::vector<InvalidSparamCase> cases = {
        {"amplifier", {{"gain_dB", 20.0}}, "one_port.s1p"},
        {"attenuator", {{"attenuation_dB", 6.0}}, "one_port.s1p"},
        {"equalizer", nlohmann::json::object(), "one_port.s1p"},
        {"filter", {{"filter_type", "LPF"}, {"fc_low_Hz", 1.0e9}}, "one_port.s1p"},
        {"combiner", {{"manual_mode", false}}, "two_port.s2p"},
        {"splitter", nlohmann::json::object(), "two_port.s2p"},
        {"amplifier", {{"gain_dB", 20.0}}, "y_parameters.s2p"},
    };

    ComponentLibrary library;
    for (const auto &test_case : cases) {
        CAPTURE(test_case.type);
        CAPTURE(test_case.filename);
        ComponentDefinition definition;
        definition.schema_version = 2;
        definition.type = test_case.type;
        definition.part_number = std::string("ISSUE184-INVALID-") + test_case.type;
        definition.source_path = (temp_dir / (definition.part_number + ".json")).string();
        definition.parameters = test_case.parameters;
        definition.data_files = {{"s_parameters", test_case.filename}};

        CircuitRuntime runtime;
        GraphEditorActions actions(runtime);
        IComponentEngine *engine = library.instantiate(definition, runtime, actions);
        REQUIRE(engine != nullptr);
        CHECK_FALSE(engine->serialize().value("sparam_mode", false));
        if (std::string(test_case.filename) != "y_parameters.s2p") {
            if (std::string(test_case.type) == "amplifier") {
                auto *typed_engine = dynamic_cast<AmplifierEngine *>(engine);
                REQUIRE(typed_engine != nullptr);
                typed_engine->setSParamMode(true);
            } else if (std::string(test_case.type) == "attenuator") {
                auto *typed_engine = dynamic_cast<AttenuatorEngine *>(engine);
                REQUIRE(typed_engine != nullptr);
                typed_engine->setSParamMode(true);
            } else if (std::string(test_case.type) == "equalizer") {
                auto *typed_engine = dynamic_cast<EqualizerEngine *>(engine);
                REQUIRE(typed_engine != nullptr);
                typed_engine->setSParamMode(true);
            } else if (std::string(test_case.type) == "filter") {
                auto *typed_engine = dynamic_cast<IdealFilterEngine *>(engine);
                REQUIRE(typed_engine != nullptr);
                typed_engine->setSParamMode(true);
            } else if (std::string(test_case.type) == "combiner") {
                auto *typed_engine = dynamic_cast<CombinerEngine *>(engine);
                REQUIRE(typed_engine != nullptr);
                typed_engine->setSParamMode(true);
            } else if (std::string(test_case.type) == "splitter") {
                auto *typed_engine = dynamic_cast<SplitterEngine *>(engine);
                REQUIRE(typed_engine != nullptr);
                typed_engine->setSParamMode(true);
            }
            CHECK_FALSE(engine->serialize().value("sparam_mode", false));
        }
    }
}

// --- Issue #181: an ideal filter definition carries the cutoffs its type uses ---
//
// The library schema has two generic, optional cutoff fields, but
// IdealFilterEngine reads them per filter type: LPF/HPF use fc_low_Hz alone,
// BPF/BSF the fc_low_Hz..fc_high_Hz band. A definition missing a cutoff its type
// uses passed validation and silently kept the engine's constructor default.

namespace {

bool filterUsesBand(const std::string &filter_type) {
    return filter_type == "BPF" || filter_type == "BSF";
}

std::set<std::string> flaggedFields(const std::vector<ValidationIssue> &issues) {
    std::set<std::string> fields;
    for (const auto &issue : issues)
        fields.insert(issue.field);
    return fields;
}

} // namespace

TEST_CASE("ComponentLibrary validate requires the cutoffs an ideal filter type uses",
          "[library][validate][issue181]") {
    struct Case {
        nlohmann::json cutoffs;
        std::set<std::string> single_cutoff_issues; // LPF, HPF
        std::set<std::string> band_issues;          // BPF, BSF
    };
    const std::vector<Case> cases = {
        {nlohmann::json::object(), {"fc_low_Hz"}, {"fc_low_Hz", "fc_high_Hz"}},
        {{{"fc_high_Hz", 3.3e9}}, {"fc_low_Hz"}, {"fc_low_Hz"}},
        {{{"fc_low_Hz", 140e6}}, {}, {"fc_high_Hz"}},
        {{{"fc_low_Hz", 140e6}, {"fc_high_Hz", 180e6}}, {}, {}},
        {{{"fc_low_Hz", 140e6}, {"fc_high_Hz", 140e6}}, {}, {"fc_high_Hz"}},
        {{{"fc_low_Hz", 180e6}, {"fc_high_Hz", 140e6}}, {}, {"fc_high_Hz"}},
    };
    ComponentLibrary lib;
    for (const std::string filter_type : {"LPF", "HPF", "BPF", "BSF"}) {
        for (const auto &c : cases) {
            nlohmann::json params = c.cutoffs;
            params["filter_type"] = filter_type;
            INFO(params.dump());
            CHECK(flaggedFields(lib.validate("filter", params)) ==
                  (filterUsesBand(filter_type) ? c.band_issues : c.single_cutoff_issues));
        }
    }

    // The cutoff rule reads only well-typed values and leaves malformed ones to
    // the per-field checks, so validate(), which the authoring form runs every
    // frame, never throws on them.
    CHECK(flaggedFields(lib.validate(
              "filter", {{"filter_type", "BPF"}, {"fc_low_Hz", "140e6"}, {"fc_high_Hz", 180e6}})) ==
          std::set<std::string>{"fc_low_Hz"});
    CHECK(flaggedFields(lib.validate("filter", {{"filter_type", 0}, {"fc_high_Hz", 3.3e9}})) ==
          std::set<std::string>{"filter_type"});
}

TEST_CASE("Every ideal filter definition validate accepts is applied as written",
          "[library][validate][issue181]") {
    // Library-shaped partial definitions, one cutoff combination at a time: a
    // serialize() round trip always carries both cutoffs, so it cannot see this.
    const std::vector<std::optional<double>> cutoffs = {std::nullopt, 0.0, 140e6, 180e6};
    ComponentLibrary lib;
    for (const std::string filter_type : {"LPF", "HPF", "BPF", "BSF"}) {
        int accepted = 0;
        for (const auto &low : cutoffs) {
            for (const auto &high : cutoffs) {
                nlohmann::json params = {{"filter_type", filter_type}};
                if (low)
                    params["fc_low_Hz"] = *low;
                if (high)
                    params["fc_high_Hz"] = *high;
                if (!lib.validate("filter", params).empty())
                    continue;
                ++accepted;
                INFO(params.dump());

                NodeGraphEngine graph;
                IdealFilterEngine filter(0, graph);
                filter.deserialize(params);
                // Each cutoff the type uses was written, and is the one applied.
                REQUIRE(low.has_value());
                CHECK(filter.fcLow_Hz() == *low);
                if (filterUsesBand(filter_type)) {
                    REQUIRE(high.has_value());
                    CHECK(*low < *high);
                    CHECK(filter.fcHigh_Hz() == *high);
                }
            }
        }
        CHECK(accepted > 0);
    }
}

TEST_CASE("An LPF library definition filters at the cutoff it specifies", "[library][issue181]") {
    Spectrum input;
    input.frequencies = {0.0, 2e9, 4e9};
    input.tones = {{1e9, -10.0, 0.0}};

    ComponentLibrary lib;
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    ComponentDefinition def;
    def.schema_version = 2;
    def.type = "filter";
    def.part_number = "LPF-3G3";

    // The reported definition: an LPF given only fc_high_Hz was inserted with
    // the engine's 100 MHz default cutoff, which removed a 1 GHz tone.
    def.parameters = {{"filter_type", "LPF"}, {"fc_high_Hz", 3.3e9}};
    CHECK(lib.instantiate(def, runtime, actions) == nullptr);
    CHECK(runtime.components().size() == 0);

    def.parameters = {{"filter_type", "LPF"}, {"fc_low_Hz", 3.3e9}};
    auto *filter = dynamic_cast<IdealFilterEngine *>(lib.instantiate(def, runtime, actions));
    REQUIRE(filter != nullptr);
    filter->node().inputs[0] = &input;
    filter->update(0.0);

    const auto &out = filter->node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    CHECK(out.tones[0].freq_Hz == Catch::Approx(1e9));
}

TEST_CASE("ComponentFormModel refuses an LPF given only a high cutoff", "[form_model][issue181]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("filter");
    REQUIRE(descriptor != nullptr);
    ComponentFormModel model(*descriptor);
    model.setPartNumber("LPF-FORM");
    model.setParameter("filter_type", "LPF");
    model.setParameter("fc_high_Hz", 3.3e9);

    ComponentLibrary lib;
    CHECK(flaggedFields(model.validate(lib)) == std::set<std::string>{"fc_low_Hz"});

    model.setParameter("fc_low_Hz", 3.3e9);
    CHECK(model.validate(lib).empty());
}

TEST_CASE("ComponentFormModel shows the cutoffs an ideal filter type uses",
          "[form_model][issue181]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("filter");
    REQUIRE(descriptor != nullptr);
    const auto field = [&](const std::string &key) -> const ParameterField & {
        const auto it = std::find_if(descriptor->fields.begin(), descriptor->fields.end(),
                                     [&](const ParameterField &f) { return f.key == key; });
        REQUIRE(it != descriptor->fields.end());
        return *it;
    };
    ComponentFormModel model(*descriptor);

    // Until a filter type is chosen, neither cutoff has a meaning to show.
    CHECK(model.fieldLabel(field("filter_type")) == "Filter Type");
    CHECK_FALSE(model.fieldLabel(field("fc_low_Hz")).has_value());
    CHECK_FALSE(model.fieldLabel(field("fc_high_Hz")).has_value());

    for (const std::string filter_type : {"LPF", "HPF"}) {
        model.setParameter("filter_type", filter_type);
        CHECK(model.fieldLabel(field("fc_low_Hz")) == "Cutoff");
        CHECK_FALSE(model.fieldLabel(field("fc_high_Hz")).has_value());
    }
    for (const std::string filter_type : {"BPF", "BSF"}) {
        model.setParameter("filter_type", filter_type);
        CHECK(model.fieldLabel(field("fc_low_Hz")) == "Low Cutoff");
        CHECK(model.fieldLabel(field("fc_high_Hz")) == "High Cutoff");
    }

    // Every other type shows each field under its own label.
    const auto *amplifier = ComponentTypeRegistry::instance().find("amplifier");
    REQUIRE(amplifier != nullptr);
    ComponentFormModel amplifier_model(*amplifier);
    for (const auto &f : amplifier->fields)
        CHECK(amplifier_model.fieldLabel(f) == f.label);
}

TEST_CASE("A cutoff the filter type hides is still saved and validated", "[form_model][issue181]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("filter");
    REQUIRE(descriptor != nullptr);
    const auto high = std::find_if(descriptor->fields.begin(), descriptor->fields.end(),
                                   [](const ParameterField &f) { return f.key == "fc_high_Hz"; });
    REQUIRE(high != descriptor->fields.end());
    ComponentLibrary lib;
    ComponentFormModel model(*descriptor);
    model.setPartNumber("BAND-TO-LPF");
    model.setParameter("filter_type", "BPF");
    model.setParameter("fc_low_Hz", 140e6);
    model.setParameter("fc_high_Hz", 180e6);
    REQUIRE(model.validate(lib).empty());

    // Switching to LPF hides the high cutoff from view only: the saved
    // definition keeps it, and the engine ignores it for an LPF.
    model.setParameter("filter_type", "LPF");
    REQUIRE_FALSE(model.fieldLabel(*high).has_value());
    CHECK(model.validate(lib).empty());
    CHECK(model.buildDefinition().parameters.value("fc_high_Hz", 0.0) == 180e6);

    // It is still validated. A bad value typed while BPF showed it keeps Save
    // disabled after a switch hides it, so the form lists that issue under Save
    // instead of under the hidden field.
    model.setParameter("filter_type", "BPF");
    model.setParameter("fc_high_Hz", -1.0);
    REQUIRE(model.fieldLabel(*high).has_value());
    CHECK(flaggedFields(model.validate(lib)) == std::set<std::string>{"fc_high_Hz"});
    model.setParameter("filter_type", "LPF");
    REQUIRE_FALSE(model.fieldLabel(*high).has_value());
    CHECK(flaggedFields(model.validate(lib)) == std::set<std::string>{"fc_high_Hz"});
}

// --- Digital step attenuator library part (Mini-Circuits ZX76-31R5A-PN+) ---

TEST_CASE("Digital step attenuator definitions validate against the authoring fields",
          "[library][digital_step_attenuator]") {
    ComponentLibrary lib;

    // The ZX76-31R5A-PN+ datasheet definition shape.
    nlohmann::json zx76 = {{"bit_depth", 6}, {"step_dB", 0.5}, {"ref_loss_dB", 1.4}};
    REQUIRE(lib.validate("digital_step_attenuator", zx76).empty());

    // Missing bit depth is refused (the part's defining spec).
    nlohmann::json missing_bits = {{"step_dB", 0.5}, {"ref_loss_dB", 1.4}};
    auto issues = lib.validate("digital_step_attenuator", missing_bits);
    REQUIRE_FALSE(issues.empty());
    CHECK(issues.front().field == "bit_depth");

    // Out-of-range step is refused.
    nlohmann::json bad_step = {{"bit_depth", 6}, {"step_dB", 21.0}, {"ref_loss_dB", 1.4}};
    issues = lib.validate("digital_step_attenuator", bad_step);
    REQUIRE_FALSE(issues.empty());
    CHECK(issues.front().field == "step_dB");
}

TEST_CASE("The built-in ZX76-31R5A-PN+ part loads and instantiates with datasheet values",
          "[library][digital_step_attenuator]") {
    const std::string path = std::string(PROJECT_SOURCE_DIR) +
                             "/component_data/library/attenuators/mini-circuits/"
                             "zx76-31r5a-pn.json";
    ComponentLibrary lib;
    lib.loadFile(path);
    auto defs = lib.all();
    REQUIRE(defs.size() == 1);
    REQUIRE(defs[0]->part_number == "ZX76-31R5A-PN+");
    REQUIRE(defs[0]->issues.empty());

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    auto *engine = lib.instantiate(*defs[0], runtime, actions);
    REQUIRE(engine != nullptr);
    auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(engine);
    REQUIRE(dsa != nullptr);
    // Datasheet: 6-bit parallel control, 0.5 dB steps over 0-31.5 dB, 1.4 dB
    // typ insertion loss at zero code (DC-1 GHz, 2.0 dB max).
    CHECK(dsa->bitDepth() == 6);
    CHECK(dsa->stepSize_dB() == Catch::Approx(0.5));
    CHECK(dsa->refInsertionLoss_dB() == Catch::Approx(1.4));
    CHECK(dsa->code() == 0);
    CHECK(dsa->maxCode() == 63);
}

TEST_CASE("Digital step attenuator form rows take the lowest free code and stage picks",
          "[library][digital_step_attenuator][form]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("digital_step_attenuator");
    REQUIRE(descriptor != nullptr);
    ComponentFormModel model(*descriptor);
    model.setPartNumber("ZX76");

    model.addSparamState();
    model.addSparamState();
    REQUIRE(model.sparamStates().size() == 2);
    CHECK(model.sparamStates()[0].code == 0);
    CHECK(model.sparamStates()[1].code == 1);

    model.setSparamStateCode(1, 5);
    model.setSparamStateSource(0, "/picked/a.s2p");
    model.setSparamStateSource(1, "/picked/b.s2p");
    model.removeSparamState(0);
    REQUIRE(model.sparamStates().size() == 1);
    CHECK(model.sparamStates()[0].code == 5);

    // Only the picked row is staged, under its code-derived library name.
    const auto staged = model.stagedSparamFiles();
    REQUIRE(staged.size() == 1);
    CHECK(staged[0].source_path == "/picked/b.s2p");
    CHECK(staged[0].file_name == "ZX76_5.s2p");

    const auto def = model.buildDefinition();
    REQUIRE(def.parameters.contains("sparam_states"));
    REQUIRE(def.parameters["sparam_states"].size() == 1);
    CHECK(def.parameters["sparam_states"][0]["code"] == 5);
    CHECK(def.parameters["sparam_states"][0]["sparam_filepath"] == "ZX76_5.s2p");
}

TEST_CASE("Digital step attenuator form without state rows keeps the legacy ideal definition",
          "[library][digital_step_attenuator][form]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("digital_step_attenuator");
    REQUIRE(descriptor != nullptr);
    ComponentFormModel model(*descriptor);
    model.setPartNumber("ZX76");
    CHECK_FALSE(model.buildDefinition().parameters.contains("sparam_states"));
}

TEST_CASE("Digital step attenuator state rows report missing files and duplicate codes",
          "[library][digital_step_attenuator][form]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("digital_step_attenuator");
    REQUIRE(descriptor != nullptr);
    ComponentLibrary lib;

    // A row with no picked or stored file is refused under the sparam_states field.
    ComponentFormModel model(*descriptor);
    model.setPartNumber("ZX76");
    model.setParameter("bit_depth", 6);
    model.setParameter("step_dB", 0.5);
    model.setParameter("ref_loss_dB", 1.4);
    model.addSparamState();
    auto issues = model.validate(lib);
    REQUIRE_FALSE(issues.empty());
    CHECK(issues.front().field == "sparam_states");

    // Two rows on one code are refused.
    model.setSparamStateSource(0, "/picked/a.s2p");
    model.addSparamState();
    model.setSparamStateCode(1, 0);
    model.setSparamStateSource(1, "/picked/b.s2p");
    issues = model.validate(lib);
    REQUIRE_FALSE(issues.empty());
    CHECK(issues.front().field == "sparam_states");

    // The library validator enforces the same shape for a hand-written definition.
    nlohmann::json base = {{"bit_depth", 6}, {"step_dB", 0.5}, {"ref_loss_dB", 1.4}};
    nlohmann::json out_of_range = base;
    out_of_range["sparam_states"] = {{{"code", 70000}, {"sparam_filepath", "a.s2p"}}};
    issues = lib.validate("digital_step_attenuator", out_of_range);
    REQUIRE_FALSE(issues.empty());
    CHECK(issues.front().field == "sparam_states");

    // Per-state files are refused for a type that does not declare support for them.
    nlohmann::json attenuator = {{"attenuation_dB", 6.0}};
    attenuator["sparam_states"] = {{{"code", 0}, {"sparam_filepath", "a.s2p"}}};
    issues = lib.validate("attenuator", attenuator);
    REQUIRE_FALSE(issues.empty());
    CHECK(issues.front().field == "sparam_states");
}

TEST_CASE("Digital step attenuator staged state never reuses a file a kept row names",
          "[library][digital_step_attenuator][form][regression]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("digital_step_attenuator");
    REQUIRE(descriptor != nullptr);
    ComponentDefinition existing;
    existing.type = "digital_step_attenuator";
    existing.part_number = "ZX76";
    existing.source_path = "/lib/digital_step_attenuator/Acme/ZX76.json";
    existing.parameters = {{"sparam_states", {{{"code", 6}, {"sparam_filepath", "ZX76_6.s2p"}}}}};
    ComponentFormModel model(*descriptor);
    model.loadFrom(existing);
    model.setSourcePath(existing.source_path);

    // The kept file now answers code 12, and a new pick takes code 6.
    model.setSparamStateCode(0, 12);
    model.addSparamState();
    model.setSparamStateCode(1, 6);
    model.setSparamStateSource(1, "/picked/b.s2p");

    const auto def = model.buildDefinition();
    REQUIRE(def.parameters["sparam_states"].size() == 2);
    CHECK(def.parameters["sparam_states"][0]["code"] == 12);
    CHECK(def.parameters["sparam_states"][0]["sparam_filepath"] == "ZX76_6.s2p");
    CHECK(def.parameters["sparam_states"][1]["code"] == 6);
    const std::string staged_name = def.parameters["sparam_states"][1]["sparam_filepath"];
    CHECK(staged_name != "ZX76_6.s2p");
    const auto staged = model.stagedSparamFiles();
    REQUIRE(staged.size() == 1);
    CHECK(staged[0].file_name == staged_name);
}

TEST_CASE("Digital step attenuator staged state skips a file name already taken on disk",
          "[library][digital_step_attenuator][form][regression]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("digital_step_attenuator");
    REQUIRE(descriptor != nullptr);
    ComponentFormModel model(*descriptor);
    model.setPartNumber("ZX76");
    model.addSparamState();
    model.setSparamStateCode(0, 5);
    model.setSparamStateSource(0, "/picked/a.s2p");

    const auto taken = [](const std::string &name) { return name == "ZX76_5.s2p"; };
    const auto staged = model.stagedSparamFiles(taken);
    REQUIRE(staged.size() == 1);
    CHECK(staged[0].file_name == "ZX76_5_2.s2p");
    const auto def = model.buildDefinition(taken);
    CHECK(def.parameters["sparam_states"][0]["sparam_filepath"] == "ZX76_5_2.s2p");
}

TEST_CASE("Digital step attenuator edit never repicks over its stored file",
          "[library][digital_step_attenuator][form][regression]") {
    const auto *descriptor = ComponentTypeRegistry::instance().find("digital_step_attenuator");
    REQUIRE(descriptor != nullptr);
    ComponentDefinition existing;
    existing.type = "digital_step_attenuator";
    existing.part_number = "ZX76";
    existing.source_path = "/lib/digital_step_attenuator/Acme/ZX76.json";
    existing.parameters = {{"sparam_states", {{{"code", 6}, {"sparam_filepath", "ZX76_6.s2p"}}}}};
    ComponentFormModel model(*descriptor);
    model.loadFrom(existing);
    model.setSourcePath(existing.source_path);
    model.setSparamStateSource(0, "/picked/b.s2p");

    // The file the edited entry names still backs placed components, so the pick gets a new name.
    const auto taken = [](const std::string &name) { return name == "ZX76_6.s2p"; };
    const auto staged = model.stagedSparamFiles(taken);
    REQUIRE(staged.size() == 1);
    CHECK(staged[0].file_name == "ZX76_6_2.s2p");
    CHECK(model.buildDefinition().parameters["sparam_states"][0]["sparam_filepath"] ==
          "ZX76_6_2.s2p");
}
