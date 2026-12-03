#include "agent_server.h"

#include "agent_api.h"
#include "agent_catalog.h"
#include "agent_endpoint.h"
#include "agent_socket.h"
#include "agent_token.h"
#include "agent_wire.h"
#include "logging_core.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

using AgentJson = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;
using SteadyClock = std::chrono::steady_clock;
using TimePoint = SteadyClock::time_point;

constexpr std::size_t kMaxQueuedAgentCalls = 64;
constexpr std::size_t kMaxQueuedAgentCallBytes = 8 * 1024 * 1024;

std::size_t agentCallPayloadBytes(const AgentCall &call) {
    return call.tool.size() + call.client.size() + call.arguments.dump().size();
}

AgentToolResult overloadedResult(std::optional<std::uint64_t> epoch) {
    return agentErrorResult(AgentError{AgentErrorCode::Overloaded, "Agent request queue is full"},
                            epoch);
}

bool queueCapacityAvailable(std::size_t count, std::size_t bytes, std::size_t payload_bytes) {
    return count < kMaxQueuedAgentCalls && payload_bytes <= kMaxQueuedAgentCallBytes - bytes;
}

bool validRpcId(const OrderedJson &id) { return id.is_string() || id.is_number(); }
bool validRpcId(const AgentJson &id) { return id.is_string() || id.is_number(); }

AgentJson rpcError(const AgentJson &id, std::string code, std::string message) {
    return {{"jsonrpc", "2.0"},
            {"id", id},
            {"error",
             {{"code", kAgentRpcErrorCode},
              {"message", std::move(message)},
              {"data", {{"code", std::move(code)}}}}}};
}

constexpr auto kAgentWriteTimeout = std::chrono::milliseconds{5000};

bool writeAgentLine(AgentChannel &channel, const std::string &line) {
    return line.size() <= kAgentMaxLineBytes && channel.writeLine(line, kAgentWriteTimeout);
}

bool writeAgentMessage(AgentChannel &channel, const AgentJson &message) {
    try {
        const std::string line = message.dump();
        return writeAgentLine(channel, line);
    } catch (...) {
        return false;
    }
}

AgentJson rpcCallResult(const AgentJson &id, const AgentToolResult &result) {
    return {{"jsonrpc", "2.0"},
            {"id", id},
            {"result",
             {{"is_error", result.is_error},
              {"structured", result.structured},
              {"text", result.structured.dump()}}}};
}

// Returns the reply's serialized protocol line, already bounded: the dump made for the
// size check is reused as the reply, so a queued result is serialized exactly once. If even
// the compact internal-error fallback exceeds the line limit, no sendable reply exists and
// the caller must close the connection (the drop path).
std::optional<std::string> boundedRpcCallResult(const AgentJson &id, const AgentToolResult &result,
                                                std::optional<std::uint64_t> epoch) {
    const auto encode_if_bounded =
        [&id](const AgentToolResult &candidate) -> std::optional<std::string> {
        try {
            AgentJson response = rpcCallResult(id, candidate);
            std::string line = response.dump();
            if (line.size() <= kAgentMaxLineBytes)
                return line;
        } catch (...) {
            // Keep serializer details out of client-facing errors.
        }
        return std::nullopt;
    };

    if (auto line = encode_if_bounded(result))
        return line;

    const AgentToolResult error = agentErrorResult(
        AgentError{AgentErrorCode::Internal, "Agent tool result exceeds the 1 MiB protocol limit"},
        epoch);
    return encode_if_bounded(error);
}

AgentToolResult unavailableResult(std::optional<std::uint64_t> epoch) {
    return agentErrorResult(
        AgentError{AgentErrorCode::SimulatorUnavailable, "RF Simulator is unavailable"}, epoch);
}

void invokeCompletion(const AgentServer::Completion &done, const AgentToolResult &result) {
    if (!done)
        return;
    try {
        done(result);
    } catch (...) {
        // Completion handlers are caller-owned and must not unwind the UI pump or shutdown.
    }
}

long long currentProcessId() {
#ifdef _WIN32
    return static_cast<long long>(_getpid());
#else
    return static_cast<long long>(getpid());
#endif
}

} // namespace

bool agentReplyFitsProtocolLine(const AgentToolResult &result) {
    // The request id is not known to the tool; the reserve covers an id of ordinary length.
    constexpr std::size_t kReplyIdReserve = 4096;
    try {
        const std::size_t envelope = rpcCallResult(AgentJson(0), result).dump().size();
        return envelope + kReplyIdReserve <= kAgentMaxLineBytes;
    } catch (...) {
        return false;
    }
}

