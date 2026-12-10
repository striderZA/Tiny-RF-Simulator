---
name: using-rf-sim-mcp
description: Use when working with RF Simulator circuits or component libraries via MCP, including library authoring, projects, measurements, or MCP errors.
---

# Using the rf-sim MCP server

Tools act on the open project. Use `tools/list` for arguments; [reference.md](reference.md) holds error codes, field shapes, op rules, limits, and worked details.

## Before the first call

- Enable Agent Server (**View > Agent > Agent Server**) or calls return `SIMULATOR_UNAVAILABLE`.
- The catalog has 19 tools; report any missing from `tools/list`.
- MCP cannot open dialogs, revert projects, or touch arbitrary files: agents write only the `.rfsim` project container (via `project_save`/`project_load`), the `rf_data/` copies a save makes, and `library_create` JSON.

## Workflow

1. `circuit_get` (`include_params: true` for values). It also reports the graph records: `graphs` (names) and `active_graph` (index). Use each component's `id`, not its label number.
2. Before changing a component, call `component_get {epoch, component}` for its `param_info` and ports. Ports are zero-based; address an output as `at: {component, port}`.
3. Make changes in one `circuit_edit` (1–64 ops, applied in order): `add` takes a lowercase registry key from `component_types`, `move` targets only pre-existing components at an absolute position, `add.position` places a new one.
4. Measure with `measure_port` or `network_analyzer_sweep`. `null` means unavailable, never zero.
5. For receiver requirements, call `requirements_get`, edit the whole format-3 object keeping each mode's `id` (omit `id` to add a mode), and send it back with `requirements_edit {epoch, revision, requirements}`, using that read's `revision`.
   - Never invent an output-power `input_level_dbm`; without one the limit reads Incomplete — ask the user. Never send a partial edit silently; say what you left out.
6. For the RF budget, call `budget_get` after `requirements_get` for each mode's ids, records, verdicts, and figures of merit. `budget_cascade {mode_id, output, start_index?, count?}` pages one output's per-frequency series (≤ 50 points).
   - **A budget Pass is a prediction, never verification.** Confirm with `measure_port`, `network_analyzer_sweep`, or `receiver_measure`.
   - Change the budget only through `budget_edit {epoch, revision?, budget}` with the whole format-1 object, keeping each record's `mode_id`; per-mode changes go in that record's `overrides`.
7. Library entries: `component_types {type}` for `authorable` and non-file `library_fields`; create with `library_create` (reference: Library authoring).

## Epochs

- Edits do not change `epoch`; `revision` advances only when an edit changes project state. On `STALE_EPOCH`, re-read `circuit_get`: ids restart at 100 and may be reassigned. Panning changes positions, not epoch — re-read before moving.

## Graphs and projects

- `circuit_switch_graph {epoch, graph}` takes the record's index in `graphs`, not its name. A switch advances the epoch, clears checkpoints, hides inactive components, and may reassign ids — call `circuit_get` and re-plan. Create/rename/delete stay in the GUI.
- `project_load {epoch, path}` returns `UNSAVED_CHANGES` while the project has unsaved edits; save first or ask the user. A successful load clears checkpoints and changes the epoch.

## Errors

Ask the user about `SIMULATOR_UNAVAILABLE`, `BUSY`, and `UNSAVED_CHANGES`. Retry `OVERLOADED` when the queue drains; re-read on `STALE_EPOCH`; fix the named argument for `NOT_FOUND`/`INVALID_ARGUMENT`. A call that times out (UNAVAILABLE at the 120 s deadline) may still have executed — likeliest while the window is minimized or parked on a dialog: re-read `circuit_get` and re-send only what is still missing.
