#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#if __has_include("imgui.h") || __has_include("circuit_runtime.h") ||                              \
                                              __has_include("editor_commands.h")
#error "agent_protocol must stay independent of the simulator and the UI"
#endif

#include "agent_catalog.h"

#include "agent_endpoint.h"
#include "agent_errors.h"
#include "agent_socket.h"
#include "agent_token.h"
#include "agent_wire.h"
#include "test_temp_paths.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <latch>
#include <set>
#include <system_error>
#include <thread>
#include <type_traits>
#include <vector>
#ifdef _WIN32
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

TEST_CASE("Line reader splits complete and partial lines and strips one CR", "[agent_protocol]") {
    CHECK(kAgentWireProtocol == "rfsim-agent/1");
    CHECK(kAgentMaxLineBytes == (std::size_t{1} << 20));
    AgentLineReader reader;
    std::string line;

    reader.append("a\r\nb");
    REQUIRE(reader.next(line) == AgentLineReader::Next::Line);
    CHECK(line == "a");
    CHECK(reader.next(line) == AgentLineReader::Next::NeedMore);

    reader.append("\n");
    REQUIRE(reader.next(line) == AgentLineReader::Next::Line);
    CHECK(line == "b");
    CHECK(reader.next(line) == AgentLineReader::Next::NeedMore);

    reader.append("hel");
    CHECK(reader.next(line) == AgentLineReader::Next::NeedMore);
    reader.append("lo\n");
    REQUIRE(reader.next(line) == AgentLineReader::Next::Line);
    CHECK(line == "hello");
}

TEST_CASE("An oversized line is reported once before the reader resynchronizes",
          "[agent_protocol]") {
    AgentLineReader reader{4};
    std::string line;

    reader.append("12345");
    CHECK(reader.next(line) == AgentLineReader::Next::Oversized);
    CHECK(reader.next(line) == AgentLineReader::Next::NeedMore);

    reader.append("6\nok\n");
    REQUIRE(reader.next(line) == AgentLineReader::Next::Line);
    CHECK(line == "ok");
    CHECK(reader.next(line) == AgentLineReader::Next::NeedMore);
}

TEST_CASE("Every agent error code maps to its protocol name", "[agent_protocol]") {
    constexpr std::array cases{
        std::pair{AgentErrorCode::InvalidArgument, std::string_view{"INVALID_ARGUMENT"}},
        std::pair{AgentErrorCode::NotFound, std::string_view{"NOT_FOUND"}},
        std::pair{AgentErrorCode::StaleEpoch, std::string_view{"STALE_EPOCH"}},
        std::pair{AgentErrorCode::UnknownType, std::string_view{"UNKNOWN_TYPE"}},
        std::pair{AgentErrorCode::UnknownPart, std::string_view{"UNKNOWN_PART"}},
        std::pair{AgentErrorCode::AmbiguousPart, std::string_view{"AMBIGUOUS_PART"}},
        std::pair{AgentErrorCode::ParamRejected, std::string_view{"PARAM_REJECTED"}},
        std::pair{AgentErrorCode::PathParamsUnsupported,
                  std::string_view{"PATH_PARAMS_UNSUPPORTED"}},
        std::pair{AgentErrorCode::LinkRejected, std::string_view{"LINK_REJECTED"}},
        std::pair{AgentErrorCode::NoMeasurement, std::string_view{"NO_MEASUREMENT"}},
        std::pair{AgentErrorCode::UnsavedChanges, std::string_view{"UNSAVED_CHANGES"}},
        std::pair{AgentErrorCode::Overloaded, std::string_view{"OVERLOADED"}},
        std::pair{AgentErrorCode::Busy, std::string_view{"BUSY"}},
        std::pair{AgentErrorCode::SimulatorUnavailable, std::string_view{"SIMULATOR_UNAVAILABLE"}},
        std::pair{AgentErrorCode::VersionMismatch, std::string_view{"VERSION_MISMATCH"}},
        std::pair{AgentErrorCode::Internal, std::string_view{"INTERNAL"}},
    };

    for (const auto &[code, expected] : cases) {
        CHECK(agentErrorCodeName(code) == expected);
    }
    CHECK(kAgentRpcErrorCode == -32000);
}

TEST_CASE("Agent error results use the common shape and omit unset optional fields",
          "[agent_protocol]") {
    AgentError error{AgentErrorCode::InvalidArgument, "invalid input"};

    CHECK((agentErrorJson(error) ==
           nlohmann::json{{"code", "INVALID_ARGUMENT"}, {"message", "invalid input"}}));

    const AgentToolResult with_epoch = agentErrorResult(error, 3);
    REQUIRE(with_epoch.is_error);
    REQUIRE(with_epoch.structured.is_object());
    CHECK(with_epoch.structured.size() == 2);
    CHECK(with_epoch.structured.at("epoch") == 3);
    CHECK(with_epoch.structured.at("error") == agentErrorJson(error));
    CHECK_FALSE(with_epoch.structured.at("error").contains("hint"));
    CHECK_FALSE(with_epoch.structured.at("error").contains("op_index"));
    CHECK_FALSE(with_epoch.structured.at("error").contains("details"));

    error.hint = "check the argument path";
    error.op_index = 2;
    error.details = {{"path", "params.gain_dB"}};
    const AgentToolResult without_epoch = agentErrorResult(error, std::nullopt);
    REQUIRE(without_epoch.is_error);
    CHECK(without_epoch.structured.at("epoch").is_null());
    CHECK(without_epoch.structured.at("error").at("code") == "INVALID_ARGUMENT");
    CHECK(without_epoch.structured.at("error").at("message") == "invalid input");
    CHECK(without_epoch.structured.at("error").at("hint") == "check the argument path");
    CHECK(without_epoch.structured.at("error").at("op_index") == 2);
    CHECK(without_epoch.structured.at("error").at("details").at("path") == "params.gain_dB");
}

TEST_CASE("Agent wire lines contain one serialized JSON message and a newline",
          "[agent_protocol]") {
    const std::string line = agentLine(nlohmann::json{{"method", "hello"}, {"id", 7}});
    CHECK(line == "{\"id\":7,\"method\":\"hello\"}\n");
}

TEST_CASE("Agent JSON nesting is bounded at 64 containers", "[agent_protocol]") {
    // Each level is moved into a new array, so building the fixture never recurses.
    const auto nested = [](std::size_t containers) {
        nlohmann::ordered_json value = nlohmann::ordered_json::array();
        for (std::size_t level = 1; level < containers; ++level) {
            nlohmann::ordered_json outer = nlohmann::ordered_json::array();
            outer.push_back(std::move(value));
            value = std::move(outer);
        }
        return value;
    };
    CHECK(agentJsonDepthWithin(nlohmann::ordered_json{{"scalar", 1}}));
    CHECK(agentJsonDepthWithin(nested(kAgentMaxJsonDepth)));
    CHECK_FALSE(agentJsonDepthWithin(nested(kAgentMaxJsonDepth + 1)));
    CHECK_FALSE(agentJsonDepthWithin(nested(200000)));
}

