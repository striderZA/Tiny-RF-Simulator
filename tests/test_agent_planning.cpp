#if __has_include("imgui.h") || __has_include("imnodes.h")
#error "agent_api tests must remain independent of the UI"
#endif

// Contract tests for frequency_plan, frequency_plan_edit, frequency_plan_export,
// filter_synthesis, filter_synthesis_export, pfb_filter_design, pfb_export_coefficients,
// and design_report_export.
#include "agent_api_test_support.h"

#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

namespace {

namespace fs = std::filesystem;
using OrderedJson = nlohmann::ordered_json;

struct PlanningTempDir {
    fs::path dir;
    explicit PlanningTempDir(const char *stem) {
        static int counter = 0;
        dir = test_temp_paths::kProcessTempRoot.root() /
              ("agent_planning_" + test_temp_paths::processTag() + "_" + stem + "_" +
               std::to_string(++counter));
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~PlanningTempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string path(const char *name) const { return (dir / name).string(); }
};

std::string readText(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream content;
    content << in.rdbuf();
    return content.str();
}

OrderedJson defaultPlan() {
    return OrderedJson{{"format", 1},           {"rf", {{"start_Hz", 1.5e9}, {"stop_Hz", 2.5e9}}},
                       {"lo_Hz", 2.0e9},        {"side", "low"},
                       {"if_center_Hz", 400e6}, {"if_bandwidth_Hz", 10e6},
                       {"max_order", 5}};
}

#ifdef _WIN32
// Creates `link` as an NTFS junction to `target`; junctions need no privilege on Windows.
bool createLinkedDirectory(const fs::path &link, const fs::path &target) {
    if (!CreateDirectoryW(link.c_str(), nullptr))
        return false;
    const HANDLE handle =
        CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        RemoveDirectoryW(link.c_str());
        return false;
    }
    const std::wstring print_name = fs::absolute(target).wstring();
    const std::wstring substitute_name = L"\\??\\" + print_name;
    const std::size_t substitute_len = substitute_name.size() * sizeof(wchar_t);
    const std::size_t print_len = print_name.size() * sizeof(wchar_t);
    const std::size_t path_bytes = substitute_len + sizeof(wchar_t) + print_len + sizeof(wchar_t);
    const std::size_t data_length = 8 + path_bytes;
    std::vector<unsigned char> buffer(8 + data_length, 0);
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    const WORD data_length_field = static_cast<WORD>(data_length);
    const WORD name_fields[4] = {0, static_cast<WORD>(substitute_len),
                                 static_cast<WORD>(substitute_len + sizeof(wchar_t)),
                                 static_cast<WORD>(print_len)};
    std::memcpy(buffer.data(), &tag, sizeof(tag));
    std::memcpy(buffer.data() + 4, &data_length_field, sizeof(data_length_field));
    std::memcpy(buffer.data() + 8, name_fields, sizeof(name_fields));
    std::memcpy(buffer.data() + 16, substitute_name.c_str(), substitute_len + sizeof(wchar_t));
    std::memcpy(buffer.data() + 16 + substitute_len + sizeof(wchar_t), print_name.c_str(),
                print_len + sizeof(wchar_t));
    DWORD returned = 0;
    const BOOL ok =
        DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(),
                        static_cast<DWORD>(buffer.size()), nullptr, 0, &returned, nullptr);
    CloseHandle(handle);
    if (!ok) {
        RemoveDirectoryW(link.c_str());
        return false;
    }
    return true;
}

void removeLinkedDirectory(const fs::path &link) { RemoveDirectoryW(link.c_str()); }
#else
bool createLinkedDirectory(const fs::path &link, const fs::path &target) {
    std::error_code ec;
    fs::create_directory_symlink(target, link, ec);
    return !ec;
}

void removeLinkedDirectory(const fs::path &link) {
    std::error_code ec;
    fs::remove(link, ec);
}
#endif

// Removes the link itself, never its target, before the temp folder's remove_all runs.
struct LinkedDirectoryGuard {
    fs::path link;
    explicit LinkedDirectoryGuard(const fs::path &path) : link(path) {}
    ~LinkedDirectoryGuard() { removeLinkedDirectory(link); }
    LinkedDirectoryGuard(const LinkedDirectoryGuard &) = delete;
    LinkedDirectoryGuard &operator=(const LinkedDirectoryGuard &) = delete;
};

} // namespace