struct AgentServer::Impl {
    struct PendingCall {
        AgentCall call;
        Completion done;
        bool has_request = false;
        std::uint64_t session = 0;
        AgentJson id = nullptr;
        std::optional<TimePoint> parked_since;
        std::unique_ptr<IAgentCallTask> task;
        std::size_t payload_bytes = 0;
    };

    struct OutgoingResponse {
        std::uint64_t session = 0;
        // The reply's serialized protocol line, already bounded (see boundedRpcCallResult).
        // Kept in serialized form so the listener thread never re-serializes a large result.
        std::string message_line;
        bool close_connection = false;
        std::optional<AgentJson> id;
        std::optional<AgentToolResult> deferred_result;
        // Set only for in-process submit() calls whose executor yields: the completion runs later
        // and would overwrite the moved-out result before flushOutbox serializes it. The
        // listener thread then serializes it fresh, bounded. Network calls never defer; their
        // result is complete when queued.
        std::optional<std::uint64_t> epoch;
    };

    Impl(IAgentCallExecutor &call_executor, IAgentHost &agent_host,
         const AgentServerConfig &server_config)
        : executor(call_executor), host(agent_host), config(server_config) {}

    IAgentCallExecutor &executor;
    IAgentHost &host;
    const AgentServerConfig &config;

    mutable std::mutex mutex;
    std::mutex lifecycle_mutex;
    std::mutex pump_mutex;
    std::deque<PendingCall> inbox;
    std::size_t inbox_payload_bytes = 0;
    std::optional<PendingCall> active_call;
    std::deque<OutgoingResponse> outbox;
    std::thread listener_thread;
    AgentServerStatus current_status;
    std::string owned_gui_token;
    std::uint64_t next_session = 0;
    std::uint64_t active_session = 0;
    std::uint64_t authenticated_session = 0;
    std::optional<std::uint64_t> current_epoch;
    bool is_running = false;
    bool execution_active = false;
    bool stopping = false;
    bool stop_requested = false;
    bool endpoint_written = false;

    bool running() const {
        std::lock_guard lock(mutex);
        return is_running && !stopping;
    }

    AgentServerStatus status() const {
        std::lock_guard lock(mutex);
        return current_status;
    }

    std::optional<std::uint64_t> epochSnapshotLocked() const { return current_epoch; }

    void refreshEpoch() {
        try {
            const std::uint64_t value = executor.epoch();
            std::lock_guard lock(mutex);
            current_epoch = value;
        } catch (...) {
            // Keep the last epoch snapshot. Never expose executor exceptions on the wire.
        }
    }

    TimePoint now() const {
        try {
            return config.now ? config.now() : SteadyClock::now();
        } catch (...) {
            return SteadyClock::now();
        }
    }

    AgentToolResult unavailableResultLocked() const {
        return ::unavailableResult(epochSnapshotLocked());
    }

    void setStatusFromWorkLocked() {
        if (stopping)
            return;
        if (execution_active || !inbox.empty()) {
            current_status.state = AgentServerState::Busy;
            return;
        }
        if (!is_running) {
            if (current_status.state != AgentServerState::Error)
                current_status = {};
            return;
        }
        if (authenticated_session != 0) {
            current_status.state = AgentServerState::Connected;
            return;
        }
        current_status = {AgentServerState::Waiting, {}, {}, {}};
    }