TEST_CASE("Non-finite numbers encode as null and finite numbers stay numeric", "[agent_protocol]") {
    CHECK(agentNumber(12.5) == nlohmann::json(12.5));
    CHECK(agentNumber(std::numeric_limits<double>::quiet_NaN()).is_null());
    CHECK(agentNumber(std::numeric_limits<double>::infinity()).is_null());
    CHECK(agentNumber(-std::numeric_limits<double>::infinity()).is_null());
}

TEST_CASE("Generated agent tokens are 64 lowercase hex characters and differ", "[agent_protocol]") {
    const auto first = generateAgentToken();
    const auto second = generateAgentToken();
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());

    CHECK(first->size() == 64);
    CHECK(second->size() == 64);

    const auto is_lowercase_hex = [](std::string_view token) {
        return std::all_of(token.begin(), token.end(), [](char character) {
            return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
        });
    };
    CHECK(is_lowercase_hex(*first));
    CHECK(is_lowercase_hex(*second));
    CHECK(*first != *second);
}

TEST_CASE("Agent token comparison checks exact values", "[agent_protocol]") {
    const std::string token = "0123456789abcdef";
    CHECK(agentTokensEqual(token, token));

    std::string changed = token;
    changed[7] = 'f';
    CHECK_FALSE(agentTokensEqual(token, changed));

    CHECK_FALSE(agentTokensEqual(token, std::string_view{token}.substr(0, token.size() - 1)));
    CHECK_FALSE(agentTokensEqual(token, token + "0"));
}

namespace {

class ScopedScratchDirectory {
  public:
    ScopedScratchDirectory() {
        static std::atomic<unsigned long long> next{0};
        m_path = std::filesystem::temp_directory_path() /
                 ("rfsim-agent-protocol-" + test_temp_paths::processTag() + "-" +
                  std::to_string(next.fetch_add(1)));
        std::filesystem::create_directories(m_path);
    }

    ~ScopedScratchDirectory() {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }

    const std::filesystem::path &path() const { return m_path; }

  private:
    std::filesystem::path m_path;
};

AgentEndpoint sampleEndpoint() {
    AgentEndpoint endpoint;
    endpoint.port = 43210;
    endpoint.bridge_token = std::string(64, 'a');
    endpoint.gui_token = std::string(64, 'b');
#ifdef _WIN32
    endpoint.pid = static_cast<long long>(GetCurrentProcessId());
#else
    endpoint.pid = static_cast<long long>(getpid());
#endif
    endpoint.app_version = "1.2.3";
    endpoint.catalog_version = 1;
    return endpoint;
}

#ifdef _WIN32
bool hasProtectedOwnerOnlyDacl(const std::filesystem::path &path, bool directory) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }

    DWORD token_size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &token_size);
    std::vector<std::byte> token_data(token_size);
    const bool token_ok =
        token_size != 0 &&
        GetTokenInformation(token, TokenUser, token_data.data(), token_size, &token_size);
    CloseHandle(token);
    if (!token_ok) {
        return false;
    }
    const PSID current_user = reinterpret_cast<const TOKEN_USER *>(token_data.data())->User.Sid;

    auto native_path = path.native();
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD security_result = GetNamedSecurityInfoW(
        native_path.data(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &owner, nullptr, &dacl, nullptr, &descriptor);
    if (security_result != ERROR_SUCCESS) {
        return false;
    }

    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    ACL_SIZE_INFORMATION acl_info{};
    bool valid = GetSecurityDescriptorControl(descriptor, &control, &revision) &&
                 (control & SE_DACL_PROTECTED) != 0 && owner != nullptr &&
                 EqualSid(owner, current_user) && dacl != nullptr &&
                 GetAclInformation(dacl, &acl_info, sizeof(acl_info), AclSizeInformation) &&
                 acl_info.AceCount == 1;
    if (valid) {
        void *ace = nullptr;
        valid = GetAce(dacl, 0, &ace) != FALSE;
        if (valid) {
            const auto *header = static_cast<const ACE_HEADER *>(ace);
            valid =
                header->AceType == ACCESS_ALLOWED_ACE_TYPE &&
                header->AceFlags == (directory ? (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE) : 0);
            if (valid) {
                const auto *allow = static_cast<const ACCESS_ALLOWED_ACE *>(ace);
                valid = allow->Mask == FILE_ALL_ACCESS &&
                        EqualSid(const_cast<DWORD *>(&allow->SidStart), current_user);
            }
        }
    }
    LocalFree(descriptor);
    return valid;
}

std::string utf8FromWide(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int length =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(length), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), result.data(), length, nullptr,
                            nullptr) != length) {
        return {};
    }
    return result;
}
#endif

} // namespace

TEST_CASE("Agent install keys use the FNV-1a reference vectors and canonical executable directory",
          "[agent_protocol]") {
    CHECK(fnv1a64Hex("") == "cbf29ce484222325");
    CHECK(fnv1a64Hex("a") == "af63dc4c8601ec8c");
    CHECK(fnv1a64Hex("foobar") == "85944171f73967e8");

    ScopedScratchDirectory scratch;
    const auto canonical = std::filesystem::weakly_canonical(scratch.path());
#ifdef _WIN32
    auto native_path = canonical.native();
    const DWORD path_size = static_cast<DWORD>(native_path.size());
    REQUIRE(CharLowerBuffW(native_path.data(), path_size) == path_size);
    const std::string encoded_path = utf8FromWide(native_path);
#else
    const std::string encoded_path = canonical.native();
#endif
    const std::string install_key = agentInstallKey(scratch.path());
    REQUIRE(install_key.size() == 16);
    CHECK(install_key == fnv1a64Hex(encoded_path));
    CHECK(std::all_of(install_key.begin(), install_key.end(), [](char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
    }));
    CHECK(agentEndpointFileName(install_key) ==
          std::filesystem::path("agent-endpoint-" + install_key + ".json"));
}