TEST_CASE("frequency_plan evaluates a supplied or saved plan", "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    const auto result = fixture.call("frequency_plan", OrderedJson{{"plan", defaultPlan()}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(result.structured.at("valid") == true);
    CHECK(result.structured.at("error").get<std::string>().empty());
    CHECK(result.structured.at("plan").at("format") == 1);
    CHECK(result.structured.at("plan").at("lo_Hz") == 2.0e9);
    CHECK(result.structured.at("wanted_rf_Hz").get<double>() == Catch::Approx(2.4e9));
    CHECK(result.structured.at("image_rf_Hz").get<double>() == Catch::Approx(1.6e9));
    CHECK(result.structured.at("if_center_Hz").get<double>() == Catch::Approx(400e6));
    CHECK(result.structured.at("wanted_in_band") == true);
    CHECK(result.structured.at("has_spurious") == true);
    CHECK(result.structured.at("summary").get<std::string>().find("spur") != std::string::npos);
    CHECK(result.structured.at("wanted_rf_band").at("start_Hz").get<double>() ==
          Catch::Approx(2.395e9));
    CHECK(result.structured.at("wanted_rf_band").at("stop_Hz").get<double>() ==
          Catch::Approx(2.405e9));

    bool found_image = false;
    for (const auto &response : result.structured.at("responses")) {
        CHECK(response.at("order").get<int>() <= 5);
        if (response.at("kind") == "image") {
            found_image = true;
            CHECK(response.at("rf_Hz").get<double>() == Catch::Approx(1.6e9));
            CHECK(response.at("rf_in_band") == true);
            CHECK(response.at("in_band") == true);
        }
    }
    CHECK(found_image);
    CHECK_FALSE(result.structured.at("products").empty());
    CHECK(result.structured.at("chain").is_null());
    CHECK(result.structured.at("search").is_null());
    CHECK(result.structured.at("phase_noise").at("valid") == true);
    CHECK(result.structured.at("phase_noise").at("reciprocal").at("has_blockers") == false);
    CHECK(result.structured.at("phase_noise").at("reciprocal").at("noise_dBm").is_null());

    // Without plan, the saved planner inputs are evaluated.
    const auto saved = fixture.call("frequency_plan");
    REQUIRE_FALSE(saved.is_error);
    CHECK(saved.structured.at("plan") == result.structured.at("plan"));
    CHECK(saved.structured.at("valid") == true);
    CHECK(saved.structured.at("wanted_rf_Hz") == result.structured.at("wanted_rf_Hz"));

    fixture.host.frequency_plan.reset();
    const auto unavailable = fixture.call("frequency_plan");
    CHECK(errorFor(unavailable).at("code") == "INTERNAL");
}

TEST_CASE("frequency_plan reports invalid plans and invalid phase-noise inputs",
          "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    OrderedJson invalid_plan = defaultPlan();
    invalid_plan["lo_Hz"] = 4.0e9; // low-side needs RF above the LO
    const auto invalid = fixture.call("frequency_plan", OrderedJson{{"plan", invalid_plan}});
    REQUIRE_FALSE(invalid.is_error);
    CHECK(invalid.structured.at("valid") == false);
    CHECK_FALSE(invalid.structured.at("error").get<std::string>().empty());
    CHECK(invalid.structured.at("responses").empty());
    CHECK(invalid.structured.at("products").empty());

    OrderedJson empty_mask = defaultPlan();
    empty_mask["phase_noise"] = {{"mask", OrderedJson::array()}};
    const auto mask_result = fixture.call("frequency_plan", OrderedJson{{"plan", empty_mask}});
    REQUIRE_FALSE(mask_result.is_error);
    CHECK(mask_result.structured.at("valid") == true);
    CHECK(mask_result.structured.at("phase_noise").at("valid") == false);
    CHECK_FALSE(mask_result.structured.at("phase_noise").at("error").get<std::string>().empty());
}