    bool start(std::string *error) {
        std::lock_guard lifecycle_lock(lifecycle_mutex);
        if (error)
            error->clear();
        {
            std::lock_guard lock(mutex);
            if (is_running && !stopping)
                return true;
        }

        if (listener_thread.joinable())
            listener_thread.join();
        removeOwnedEndpoint();

        std::string bind_error;
        auto listener = AgentListener::bindLoopback(&bind_error);
        if (!listener) {
            failStart(error, bind_error.empty() ? "could not bind agent listener" : bind_error);
            return false;
        }

        auto bridge = generateAgentToken();
        auto gui = generateAgentToken();
        if (!bridge || !gui) {
            failStart(error, "could not generate agent session tokens");
            return false;
        }
        while (agentTokensEqual(*bridge, *gui)) {
            gui = generateAgentToken();
            if (!gui) {
                failStart(error, "could not generate agent session tokens");
                return false;
            }
        }

        AgentEndpoint endpoint;
        endpoint.port = listener->port();
        endpoint.bridge_token = *bridge;
        endpoint.gui_token = *gui;
        endpoint.pid = currentProcessId();
        endpoint.app_version = config.app_version;
        endpoint.catalog_version = kAgentCatalogVersion;
        std::string endpoint_error;
        if (!writeAgentEndpoint(config.endpoint_file, endpoint, &endpoint_error)) {
            failStart(error,
                      endpoint_error.empty() ? "could not write agent endpoint" : endpoint_error);
            return false;
        }

        {
            std::lock_guard lock(mutex);
            owned_gui_token = *gui;
            endpoint_written = true;
            is_running = true;
            stopping = false;
            stop_requested = false;
            active_session = 0;
            authenticated_session = 0;
            current_status = {AgentServerState::Waiting, {}, {}, {}};
            setStatusFromWorkLocked();
        }

        try {
            AgentListener thread_listener = std::move(*listener);
            listener_thread =
                std::thread([this, thread_listener = std::move(thread_listener),
                             bridge = std::move(*bridge), gui = std::move(*gui)]() mutable {
                    listenerLoop(std::move(thread_listener), std::move(bridge), std::move(gui));
                });
        } catch (...) {
            {
                std::lock_guard lock(mutex);
                is_running = false;
                current_status = {
                    AgentServerState::Error, {}, {}, "could not start agent listener thread"};
            }
            if (error)
                *error = "could not start agent listener thread";
            removeOwnedEndpoint();
            return false;
        }
        return true;
    }

    void failStart(std::string *error, const std::string &message) {
        std::lock_guard lock(mutex);
        is_running = false;
        stopping = false;
        stop_requested = false;
        current_status = {AgentServerState::Error, {}, {}, message};
        if (error)
            *error = message;
    }

    void removeOwnedEndpoint() {
        std::string token;
        bool should_remove = false;
        {
            std::lock_guard lock(mutex);
            token = owned_gui_token;
            should_remove = endpoint_written && !token.empty();
            endpoint_written = false;
            owned_gui_token.clear();
        }
        if (should_remove)
            (void)removeAgentEndpointIfOwned(config.endpoint_file, token);
    }

    void stop() {
        std::unique_lock lifecycle_lock(lifecycle_mutex);
        {
            std::lock_guard lock(mutex);
            stopping = true;
            is_running = false;
        }

        std::vector<std::pair<Completion, AgentToolResult>> completions;
        {
            std::lock_guard pump_lock(pump_mutex);
            std::optional<PendingCall> active;
            if (active_call) {
                active = std::move(active_call);
                active_call.reset();
            }
            std::optional<AgentToolResult> active_result;
            if (active) {
                {
                    std::lock_guard lock(mutex);
                    active_result = unavailableResultLocked();
                }
                if (active->task)
                    active->task->cancelWithResult(*active_result);
            }

            std::lock_guard lock(mutex);
            execution_active = false;
            if (active) {
                AgentToolResult result = std::move(*active_result);
                if (active->has_request) {
                    outbox.push_back(
                        responseForCall(active->session, active->id, result, current_epoch));
                }
                if (active->done)
                    completions.emplace_back(std::move(active->done), std::move(result));
            }
            while (!inbox.empty()) {
                PendingCall pending = std::move(inbox.front());
                inbox_payload_bytes -= pending.payload_bytes;
                inbox.pop_front();
                AgentToolResult result = unavailableResultLocked();
                if (pending.has_request) {
                    outbox.push_back(
                        responseForCall(pending.session, pending.id, result, current_epoch));
                }
                if (pending.done)
                    completions.emplace_back(std::move(pending.done), std::move(result));
            }
            stop_requested = true;
        }
        if (listener_thread.joinable())
            listener_thread.join();
        removeOwnedEndpoint();

        {
            std::lock_guard lock(mutex);
            active_session = 0;
            authenticated_session = 0;
            stopping = false;
            stop_requested = false;
            current_status = {};
        }
        lifecycle_lock.unlock();
        for (const auto &[done, result] : completions)
            invokeCompletion(done, result);
    }

    void submit(AgentCall call, Completion done) {
        std::optional<AgentToolResult> rejected;
        {
            std::lock_guard lock(mutex);
            if (stopping) {
                rejected = unavailableResultLocked();
            } else {
                const std::size_t payload_bytes = agentCallPayloadBytes(call);
                if (!queueCapacityAvailable(inbox.size(), inbox_payload_bytes, payload_bytes)) {
                    rejected = ::overloadedResult(epochSnapshotLocked());
                } else {
                    inbox_payload_bytes += payload_bytes;
                    inbox.push_back({std::move(call), std::move(done), false, 0, nullptr,
                                     std::nullopt, nullptr, payload_bytes});
                    setStatusFromWorkLocked();
                }
            }
        }
        if (rejected)
            invokeCompletion(done, *rejected);
    }

