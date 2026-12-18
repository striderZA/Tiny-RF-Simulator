---
type: Engineering testing guide
title: Testing Guide
description: Explains the Catch2, standalone, UI, integration, and GUI-free Test Flow harnesses. Use it to choose focused regression coverage, isolate shared state, and validate tag-triggered releases.
tags: [testing, catch2, ui-testing, integration-testing, regression-testing, test-flow]
sources:
  - id: openwiki-source-17e3636a8122b268d25b0c21
    resource: repo://.github/actions/build-and-test/action.yml
  - id: openwiki-source-4d1d392666be6dfdd7a91a2e
    resource: repo://.github/workflows/release.yml
  - id: openwiki-source-4dd766881eeb1848d297e025
    resource: repo://agent/AGENTS.md
  - id: openwiki-source-566e993351b4fc9de152907f
    resource: repo://app/AGENTS.md
  - id: openwiki-source-e7932f8366579c2ce8c1865d
    resource: repo://app/src/test_flow_widget.cpp
  - id: openwiki-source-8c357fec0d6783d0809a624a
    resource: repo://test_engine/CMakeLists.txt
  - id: openwiki-source-d421666d5c747b865626a28b
    resource: repo://test_flow/AGENTS.md
  - id: openwiki-source-5063b6aa8934c32dd8a94ee1
    resource: repo://tests/AGENTS.md
  - id: openwiki-source-fa68239bf614d837d7e5522c
    resource: repo://tests/CMakeLists.txt
  - id: openwiki-source-86949a298d24dfef3de6fc0c
    resource: repo://tests/test_agent_position_read.cpp
  - id: openwiki-source-798feeba9e1cc5b47be50e7a
    resource: repo://tests/test_flow_boundary.cpp
  - id: openwiki-source-4dfd7f9c1762ef4b4babacaf
    resource: repo://tests/test_issue78_multi_output.cpp
  - id: openwiki-source-8568eb9d2755f18e4ab13407
    resource: repo://tests/test_path_containment.cpp
  - id: openwiki-source-86241b4bc592c332461c936b
    resource: repo://tests/test_temp_paths.h