TEST_CASE("frequency_plan evaluates two-conversion chains, search, and phase noise",
          "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    OrderedJson plan = defaultPlan();
    plan["two_conversions"] = true;
    plan["second_conversion"] = {
        {"lo_Hz", 300e6}, {"side", "low"}, {"if_center_Hz", 100e6}, {"if_bandwidth_Hz", 10e6}};
    plan["phase_noise"] = {
        {"blockers", OrderedJson::array({OrderedJson{{"offset_Hz", 1e6}, {"level_dBm", -20.0}}})}};
    plan["search"] = {{"lo_start_Hz", 1.6e9},       {"lo_stop_Hz", 2.4e9},
                      {"lo_step_Hz", 100e6},        {"if_center_start_Hz", 100e6},
                      {"if_center_stop_Hz", 500e6}, {"if_center_step_Hz", 100e6},
                      {"max_evaluations", 1000}};

    const auto result = fixture.call("frequency_plan", OrderedJson{{"plan", plan},
                                                                   {"run_search", true},
                                                                   {"candidate_limit", 3},
                                                                   {"chain_count", 2}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("valid") == true);
    const auto &chain = result.structured.at("chain");
    REQUIRE_FALSE(chain.is_null());
    CHECK(chain.at("valid") == true);
    CHECK(chain.at("total_count").get<int>() > 0);
    CHECK(chain.at("responses").size() <= 2);
    CHECK(chain.at("start_index") == 0);
    for (const auto &response : chain.at("responses")) {
        CHECK(response.at("stages").size() == 2);
        CHECK(response.at("total_order").get<int>() >= 2);
    }
    if (chain.at("total_count").get<int>() > 2) {
        CHECK(chain.at("next_index") == 2);
        const auto next =
            fixture.call("frequency_plan",
                         OrderedJson{{"plan", plan}, {"chain_start_index", 2}, {"chain_count", 2}});
        REQUIRE_FALSE(next.is_error);
        CHECK(next.structured.at("chain").at("start_index") == 2);
        CHECK(next.structured.at("chain").at("responses").size() > 0);
        CHECK(next.structured.at("chain").at("responses").at(0).at("rf_Hz") !=
              chain.at("responses").at(0).at("rf_Hz"));
    } else {
        CHECK(chain.at("next_index").is_null());
    }

    const auto &search = result.structured.at("search");
    REQUIRE_FALSE(search.is_null());
    CHECK(search.at("valid") == true);
    CHECK(search.at("candidate_count").get<int>() >= search.at("candidates").size());
    CHECK(search.at("candidates").size() <= 3);
    REQUIRE_FALSE(search.at("candidates").empty());
    CHECK(search.at("candidates").at(0).at("rank") == 1);
    CHECK(search.at("candidates").at(0).at("lo_Hz").get<double>() >= 1.6e9);
    CHECK(search.at("candidates").at(0).at("lo_Hz").get<double>() <= 2.4e9);

    const auto &phase_noise = result.structured.at("phase_noise");
    CHECK(phase_noise.at("valid") == true);
    CHECK(phase_noise.at("reciprocal").at("has_blockers") == true);
    CHECK(phase_noise.at("reciprocal").at("noise_dBm").is_number());
    CHECK(phase_noise.at("reciprocal").at("contributions").size() == 1);
    CHECK(phase_noise.at("reciprocal").at("contributions").at(0).at("offset_Hz").get<double>() ==
          Catch::Approx(1e6));

    const auto out_of_range =
        fixture.call("frequency_plan", OrderedJson{{"plan", plan}, {"chain_start_index", 100000}});
    CHECK(errorFor(out_of_range).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(out_of_range).at("details").at("path") == "/chain_start_index");

    const auto single = fixture.call(
        "frequency_plan", OrderedJson{{"plan", defaultPlan()}, {"chain_start_index", 1}});
    CHECK(errorFor(single).at("details").at("path") == "/chain_start_index");
}

TEST_CASE("frequency_plan rejects malformed arguments with stable paths",
          "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    const auto expectPath = [&](OrderedJson arguments, const char *path) {
        CAPTURE(path);
        const auto result = fixture.call("frequency_plan", std::move(arguments));
        CHECK(errorFor(result).at("code") == "INVALID_ARGUMENT");
        CHECK(errorFor(result).at("details").at("path") == path);
    };

    OrderedJson missing_format = defaultPlan();
    missing_format.erase("format");
    expectPath(OrderedJson{{"plan", missing_format}}, "/plan/format");

    OrderedJson unknown = defaultPlan();
    unknown["bogus"] = 1;
    expectPath(OrderedJson{{"plan", unknown}}, "/plan/bogus");

    OrderedJson order = defaultPlan();
    order["max_order"] = 16;
    expectPath(OrderedJson{{"plan", order}}, "/plan/max_order");

    OrderedJson side = defaultPlan();
    side["side"] = "up";
    expectPath(OrderedJson{{"plan", side}}, "/plan/side");

    OrderedJson search = defaultPlan();
    search["search"] = {{"max_evaluations", 10001}};
    expectPath(OrderedJson{{"plan", search}}, "/plan/search/max_evaluations");

    OrderedJson mask = defaultPlan();
    mask["phase_noise"] = {{"mask", OrderedJson::array()}};
    for (int index = 0; index < 65; ++index)
        mask["phase_noise"]["mask"].push_back(
            {{"offset_Hz", 10.0 + index}, {"level_dBcPerHz", -100.0}});
    expectPath(OrderedJson{{"plan", mask}}, "/plan/phase_noise/mask");

    OrderedJson blocker = defaultPlan();
    blocker["phase_noise"] = {{"blockers", OrderedJson::array({OrderedJson{{"offset_Hz", 1e6}}})}};
    expectPath(OrderedJson{{"plan", blocker}}, "/plan/phase_noise/blockers/0/level_dBm");

    expectPath(OrderedJson{{"bogus", 1}}, "/bogus");
    expectPath(OrderedJson{{"plan", 1}}, "/plan");
}

TEST_CASE("frequency_plan_edit stores the plan with one checkpoint and revision check",
          "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    const std::uint64_t epoch = fixture.api.epoch();
    OrderedJson plan = defaultPlan();
    plan["lo_Hz"] = 2.1e9;

    const auto edited =
        fixture.call("frequency_plan_edit", OrderedJson{{"epoch", epoch}, {"plan", plan}});
    REQUIRE_FALSE(edited.is_error);
    CHECK(edited.structured.at("epoch") == epoch);
    CHECK(edited.structured.at("dirty") == true);
    CHECK(edited.structured.at("revision") == fixture.commands.revision());
    CHECK(fixture.commands.revision() > 0);
    CHECK(edited.structured.at("plan").at("lo_Hz") == 2.1e9);
    CHECK(edited.structured.at("plan").at("format") == 1);
    CHECK(fixture.host.frequency_plan.has_value());
    CHECK(fixture.host.frequency_plan->lo_Hz == 2.1e9);
    CHECK(fixture.host.frequency_plan_writes == 1);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    CHECK(fixture.host.last_checkpoint_summary == "frequency plan");

    // A matching edit changes nothing and opens no checkpoint.
    const std::uint64_t revision = fixture.commands.revision();
    const auto again =
        fixture.call("frequency_plan_edit", OrderedJson{{"epoch", epoch}, {"plan", plan}});
    REQUIRE_FALSE(again.is_error);
    CHECK(again.structured.at("revision") == revision);
    CHECK(fixture.host.frequency_plan_writes == 1);
    CHECK(fixture.host.checkpoint_begins == 1);

    // A stale epoch is judged first.
    const auto stale =
        fixture.call("frequency_plan_edit", OrderedJson{{"epoch", epoch + 1}, {"plan", plan}});
    CHECK(errorFor(stale).at("code") == "STALE_EPOCH");
    CHECK(errorFor(stale).at("details").at("epoch") == epoch);

    // A revision from an older read refuses the edit.
    const auto busy =
        fixture.call("frequency_plan_edit",
                     OrderedJson{{"epoch", epoch}, {"revision", revision - 1}, {"plan", plan}});
    CHECK(errorFor(busy).at("code") == "BUSY");

    const auto missing = fixture.call("frequency_plan_edit", OrderedJson{{"epoch", epoch}});
    CHECK(errorFor(missing).at("details").at("path") == "/plan");
}