    bool enqueueNetworkCall(AgentCall call, std::uint64_t session, AgentJson id) {
        std::lock_guard lock(mutex);
        if (stopping) {
            AgentToolResult result = unavailableResultLocked();
            outbox.push_back(responseForCall(session, id, result, current_epoch));
            return true;
        }
        const std::size_t payload_bytes = agentCallPayloadBytes(call) + id.dump().size();
        if (!queueCapacityAvailable(inbox.size(), inbox_payload_bytes, payload_bytes))
            return false;
        inbox_payload_bytes += payload_bytes;
        inbox.push_back({std::move(call),
                         {},
                         true,
                         session,
                         std::move(id),
                         std::nullopt,
                         nullptr,
                         payload_bytes});
        setStatusFromWorkLocked();
        return true;
    }

    OutgoingResponse responseForCall(std::uint64_t session, const AgentJson &id,
                                     const AgentToolResult &result,
                                     std::optional<std::uint64_t> epoch) const {
        // Serialize and bound the reply once, at queue time: boundedRpcCallResult reuses the
        // dump made for the size check, so the listener thread writes the queued line and
        // never re-serializes a large result. The deferred_result path (see OutgoingResponse)
        // is the only exception.
        auto line = boundedRpcCallResult(id, result, epoch);
        if (!line)
            return {session, {}, true};
        return {session, std::move(*line), false};
    }

    void queueResult(const PendingCall &pending, AgentToolResult result) {
        // Deferred only for in-process submit() calls whose executor yields: the completion
        // runs later and would overwrite the moved-out result before serialization. Network
        // calls never defer; their result is complete when queued, and is serialized and
        // bounded here (see responseForCall).
        if (!pending.has_request)
            return;
        OutgoingResponse response{pending.session, {}, false, pending.id, std::move(result),
                                  epochSnapshot()};
        std::lock_guard lock(mutex);
        outbox.push_back(std::move(response));
    }

    void finishCall(PendingCall pending, AgentToolResult result,
                    std::vector<std::pair<Completion, AgentToolResult>> &completions) {
        if (pending.has_request) {
            if (pending.done)
                queueResult(pending, result);
            else
                queueResult(pending, std::move(result));
        }
        if (pending.done)
            completions.emplace_back(std::move(pending.done), std::move(result));
    }

