#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

#include "agent_catalog.h"
#include "agent_errors.h"
#include "agent_host.h"
#include "agent_server.h"
#include "agent_socket.h"
#include "agent_wire.h"
#include "agent_wire_test_support.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {

class ScratchDirectory_test_agent_server {
  public:
    ScratchDirectory_test_agent_server() {
        static std::atomic<unsigned long long> next{0};
        m_path = std::filesystem::temp_directory_path() /
                 ("rfsim-agent-server-" + test_temp_paths::processTag() + "-" +
                  std::to_string(next.fetch_add(1)));
        std::filesystem::create_directories(m_path);
    }
    ~ScratchDirectory_test_agent_server() {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }
    std::filesystem::path endpoint() const { return m_path / "private" / "agent-endpoint.json"; }

  private:
    std::filesystem::path m_path;
};

class TestHost final : public IAgentHost {
  public:
    void beginCheckpoint(const AgentCall &) override {}
    void commitCheckpoint(const std::string &) override {}
    void discardCheckpoint() override {}
    void placeComponents(const std::vector<AgentPlacement> &) override {}
    std::array<float, 2> nodeEditorSpacePosition(int graph_node_id) const override {
        const auto position = node_positions.find(graph_node_id);
        return position == node_positions.end() ? std::array<float, 2>{0.0f, 0.0f}
                                                : position->second;
    }
    bool setNodeEditorSpacePosition(int graph_node_id, std::array<float, 2> position) override {
        if (nodeEditorSpacePosition(graph_node_id) == position)
            return false;
        node_positions[graph_node_id] = position;
        return true;
    }
    bool appModalOpen() const override { return modal; }
    std::optional<std::string> projectName() const override { return std::nullopt; }
    std::optional<std::string> projectPath() const override { return std::nullopt; }
    bool saveProjectFile(const std::string &) override { return false; }
    AgentProjectLoadResult loadProjectFile(const std::string &) override { return {}; }
    void recordActivity(const AgentActivity &) override {}
    std::unordered_map<int, std::array<float, 2>> node_positions;
    bool modal = false;
};

class TestExecutor final : public IAgentCallExecutor {
  public:
    AgentToolResult execute(const AgentCall &call) override {
        calls.push_back(call.tool);
        if (on_execute)
            on_execute();
        if (result_override)
            return *result_override;
        return {false, nlohmann::json{{"tool", call.tool}, {"client", call.client}}};
    }
    std::uint64_t epoch() const override { return current_epoch; }
    std::vector<std::string> calls;
    std::function<void()> on_execute;
    std::uint64_t current_epoch = 41;
    std::optional<AgentToolResult> result_override;
};

AgentServerConfig configFor(const ScratchDirectory_test_agent_server &scratch) {
    AgentServerConfig config;
    config.endpoint_file = scratch.endpoint();
    config.app_version = "9.8.7";
    return config;
}

bool waitFor(const std::function<bool()> &predicate, std::chrono::milliseconds timeout = 2s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate())
            return true;
        std::this_thread::sleep_for(5ms);
    }
    return predicate();
}

std::optional<nlohmann::json> receiveUntil(TestBridgeClient &client,
                                           std::chrono::milliseconds timeout = 2s) {
    return client.receive(timeout);
}

// Pumps until the client has a reply, so the test waits on the response instead of a fixed delay.
std::optional<nlohmann::json> pumpUntilReply(AgentServer &server, TestBridgeClient &client,
                                             std::chrono::milliseconds timeout = 2s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        server.pump();
        if (auto reply = client.receive(50ms))
            return reply;
    }
    return std::nullopt;
}

// The listener answers a line that is not a call at once, and replies on one connection stay in
// order. Receiving that answer therefore proves every call sent before it is already queued.
void awaitQueuedCalls(TestBridgeClient &client) {
    // The barrier reply follows the server draining every queued call, which can take seconds
    // under a loaded parallel run. Bound the wait generously; a real stall still fails.
    REQUIRE(client.sendRawLine(R"({"jsonrpc":"2.0","id":99,"method":"barrier"})"));
    const auto answer = client.receive(30s);
    REQUIRE(answer.has_value());
    REQUIRE(answer->contains("error"));
}

class YieldingTask final : public IAgentCallTask {
  public:
    YieldingTask(int &advances, bool &cancelled, int completion_step, std::string tool)
        : m_advances(advances), m_cancelled(cancelled), m_completion_step(completion_step),
          m_tool(std::move(tool)) {}