TEST_CASE("Agent endpoint round-trips the exact protocol JSON without a temp artifact",
          "[agent_protocol]") {
    ScopedScratchDirectory scratch;
    const auto directory = scratch.path() / "private";
    const auto file = directory / "agent-endpoint-test.json";
    std::string error;
    REQUIRE(ensurePrivateDirectory(directory, &error));

    const auto endpoint = sampleEndpoint();
    REQUIRE(writeAgentEndpoint(file, endpoint, &error));
    const auto loaded = readAgentEndpoint(file, &error);
    REQUIRE(loaded.has_value());
    CHECK(loaded->port == endpoint.port);
    CHECK(loaded->bridge_token == endpoint.bridge_token);
    CHECK(loaded->gui_token == endpoint.gui_token);
    CHECK(loaded->pid == endpoint.pid);
    CHECK(loaded->app_version == endpoint.app_version);
    CHECK(loaded->catalog_version == endpoint.catalog_version);

    std::ifstream input(file, std::ios::binary);
    REQUIRE(input.good());
    const auto json = nlohmann::json::parse(input);
    const std::set<std::string> expected_keys{
        "protocol", "port", "bridge_token", "gui_token", "pid", "app_version", "catalog_version"};
    std::set<std::string> actual_keys;
    for (const auto &[key, value] : json.items()) {
        static_cast<void>(value);
        actual_keys.insert(key);
    }
    CHECK(json.at("protocol") == "rfsim-agent/1");
    CHECK(actual_keys == expected_keys);

    for (const auto &entry : std::filesystem::directory_iterator(directory)) {
        CHECK(entry.path() == file);
    }
}

TEST_CASE("Agent endpoint paths preserve non-ASCII directory names", "[agent_protocol]") {
    ScopedScratchDirectory scratch;
    const auto directory = scratch.path() / std::filesystem::path{u8"rf-sim-é-測試"};
    const auto endpoint_dir = directory / "private";
    const auto file = endpoint_dir / "agent-endpoint-test.json";
    std::string error;
    REQUIRE(ensurePrivateDirectory(endpoint_dir, &error));
    REQUIRE(writeAgentEndpoint(file, sampleEndpoint(), &error));

    const auto loaded = readAgentEndpoint(file, &error);
    REQUIRE(loaded.has_value());
    CHECK(loaded->gui_token == sampleEndpoint().gui_token);
}

TEST_CASE("Agent endpoint directories and files are owner-only", "[agent_protocol]") {
    ScopedScratchDirectory scratch;
    const auto directory = scratch.path() / "private";
    std::string error;
    REQUIRE(ensurePrivateDirectory(directory, &error));

#ifdef _WIN32
    CHECK(hasProtectedOwnerOnlyDacl(directory, true));
#elif defined(__ftl_windows__)
    // FTLC's Windows runtime reports fixed 0755 directory modes and ignores chmod().
    struct stat directory_status {};
    REQUIRE(stat(directory.c_str(), &directory_status) == 0);
    CHECK(directory_status.st_uid == geteuid());
#else
    struct stat directory_status {};
    REQUIRE(stat(directory.c_str(), &directory_status) == 0);
    CHECK(directory_status.st_uid == geteuid());
    CHECK((directory_status.st_mode & 0777) == 0700);
#endif

    const auto endpoint_file = directory / "agent-endpoint-secure.json";
    REQUIRE(writeAgentEndpoint(endpoint_file, sampleEndpoint(), &error));
#ifdef _WIN32
    CHECK(hasProtectedOwnerOnlyDacl(endpoint_file, false));
#elif defined(__ftl_windows__)
    // FTLC's Windows runtime reports fixed 0644 file modes and ignores chmod().
    struct stat file_status {};
    REQUIRE(stat(endpoint_file.c_str(), &file_status) == 0);
    CHECK(file_status.st_uid == geteuid());
#else
    struct stat file_status {};
    REQUIRE(stat(endpoint_file.c_str(), &file_status) == 0);
    CHECK(file_status.st_uid == geteuid());
    CHECK((file_status.st_mode & 0777) == 0600);
#endif

    const auto unsafe_directory = scratch.path() / "unsafe-directory";
    std::filesystem::create_directory(unsafe_directory);
#ifdef _WIN32
    CHECK_FALSE(ensurePrivateDirectory(unsafe_directory, &error));
#elif !defined(__ftl_windows__)
    REQUIRE(chmod(unsafe_directory.c_str(), 0755) == 0);
    CHECK_FALSE(ensurePrivateDirectory(unsafe_directory, &error));
#endif

#if !defined(__ftl_windows__)
    const auto unsafe_file = directory / "unsafe-endpoint.json";
    const auto unsafe_endpoint = sampleEndpoint();
    const nlohmann::json unsafe_json{{"protocol", "rfsim-agent/1"},
                                     {"port", unsafe_endpoint.port},
                                     {"bridge_token", unsafe_endpoint.bridge_token},
                                     {"gui_token", unsafe_endpoint.gui_token},
                                     {"pid", unsafe_endpoint.pid},
                                     {"app_version", unsafe_endpoint.app_version},
                                     {"catalog_version", unsafe_endpoint.catalog_version}};
    {
        std::ofstream output(unsafe_file, std::ios::binary);
        REQUIRE(output.good());
        output << unsafe_json.dump();
    }
#ifndef _WIN32
    REQUIRE(chmod(unsafe_file.c_str(), 0644) == 0);
#endif
    CHECK_FALSE(readAgentEndpoint(unsafe_file, &error).has_value());
    removeAgentEndpointIfOwned(unsafe_file, sampleEndpoint().gui_token);
    CHECK(std::filesystem::exists(unsafe_file));
#endif
}

TEST_CASE("Agent endpoint reads reject malformed JSON, fields, types, and ranges",
          "[agent_protocol]") {
    ScopedScratchDirectory scratch;
    const auto directory = scratch.path() / "private";
    const auto file = directory / "agent-endpoint-invalid.json";
    std::string error;
    REQUIRE(ensurePrivateDirectory(directory, &error));
    REQUIRE(writeAgentEndpoint(file, sampleEndpoint(), &error));

    std::ifstream input(file, std::ios::binary);
    REQUIRE(input.good());
    const auto valid = nlohmann::json::parse(input);
    input.close();

    auto wrong_protocol = valid;
    wrong_protocol["protocol"] = "rfsim-agent/2";
    auto wrong_type = valid;
    wrong_type["port"] = "43210";
    auto out_of_range = valid;
    out_of_range["port"] = 65536;
    auto extra_field = valid;
    extra_field["unexpected"] = true;
    auto missing_field = valid;
    missing_field.erase("gui_token");
    const std::vector<nlohmann::json> invalid_endpoints{wrong_protocol, wrong_type, out_of_range,
                                                        extra_field, missing_field};

    for (const auto &invalid : invalid_endpoints) {
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        REQUIRE(output.good());
        output << invalid.dump();
        output.close();
        REQUIRE(output.good());
        CHECK_FALSE(readAgentEndpoint(file, &error).has_value());
    }

    {
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        REQUIRE(output.good());
        output << "{";
    }
    CHECK_FALSE(readAgentEndpoint(file, &error).has_value());
}