    // Lock ordering is mutex -> pump_mutex inside stop() and pump(); lifecycle_mutex is taken
    // first in start()/stop() alone and is never held while taking the other two. Pump
    // completion handlers run after pump_lock.unlock() so they can take any of these locks
    // without deadlocking against the pump.
    void pump() {
        std::unique_lock pump_lock(pump_mutex);
        std::vector<std::pair<Completion, AgentToolResult>> completions;
        {
            std::lock_guard lock(mutex);
            if (stopping)
                return;
        }

        refreshEpoch();
        const TimePoint pump_started = now();
        std::size_t completed = 0;
        for (;;) {
            if (completed != 0 && now() - pump_started >= config.pump_budget)
                break;

            PendingCall pending;
            bool resuming = false;
            {
                std::lock_guard lock(mutex);
                if (stopping)
                    break;
                if (active_call) {
                    pending = std::move(*active_call);
                    active_call.reset();
                    resuming = true;
                } else if (inbox.empty()) {
                    break;
                }
            }

            if (resuming) {
                bool modal_open = false;
                try {
                    modal_open = host.appModalOpen();
                } catch (...) {
                    AgentToolResult result =
                        agentErrorResult(AgentError{AgentErrorCode::Internal,
                                                    "could not inspect simulator dialog state"},
                                         epochSnapshot());
                    if (pending.task)
                        pending.task->cancelWithResult(result);
                    {
                        std::lock_guard lock(mutex);
                        execution_active = false;
                        setStatusFromWorkLocked();
                    }
                    finishCall(std::move(pending), std::move(result), completions);
                    ++completed;
                    continue;
                }

                const TimePoint observed_at = now();
                bool timed_out = false;
                bool parked = false;
                bool server_stopping = false;
                {
                    std::lock_guard lock(mutex);
                    if (stopping) {
                        active_call = std::move(pending);
                        server_stopping = true;
                    } else if (modal_open) {
                        if (!pending.parked_since)
                            pending.parked_since = observed_at;
                        for (PendingCall &queued : inbox) {
                            if (!queued.parked_since)
                                queued.parked_since = observed_at;
                        }
                        timed_out = observed_at - *pending.parked_since > config.park_timeout;
                        parked = !timed_out;
                    } else {
                        pending.parked_since.reset();
                        for (PendingCall &queued : inbox)
                            queued.parked_since.reset();
                    }
                    if (parked) {
                        active_call = std::move(pending);
                        execution_active = true;
                        setStatusFromWorkLocked();
                    } else if (timed_out) {
                        execution_active = false;
                        setStatusFromWorkLocked();
                    }
                }
                if (server_stopping || parked)
                    break;
                if (timed_out) {
                    AgentToolResult result = agentErrorResult(
                        AgentError{AgentErrorCode::Busy, "RF Simulator is showing a dialog; ask "
                                                         "the user to close it, then retry"},
                        epochSnapshot());
                    if (pending.task)
                        pending.task->cancelWithResult(result);
                    finishCall(std::move(pending), std::move(result), completions);
                    ++completed;
                    continue;
                }
            }

            if (!resuming) {
                bool modal_open = false;
                try {
                    modal_open = host.appModalOpen();
                } catch (...) {
                    {
                        std::lock_guard lock(mutex);
                        if (inbox.empty() || stopping)
                            break;
                        pending = std::move(inbox.front());
                        inbox_payload_bytes -= pending.payload_bytes;
                        inbox.pop_front();
                    }
                    AgentToolResult result =
                        agentErrorResult(AgentError{AgentErrorCode::Internal,
                                                    "could not inspect simulator dialog state"},
                                         epochSnapshot());
                    finishCall(std::move(pending), std::move(result), completions);
                    ++completed;
                    continue;
                }

                const TimePoint observed_at = now();
                bool timed_out = false;
                bool parked = false;
                {
                    std::lock_guard lock(mutex);
                    if (stopping || inbox.empty())
                        break;
                    if (modal_open) {
                        for (PendingCall &queued : inbox) {
                            if (!queued.parked_since)
                                queued.parked_since = observed_at;
                        }
                    } else {
                        // The park clock runs only while a dialog is open.
                        for (PendingCall &queued : inbox)
                            queued.parked_since.reset();
                    }
                    PendingCall &front = inbox.front();
                    timed_out = modal_open && front.parked_since &&
                                observed_at - *front.parked_since > config.park_timeout;
                    if (modal_open && !timed_out) {
                        parked = true;
                    } else {
                        pending = std::move(front);
                        inbox_payload_bytes -= pending.payload_bytes;
                        inbox.pop_front();
                        if (!timed_out) {
                            execution_active = true;
                            setStatusFromWorkLocked();
                        }
                    }
                }

                if (parked)
                    break;
                if (timed_out) {
                    AgentToolResult result = agentErrorResult(
                        AgentError{AgentErrorCode::Busy, "RF Simulator is showing a dialog; ask "
                                                         "the user to close it, then retry"},
                        epochSnapshot());
                    finishCall(std::move(pending), std::move(result), completions);
                    ++completed;
                    continue;
                }
            }

            // Reserve most of the 16.7 ms frame for the remaining app update and rendering.
            // A yielded task has no per-call yield cap: a task that always returns nullopt stays
            // active indefinitely by design (it is the executor's responsibility to finish), and
            // the modal park path is what bounds how long it can starve later calls.
            const auto task_budget = std::min(config.pump_budget, std::chrono::milliseconds{6});
            std::optional<AgentToolResult> result;
            try {
                if (!pending.task)
                    pending.task = executor.beginCall(pending.call);
                if (pending.task)
                    result = pending.task->advance(task_budget);
                else
                    result =
                        agentErrorResult(AgentError{AgentErrorCode::Internal,
                                                    "agent executor did not create a call task"},
                                         epochSnapshot());
            } catch (...) {
                result = agentErrorResult(AgentError{AgentErrorCode::Internal,
                                                     "internal error while processing agent call"},
                                          epochSnapshot());
                if (pending.task)
                    pending.task->cancelWithResult(*result);
            }

            if (!result) {
                std::lock_guard lock(mutex);
                active_call = std::move(pending);
                execution_active = true;
                setStatusFromWorkLocked();
                break;
            }

            pending.task.reset();
            refreshEpoch();
            {
                std::lock_guard lock(mutex);
                execution_active = false;
                setStatusFromWorkLocked();
            }
            finishCall(std::move(pending), std::move(*result), completions);
            ++completed;
        }

        {
            std::lock_guard lock(mutex);
            setStatusFromWorkLocked();
        }
        pump_lock.unlock();
        for (const auto &[done, result] : completions)
            invokeCompletion(done, result);
    }