    std::optional<AgentToolResult> advance(std::chrono::steady_clock::duration) override {
        if (++m_advances < m_completion_step)
            return std::nullopt;
        return AgentToolResult{false, nlohmann::json{{"tool", m_tool}, {"done", true}}};
    }

    void cancel() noexcept override { m_cancelled = true; }

  private:
    int &m_advances;
    bool &m_cancelled;
    int m_completion_step;
    std::string m_tool;
};

class YieldingExecutor final : public IAgentCallExecutor {
  public:
    AgentToolResult execute(const AgentCall &call) override {
        executed.push_back(call.tool);
        return {false, nlohmann::json{{"tool", call.tool}}};
    }

    std::unique_ptr<IAgentCallTask> beginCall(const AgentCall &call) override {
        if (call.tool == "yield")
            return std::make_unique<YieldingTask>(advances, cancelled, completion_step, call.tool);
        return IAgentCallExecutor::beginCall(call);
    }

    std::uint64_t epoch() const override { return 41; }

    int advances = 0;
    int completion_step = 2;
    bool cancelled = false;
    std::vector<std::string> executed;
};

} // namespace

TEST_CASE("start writes an endpoint and stop removes it", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;

    REQUIRE(server.start(&error));
    REQUIRE(std::filesystem::exists(scratch.endpoint()));
    const auto endpoint = readAgentEndpoint(scratch.endpoint(), &error);
    REQUIRE(endpoint.has_value());
    CHECK(endpoint->port > 0);
    CHECK(endpoint->app_version == "9.8.7");
    CHECK(endpoint->catalog_version == kAgentCatalogVersion);
    CHECK(endpoint->bridge_token != endpoint->gui_token);

    server.stop();
    CHECK_FALSE(std::filesystem::exists(scratch.endpoint()));
    CHECK_FALSE(server.running());
}

TEST_CASE("stop leaves a replacement endpoint owned by another token", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto endpoint = readAgentEndpoint(scratch.endpoint(), &error);
    REQUIRE(endpoint.has_value());

    endpoint->gui_token =
        endpoint->gui_token == std::string(64, 'a') ? std::string(64, 'b') : std::string(64, 'a');
    REQUIRE(writeAgentEndpoint(scratch.endpoint(), *endpoint, &error));
    server.stop();

    CHECK(std::filesystem::exists(scratch.endpoint()));
    const auto replacement = readAgentEndpoint(scratch.endpoint(), &error);
    REQUIRE(replacement.has_value());
    CHECK(replacement->gui_token == endpoint->gui_token);
}

TEST_CASE("bad first lines close silently", "[agent_server]") {
    SECTION("wrong bridge token") {
        ScratchDirectory_test_agent_server scratch;
        TestExecutor executor;
        TestHost host;
        AgentServer server(executor, host, configFor(scratch));
        std::string error;
        REQUIRE(server.start(&error));
        auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
        REQUIRE(client.has_value());
        REQUIRE(
            client->sendRawLine(nlohmann::json{{"jsonrpc", "2.0"},
                                               {"id", 1},
                                               {"method", "hello"},
                                               {"params",
                                                {{"protocol", kAgentWireProtocol},
                                                 {"bridge_token", std::string(64, '0')},
                                                 {"catalog_version", kAgentCatalogVersion},
                                                 {"client", {{"name", "bad"}, {"version", "1"}}}}}}
                                    .dump()));
        CHECK(client->readStatus(error, 2s) == AgentReadStatus::Closed);
        server.stop();
    }
    SECTION("HTTP request line") {
        ScratchDirectory_test_agent_server scratch;
        TestExecutor executor;
        TestHost host;
        AgentServer server(executor, host, configFor(scratch));
        std::string error;
        REQUIRE(server.start(&error));
        auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
        REQUIRE(client.has_value());
        REQUIRE(client->sendRawLine("GET / HTTP/1.1"));
        // A pre-auth framing failure closes silently; only the hello deadline sends AUTH_TIMEOUT.
        CHECK(client->receive(std::chrono::milliseconds{200}) == std::nullopt);
        CHECK(client->readStatus(error, 2s) == AgentReadStatus::Closed);
        server.stop();
    }
    SECTION("oversized frame") {
        ScratchDirectory_test_agent_server scratch;
        TestExecutor executor;
        TestHost host;
        AgentServer server(executor, host, configFor(scratch));
        std::string error;
        REQUIRE(server.start(&error));
        auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
        REQUIRE(client.has_value());
        REQUIRE(client->sendRawLine(std::string(kAgentMaxLineBytes + 1, 'x')));
        CHECK(client->readStatus(error, 5s) == AgentReadStatus::Closed);
        server.stop();
    }
}