TEST_CASE("frequency_plan_edit discards its checkpoint when the host refuses",
          "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    fixture.host.frequency_plan_write_succeeds = false;
    OrderedJson plan = defaultPlan();
    plan["lo_Hz"] = 2.2e9;
    const std::uint64_t revision = fixture.commands.revision();
    const auto refused = fixture.call("frequency_plan_edit",
                                      OrderedJson{{"epoch", fixture.api.epoch()}, {"plan", plan}});
    CHECK(errorFor(refused).at("code") == "INTERNAL");
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_discards == 1);
    CHECK(fixture.host.checkpoint_commits == 0);
    CHECK(fixture.commands.revision() == revision);

    ApiFixture bare;
    bare.host.frequency_plan.reset();
    const auto unavailable =
        bare.call("frequency_plan_edit", OrderedJson{{"epoch", bare.api.epoch()}, {"plan", plan}});
    CHECK(errorFor(unavailable).at("code") == "INTERNAL");
    CHECK(bare.host.checkpoint_begins == 0);
}

TEST_CASE("frequency_plan_export writes CSV with path and overwrite rules",
          "[agent_api][frequency_plan]") {
    ApiFixture fixture;
    PlanningTempDir temp("plan_export");
    const OrderedJson plan = defaultPlan();

    const auto csv = temp.path("plan.csv");
    const auto exported =
        fixture.call("frequency_plan_export", OrderedJson{{"plan", plan}, {"path", csv}});
    REQUIRE_FALSE(exported.is_error);
    CHECK(exported.structured.at("epoch") == fixture.api.epoch());
    CHECK(exported.structured.at("path") == fs::path(csv).lexically_normal().string());
    CHECK(exported.structured.at("table") == "responses");
    CHECK(exported.structured.at("bytes") == fs::file_size(csv));
    const std::string text = readText(csv);
    CHECK(text.rfind("table,kind,order,lo_multiple,rf_multiple,", 0) == 0);
    CHECK(text.find("Wanted") != std::string::npos);
    CHECK(text.find("Image") != std::string::npos);

    const auto existing =
        fixture.call("frequency_plan_export", OrderedJson{{"plan", plan}, {"path", csv}});
    CHECK(errorFor(existing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(existing).at("details").at("path") == "/overwrite");
    CHECK(readText(csv) == text);

    const auto replaced = fixture.call(
        "frequency_plan_export", OrderedJson{{"plan", plan}, {"path", csv}, {"overwrite", true}});
    REQUIRE_FALSE(replaced.is_error);

    OrderedJson chain = defaultPlan();
    chain["two_conversions"] = true;
    chain["second_conversion"] = {
        {"lo_Hz", 300e6}, {"side", "low"}, {"if_center_Hz", 100e6}, {"if_bandwidth_Hz", 10e6}};
    const auto chain_csv = temp.path("chain.csv");
    const auto chain_export =
        fixture.call("frequency_plan_export", OrderedJson{{"plan", chain}, {"path", chain_csv}});
    REQUIRE_FALSE(chain_export.is_error);
    CHECK(chain_export.structured.at("table") == "chain");
    CHECK(readText(chain_csv).rfind("table,kind,total_order,spurious,", 0) == 0);

    OrderedJson invalid = defaultPlan();
    invalid["lo_Hz"] = 4.0e9;
    const auto invalid_csv = temp.path("invalid.csv");
    const auto refused = fixture.call("frequency_plan_export",
                                      OrderedJson{{"plan", invalid}, {"path", invalid_csv}});
    CHECK(errorFor(refused).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(refused).at("details").at("path") == "/plan");
    CHECK_FALSE(fs::exists(invalid_csv));

    const auto wrong_extension = fixture.call(
        "frequency_plan_export", OrderedJson{{"plan", plan}, {"path", temp.path("plan.txt")}});
    CHECK(errorFor(wrong_extension).at("details").at("path") == "/path");
    const auto relative =
        fixture.call("frequency_plan_export", OrderedJson{{"plan", plan}, {"path", "plan.csv"}});
    CHECK(errorFor(relative).at("details").at("path") == "/path");
    const auto missing_folder =
        fixture.call("frequency_plan_export",
                     OrderedJson{{"plan", plan}, {"path", temp.path("missing/plan.csv")}});
    CHECK(errorFor(missing_folder).at("details").at("path") == "/path");

    OrderedJson unknown = plan;
    unknown["extra"] = true;
    const auto unknown_key = fixture.call(
        "frequency_plan_export", OrderedJson{{"plan", unknown}, {"path", temp.path("x.csv")}});
    CHECK(errorFor(unknown_key).at("details").at("path") == "/plan/extra");

    // The saved plan is used when plan is omitted; an invalid saved plan reports /plan.
    fixture.host.frequency_plan->lo_Hz = 4.0e9;
    const auto saved_invalid_csv = temp.path("saved-invalid.csv");
    const auto saved_invalid =
        fixture.call("frequency_plan_export", OrderedJson{{"path", saved_invalid_csv}});
    CHECK(errorFor(saved_invalid).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(saved_invalid).at("details").at("path") == "/plan");
    CHECK_FALSE(fs::exists(saved_invalid_csv));

    fixture.host.frequency_plan.reset();
    const auto unavailable =
        fixture.call("frequency_plan_export", OrderedJson{{"path", temp.path("saved.csv")}});
    CHECK(errorFor(unavailable).at("code") == "INTERNAL");
}

TEST_CASE("filter_synthesis returns ladder elements, metrics, and order hints",
          "[agent_api][filter_synthesis]") {
    ApiFixture fixture;
    const auto result = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                     {"response", "lowpass"},
                                                                     {"order", 5},
                                                                     {"cutoff_Hz", 100e6},
                                                                     {"stopband_Hz", 200e6},
                                                                     {"rejection_dB", 40.0}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(result.structured.at("valid") == true);
    CHECK(result.structured.at("error").get<std::string>().empty());
    const auto &design = result.structured.at("design");
    CHECK(design.at("family") == "butterworth");
    CHECK(design.at("response") == "lowpass");
    CHECK(design.at("requested_order") == 5);
    CHECK(design.at("order") == 5);
    CHECK(design.at("elements").size() == 5);
    CHECK(design.at("elements").at(0).at("kind") == "shunt_capacitor");
    CHECK(result.structured.at("metrics").at("dc_loss_db").get<double>() == Catch::Approx(0.0));
    CHECK(result.structured.at("metrics").at("insertion_loss_db").get<double>() ==
          Catch::Approx(3.0103).margin(0.01));
    CHECK(result.structured.at("metrics").at("has_stopband") == true);
    CHECK(result.structured.at("order_for_rejection") == 7);

    const auto defaults = fixture.call("filter_synthesis");
    REQUIRE_FALSE(defaults.is_error);
    CHECK(defaults.structured.at("valid") == true);
    CHECK(defaults.structured.at("design").at("family") == "butterworth");
    CHECK(defaults.structured.at("design").at("response") == "lowpass");
    CHECK(defaults.structured.at("order_for_rejection").is_null());

    const auto highpass = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                       {"response", "highpass"},
                                                                       {"order", 3},
                                                                       {"cutoff_Hz", 100e6}});
    REQUIRE_FALSE(highpass.is_error);
    CHECK(highpass.structured.at("valid") == true);
    CHECK(highpass.structured.at("metrics").at("dc_loss_db").is_null());

    const auto bandpass = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                       {"response", "bandpass"},
                                                                       {"order", 3},
                                                                       {"low_cutoff_Hz", 100e6},
                                                                       {"high_cutoff_Hz", 200e6}});
    REQUIRE_FALSE(bandpass.is_error);
    CHECK(bandpass.structured.at("valid") == true);
    CHECK(bandpass.structured.at("design").at("cutoff_Hz").get<double>() ==
          Catch::Approx(std::sqrt(100e6 * 200e6)));
    CHECK_FALSE(bandpass.structured.at("design").at("elements").empty());

    const auto invalid = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                      {"response", "bandpass"},
                                                                      {"order", 3},
                                                                      {"low_cutoff_Hz", 200e6},
                                                                      {"high_cutoff_Hz", 100e6}});
    REQUIRE_FALSE(invalid.is_error);
    CHECK(invalid.structured.at("valid") == false);
    CHECK_FALSE(invalid.structured.at("error").get<std::string>().empty());
    CHECK(invalid.structured.at("metrics").is_null());
    CHECK(invalid.structured.at("design").at("elements").empty());
}