    std::optional<std::uint64_t> epochSnapshot() const {
        std::lock_guard lock(mutex);
        return current_epoch;
    }

    void listenerLoop(AgentListener listener, std::string expected_bridge_token,
                      std::string gui_token) noexcept {
        std::optional<AgentChannel> client;
        bool authenticated = false;
        std::uint64_t session = 0;
        TimePoint hello_deadline{};
        std::string client_name;
        std::string client_version;
        // A newcomer that arrives while the previous client is still registered waits here, for
        // at most kReplacementGrace, until that client's EOF is observed. Bridge identity changes
        // close one link and then open the next, so the newcomer is not refused BUSY meanwhile.
        std::optional<AgentChannel> waiting;
        TimePoint waiting_deadline{};
        constexpr auto kReplacementGrace = std::chrono::milliseconds{100};
        const auto admit = [&](AgentChannel channel) {
            client.emplace(std::move(channel));
            session = allocateSession();
            hello_deadline = SteadyClock::now() +
                             std::max(config.hello_timeout, std::chrono::milliseconds::zero());
            authenticated = false;
            client_name.clear();
            client_version.clear();
        };

        try {
            for (;;) {
                bool should_stop_accepting = false;
                bool requested_stop = false;
                {
                    std::lock_guard lock(mutex);
                    should_stop_accepting = stopping;
                    requested_stop = stop_requested;
                }

                if (!should_stop_accepting) {
                    const auto accept_timeout =
                        client ? std::chrono::milliseconds{1} : std::chrono::milliseconds{10};
                    auto accepted = listener.accept(accept_timeout);
                    if (accepted) {
                        if (client || waiting) {
                            if (waiting) {
                                const AgentJson busy =
                                    rpcError(nullptr, "BUSY", "another agent is connected");
                                (void)writeAgentMessage(*accepted, busy);
                                accepted->close();
                            } else {
                                waiting.emplace(std::move(*accepted));
                                waiting_deadline = SteadyClock::now() + kReplacementGrace;
                            }
                        } else {
                            admit(std::move(*accepted));
                        }
                    }
                } else if (!requested_stop) {
                    std::this_thread::sleep_for(std::chrono::milliseconds{10});
                }

                if (client && client->isOpen()) {
                    bool shutting_down = false;
                    {
                        std::lock_guard lock(mutex);
                        shutting_down = stopping;
                    }
                    if (!shutting_down) {
                        if (!authenticated && SteadyClock::now() >= hello_deadline) {
                            // Best-effort: tell the client why it was dropped before closing.
                            const AgentJson timeout =
                                rpcError(nullptr, "AUTH_TIMEOUT",
                                         "client did not complete the hello handshake in time");
                            (void)writeAgentMessage(*client, timeout);
                            closeSession(client, authenticated, session, client_name,
                                         client_version);
                            authenticated = false;
                            session = 0;
                        } else {
                            std::string line;
                            const AgentReadStatus read_status =
                                client->readLine(line, std::chrono::milliseconds{1});
                            if (read_status == AgentReadStatus::Closed ||
                                read_status == AgentReadStatus::Oversized ||
                                read_status == AgentReadStatus::Error) {
                                closeSession(client, authenticated, session, client_name,
                                             client_version);
                                authenticated = false;
                                session = 0;
                            } else if (read_status == AgentReadStatus::Line) {
                                if (!authenticated) {
                                    if (!handleHello(line, *client, session, expected_bridge_token,
                                                     gui_token, client_name, client_version)) {
                                        closeSession(client, authenticated, session, client_name,
                                                     client_version);
                                        authenticated = false;
                                        session = 0;
                                    } else {
                                        authenticated = true;
                                        setConnected(session, client_name, client_version);
                                    }
                                } else if (!handleCall(line, session, client_name, *client)) {
                                    closeSession(client, authenticated, session, client_name,
                                                 client_version);
                                    authenticated = false;
                                    session = 0;
                                }
                            } else if (read_status == AgentReadStatus::Timeout) {
                                // No idle sleep while a newcomer waits, so the grace check
                                // below runs right after this read, not up to 8 ms later.
                                if (!waiting)
                                    std::this_thread::sleep_for(std::chrono::milliseconds{8});
                            }
                        }
                    }
                } else if (client) {
                    closeSession(client, authenticated, session, client_name, client_version);
                    authenticated = false;
                    session = 0;
                }

                if (waiting && !client) {
                    admit(std::move(*waiting));
                    waiting.reset();
                } else if (waiting && SteadyClock::now() >= waiting_deadline) {
                    const AgentJson busy = rpcError(nullptr, "BUSY", "another agent is connected");
                    (void)writeAgentMessage(*waiting, busy);
                    waiting->close();
                    waiting.reset();
                }
                if (!flushOutbox(client, authenticated, session)) {
                    closeSession(client, authenticated, session, client_name, client_version);
                    authenticated = false;
                    session = 0;
                }

                bool queue_empty = false;
                {
                    std::lock_guard lock(mutex);
                    queue_empty = outbox.empty();
                    requested_stop = stop_requested;
                }
                if (requested_stop && queue_empty)
                    break;
            }
        } catch (...) {
            std::string detail = "unknown exception";
            try {
                throw;
            } catch (const std::exception &error) {
                detail = error.what();
            } catch (...) {
            }
            try {
                LOG_ERROR("agent listener thread failed: %s", detail.c_str());
            } catch (...) {
                // The log must never become the crash.
            }
            if (client)
                client->close();
            std::lock_guard lock(mutex);
            if (!stopping) {
                is_running = false;
                current_status = {AgentServerState::Error, {}, {}, "agent listener failed"};
            }
        }

        if (client)
            closeSession(client, authenticated, session, client_name, client_version);
        if (waiting)
            waiting->close();
        listener.close();
    }