TEST_CASE("a second connected client receives BUSY and closes", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto first = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(first.has_value());
    REQUIRE(first->hello("first"));
    auto second = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(second.has_value());
    const auto response = receiveUntil(*second);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("error"));
    CHECK(response->at("error").at("code") == kAgentRpcErrorCode);
    CHECK(response->at("error").at("data").at("code") == "BUSY");
    CHECK(response->at("error").at("message") == "another agent is connected");
    CHECK(second->readStatus(error, 2s) == AgentReadStatus::Closed);
    server.stop();
}

TEST_CASE("a replacement client is admitted after the previous client closes", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto first = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(first.has_value());
    REQUIRE(first->hello("first"));
    first->close();
    auto second = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(second.has_value());
    CHECK(second->hello("second"));
    server.stop();
}

TEST_CASE("a pre-auth line with many distinct keys cannot delay stop", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    std::string members;
    for (int index = 0; index < 20000; ++index) {
        if (index > 0)
            members += ',';
        members += "\"k" + std::to_string(index) + "\":0";
    }
    const std::string line =
        R"({"jsonrpc":"2.0","id":1,"method":"hello","params":{)" + members + "}}";
    REQUIRE(client->sendRawLine(line));
    // Let the listener pick up the line before stop() asks it to shut down.
    std::this_thread::sleep_for(100ms);
    const auto start = std::chrono::steady_clock::now();
    server.stop();
    CHECK(std::chrono::steady_clock::now() - start < 1s);
    std::string reply;
    CHECK(client->readStatus(reply, 2s) == AgentReadStatus::Closed);
    server.stop();
}

TEST_CASE("catalog mismatch is answered and then closed", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->sendRawLine(nlohmann::json{{"jsonrpc", "2.0"},
                                               {"id", 1},
                                               {"method", "hello"},
                                               {"params",
                                                {{"protocol", kAgentWireProtocol},
                                                 {"bridge_token", client->endpoint().bridge_token},
                                                 {"catalog_version", kAgentCatalogVersion + 1},
                                                 {"client", {{"name", "test"}, {"version", "1"}}}}}}
                                    .dump()));
    const auto response = receiveUntil(*client);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("error"));
    CHECK(response->at("error").at("code") == kAgentRpcErrorCode);
    CHECK(response->at("error").at("data").at("code") == "VERSION_MISMATCH");
    CHECK(client->readStatus(error, 2s) == AgentReadStatus::Closed);
    server.stop();
}

TEST_CASE("a client that never says hello is sent AUTH_TIMEOUT and closed after the configured "
          "timeout",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto config = configFor(scratch);
    config.hello_timeout = 100ms;
    AgentServer server(executor, host, std::move(config));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    const auto timeout_error = client->receive(2s);
    REQUIRE(timeout_error.has_value());
    REQUIRE(timeout_error->contains("error"));
    CHECK(timeout_error->at("id").is_null());
    CHECK(timeout_error->at("error").at("data").value("code", "") == "AUTH_TIMEOUT");
    CHECK(client->readStatus(error, 2s) == AgentReadStatus::Closed);
    server.stop();
}

TEST_CASE("calls round-trip through pump with connected client status", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    server.pump();
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello("round-trip-client", "2.3"));
    const auto hello = client->lastResponse();
    REQUIRE(hello.has_value());
    CHECK(hello->at("result").at("gui_token") == client->guiToken());
    CHECK(hello->at("result").at("app_version") == "9.8.7");
    CHECK(hello->at("result").at("catalog_version") == kAgentCatalogVersion);
    CHECK(hello->at("result").at("epoch") == executor.epoch());
    REQUIRE(waitFor([&] { return server.status().state == AgentServerState::Connected; }));
    CHECK(server.status().client_name == "round-trip-client");
    CHECK(server.status().client_version == "2.3");

    REQUIRE(client->call("test_tool", {{"value", 5}}));
    const auto reply = pumpUntilReply(server, *client);
    REQUIRE(reply.has_value());
    REQUIRE(reply->contains("result"));
    CHECK(reply->at("result").at("is_error") == false);
    CHECK((reply->at("result").at("structured") ==
           nlohmann::json{{"tool", "test_tool"}, {"client", "round-trip-client"}}));
    CHECK(reply->at("result").at("text") == reply->at("result").at("structured").dump());
    server.stop();
}