TEST_CASE("filter_synthesis suppresses stopband metrics outside the stopband",
          "[agent_api][filter_synthesis]") {
    ApiFixture fixture;
    const auto inside = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                     {"response", "lowpass"},
                                                                     {"order", 5},
                                                                     {"cutoff_Hz", 100e6},
                                                                     {"stopband_Hz", 50e6},
                                                                     {"rejection_dB", 40.0}});
    REQUIRE_FALSE(inside.is_error);
    CHECK(inside.structured.at("valid") == true);
    CHECK(inside.structured.at("metrics").at("has_stopband") == false);
    CHECK(inside.structured.at("metrics").at("stopband_rejection_db").is_null());
    CHECK(inside.structured.at("order_for_rejection") == 0);

    const auto extreme = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                      {"response", "lowpass"},
                                                                      {"order", 5},
                                                                      {"cutoff_Hz", 100e6},
                                                                      {"stopband_Hz", 1e308},
                                                                      {"rejection_dB", 40.0}});
    REQUIRE_FALSE(extreme.is_error);
    CHECK(extreme.structured.at("valid") == true);
    CHECK(extreme.structured.at("metrics").at("has_stopband") == false);
    CHECK(extreme.structured.at("metrics").at("stopband_rejection_db").is_null());
    CHECK(extreme.structured.at("order_for_rejection") == 0);

    // A genuine stopband still reports the reading and order hint.
    const auto stopband = fixture.call("filter_synthesis", OrderedJson{{"family", "butterworth"},
                                                                       {"response", "lowpass"},
                                                                       {"order", 5},
                                                                       {"cutoff_Hz", 100e6},
                                                                       {"stopband_Hz", 200e6},
                                                                       {"rejection_dB", 40.0}});
    REQUIRE_FALSE(stopband.is_error);
    CHECK(stopband.structured.at("metrics").at("has_stopband") == true);
    CHECK(stopband.structured.at("metrics").at("stopband_rejection_db").is_number());
    CHECK(stopband.structured.at("order_for_rejection") == 7);
}

