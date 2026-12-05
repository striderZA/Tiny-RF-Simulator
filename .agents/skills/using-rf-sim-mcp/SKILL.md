---
name: using-rf-sim-mcp
description: Use when working with RF Simulator circuits or component libraries via MCP, including library authoring, projects, measurements, or MCP errors.
---

# Using the rf-sim MCP server

Tools act on the open project. Use `tools/list` for arguments and [reference.md](reference.md) for error codes, field shapes, and limits.

## Before the first call

- Enable Agent Server (**View > Agent > Agent Server**) or calls return `SIMULATOR_UNAVAILABLE`.
- The catalog has 19 tools; report any missing from `tools/list`.
- Only `project_save`/`project_load` read or write `.rfsim`; MCP offers no dialogs or checkpoint reverts. Agents write only the project file, the `rf_data/` copies a save makes, and `library_create` JSON.

## Workflow

1. `circuit_get` (`include_params: true` for values). It also reports the project's graph records: `graphs` (names in record order) and `active_graph` (index), both `null` when the host has no graph state. Use each component's `id`, not its label number.
2. Before changing a component, call `component_get {epoch, component}` for its `param_info` and ports. Ports are zero-based; measurements address an output port as `at: {component, port}`.
3. Make changes in one `circuit_edit` (1 to 64 ops, applied in order). `move` takes an existing id and an absolute position; `add.position` places a new component. `component_types` with no `type` lists the valid lowercase registry keys.
4. Measure with `measure_port` or `network_analyzer_sweep`. `null` means unavailable, never zero.
5. For receiver requirements, call `requirements_get`, edit the whole format-3 object keeping each mode's `id` (omit `id` to add a mode), and send it back with `requirements_edit {epoch, revision, requirements}`, using that read's `revision`.
   - Never invent an output-power `input_level_dbm`. Without one the limit reads Incomplete, so ask the user for the level first.
   - If you must leave part of a request out, say so. Never send a partial edit silently.
6. For the RF budget, call `budget_get` after `requirements_get` to learn each mode's ids, records, and predicted verdicts, plus each reached output's figures of merit (noise floor, MDS, SFDR, dynamic range, OIP3, P1dB, gain ripple; shapes in the reference). `budget_cascade {mode_id, output, start_index?, count?}` reads one output's per-frequency series (at most 50 points).
   - **A budget Pass is a prediction from the component models, never verification.** Verify with `measure_port`, `network_analyzer_sweep`, or `receiver_measure`.
   - Change the budget only through `budget_edit {epoch, revision?, budget}` with the whole format-1 object, keeping each record's `mode_id`. A per-mode change belongs in that mode record's `overrides`; do not insert a component into the shared circuit to scope a mode.
   - `budget_cascade` takes no epoch. A `null` series value is no value at that point; the `reasons` table says why.

## Epochs

- Edits do not change `epoch`. `revision` advances only when an edit changes project state.
- On `STALE_EPOCH`, re-read `circuit_get`: project ids restart at 100 and may be reassigned.
- Panning changes positions, not epoch; re-read before moving.

## Graphs

- `circuit_switch_graph {epoch, graph}` makes another record live; `graph` is the record's index in `circuit_get.graphs`, not its name. It returns `BUSY` while a test-flow run is in progress, `INVALID_ARGUMENT` for a negative index, `NOT_FOUND` for an index at or past the record count, and `INVALID_ARGUMENT` when the target is already active. Create, rename, and delete graphs stay in the GUI.
- A switch advances the epoch, clears checkpoints, and makes inactive components invisible to every tool; ids may be reassigned, so call `circuit_get` afterwards and re-plan.

## Projects

- `project_save` writes the open file, or `path` when given. `project_load {epoch, path}` replaces the circuit. Both use absolute `.rfsim` paths.
- `project_load` returns `UNSAVED_CHANGES` while the project has unsaved edits. Save first, or ask the user to save or discard them.
- A successful load clears checkpoints and changes the epoch. Call `circuit_get` afterwards.

## circuit_edit rules

- `add` takes a lowercase registry key; unknown types return `UNKNOWN_TYPE`.
- Ops stop at first error, but earlier ops remain applied. Use `op_index`/`applied`, re-read, then send remaining work; confirm before retrying `NOT_FOUND`.
- To rewire an occupied input (`INPUT_OCCUPIED`), put `{op:"disconnect", to}` before the `connect` in the same call.
- PFB channelizer input 0 accepts only RF ADC output 0 (`ADC_TO_PFB_ONLY`). If no ADC exists, add one (`type: "adc"`, with a `ref`) and route through it in the same call.

## Parameters

- Use top-level `param_info` keys; units appear in suffixes. Array roots such as `tones` replace the whole array.
- Send each array element with all fields. Dotted/indexed keys return `UNKNOWN_KEY`.

## Errors

Ask the user about `SIMULATOR_UNAVAILABLE`, `BUSY` (a dialog is open, or another agent holds the single client slot), and `UNSAVED_CHANGES`. Retry `OVERLOADED` when the queue drains; re-read on `STALE_EPOCH`; fix the named argument for `NOT_FOUND`/`INVALID_ARGUMENT`. A call that times out without a reply (UNAVAILABLE at the client's 120 s deadline) may still have executed — this is likeliest while the window is minimized or a dialog is open, because the app's frame pump is throttled or parked: re-read `circuit_get` and re-send only what is still missing.