TEST_CASE("pump preserves arrival order and enforces budget while always progressing",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto now = std::chrono::steady_clock::time_point{};
    auto config = configFor(scratch);
    config.pump_budget = 8ms;
    config.now = [&] { return now; };
    executor.on_execute = [&] { now += 5ms; };
    AgentServer server(executor, host, config);
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    for (const auto *name : {"first", "second", "third"})
        REQUIRE(client->call(name));
    REQUIRE(client->sendRawLine(nlohmann::json{
        {"jsonrpc", "2.0"}, {"id", 99}, {"method", "call"}, {"params", nlohmann::json::object()}}
                                    .dump()));
    const auto barrier = receiveUntil(*client);
    REQUIRE(barrier.has_value());
    REQUIRE(barrier->contains("error"));
    CHECK(barrier->at("error").at("data").at("code") == "INVALID_ARGUMENT");

    server.pump();
    CHECK((executor.calls == std::vector<std::string>{"first", "second"}));
    CHECK(server.status().state == AgentServerState::Busy);
    server.stop();

    ScratchDirectory_test_agent_server short_budget_scratch;
    TestExecutor short_budget_executor;
    TestHost short_budget_host;
    auto short_now = std::chrono::steady_clock::time_point{};
    auto short_config = configFor(short_budget_scratch);
    short_config.pump_budget = 1ms;
    short_config.now = [&] { return short_now; };
    short_budget_executor.on_execute = [&] { short_now += 5ms; };
    AgentServer short_budget_server(short_budget_executor, short_budget_host, short_config);
    REQUIRE(short_budget_server.start(&error));
    auto short_client = TestBridgeClient::connect(short_budget_scratch.endpoint(), &error);
    REQUIRE(short_client.has_value());
    REQUIRE(short_client->hello());
    REQUIRE(short_client->call("over-budget"));
    awaitQueuedCalls(*short_client);
    short_budget_server.pump();
    CHECK((short_budget_executor.calls == std::vector<std::string>{"over-budget"}));
    short_budget_server.stop();
}

TEST_CASE("modal calls park and time out with the exact BUSY response", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto now = std::chrono::steady_clock::time_point{};
    auto config = configFor(scratch);
    config.park_timeout = 30s;
    config.now = [&] { return now; };
    host.modal = true;
    AgentServer server(executor, host, config);
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("parked"));
    awaitQueuedCalls(*client);

    server.pump();
    CHECK(executor.calls.empty());
    now += 31s;
    server.pump();
    const auto response = receiveUntil(*client);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("result"));
    CHECK(response->at("result").at("is_error") == true);
    CHECK(response->at("result").at("structured").at("error").at("code") == "BUSY");
    CHECK(response->at("result").at("structured").at("error").at("message") ==
          "RF Simulator is showing a dialog; ask the user to close it, then retry");
    CHECK(response->at("result").at("text") == response->at("result").at("structured").dump());
    server.stop();
}

TEST_CASE("AgentServer bounds queued calls by count and frees capacity after pump",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto config = configFor(scratch);
    config.pump_budget = 1s;
    AgentServer server(executor, host, config);
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());

    for (int id = 1; id <= 64; ++id) {
        REQUIRE(client->sendRawLine(nlohmann::json{
            {"jsonrpc", "2.0"},
            {"id", id},
            {"method", "call"},
            {"params", {{"tool", "queued"}, {"arguments", nlohmann::json::object()}}}}
                                        .dump()));
    }
    awaitQueuedCalls(*client);
    REQUIRE(client->sendRawLine(
        R"({"jsonrpc":"2.0","id":"over-count","method":"call","params":{"tool":"extra","arguments":{}}})"));
    const auto rejected = receiveUntil(*client);
    REQUIRE(rejected.has_value());
    CHECK(rejected->at("id") == "over-count");
    CHECK(rejected->at("error").at("data").at("code") == "OVERLOADED");

    server.pump();
    REQUIRE(client->sendRawLine(
        R"({"jsonrpc":"2.0","id":"after-pump","method":"call","params":{"tool":"next","arguments":{}}})"));
    REQUIRE(client->sendRawLine(R"({"jsonrpc":"2.0","id":99,"method":"barrier"})"));
    bool barrier_seen = false;
    for (int reply_count = 0; reply_count < 70 && !barrier_seen; ++reply_count) {
        const auto response = receiveUntil(*client);
        REQUIRE(response.has_value());
        barrier_seen = response->value("id", nlohmann::json()) == 99;
    }
    REQUIRE(barrier_seen);
    server.pump();
    REQUIRE_FALSE(executor.calls.empty());
    CHECK(executor.calls.back() == "next");
    server.stop();
}