TEST_CASE("filter_synthesis rejects out-of-range arguments with stable paths",
          "[agent_api][filter_synthesis]") {
    ApiFixture fixture;
    const auto expectPath = [&](OrderedJson arguments, const char *path) {
        CAPTURE(path);
        const auto result = fixture.call("filter_synthesis", std::move(arguments));
        CHECK(errorFor(result).at("code") == "INVALID_ARGUMENT");
        CHECK(errorFor(result).at("details").at("path") == path);
    };
    expectPath(OrderedJson{{"family", "chebyshev"}, {"order", 11}}, "/order");
    expectPath(OrderedJson{{"order", 0}}, "/order");
    expectPath(OrderedJson{{"family", "chebyshev"}, {"passband_ripple_dB", 0.001}},
               "/passband_ripple_dB");
    expectPath(OrderedJson{{"family", "elliptic"}, {"stopband_attenuation_dB", 81}},
               "/stopband_attenuation_dB");
    expectPath(OrderedJson{{"impedance_ohm", 0.0}}, "/impedance_ohm");
    expectPath(OrderedJson{{"cutoff_Hz", 0.0}}, "/cutoff_Hz");
    expectPath(OrderedJson{{"cutoff_Hz", 21e9}}, "/cutoff_Hz");
    expectPath(OrderedJson{{"stopband_Hz", -1.0}}, "/stopband_Hz");
    expectPath(OrderedJson{{"rejection_dB", 40.0}}, "/rejection_dB");
    expectPath(OrderedJson{{"family", "gaussian"}}, "/family");
    expectPath(OrderedJson{{"response", "notch"}}, "/response");
    expectPath(OrderedJson{{"bogus", 1}}, "/bogus");
}

TEST_CASE("filter_synthesis_export writes a project-library part",
          "[agent_api][filter_synthesis]") {
    ApiFixture fixture;
    const auto exported =
        fixture.call("filter_synthesis_export", OrderedJson{{"family", "butterworth"},
                                                            {"response", "lowpass"},
                                                            {"order", 5},
                                                            {"cutoff_Hz", 100e6},
                                                            {"part_number", "API-LPF-5"},
                                                            {"manufacturer", "ApiCo"},
                                                            {"description", "API filter"}});
    REQUIRE_FALSE(exported.is_error);
    CHECK(exported.structured.at("epoch") == fixture.api.epoch());
    CHECK(exported.structured.at("part_number") == "API-LPF-5");
    CHECK(exported.structured.at("manufacturer") == "ApiCo");
    CHECK(exported.structured.at("library_path") == "filters/ApiCo/API-LPF-5.json");
    CHECK(exported.structured.at("data_path") == "filters/ApiCo/API-LPF-5.s2p");
    const fs::path root(fixture.host.project_library_root);
    const fs::path definition = root / "filters/ApiCo/API-LPF-5.json";
    const fs::path data = root / "filters/ApiCo/API-LPF-5.s2p";
    REQUIRE(fs::exists(definition));
    REQUIRE(fs::exists(data));
    const std::string json_text = readText(definition);
    CHECK(json_text.find("\"type\": \"filter\"") != std::string::npos);
    CHECK(json_text.find("\"filter_type\": \"LPF\"") != std::string::npos);
    CHECK(readText(data).find("# Hz S RI R 50") != std::string::npos);
    CHECK(fixture.host.library_refreshes == 1);

    // An existing part is refused without overwriting or refreshing.
    const auto duplicate =
        fixture.call("filter_synthesis_export", OrderedJson{{"family", "butterworth"},
                                                            {"order", 5},
                                                            {"cutoff_Hz", 100e6},
                                                            {"part_number", "API-LPF-5"},
                                                            {"manufacturer", "ApiCo"}});
    CHECK(errorFor(duplicate).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(duplicate).at("details").at("path") == "/part_number");
    CHECK(fixture.host.library_refreshes == 1);

    const auto blank = fixture.call("filter_synthesis_export", OrderedJson{{"part_number", "   "}});
    CHECK(errorFor(blank).at("details").at("path") == "/part_number");

    const auto long_part = fixture.call("filter_synthesis_export",
                                        OrderedJson{{"part_number", std::string(129, 'A')}});
    CHECK(errorFor(long_part).at("details").at("path") == "/part_number");

    const auto long_description = fixture.call(
        "filter_synthesis_export",
        OrderedJson{{"part_number", "API-LONG"}, {"description", std::string(1025, 'd')}});
    CHECK(errorFor(long_description).at("details").at("path") == "/description");

    const auto invalid_design =
        fixture.call("filter_synthesis_export", OrderedJson{{"response", "bandpass"},
                                                            {"order", 3},
                                                            {"low_cutoff_Hz", 200e6},
                                                            {"high_cutoff_Hz", 100e6},
                                                            {"part_number", "API-BAD"}});
    CHECK(errorFor(invalid_design).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(invalid_design).at("details").at("path") == "/");
    CHECK_FALSE(fs::exists(root / "filters/unknown/API-BAD.json"));

    ApiFixture bare;
    bare.host.project_library_root = "";
    const auto unavailable =
        bare.call("filter_synthesis_export", OrderedJson{{"part_number", "API-NO-ROOT"}});
    CHECK(errorFor(unavailable).at("code") == "INTERNAL");
    CHECK(bare.host.library_refreshes == 0);
}