    std::uint64_t allocateSession() {
        std::lock_guard lock(mutex);
        active_session = ++next_session;
        return active_session;
    }

    bool handleHello(const std::string &line, AgentChannel &channel, std::uint64_t session,
                     const std::string &expected_bridge_token, const std::string &gui_token,
                     std::string &name, std::string &version) {
        AgentJson request;
        try {
            request = AgentJson::parse(line);
        } catch (...) {
            return false;
        }
        if (!request.is_object() || !request.contains("jsonrpc") ||
            !request["jsonrpc"].is_string() || request["jsonrpc"] != "2.0" ||
            !request.contains("id") || !validRpcId(request["id"]) || !request.contains("method") ||
            !request["method"].is_string() || request["method"] != "hello" ||
            !request.contains("params") || !request["params"].is_object())
            return false;

        const AgentJson &params = request["params"];
        if (!params.contains("protocol") || !params["protocol"].is_string() ||
            params["protocol"] != std::string{kAgentWireProtocol} ||
            !params.contains("bridge_token") || !params["bridge_token"].is_string() ||
            !agentTokensEqual(params["bridge_token"].get<std::string>(), expected_bridge_token) ||
            !params.contains("catalog_version") || !params["catalog_version"].is_number_integer() ||
            !params.contains("client") || !params["client"].is_object() ||
            !params["client"].contains("name") || !params["client"]["name"].is_string() ||
            !params["client"].contains("version") || !params["client"]["version"].is_string())
            return false;

        const bool catalog_matches = params["catalog_version"] == kAgentCatalogVersion;
        name = params["client"]["name"].get<std::string>();
        version = params["client"]["version"].get<std::string>();
        const AgentJson id = request["id"];
        if (!catalog_matches) {
            const AgentJson mismatch =
                rpcError(id, "VERSION_MISMATCH", "agent catalog version mismatch");
            (void)writeAgentMessage(channel, mismatch);
            return false;
        }

        std::optional<std::uint64_t> epoch;
        {
            // TOCTOU window: active_session can change between the hello-detection check above
            // and this re-read. The check here re-closes the gap: a session that was replaced
            // while its hello line was being validated fails this check and the caller drops
            // the connection, so a stale channel can never become the authenticated one.
            std::lock_guard lock(mutex);
            if (active_session != session)
                return false;
            epoch = current_epoch;
        }
        const AgentJson hello_result = {
            {"jsonrpc", "2.0"},
            {"id", id},
            {"result",
             {{"gui_token", gui_token},
              {"app_version", config.app_version},
              {"catalog_version", kAgentCatalogVersion},
              {"epoch", epoch ? AgentJson(*epoch) : AgentJson(nullptr)}}}};
        return writeAgentMessage(channel, hello_result);
    }