TEST_CASE("Agent endpoint removal requires the matching GUI token", "[agent_protocol]") {
    ScopedScratchDirectory scratch;
    const auto directory = scratch.path() / "private";
    const auto file = directory / "agent-endpoint-owned.json";
    std::string error;
    REQUIRE(ensurePrivateDirectory(directory, &error));
    const auto endpoint = sampleEndpoint();
    REQUIRE(writeAgentEndpoint(file, endpoint, &error));

    CHECK_FALSE(removeAgentEndpointIfOwned(file, std::string(64, 'c')));
    CHECK(std::filesystem::exists(file));
    CHECK(removeAgentEndpointIfOwned(file, endpoint.gui_token));
    CHECK_FALSE(std::filesystem::exists(file));
}

#if !defined(_WIN32) && !defined(__ftl_windows__)
TEST_CASE("Endpoint replacement and stale-owner removal serialize on their parent directory",
          "[agent_protocol]") {
    ScopedScratchDirectory scratch;
    const auto directory = scratch.path() / "private";
    const auto file = directory / "agent-endpoint-race.json";
    std::string error;
    REQUIRE(ensurePrivateDirectory(directory, &error));

    const AgentEndpoint stale_endpoint = sampleEndpoint();
    AgentEndpoint replacement = stale_endpoint;
    replacement.gui_token = std::string(64, 'c');
    REQUIRE(writeAgentEndpoint(file, stale_endpoint, &error));

    const int directory_fd = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    REQUIRE(directory_fd >= 0);
    if (flock(directory_fd, LOCK_EX) != 0) {
        close(directory_fd);
        FAIL("could not acquire the parent-directory advisory lock");
    }

    std::latch calls_started{2};
    std::promise<bool> removal_promise;
    std::promise<bool> replacement_promise;
    auto removal_finished = removal_promise.get_future();
    auto replacement_finished = replacement_promise.get_future();
    std::thread remover([&] {
        calls_started.count_down();
        removal_promise.set_value(removeAgentEndpointIfOwned(file, stale_endpoint.gui_token));
    });
    std::thread writer([&] {
        calls_started.count_down();
        replacement_promise.set_value(writeAgentEndpoint(file, replacement, nullptr));
    });

    calls_started.wait();
    const auto removal_while_locked = removal_finished.wait_for(std::chrono::milliseconds{100});
    const auto replacement_while_locked =
        replacement_finished.wait_for(std::chrono::milliseconds{100});

    const int unlock_result = flock(directory_fd, LOCK_UN);
    close(directory_fd);
    static_cast<void>(removal_finished.get());
    const bool replacement_result = replacement_finished.get();
    remover.join();
    writer.join();

    CHECK(removal_while_locked == std::future_status::timeout);
    CHECK(replacement_while_locked == std::future_status::timeout);
    CHECK(unlock_result == 0);
    REQUIRE(replacement_result);

    const auto loaded = readAgentEndpoint(file, &error);
    REQUIRE(loaded.has_value());
    CHECK(loaded->gui_token == replacement.gui_token);
}
#endif

static_assert(!std::is_copy_constructible_v<AgentChannel>);
static_assert(std::is_move_constructible_v<AgentChannel>);
static_assert(!std::is_copy_constructible_v<AgentListener>);
static_assert(std::is_move_constructible_v<AgentListener>);

TEST_CASE("A loopback listener exchanges lines both ways", "[agent_protocol]") {
    std::string error;
    auto bound_listener = AgentListener::bindLoopback(&error);
    REQUIRE(bound_listener.has_value());
    AgentListener listener = std::move(*bound_listener);
    CHECK(listener.port() > 0);
    CHECK(bound_listener->port() == 0);

    auto connected = connectAgentLoopback(listener.port(), std::chrono::seconds{1}, &error);
    REQUIRE(connected.has_value());
    AgentChannel client = std::move(*connected);
    CHECK(client.isOpen());
    CHECK_FALSE(connected->isOpen());
    auto server = listener.accept(std::chrono::seconds{1});
    REQUIRE(server.has_value());
    CHECK(server->isOpen());

    CHECK(client.writeLine("hello server"));
    std::string line;
    REQUIRE(server->readLine(line, std::chrono::seconds{1}) == AgentReadStatus::Line);
    CHECK(line == "hello server");

    CHECK(server->writeLine("hello client"));
    REQUIRE(client.readLine(line, std::chrono::seconds{1}) == AgentReadStatus::Line);
    CHECK(line == "hello client");
    CHECK_FALSE(client.writeLine("two\nlines"));
}

TEST_CASE("Reads time out, report peer close, and flag oversized lines", "[agent_protocol]") {
    std::string error;
    auto listener = AgentListener::bindLoopback(&error);
    REQUIRE(listener.has_value());
    const auto accept_start = std::chrono::steady_clock::now();
    CHECK_FALSE(listener->accept(std::chrono::milliseconds{40}).has_value());
    const auto accept_elapsed = std::chrono::steady_clock::now() - accept_start;
    CHECK(accept_elapsed >= std::chrono::milliseconds{20});
    CHECK(accept_elapsed < std::chrono::seconds{2});

    auto client = connectAgentLoopback(listener->port(), std::chrono::seconds{1}, &error);
    REQUIRE(client.has_value());
    auto server = listener->accept(std::chrono::seconds{1});
    REQUIRE(server.has_value());

    std::string line;
    const auto read_start = std::chrono::steady_clock::now();
    CHECK(server->readLine(line, std::chrono::milliseconds{40}) == AgentReadStatus::Timeout);
    const auto read_elapsed = std::chrono::steady_clock::now() - read_start;
    CHECK(read_elapsed >= std::chrono::milliseconds{20});
    CHECK(read_elapsed < std::chrono::seconds{2});

    const std::string oversized(kAgentMaxLineBytes + 1, 'x');
    bool oversized_sent = false;
    bool recovery_sent = false;
    std::thread writer([&] {
        oversized_sent = client->writeLine(oversized);
        recovery_sent = client->writeLine("recovered");
    });

    const auto oversized_status = server->readLine(line, std::chrono::seconds{5});
    AgentReadStatus recovery_status = AgentReadStatus::Error;
    std::string recovered_line;
    if (oversized_status == AgentReadStatus::Oversized) {
        recovery_status = server->readLine(recovered_line, std::chrono::seconds{5});
    }
    if (oversized_status != AgentReadStatus::Oversized ||
        recovery_status != AgentReadStatus::Line) {
        server->close();
    }
    writer.join();

    CHECK(oversized_sent);
    CHECK(recovery_sent);
    CHECK(oversized_status == AgentReadStatus::Oversized);
    CHECK(recovery_status == AgentReadStatus::Line);
    CHECK(recovered_line == "recovered");

    client->close();
    CHECK(server->readLine(line, std::chrono::seconds{1}) == AgentReadStatus::Closed);
    CHECK_FALSE(server->isOpen());
}