generated: { by: "omp", at: "2026-12-18T11:15:26.321Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T11:15:26.321Z
---

# Testing Guide

The repository has two test harnesses with different ownership boundaries:

- **Catch2 v3** tests DSP engines, serialization, graph behavior, application integration, security boundaries, and the Test Flow library. The main `tests` target is supplemented by standalone Catch2 executables.
- **imgui_test_engine** drives the application UI through `test_ui`. It verifies visible windows, menus, gestures, and panel interactions; it is not a substitute for testing the model or engine behind a panel.

CTest discovers the main Catch2 cases and standalone targets from `tests/CMakeLists.txt`. Rebuild before running tests so CMake discovery and executables reflect the current registration.

## Test-flow ownership

`test_flow` is a GUI-free library for schema, validation, metrics, and sweeps. `TestFlowWidget` validates through `ValidateFlow()`, starts a resumable `FlowRunSession` from its Run button (`startRun()`), and advances it in bounded UI slices. Agent-server calls use the same resumable session, restoring state and wiring after each row before yielding. Synchronous callers, `AgentApi::execute()` and `TestFlowWidget::run()`, use the one-shot `RunFlowWithinBoundary()`, which snapshots all engines, restores them independently, and rewires. A restoration failure suppresses results and latches the caller until project replacement.

```mermaid
flowchart TD
    file["Flow JSON"] --> loader["test_flow LoadFlowFile"]
    loader --> validate["ValidateFlow"]
    validate -->|valid| panel["TestFlowWidget preview and Run"]
    validate -->|errors| displayError["Panel shows harness wording"]
    panel --> boundary["FlowRunSession slices"]
    boundary --> snapshot["Snapshot every live engine"]
    snapshot --> runner["RunFlow"]
    runner --> restore["Restore each snapshot and rewire inputs"]
    restore --> outcome["Rows, run failure, or restore failure"]
    outcome --> display["Panel table and JSON export"]
```

*The harness owns flow semantics, measurements, and the shared run boundary; the panel owns authoring, UI limits, presentation, and the restore-failure latch.*

Flow conditions use serialized engine keys and positional component IDs, not inspector labels or graph node IDs. Deleting or reordering components can silently redirect a flow reference. Metrics include total and integrated power, peak power and frequency, noise density and integrated noise, peak-to-noise, and SNR; unavailable values encode as JSON `null`.

`ValidateFlow()` exhaustively checks every candidate value and measurement reference in the same order and wording used by `RunFlow()`. It resolves each condition slot once, then checks type, finiteness, integral-ness, and range without mutating the circuit. `RunFlow()` refuses invalid specs before producing rows and starts each sweep row from the targeted components' baseline snapshots. The widget refuses a cartesian sweep above `kMaxRunRows` before execution. `RunFlowWithinBoundary()` snapshots every live engine first, and a snapshot failure refuses the run. It then runs `RunFlow()`, restores each snapshot independently by id so one failure never stops later restores, and rewires graph inputs whatever the outcome. A restore failure outranks the run's own outcome and discards its result. Successful restoration leaves serialized component state and graph links unchanged. A restore failure is distinct from an ordinary run failure and requires circuit reload.

## Running the suite

```bash
cmake --build build
ctest --test-dir build --output-on-failure

# Main Catch2 binary and tag filters
build/bin/tests
build/bin/tests [sparam]
build/bin/tests [edge]
build/bin/tests [bench]

# Focused Test Flow harness, app panel, and agent integration
ctest --test-dir build -R '^test_flow_harness$|^test_flow_app$|^test_agent_api$' --output-on-failure

# App-level agent tests, including position handling
ctest --test-dir build -R '^test_agent_app$' --output-on-failure

# UI tests (a display server is required)
build/bin/test_ui
# UI tests are local-only; use a display.
```

`test_ui` runs the whole UI target for verification. A local `RF_SIM_UI_FILTER` substring can narrow exploratory runs. Flow harness coverage lives in `test_flow_harness`; consult `tests/CMakeLists.txt` for current grouping.

## Current Catch2 inventory

`tests/CMakeLists.txt` is the authoritative inventory: the main `tests` binary holds core cases, and subsystem-group executables hold additional coverage. Not every source has a same-named CTest target. Representative groups include `test_flow_harness`, `test_editor_services`, `test_editor_app`, `test_project`, `test_rf_budget`, `test_agent_api`, `test_agent_app`, and `test_pfb_channelizer`. The flow harness group covers parsing, metrics, one-shot and resumable boundaries; the app group covers panel behavior. Agent app tests include position and project persistence cases.

Regression coverage spans topology and multi-output routing, JSON error isolation, project save/load and containment, extension trust, and numeric engine behavior. Register new test sources in the appropriate group; consult [tests/AGENTS.md](../../tests/AGENTS.md) for focused group commands.

## Isolation and temporary state

Parallel CTest is useful but not universally safe; use the isolation rules below.

The following shared resources require care:

- `tests/test_temp_paths.h` creates a process-private temporary root, avoiding collisions across Catch2 processes.
- `SessionState` writes executable-relative `app.ini` on Windows. App fixtures and `test_ui` use `RUN_SERIAL`; this protects only one CTest invocation, not separate concurrent invocations against the same build tree.
- UI tests need a display and are excluded from CI on all platforms. Windows release builds check both main and aggregate Catch2 registration floors.

## Choosing coverage for a change

Pair the smallest test that exercises the changed ownership boundary with an integration/regression test when state crosses boundaries:

| Change | First focused coverage |
|---|---|
| DSP engine math, noise, phase, filtering, dirty flags | engine subsystem group; cover limiting values and clean-vs-dirty updates |
| Serialization, project load/save, registry or library | `test_project` and `test_component_library`; cover round trips, malformed input, rollback, and containment |
| Runtime topology and editor commands | `test_editor_services`, `test_editor_app`, and `test_node_graph` |
| Receiver requirement measurement or persistence | `test_receiver_requirements` |
| Extensions, external tools, paths, or trust | `test_extensions` and `test_project`; test refusal as well as success |
| Test Flow grammar, metrics, authoring, sweep, snapshot and restore | `test_flow_harness`; use the relevant app test group for panel behavior |
| Test Flow panel, preview, export, or state lifecycle | `test_flow_app`; add a UI case for visible interaction |
| UI display, menus, gestures, layout, tutorial, or tooltips | `test_engine/ui_tests.cpp` through `test_ui`, with model/data assertions in a standalone Catch2 test where ImGui text is not queryable |

Do not put ImGui/GLFW dependencies into pure engine tests. Do not duplicate harness validation rules in the panel: call `ValidateFlow()` and preserve its wording. For new coverage, prefer a standalone target because MinGW-w64 can silently drop registrations appended beyond the main `tests` executable's ceiling; verify the target appears in CTest and run it directly when platform discovery is suspect.

## CI and local verification

Pull requests run no automated CI. Release tags and manual dispatch run the Linux Debug AddressSanitizer job. Release tags test Linux GCC 14 and Windows CLANG64 Release builds; minor/major tags also run Linux Clang 18 and Windows CLANG64 Debug. Every release leg excludes benchmarks and UI tests and Windows verifies registration floors. See [Build & Operations](../operations/build-runbook.md).

Before submitting a change:

```bash
cmake --build build
ctest --test-dir build --output-on-failure
ctest --test-dir build -j8 --output-on-failure   # only with clean extensions/ and one CTest invocation
ctest --test-dir build -R '^test_flow_harness$' --output-on-failure
```

For a new test: add the source/target to `tests/CMakeLists.txt`, use stable process-unique temporary paths, keep app fixtures behind the ImGui context fixture, choose descriptive tags, and confirm CTest discovery. For engine, serialization, graph, extension/path, or UI changes, the focused tests should fail before the fix and pass after it; that is the regression signal that matters more than a stale total count.
