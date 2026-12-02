# MCP adapter — AGENTS.md

## Purpose

Provide the UI- and simulator-independent MCP session layer over the agent tool catalog.

## Ownership

- `simulator::mcp_adapter` owns JSON-RPC envelope handling, initialization-era negotiation for 2025-06-18/2025-11-25, stateless 2026-07-28 request metadata, tools discovery/call conversion, and cancellation ID handoff.
- `GuiLink` owns lazy authenticated `rfsim-agent/1` loopback transport for `tools/call`: endpoint lookup, client hello, GUI-token/catalog verification, ordered-argument relay, reply/error conversion, bounded connect/hello/call waits, and failed-channel drop with retry on a later call.
- `McpToolCall` carries ordered JSON arguments to the `GuiLink` boundary; do not convert arguments to unordered JSON before serialization.

## Local Contracts

- Link `simulator::agent_protocol`, `simulator::logging_core`, and `Threads::Threads`; do not include or link simulator, app, UI, or engine modules. `logging_core` supplies `LOG_ERROR` for unexpected bridge call exceptions.
- Select protocol era independently for each request: legacy `initialize` establishes initialization-era support, while modern requests require their own protocol version and client capabilities metadata.
- Modern client information is optional and stateless; an omitted identity is empty for that request. Preserve the initialized legacy identity separately and restore it for later legacy requests after interleaved modern requests.
- If `_meta` is present, it must be an object; reject malformed metadata with `-32602` before `initialize` or any tool dispatch.
- `GuiLink` authenticates `gui_token` with `agentTokensEqual`; malformed reply envelopes or JSON-RPC error fields drop the channel and return `SIMULATOR_UNAVAILABLE`.
- Mapped GUI JSON-RPC tool errors preserve `data.code` and top-level `message` in the common result shape, using `epoch: null` when no epoch is available.
- `runBridge` preserves the 1 MiB line limit, CRLF handling, and oversized-line discard through newline. Its event and call queues are bounded at 64 entries and 8 MiB aggregate payload; the reader never waits for event-queue capacity, and uses a bounded cancellation-token registry so a dropped cancellation event still suppresses only its matching reply. Event-queue overload errors are written by the reader, so stdout backpressure can stall input/EOF observation even though queue admission itself never waits. Client identity and exception diagnostics are control-escaped in stderr; unexpected caller exceptions return generic `INTERNAL`.
- `McpSession::onLine` refuses a parsed request nested beyond 64 containers with `-32600` before any copy of its id or arguments; only a scalar id is echoed, otherwise the id is null. A valid notification over the limit (`jsonrpc` `2.0`, string `method`, no `id`) gets no response; any other id-less over-deep object gets `-32600` with a null id.
- A bare `notifications/cancelled` (no `id`) is handled before initialize or `_meta` negotiation: a string or integer `requestId` sets `cancel_id` and no reply is written. The `id` form stays `-32601`. The bridge suppresses only the matching reply; GUI work continues.
- `BridgeOptions::call_override` is a test seam: when set, `runBridge` routes each `tools/call` through it instead of `GuiLink`, so the caller's exception handling can be exercised. Production leaves it empty.
- A failed connect keeps its OS cause in `GuiLink::lastConnectError()`; `runBridge` writes it to stderr after a `tools/call` returns `SIMULATOR_UNAVAILABLE`. The connect default is 3 s, above the ~2.05 s Windows loopback refusal latency, so a refusal reports its cause instead of `connect loopback timed out`.

## Work Guidance

Keep MCP-specific behavior isolated here so protocol replacement does not affect simulator integration.

## Verification

- `ctest --test-dir build -R '^test_agent_protocol$' --output-on-failure` (the MCP bridge cases, `tests/test_mcp_bridge.cpp`, run in this group)

## Child DOX Index

No child docs.