TEST_CASE("A timed loopback write closes when its peer does not read", "[agent_protocol]") {
    std::string error;
    auto listener = AgentListener::bindLoopback(&error);
    REQUIRE(listener.has_value());
    auto peer = connectAgentLoopback(listener->port(), std::chrono::seconds{1}, &error);
    REQUIRE(peer.has_value());
    auto server = listener->accept(std::chrono::seconds{1});
    REQUIRE(server.has_value());

    const std::string payload(16u * 1024u * 1024u, 'x');
    const auto timeout = std::chrono::milliseconds{100};
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(server->writeLine(payload, timeout));
    const auto elapsed = std::chrono::steady_clock::now() - start;

    CHECK(elapsed >= timeout / 2);
    CHECK(elapsed < timeout + std::chrono::seconds{1});
    CHECK_FALSE(server->isOpen());
}

TEST_CASE("Connecting to a closed port is refused without waiting out the timeout",
          "[agent_protocol]") {
    std::string error;
    auto listener = AgentListener::bindLoopback(&error);
    REQUIRE(listener.has_value());
    const int closed_port = listener->port();
    listener->close();

    const auto start = std::chrono::steady_clock::now();
    auto client = connectAgentLoopback(closed_port, std::chrono::seconds{10}, &error);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    CHECK_FALSE(client.has_value());
    CHECK(error.starts_with("connect loopback"));
    CHECK(error.find("timed out") == std::string::npos);
    CHECK(elapsed < std::chrono::seconds{5});
}

namespace {

bool schemaUsesOnlyAllowedKeywords(const nlohmann::json &schema) {
    static const std::set<std::string, std::less<>> allowed{
        "type",     "properties", "required",    "additionalProperties",
        "items",    "minItems",   "maxItems",    "minimum",
        "maximum",  "enum",       "const",       "pattern",
        "anyOf",    "oneOf",      "description", "default",
        "examples", "title"};

    if (!schema.is_object()) {
        return true;
    }

    for (auto it = schema.begin(); it != schema.end(); ++it) {
        if (!allowed.contains(it.key())) {
            return false;
        }
        if (it.key() == "properties" && it.value().is_object()) {
            for (auto property = it.value().begin(); property != it.value().end(); ++property) {
                if (!schemaUsesOnlyAllowedKeywords(property.value())) {
                    return false;
                }
            }
        } else if (it.key() == "items" ||
                   (it.key() == "additionalProperties" && it.value().is_object())) {
            if (!schemaUsesOnlyAllowedKeywords(it.value())) {
                return false;
            }
        } else if ((it.key() == "anyOf" || it.key() == "oneOf") && it.value().is_array()) {
            for (const auto &branch : it.value()) {
                if (!schemaUsesOnlyAllowedKeywords(branch)) {
                    return false;
                }
            }
        }
    }
    return true;
}

} // namespace

TEST_CASE("The catalog lists the v1 tools in a fixed order", "[catalog]") {
    constexpr std::array<std::string_view, 28> expected{"component_types",
                                                        "library_search",
                                                        "library_create",
                                                        "circuit_get",
                                                        "component_get",
                                                        "circuit_switch_graph",
                                                        "circuit_edit",
                                                        "measure_port",
                                                        "network_analyzer_sweep",
                                                        "data_file_read",
                                                        "test_flow_run",
                                                        "receiver_measure",
                                                        "project_save",
                                                        "project_load",
                                                        "requirements_get",
                                                        "requirements_edit",
                                                        "budget_get",
                                                        "budget_cascade",
                                                        "budget_edit",
                                                        "budget_mismatch",
                                                        "frequency_plan",
                                                        "frequency_plan_edit",
                                                        "frequency_plan_export",
                                                        "filter_synthesis",
                                                        "filter_synthesis_export",
                                                        "pfb_filter_design",
                                                        "pfb_export_coefficients",
                                                        "design_report_export"};
    const auto &catalog = agentToolCatalog();

    REQUIRE(kAgentCatalogVersion == 1);
    REQUIRE(catalog.size() == expected.size());
    CHECK(&catalog == &agentToolCatalog());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(catalog[i].name == expected[i]);
        CHECK(findAgentTool(expected[i]) == &catalog[i]);
    }
    CHECK(findAgentTool("Component_types") == nullptr);
    CHECK(findAgentTool("unknown_tool") == nullptr);
}

TEST_CASE("Tool annotations follow the spec", "[catalog]") {
    const auto &catalog = agentToolCatalog();
    const nlohmann::json read_only{{"readOnlyHint", true}, {"openWorldHint", false}};
    const nlohmann::json destructive{{"destructiveHint", true}, {"openWorldHint", false}};
    const nlohmann::json idempotent{{"idempotentHint", true}, {"openWorldHint", false}};

    REQUIRE(catalog.size() == 28);
    CHECK(catalog[0].annotations == read_only);
    CHECK(catalog[1].annotations == read_only);
    CHECK(catalog[2].annotations == destructive);
    CHECK(catalog[3].annotations == read_only);
    CHECK(catalog[4].annotations == read_only);
    CHECK(catalog[5].annotations == destructive);
    CHECK(catalog[6].annotations == destructive);
    CHECK(catalog[7].annotations == read_only);
    CHECK(catalog[8].annotations == idempotent);
    CHECK(catalog[9].annotations == read_only);
    CHECK(catalog[10].annotations == idempotent);
    CHECK(catalog[11].annotations == read_only);
    CHECK(catalog[12].annotations == destructive);
    CHECK(catalog[13].annotations == destructive);
    CHECK(catalog[14].annotations == read_only);
    CHECK(catalog[15].annotations == destructive);
    CHECK(catalog[16].annotations == read_only);
    CHECK(catalog[17].annotations == read_only);
    CHECK(catalog[18].annotations == destructive);
    CHECK(catalog[19].annotations == read_only);
    CHECK(catalog[20].annotations == read_only);
    CHECK(catalog[21].annotations == destructive);
    CHECK(catalog[22].annotations == destructive);
    CHECK(catalog[23].annotations == read_only);
    CHECK(catalog[24].annotations == destructive);
    CHECK(catalog[25].annotations == read_only);
    CHECK(catalog[26].annotations == destructive);
    CHECK(catalog[27].annotations == destructive);
    CHECK(catalog[7].description.find("3.01 dB") != std::string::npos);
    CHECK(catalog[7].description.find("spectrum analyzer's displayed peak") != std::string::npos);
}