TEST_CASE("AgentServer bounds queued call payload bytes", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());

    const std::string payload(950 * 1024, 'x');
    for (int id = 1; id <= 8; ++id) {
        const nlohmann::json request{
            {"jsonrpc", "2.0"},
            {"id", id},
            {"method", "call"},
            {"params", {{"tool", "queued"}, {"arguments", {{"payload", payload}}}}}};
        const std::string line = request.dump();
        REQUIRE(line.size() < kAgentMaxLineBytes);
        REQUIRE(client->sendRawLine(line));
    }
    awaitQueuedCalls(*client);
    REQUIRE(client->sendRawLine(
        nlohmann::json{{"jsonrpc", "2.0"},
                       {"id", "over-bytes"},
                       {"method", "call"},
                       {"params", {{"tool", "extra"}, {"arguments", {{"payload", payload}}}}}}
            .dump()));
    const auto rejected = receiveUntil(*client);
    REQUIRE(rejected.has_value());
    CHECK(rejected->at("id") == "over-bytes");
    CHECK(rejected->at("error").at("data").at("code") == "OVERLOADED");
    server.stop();
}

TEST_CASE("AgentServer drains queued calls on EOF before completing shutdown", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("queued-before-eof"));
    awaitQueuedCalls(*client);
    client->close();
    server.pump();
    CHECK((executor.calls == std::vector<std::string>{"queued-before-eof"}));
    server.stop();
}

TEST_CASE("stop fails queued calls with SIMULATOR_UNAVAILABLE", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("queued"));
    awaitQueuedCalls(*client);

    server.stop();
    const auto response = receiveUntil(*client);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("result"));
    CHECK(response->at("result").at("is_error") == true);
    CHECK(response->at("result").at("structured").at("error").at("code") ==
          "SIMULATOR_UNAVAILABLE");
}

TEST_CASE("oversized tool results are replaced with a bounded internal error", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    executor.result_override =
        AgentToolResult{false, nlohmann::json{{"payload", std::string(kAgentMaxLineBytes, 'x')}}};
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("oversized"));
    const auto response = pumpUntilReply(server, *client);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("result"));
    const auto &result = response->at("result");
    CHECK(result.at("is_error") == true);
    const auto &structured = result.at("structured");
    const AgentError expected_error{AgentErrorCode::Internal,
                                    "Agent tool result exceeds the 1 MiB protocol limit"};
    CHECK(structured == agentErrorResult(expected_error, executor.epoch()).structured);
    CHECK(result.at("text") == structured.dump());
    CHECK(response->dump().size() <= kAgentMaxLineBytes);
    server.stop();
}

TEST_CASE("a large but bounded result round-trips under the protocol line limit",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    // Large enough that the doubled structured payload exercises the bounding comparison,
    // still comfortably inside the limit.
    const std::string payload(std::size_t{300} * 1024, 'a');
    executor.result_override = AgentToolResult{false, nlohmann::json{{"payload", payload}}};
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("big"));
    const auto response = pumpUntilReply(server, *client);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("id"));
    CHECK(response->at("result").at("is_error") == false);
    CHECK(response->at("result").at("structured").at("payload") == payload);
    CHECK(response->dump().size() <= kAgentMaxLineBytes);
    server.stop();
}