TEST_CASE("filter_synthesis_export refuses linked library directories",
          "[agent_api][filter_synthesis]") {
    ApiFixture fixture;
    PlanningTempDir temp("lib_links");
    for (int placement = 0; placement < 3; ++placement) {
        CAPTURE(placement);
        const fs::path case_dir = temp.dir / ("case_" + std::to_string(placement));
        const fs::path outside = case_dir / "outside";
        const fs::path root = case_dir / "lib";
        fs::create_directories(outside);
        fs::path link;
        if (placement == 0) {
            link = root;
        } else if (placement == 1) {
            fs::create_directories(root);
            link = root / "filters";
        } else {
            fs::create_directories(root / "filters");
            link = root / "filters" / "Evil";
        }
        if (!createLinkedDirectory(link, outside))
            SKIP("directory links are unavailable on this machine");
        LinkedDirectoryGuard guard{link};
        fixture.host.project_library_root = root.string();
        fixture.host.library_refreshes = 0;

        const auto result =
            fixture.call("filter_synthesis_export",
                         OrderedJson{{"part_number", "JUNC-1"}, {"manufacturer", "Evil"}});
        CHECK(errorFor(result).at("code") == "INTERNAL");
        CHECK(fs::is_empty(outside));
        CHECK(fixture.host.library_refreshes == 0);
    }
}

TEST_CASE("pfb_filter_design reports metrics, verdict, recommendation, and quantization",
          "[agent_api][pfb]") {
    ApiFixture fixture;
    const auto result = fixture.call("pfb_filter_design");
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(result.structured.at("channels_M") == 32);
    CHECK(result.structured.at("taps_per_branch_K") == 8);
    CHECK(result.structured.at("kaiser_beta").get<double>() == Catch::Approx(8.0));
    CHECK(result.structured.at("target_rejection_db").get<double>() == Catch::Approx(80.0));
    CHECK(result.structured.at("format") == "float64");
    CHECK(result.structured.at("total_taps") == 256);
    CHECK(result.structured.at("metrics").at("total_taps") == 256);
    CHECK(result.structured.at("metrics").at("far_floor_db").is_number());
    const std::string verdict = result.structured.at("verdict");
    CHECK((verdict == "meets" || verdict == "within_10db" || verdict == "misses"));
    CHECK(result.structured.at("guidance").is_string());
    CHECK(result.structured.at("recommendation").at("searched") == true);
    CHECK(result.structured.at("quantization").at("format") == "float64");
    CHECK(result.structured.at("quantization").at("valid") == true);
    CHECK(result.structured.at("quantization").at("metrics").at("total_taps") == 256);

    const auto int16 = fixture.call("pfb_filter_design", OrderedJson{{"channels_M", 16},
                                                                     {"taps_per_branch_K", 4},
                                                                     {"kaiser_beta", 6.0},
                                                                     {"target_rejection_db", 60.0},
                                                                     {"format", "int16"}});
    REQUIRE_FALSE(int16.is_error);
    CHECK(int16.structured.at("channels_M") == 16);
    CHECK(int16.structured.at("taps_per_branch_K") == 4);
    CHECK(int16.structured.at("total_taps") == 64);
    CHECK(int16.structured.at("format") == "int16");
    CHECK(int16.structured.at("quantization").at("valid") == true);
    CHECK(int16.structured.at("quantization").at("metrics").at("total_taps") == 64);

    const auto expectPath = [&](OrderedJson arguments, const char *path) {
        CAPTURE(path);
        const auto invalid = fixture.call("pfb_filter_design", std::move(arguments));
        CHECK(errorFor(invalid).at("code") == "INVALID_ARGUMENT");
        CHECK(errorFor(invalid).at("details").at("path") == path);
    };
    expectPath(OrderedJson{{"channels_M", 1}}, "/channels_M");
    expectPath(OrderedJson{{"channels_M", 2049}}, "/channels_M");
    expectPath(OrderedJson{{"taps_per_branch_K", 65}}, "/taps_per_branch_K");
    expectPath(OrderedJson{{"kaiser_beta", 20.5}}, "/kaiser_beta");
    expectPath(OrderedJson{{"target_rejection_db", 19.0}}, "/target_rejection_db");
    expectPath(OrderedJson{{"format", "int32"}}, "/format");
    expectPath(OrderedJson{{"bogus", 1}}, "/bogus");
}