TEST_CASE("Input schemas are closed objects with consistent required fields", "[catalog]") {
    for (const auto &tool : agentToolCatalog()) {
        CAPTURE(tool.name);
        const auto &schema = tool.input_schema;
        REQUIRE(schema.is_object());
        REQUIRE(schema.value("type", "") == "object");
        REQUIRE(schema.value("additionalProperties", true) == false);
        REQUIRE(schema.contains("properties"));
        REQUIRE(schema.at("properties").is_object());
        REQUIRE(schema.contains("required"));
        REQUIRE(schema.at("required").is_array());
        REQUIRE(schema.contains("examples"));
        REQUIRE(schema.at("examples").is_array());
        CHECK_FALSE(schema.at("examples").empty());
        for (const auto &required : schema.at("required")) {
            REQUIRE(required.is_string());
            CHECK(schema.at("properties").contains(required.get<std::string>()));
        }
    }
    const auto *library_search = findAgentTool("library_search");
    REQUIRE(library_search != nullptr);
    const auto &limit = library_search->input_schema.at("properties").at("limit");
    CHECK(limit.at("default") == 20);
    CHECK(limit.at("minimum") == 1);
    CHECK(limit.at("maximum") == 50);

    const auto *library_create = findAgentTool("library_create");
    REQUIRE(library_create != nullptr);
    CHECK(library_create->input_schema.at("required") ==
          nlohmann::json::array({"type", "part_number", "parameters"}));
    CHECK(library_create->input_schema.at("properties").at("scope").at("default") == "project");
    CHECK(library_create->input_schema.at("properties").at("scope").at("enum") ==
          nlohmann::json::array({"project", "global"}));
    CHECK(
        library_create->output_schema.at("anyOf").at(0).at("properties").contains("library_path"));

    const auto *component_types = findAgentTool("component_types");
    REQUIRE(component_types != nullptr);
    const auto &type_schema =
        component_types->output_schema.at("anyOf").at(0).at("properties").at("types").at("items");
    REQUIRE(type_schema.at("properties").contains("authorable"));
    REQUIRE(type_schema.at("properties").contains("library_fields"));

    const auto *circuit_get = findAgentTool("circuit_get");
    REQUIRE(circuit_get != nullptr);
    CHECK(circuit_get->input_schema.at("properties").at("include_params").at("default") == false);

    const auto &circuit_component =
        circuit_get->output_schema.at("anyOf").at(0).at("properties").at("components").at("items");
    REQUIRE(circuit_component.at("properties").contains("position"));
    CHECK(circuit_component.at("properties").at("position").at("required") ==
          nlohmann::json::array({"x", "y"}));
    CHECK(circuit_component.at("required") ==
          nlohmann::json::array({"id", "type", "label", "inputs", "outputs"}));

    const auto *circuit_edit = findAgentTool("circuit_edit");
    REQUIRE(circuit_edit != nullptr);
    const auto &operations = circuit_edit->input_schema.at("properties").at("ops");
    CHECK(operations.at("minItems") == 1);
    CHECK(operations.at("maxItems") == 64);
    const auto &variants = operations.at("items").at("oneOf");
    REQUIRE(variants.size() == 10);
    std::set<std::string> operation_names;
    for (const auto &variant : variants) {
        REQUIRE(variant.at("properties").contains("op"));
        CHECK(variant.at("properties").at("op").contains("const"));
        operation_names.insert(variant.at("properties").at("op").at("const").get<std::string>());
    }
    CHECK((operation_names == std::set<std::string>{"add", "remove", "set_params", "connect",
                                                    "disconnect", "probe_add", "probe_remove",
                                                    "move"}));

    const auto *measure_port = findAgentTool("measure_port");
    REQUIRE(measure_port != nullptr);
    const auto &measure_properties = measure_port->input_schema.at("properties");
    CHECK(measure_properties.at("max_tones").at("default") == 8);
    CHECK(measure_properties.at("max_tones").at("minimum") == 1);
    CHECK(measure_properties.at("max_tones").at("maximum") == 32);
    const auto &trace_points = measure_properties.at("trace").at("properties").at("points");
    CHECK(trace_points.at("default") == 201);
    CHECK(trace_points.at("minimum") == 2);
    CHECK(trace_points.at("maximum") == 401);

    const auto *network_sweep = findAgentTool("network_analyzer_sweep");
    REQUIRE(network_sweep != nullptr);
    const auto &max_points =
        network_sweep->input_schema.at("properties").at("arrays").at("properties").at("max_points");
    CHECK(max_points.at("minimum") == 2);
    CHECK(max_points.at("maximum") == 401);
    const auto *sweep = findAgentTool("network_analyzer_sweep");
    REQUIRE(sweep != nullptr);
    const auto &points = sweep->input_schema.at("properties").at("points");
    CHECK(points.at("type") == "integer");
    CHECK_FALSE(points.contains("minimum"));
    CHECK_FALSE(points.contains("maximum"));
}