    bool handleCall(const std::string &line, std::uint64_t session, const std::string &client_name,
                    AgentChannel &channel) {
        OrderedJson request;
        try {
            request = OrderedJson::parse(line);
        } catch (...) {
            return false;
        }
        const AgentJson id =
            request.is_object() && request.contains("id") && validRpcId(request["id"])
                ? AgentJson(request["id"])
                : AgentJson(nullptr);
        if (!agentJsonDepthWithin(request)) {
            const AgentJson invalid =
                rpcError(id, "INVALID_ARGUMENT", "call request is nested too deeply");
            return writeAgentMessage(channel, invalid);
        }
        if (!request.is_object() || !request.contains("jsonrpc") ||
            !request["jsonrpc"].is_string() || request["jsonrpc"] != "2.0" ||
            !request.contains("id") || !validRpcId(request["id"]) || !request.contains("method") ||
            !request["method"].is_string() || request["method"] != "call" ||
            !request.contains("params") || !request["params"].is_object()) {
            const AgentJson invalid = rpcError(id, "INVALID_ARGUMENT", "invalid call request");
            return writeAgentMessage(channel, invalid);
        }

        const OrderedJson &params = request["params"];
        if (!params.contains("tool") || !params["tool"].is_string() ||
            params["tool"].get_ref<const std::string &>().empty() ||
            !params.contains("arguments") || !params["arguments"].is_object()) {
            const AgentJson invalid = rpcError(id, "INVALID_ARGUMENT", "invalid call request");
            return writeAgentMessage(channel, invalid);
        }

        AgentCall call;
        call.tool = params["tool"].get<std::string>();
        call.arguments = params["arguments"];
        call.client = client_name;
        if (!enqueueNetworkCall(std::move(call), session, id)) {
            const AgentJson overloaded = rpcError(id, "OVERLOADED", "Agent request queue is full");
            return writeAgentMessage(channel, overloaded);
        }
        return true;
    }

    void setConnected(std::uint64_t session, const std::string &name, const std::string &version) {
        std::lock_guard lock(mutex);
        if (active_session != session || stopping)
            return;
        authenticated_session = session;
        current_status.client_name = name;
        current_status.client_version = version;
        current_status.error.clear();
        setStatusFromWorkLocked();
    }

    void closeSession(std::optional<AgentChannel> &client, bool was_authenticated,
                      std::uint64_t session, std::string &name, std::string &version) {
        if (client) {
            client->close();
            client.reset();
        }
        {
            std::lock_guard lock(mutex);
            if (active_session == session)
                active_session = 0;
            if (was_authenticated && authenticated_session == session) {
                authenticated_session = 0;
                current_status.client_name.clear();
                current_status.client_version.clear();
                setStatusFromWorkLocked();
            }
            outbox.erase(std::remove_if(outbox.begin(), outbox.end(),
                                        [session](const OutgoingResponse &response) {
                                            return response.session == session;
                                        }),
                         outbox.end());
        }
        name.clear();
        version.clear();
    }

    bool flushOutbox(std::optional<AgentChannel> &client, bool authenticated,
                     std::uint64_t session) {
        for (;;) {
            OutgoingResponse response;
            bool have_response = false;
            {
                std::lock_guard lock(mutex);
                if (outbox.empty())
                    return true;
                if (!client || !authenticated || outbox.front().session != session) {
                    outbox.pop_front();
                    continue;
                }
                response = std::move(outbox.front());
                outbox.pop_front();
                have_response = true;
            }
            if (response.deferred_result) {
                // The one deferred path: serialize fresh, bounded, here on the listener thread.
                if (!response.id)
                    return false;
                const auto line =
                    boundedRpcCallResult(*response.id, *response.deferred_result, response.epoch);
                if (!line)
                    return false;
                response.message_line = std::move(*line);
            }
            if (response.close_connection || !writeAgentLine(*client, response.message_line))
                return false;
        }
    }
};

AgentServer::AgentServer(IAgentCallExecutor &executor, IAgentHost &host, AgentServerConfig config)
    : m_config(std::move(config)), m_impl(std::make_unique<Impl>(executor, host, m_config)) {}

AgentServer::~AgentServer() { stop(); }

bool AgentServer::start(std::string *error) { return m_impl->start(error); }

void AgentServer::stop() { m_impl->stop(); }

bool AgentServer::running() const { return m_impl->running(); }

void AgentServer::submit(AgentCall call, Completion done) {
    m_impl->submit(std::move(call), std::move(done));
}

void AgentServer::pump() { m_impl->pump(); }

AgentServerStatus AgentServer::status() const { return m_impl->status(); }

const AgentServerConfig &AgentServer::config() const { return m_config; }
