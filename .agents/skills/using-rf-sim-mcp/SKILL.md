---
name: using-rf-sim-mcp
description: Use when working with RF Simulator circuits or component libraries via MCP, including library authoring, projects, measurements, or MCP errors.
---

# Using the rf-sim MCP server

Tools act on the open project; `tools/list` has arguments and [reference.md](reference.md) holds errors, field shapes, op rules, and limits.

## Before the first call

- Enable Agent Server (**View > Agent > Agent Server**) or calls return `SIMULATOR_UNAVAILABLE`.
- The catalog has 28 tools; report any missing from `tools/list`.
- MCP cannot open dialogs or revert projects. Writes stay within the project container, `rf_data/` save copies, library entries, and validated `.csv`/`.txt`/`.html` export paths; export paths need an existing folder, and replacing a file needs `overwrite: true`.

## Workflow

1. `circuit_get` (`include_params: true` for values) reports `graphs` and `active_graph` too. Use component `id`s, not label numbers.
2. Call `component_get {epoch, component}` before changing a component for `param_info` and zero-based ports. Output endpoints use `at: {component, port}`.
3. Apply changes in one `circuit_edit` (1–64 ordered ops): `add` takes a lowercase `component_types` key, `move` targets pre-existing components at absolute positions, and `add.position` places new ones.
4. Measure with `measure_port` or `network_analyzer_sweep`; `null` means unavailable, never zero.
5. Requirements: `requirements_get`, edit the whole format-3 object keeping each mode `id` (omit `id` to add), then `requirements_edit {epoch, revision, requirements}` with that read's `revision`. Never invent `input_level_dbm` (the limit reads Incomplete — ask) or send a partial edit silently.
6. Budget: `budget_get` gives mode ids, records, verdicts, and figures; `budget_cascade {mode_id, output, start_index?, count?}` pages a series (≤ 50 points). **A Pass is a prediction, never verification:** confirm with a measurement. Change it only with `budget_edit {epoch, revision?, budget}` keeping each `mode_id` and its `overrides`.
7. Library: read `component_types {type}` (`authorable`, non-file `library_fields`); create with `library_create`; export synthesized filters with `filter_synthesis_export`.
8. Planning/synthesis: `frequency_plan` evaluates a format-1 or saved plan; `frequency_plan_edit {epoch, revision?, plan}` saves it as one checkpoint; `filter_synthesis` and `pfb_filter_design` are read-only calculators; `frequency_plan_export`, `pfb_export_coefficients`, and `design_report_export` write files (reference: Planning, synthesis, and report).

## Epochs

Edits do not change `epoch`; `revision` advances only on state changes. On `STALE_EPOCH`, re-read `circuit_get` (ids restart at 100 and may be reassigned). Panning changes positions, not epoch — re-read before moving.

## Graphs and projects

- `circuit_switch_graph {epoch, graph}` takes the index in `graphs`. It advances the epoch, clears checkpoints, and may reassign ids — re-read and re-plan. Create/rename/delete stay in the GUI.
- `project_load {epoch, path}` returns `UNSAVED_CHANGES` while edits are unsaved; save first or ask. A successful load clears checkpoints and changes the epoch.

## Errors

Ask the user about `SIMULATOR_UNAVAILABLE`, `BUSY`, and `UNSAVED_CHANGES`. Retry `OVERLOADED` when the queue drains; re-read on `STALE_EPOCH`; fix the named argument for `NOT_FOUND`/`INVALID_ARGUMENT`. A call that times out at the 120 s deadline may still have executed (likeliest while minimized or parked on a dialog): re-read `circuit_get` and re-send only what is missing.