TEST_CASE("Calls nested beyond the depth limit are refused and the server keeps serving",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    std::string error;
    REQUIRE(server.start(&error));
    server.pump();
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello("deep-client", "1.0"));
    REQUIRE(waitFor([&] { return server.status().state == AgentServerState::Connected; }));

    nlohmann::json deep = nlohmann::json::array();
    for (std::size_t level = 1; level < 70; ++level) {
        nlohmann::json outer = nlohmann::json::array();
        outer.push_back(std::move(deep));
        deep = std::move(outer);
    }
    REQUIRE(client->call("test_tool", nlohmann::json{{"deep", std::move(deep)}}));
    const auto rejected = pumpUntilReply(server, *client);
    REQUIRE(rejected.has_value());
    REQUIRE(rejected->contains("error"));
    CHECK(rejected->at("error").at("data").at("code") == "INVALID_ARGUMENT");

    REQUIRE(client->call("test_tool", {{"value", 5}}));
    const auto reply = pumpUntilReply(server, *client);
    REQUIRE(reply.has_value());
    REQUIRE(reply->contains("result"));
    CHECK(reply->at("result").at("is_error") == false);
    server.stop();
}

TEST_CASE("A parked call runs once the dialog closes, however long it waited", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto now = std::chrono::steady_clock::time_point{};
    auto config = configFor(scratch);
    config.park_timeout = 30s;
    config.now = [&] { return now; };
    host.modal = true;
    AgentServer server(executor, host, config);
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("parked"));
    awaitQueuedCalls(*client);
    server.pump(); // the dialog is open at fake time 0, so the call parks
    CHECK(executor.calls.empty());

    now += 31s;
    host.modal = false;
    server.pump();
    CHECK(executor.calls == std::vector<std::string>{"parked"});
    const auto response = receiveUntil(*client);
    REQUIRE(response.has_value());
    REQUIRE(response->contains("result"));
    CHECK(response->at("result").at("is_error") == false);
    server.stop();
}

TEST_CASE("A reopened dialog restarts the park clock for calls still queued", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto now = std::chrono::steady_clock::time_point{};
    auto config = configFor(scratch);
    config.park_timeout = 30s;
    config.now = [&] { return now; };
    host.modal = true;
    AgentServer server(executor, host, config);
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("first"));
    REQUIRE(client->call("second"));
    awaitQueuedCalls(*client);
    server.pump(); // both calls park at fake time 0 while the dialog is open
    CHECK(executor.calls.empty());

    // "first" runs for 40 s with the dialog closed, so "second" stays queued through that period.
    int runs = 0;
    executor.on_execute = [&] {
        if (++runs == 1)
            now += 40s;
    };
    host.modal = false;
    server.pump();
    const auto first = receiveUntil(*client);
    REQUIRE(first.has_value());
    REQUIRE(first->contains("result"));
    CHECK(executor.calls == std::vector<std::string>{"first"});

    host.modal = true; // a new dialog opens at fake time 40 s
    server.pump();     // its park clock starts now, so "second" is not yet timed out
    CHECK_FALSE(client->receive(50ms).has_value());
    now += 31s;
    server.pump();
    const auto busy = receiveUntil(*client);
    REQUIRE(busy.has_value());
    REQUIRE(busy->contains("result"));
    CHECK(busy->at("result").at("structured").at("error").at("code") == "BUSY");
    CHECK(executor.calls == std::vector<std::string>{"first"});
    server.stop();
}

TEST_CASE("A call queued behind a long call still runs while the dialog stays closed",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto now = std::chrono::steady_clock::time_point{};
    auto config = configFor(scratch);
    config.park_timeout = 30s;
    config.now = [&] { return now; };
    host.modal = true;
    AgentServer server(executor, host, config);
    std::string error;
    REQUIRE(server.start(&error));
    auto client = TestBridgeClient::connect(scratch.endpoint(), &error);
    REQUIRE(client.has_value());
    REQUIRE(client->hello());
    REQUIRE(client->call("first"));
    REQUIRE(client->call("second"));
    awaitQueuedCalls(*client);
    server.pump(); // both calls park at fake time 0 while the dialog is open
    CHECK(executor.calls.empty());

    // "first" runs for 40 s after the dialog closes, longer than park_timeout. "second" was parked
    // at fake time 0, so the closed dialog must reset its park clock rather than time it out.
    int runs = 0;
    executor.on_execute = [&] {
        if (++runs == 1)
            now += 40s;
    };
    host.modal = false;
    server.pump();
    CHECK(executor.calls == std::vector<std::string>{"first"});
    server.pump();
    CHECK(executor.calls == std::vector<std::string>{"first", "second"});
    const auto first_reply = receiveUntil(*client);
    REQUIRE(first_reply.has_value());
    REQUIRE(first_reply->contains("result"));
    CHECK(first_reply->at("result").at("is_error") == false);
    const auto second_reply = receiveUntil(*client);
    REQUIRE(second_reply.has_value());
    REQUIRE(second_reply->contains("result"));
    CHECK(second_reply->at("result").at("is_error") == false);
    server.stop();
}