TEST_CASE("Output schemas accept the success or the common error shape", "[catalog]") {
    const auto error_schema = agentErrorSchema();
    REQUIRE(error_schema.is_object());
    CHECK(error_schema.value("type", "") == "object");
    CHECK(error_schema.value("additionalProperties", true) == false);
    CHECK(error_schema.contains("properties"));
    CHECK(error_schema.at("properties").contains("epoch"));
    CHECK(error_schema.at("properties").contains("error"));
    CHECK(error_schema.at("properties").contains("applied"));
    CHECK(error_schema.at("properties").contains("refs"));
    const auto &result_properties = error_schema.at("properties");
    CHECK(result_properties.at("epoch").at("anyOf").size() == 2);
    CHECK(result_properties.at("epoch").at("anyOf").at(0).at("type") == "integer");
    CHECK(result_properties.at("epoch").at("anyOf").at(1).at("type") == "null");
    CHECK(result_properties.at("applied").at("type") == "array");
    CHECK(result_properties.at("refs").at("type") == "object");
    const auto &error_properties = result_properties.at("error");
    CHECK(error_properties.value("additionalProperties", true) == false);
    CHECK(error_properties.at("properties").contains("hint"));
    CHECK(error_properties.at("properties").contains("op_index"));
    CHECK(error_properties.at("properties").contains("details"));
    CHECK(error_properties.at("properties").at("code").at("type") == "string");
    CHECK(error_properties.at("properties").at("message").at("type") == "string");
    CHECK(error_properties.at("properties").at("details").at("type") == "object");
    CHECK(error_properties.at("properties").at("details").value("additionalProperties", true) ==
          false);
    const auto &detail_properties =
        error_properties.at("properties").at("details").at("properties");
    REQUIRE(detail_properties.contains("reason"));
    REQUIRE(detail_properties.at("reason").contains("enum"));
    const auto &reasons = detail_properties.at("reason").at("enum");
    CHECK(std::find(reasons.begin(), reasons.end(), "RESTORE_FAILED") != reasons.end());
    CHECK(detail_properties.contains("undone"));
    CHECK_FALSE(detail_properties.contains("undone_calls"));
    CHECK(detail_properties.at("suggestions").at("type") == "array");
    CHECK(detail_properties.at("suggestions").at("maxItems") == 5);
    CHECK(detail_properties.at("suggestions").at("items").at("type") == "string");
    CHECK(detail_properties.at("expected").at("type") == "string");
    CHECK(detail_properties.at("existing_source").at("type") == "object");
    CHECK(detail_properties.at("existing_source").at("properties").contains("component"));
    CHECK(detail_properties.at("existing_source").at("properties").contains("port"));
    CHECK(detail_properties.at("existing_source").at("required") ==
          nlohmann::json::array({"component", "port"}));
    CHECK(error_schema.at("required") == nlohmann::json::array({"epoch", "error"}));
    CHECK(error_schema.at("properties").at("error").at("required") ==
          nlohmann::json::array({"code", "message"}));

    for (const auto &tool : agentToolCatalog()) {
        CAPTURE(tool.name);
        const auto &schema = tool.output_schema;
        REQUIRE(schema.is_object());
        REQUIRE(schema.value("type", "") == "object");
        REQUIRE(schema.contains("anyOf"));
        REQUIRE(schema.at("anyOf").is_array());
        REQUIRE(schema.at("anyOf").size() == 2);
        CHECK(schema.at("anyOf").at(1) == error_schema);
        CHECK(schema.at("anyOf").at(0).value("type", "") == "object");
    }
    const auto *circuit_edit = findAgentTool("circuit_edit");
    REQUIRE(circuit_edit != nullptr);
    const auto &edit_success = circuit_edit->output_schema.at("anyOf").at(0);
    const auto &also_changed =
        edit_success.at("properties").at("applied").at("items").at("properties").at("also_changed");
    REQUIRE(also_changed.at("type") == "array");
    const auto &change = also_changed.at("items");
    REQUIRE(change.at("type") == "object");
    CHECK(change.at("additionalProperties") == false);
    CHECK(change.at("properties").at("path").at("type") == "string");
    CHECK(change.at("properties").contains("old_value"));
    CHECK(change.at("properties").contains("new_value"));
    CHECK(change.at("required") == nlohmann::json::array({"path", "old_value", "new_value"}));
    const auto *component_get = findAgentTool("component_get");
    REQUIRE(component_get != nullptr);
    const auto &component_success = component_get->output_schema.at("anyOf").at(0);
    CHECK(component_success.at("properties").contains("epoch"));
    CHECK(std::find(component_success.at("required").begin(),
                    component_success.at("required").end(),
                    "epoch") != component_success.at("required").end());
    for (const std::string_view name : {"component_types", "library_search"}) {
        CAPTURE(name);
        const auto *tool = findAgentTool(name);
        REQUIRE(tool != nullptr);
        const auto &success = tool->output_schema.at("anyOf").at(0);
        CHECK(success.at("properties").contains("epoch"));
        CHECK(std::find(success.at("required").begin(), success.at("required").end(), "epoch") !=
              success.at("required").end());
    }
    for (const std::string_view name : {"measure_port", "network_analyzer_sweep"}) {
        CAPTURE(name);
        const auto *tool = findAgentTool(name);
        REQUIRE(tool != nullptr);
        const auto &success = tool->output_schema.at("anyOf").at(0);
        CHECK(success.at("properties").contains("epoch"));
        CHECK(std::find(success.at("required").begin(), success.at("required").end(), "epoch") !=
              success.at("required").end());
    }
    const auto *measure_port = findAgentTool("measure_port");
    REQUIRE(measure_port != nullptr);
    const auto &measure_success = measure_port->output_schema.at("anyOf").at(0);
    const auto &peak_properties = measure_success.at("properties").at("peak").at("properties");
    for (const std::string_view field : {"freq_Hz", "power_dBm"}) {
        CAPTURE(field);
        const auto &schema = peak_properties.at(field);
        REQUIRE(schema.contains("anyOf"));
        CHECK(std::any_of(schema.at("anyOf").begin(), schema.at("anyOf").end(),
                          [](const auto &branch) { return branch.value("type", "") == "null"; }));
    }
    const auto &channel_noise = measure_success.at("properties")
                                    .at("snr_basis")
                                    .at("oneOf")
                                    .at(1)
                                    .at("properties")
                                    .at("channel_noise_dBm");
    REQUIRE(channel_noise.contains("anyOf"));
    CHECK(std::any_of(channel_noise.at("anyOf").begin(), channel_noise.at("anyOf").end(),
                      [](const auto &branch) { return branch.value("type", "") == "null"; }));
    const auto &trace_schema = measure_success.at("properties").at("trace");
    REQUIRE(trace_schema.at("type") == "object");
    CHECK(trace_schema.at("required") ==
          nlohmann::json::array({"frequencies_Hz", "noise_dBm_per_Hz"}));
    CHECK(trace_schema.at("properties").at("frequencies_Hz").at("type") == "array");
    CHECK(trace_schema.at("properties").at("noise_dBm_per_Hz").at("type") == "array");
    const auto &tone_properties =
        measure_success.at("properties").at("tones").at("items").at("properties");
    for (const std::string_view field : {"freq_Hz", "power_dBm", "phase_deg"}) {
        CAPTURE(field);
        const auto &schema = tone_properties.at(field);
        REQUIRE(schema.contains("anyOf"));
        CHECK(std::any_of(schema.at("anyOf").begin(), schema.at("anyOf").end(),
                          [](const auto &branch) { return branch.value("type", "") == "null"; }));
    }
}