TEST_CASE("pfb_export_coefficients writes coefficient text with path rules", "[agent_api][pfb]") {
    ApiFixture fixture;
    PlanningTempDir temp("pfb_export");
    const auto path = temp.path("taps.txt");
    const auto exported =
        fixture.call("pfb_export_coefficients", OrderedJson{{"channels_M", 32},
                                                            {"taps_per_branch_K", 8},
                                                            {"kaiser_beta", 8.0},
                                                            {"format", "float64"},
                                                            {"path", path}});
    REQUIRE_FALSE(exported.is_error);
    CHECK(exported.structured.at("epoch") == fixture.api.epoch());
    CHECK(exported.structured.at("path") == fs::path(path).lexically_normal().string());
    CHECK(exported.structured.at("format") == "float64");
    CHECK(exported.structured.at("tap_count") == 256);
    CHECK(exported.structured.at("bytes") == fs::file_size(path));
    const std::string text = readText(path);
    CHECK(text.rfind("# format=float64;", 0) == 0);
    std::size_t lines = 0;
    for (const char character : text)
        lines += character == '\n' ? 1u : 0u;
    CHECK(lines == 257);

    const auto existing =
        fixture.call("pfb_export_coefficients", OrderedJson{{"format", "float64"}, {"path", path}});
    CHECK(errorFor(existing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(existing).at("details").at("path") == "/overwrite");
    const auto replaced =
        fixture.call("pfb_export_coefficients",
                     OrderedJson{{"format", "int16"}, {"path", path}, {"overwrite", true}});
    REQUIRE_FALSE(replaced.is_error);
    CHECK(replaced.structured.at("format") == "int16");
    CHECK(readText(path).rfind("# format=int16;", 0) == 0);

    const auto uint32 = temp.path("taps-u32.txt");
    const auto u32_export = fixture.call(
        "pfb_export_coefficients",
        OrderedJson{
            {"channels_M", 4}, {"taps_per_branch_K", 2}, {"format", "uint32"}, {"path", uint32}});
    REQUIRE_FALSE(u32_export.is_error);
    CHECK(u32_export.structured.at("tap_count") == 8);
    CHECK(readText(uint32).rfind("# format=uint32;", 0) == 0);

    const auto wrong_extension =
        fixture.call("pfb_export_coefficients", OrderedJson{{"path", temp.path("taps.dat")}});
    CHECK(errorFor(wrong_extension).at("details").at("path") == "/path");
    const auto relative =
        fixture.call("pfb_export_coefficients", OrderedJson{{"path", "taps.txt"}});
    CHECK(errorFor(relative).at("details").at("path") == "/path");
    const auto missing_folder = fixture.call("pfb_export_coefficients",
                                             OrderedJson{{"path", temp.path("missing/taps.txt")}});
    CHECK(errorFor(missing_folder).at("details").at("path") == "/path");
}

TEST_CASE("design_report_export routes through the host and enforces output paths",
          "[agent_api][design_report]") {
    ApiFixture fixture;
    PlanningTempDir temp("report");
    const fs::path html = temp.dir / "report.html";
    const auto exported =
        fixture.call("design_report_export", OrderedJson{{"path", html.string()}});
    REQUIRE_FALSE(exported.is_error);
    CHECK(exported.structured.at("epoch") == fixture.api.epoch());
    CHECK(exported.structured.at("path") == html.lexically_normal().string());
    CHECK(exported.structured.at("csv_path") == (temp.dir / "report.csv").string());
    CHECK(exported.structured.at("dependencies_path") ==
          (temp.dir / "report.dependencies.json").string());
    REQUIRE(fixture.host.report_paths.size() == 1);
    CHECK(fixture.host.report_paths.front() == html.lexically_normal().string());

    {
        std::ofstream(html) << "old";
    }
    const auto existing =
        fixture.call("design_report_export", OrderedJson{{"path", html.string()}});
    CHECK(errorFor(existing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(existing).at("details").at("path") == "/overwrite");
    const auto replaced = fixture.call("design_report_export",
                                       OrderedJson{{"path", html.string()}, {"overwrite", true}});
    REQUIRE_FALSE(replaced.is_error);
    CHECK(fixture.host.report_paths.size() == 2);

    // A companion file that exists also needs overwrite.
    PlanningTempDir companion("report_companion");
    const fs::path other_html = companion.dir / "review.html";
    {
        std::ofstream(companion.dir / "review.csv") << "old";
    }
    const auto companion_existing =
        fixture.call("design_report_export", OrderedJson{{"path", other_html.string()}});
    CHECK(errorFor(companion_existing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(companion_existing).at("details").at("path") == "/overwrite");

    fixture.host.report_export_succeeds = false;
    fixture.host.report_export_error = "disk full";
    const auto failed = fixture.call("design_report_export",
                                     OrderedJson{{"path", (temp.dir / "failed.html").string()}});
    CHECK(errorFor(failed).at("code") == "INTERNAL");
    CHECK(errorFor(failed).at("message").get<std::string>().find("disk full") != std::string::npos);

    const auto wrong_extension =
        fixture.call("design_report_export", OrderedJson{{"path", temp.path("report.txt")}});
    CHECK(errorFor(wrong_extension).at("details").at("path") == "/path");
    const auto relative =
        fixture.call("design_report_export", OrderedJson{{"path", "report.html"}});
    CHECK(errorFor(relative).at("details").at("path") == "/path");
    const auto missing_folder = fixture.call(
        "design_report_export", OrderedJson{{"path", temp.path("missing/report.html")}});
    CHECK(errorFor(missing_folder).at("details").at("path") == "/path");
    const fs::path folder_target = temp.dir / "folder.html";
    fs::create_directories(folder_target);
    const auto folder =
        fixture.call("design_report_export", OrderedJson{{"path", folder_target.string()}});
    CHECK(errorFor(folder).at("details").at("path") == "/path");
}