TEST_CASE("AgentServer submit rejects overload immediately and releases slots after pumping",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    TestExecutor executor;
    TestHost host;
    auto config = configFor(scratch);
    config.pump_budget = 1s;
    AgentServer server(executor, host, config);
    for (int index = 0; index < 64; ++index)
        server.submit(AgentCall{.tool = "queued"}, {});

    bool rejected = false;
    server.submit(AgentCall{.tool = "overflow"}, [&](const AgentToolResult &result) {
        rejected = result.is_error && result.structured.at("error").at("code") == "OVERLOADED";
    });
    CHECK(rejected);

    server.pump();
    CHECK(executor.calls.size() == 64);
    bool resumed = false;
    server.submit(AgentCall{.tool = "after-pump"},
                  [&](const AgentToolResult &result) { resumed = !result.is_error; });
    server.pump();
    CHECK(resumed);
    REQUIRE_FALSE(executor.calls.empty());
    CHECK(executor.calls.back() == "after-pump");
}

TEST_CASE("Deferred calls yield across pumps and keep later calls in FIFO order",
          "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    YieldingExecutor executor;
    TestHost host;
    auto config = configFor(scratch);
    config.pump_budget = 1s;
    AgentServer server(executor, host, config);

    std::vector<std::string> completions;
    std::vector<AgentToolResult> results;
    server.submit(AgentCall{.tool = "yield"}, [&](const AgentToolResult &result) {
        completions.push_back(result.structured.at("tool").get<std::string>());
        results.push_back(result);
    });
    server.submit(AgentCall{.tool = "sync"}, [&](const AgentToolResult &result) {
        completions.push_back(result.structured.at("tool").get<std::string>());
        results.push_back(result);
    });
    server.pump();
    CHECK(executor.advances == 1);
    CHECK(completions.empty());
    CHECK(server.status().state == AgentServerState::Busy);

    server.pump();
    CHECK(executor.advances == 2);
    REQUIRE(results.size() == 2);
    CHECK_FALSE(results[0].is_error);
    CHECK_FALSE(results[1].is_error);
    CHECK(completions == std::vector<std::string>{"yield", "sync"});
    CHECK(executor.executed == std::vector<std::string>{"sync"});
}

TEST_CASE("An active deferred call parks and times out while a modal is open", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    YieldingExecutor executor;
    TestHost host;
    auto now = std::chrono::steady_clock::time_point{};
    auto config = configFor(scratch);
    config.park_timeout = 30s;
    config.now = [&] { return now; };
    AgentServer server(executor, host, config);
    bool completed = false;
    AgentToolResult result;
    server.submit(AgentCall{.tool = "yield"}, [&](const AgentToolResult &value) {
        completed = true;
        result = value;
    });

    server.pump();
    REQUIRE(executor.advances == 1);
    host.modal = true;
    server.pump();
    CHECK(executor.advances == 1);
    CHECK_FALSE(completed);

    now += 31s;
    server.pump();
    REQUIRE(completed);
    CHECK(executor.advances == 1);
    CHECK(executor.cancelled);
    CHECK(result.is_error);
    CHECK(result.structured.at("error").at("code") == "BUSY");
}

TEST_CASE("Stopping cancels an active deferred call", "[agent_server]") {
    ScratchDirectory_test_agent_server scratch;
    YieldingExecutor executor;
    executor.completion_step = 100;
    TestHost host;
    AgentServer server(executor, host, configFor(scratch));
    bool completed = false;
    AgentToolResult result;
    server.submit(AgentCall{.tool = "yield"}, [&](const AgentToolResult &value) {
        completed = true;
        result = value;
    });

    server.pump();
    REQUIRE(executor.advances == 1);
    CHECK_FALSE(completed);
    server.stop();

    REQUIRE(completed);
    CHECK(executor.cancelled);
    CHECK(result.is_error);
    CHECK(result.structured.at("error").at("code") == "SIMULATOR_UNAVAILABLE");
}