TEST_CASE("Budget output schemas declare the cascade figures", "[catalog]") {
    const auto requiredContains = [](const nlohmann::json &schema, const char *name) {
        const auto &required = schema.at("required");
        return std::find(required.begin(), required.end(), name) != required.end();
    };

    const auto *get = findAgentTool("budget_get");
    REQUIRE(get != nullptr);
    const auto &get_success = get->output_schema.at("anyOf").at(0);
    const auto &output_item = get_success.at("properties")
                                  .at("modes")
                                  .at("items")
                                  .at("properties")
                                  .at("outputs")
                                  .at("items");
    REQUIRE(output_item.at("properties").contains("figures"));
    CHECK(requiredContains(output_item, "figures"));
    const auto &figures = output_item.at("properties").at("figures");
    REQUIRE(figures.contains("anyOf"));
    const auto &figures_object = figures.at("anyOf").at(0);
    CHECK(figures_object.value("additionalProperties", true) == false);
    for (const char *name :
         {"noise_floor_dbm", "mds_dbm", "sfdr_db", "dr2_db", "dr3_db", "oip3_out_dbm",
          "p1db_out_dbm", "phase_noise_snr_db", "reciprocal_mixing_floor_dbm"}) {
        CAPTURE(name);
        CHECK(figures_object.at("properties").contains(name));
        CHECK(requiredContains(figures_object, name));
    }

    const auto *cascade = findAgentTool("budget_cascade");
    REQUIRE(cascade != nullptr);
    const auto &cascade_success = cascade->output_schema.at("anyOf").at(0);
    const auto &stage_item = cascade_success.at("properties").at("stages").at("items");
    for (const char *name : {"oip2_dbm", "cumulative_iip2_dbm", "noise_floor_dbm", "mds_dbm",
                             "sfdr_db", "dr2_db", "dr3_db", "oip3_out_dbm", "p1db_out_dbm"}) {
        CAPTURE(name);
        CHECK(stage_item.at("properties").contains(name));
        CHECK(requiredContains(stage_item, name));
    }
    for (const char *name :
         {"has_phase_noise_profile", "phase_noise_snr_db", "reciprocal_mixing_floor_dbm"}) {
        CAPTURE(name);
        CHECK(stage_item.at("properties").contains(name));
        CHECK_FALSE(requiredContains(stage_item, name));
    }
}

TEST_CASE("Schemas use only supported JSON Schema keywords", "[catalog]") {
    CHECK(schemaUsesOnlyAllowedKeywords(agentErrorSchema()));
    for (const auto &tool : agentToolCatalog()) {
        CAPTURE(tool.name);
        CHECK(schemaUsesOnlyAllowedKeywords(tool.input_schema));
        CHECK(schemaUsesOnlyAllowedKeywords(tool.output_schema));
    }
}

namespace {
// A nullable schema is an anyOf with a null branch.
bool acceptsNull(const nlohmann::json &schema) {
    return schema.contains("anyOf") &&
           std::any_of(schema.at("anyOf").begin(), schema.at("anyOf").end(),
                       [](const auto &branch) { return branch.value("type", "") == "null"; });
}
} // namespace

TEST_CASE("Numeric outputs the API can emit as null accept null", "[catalog]") {
    const auto *measure_port = findAgentTool("measure_port");
    REQUIRE(measure_port != nullptr);
    const auto &measure = measure_port->output_schema.at("anyOf").at(0).at("properties");
    CHECK(acceptsNull(measure.at("snr_basis").at("oneOf").at(0).at("properties").at("rbw_Hz")));
    CHECK(acceptsNull(measure.at("snr_basis").at("oneOf").at(1).at("properties").at("enbw_Hz")));

    const auto *sweep = findAgentTool("network_analyzer_sweep");
    REQUIRE(sweep != nullptr);
    const auto &sweep_success = sweep->output_schema.at("anyOf").at(0).at("properties");
    const auto &settings = sweep_success.at("settings").at("properties");
    for (const std::string_view field : {"start_Hz", "stop_Hz", "stimulus_dBm"}) {
        CAPTURE(field);
        CHECK(acceptsNull(settings.at(field)));
    }
    const auto &frequencies = sweep_success.at("arrays").at("properties").at("frequencies_Hz");
    CHECK(acceptsNull(frequencies.at("items")));

    const auto *circuit_get = findAgentTool("circuit_get");
    REQUIRE(circuit_get != nullptr);
    const auto &network = circuit_get->output_schema.at("anyOf")
                              .at(0)
                              .at("properties")
                              .at("network_analyzer")
                              .at("properties");
    for (const std::string_view field : {"start_Hz", "stop_Hz", "stimulus_dBm"}) {
        CAPTURE(field);
        CHECK(acceptsNull(network.at(field)));
    }

    CHECK(acceptsNull(measure.at("total_power_dBm")));
    CHECK(acceptsNull(measure.at("noise_floor_dBm_per_Hz")));
    CHECK(acceptsNull(measure.at("snr_dB")));
    CHECK(acceptsNull(measure.at("fs_Hz")));
    const auto &trace = measure.at("trace").at("properties");
    CHECK(acceptsNull(trace.at("frequencies_Hz").at("items")));
    CHECK(acceptsNull(trace.at("noise_dBm_per_Hz").at("items")));
    for (const std::string_view metric : {"gain_dB", "nf_dB"}) {
        CAPTURE(metric);
        CHECK(acceptsNull(sweep_success.at("arrays").at("properties").at(metric).at("items")));
        const auto &summary =
            sweep_success.at("summary").at("properties").at(metric).at("properties");
        for (const std::string_view field :
             {"min", "max", "mean", "at_start", "at_center", "at_stop"}) {
            CAPTURE(metric, field);
            CHECK(acceptsNull(summary.at(field)));
        }
    }
}

TEST_CASE("Test-flow schemas declare measurement bands, checks, and verdicts", "[catalog]") {
    const auto requiredContains = [](const nlohmann::json &schema, const char *name) {
        const auto &required = schema.at("required");
        return std::find(required.begin(), required.end(), name) != required.end();
    };

    const auto *tool = findAgentTool("test_flow_run");
    REQUIRE(tool != nullptr);

    const auto &input = tool->input_schema.at("properties");
    const auto &measure = input.at("measure").at("items").at("properties");
    CHECK(measure.contains("band_start_Hz"));
    CHECK(measure.contains("band_stop_Hz"));
    CHECK(measure.contains("snr_bandwidth_Hz"));
    REQUIRE(input.contains("checks"));
    const auto &check_input = input.at("checks").at("items");
    CHECK(check_input.value("additionalProperties", true) == false);
    for (const char *name : {"metric_ref", "min", "max"}) {
        CAPTURE(name);
        CHECK(check_input.at("properties").contains(name));
    }
    CHECK(requiredContains(check_input, "metric_ref"));

    const auto &success = tool->output_schema.at("anyOf").at(0);
    REQUIRE(success.at("properties").contains("check_summary"));
    CHECK(requiredContains(success, "check_summary"));
    const auto &summary = success.at("properties").at("check_summary");
    CHECK(requiredContains(summary, "passed"));
    CHECK(requiredContains(summary, "failed"));

    const auto &row = success.at("properties").at("rows").at("items");
    CHECK(requiredContains(row, "checks"));
    CHECK(requiredContains(row, "passed"));
    CHECK(requiredContains(row, "first_failure"));
    const auto &check = row.at("properties").at("checks").at("items");
    for (const char *name : {"metric_ref", "value", "unit", "valid", "passed"}) {
        CAPTURE(name);
        CHECK(requiredContains(check, name));
    }
}
