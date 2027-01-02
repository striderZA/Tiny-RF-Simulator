# Agent (MCP)

The local `rf-sim-mcp` bridge connects an MCP client to the project that is open in Tiny RF Simulator.
For installation details, see [Install](install.md). For client configuration examples, see the [repository README](../README.md).

The installers set up the agent skills (such as `using-rf-sim-mcp`) into `~/.agents/skills` (Linux) or `%USERPROFILE%\.agents\skills` (Windows); see [Agent skills](install.md#agent-skills).

The bridge can read and edit the circuit, run measurements and sweeps, save or load `.rfsim` project files, edit receiver requirements and the RF budget, create reusable component-library entries, plan frequency conversions, synthesize filters, design PFB prototypes, and export the design report. Library authoring is separate from circuit editing and does not place an instance. The bridge cannot open file dialogs, and it cannot read or write arbitrary files: agents write only the project file, the `rf_data/` copies a save makes, `library_create` JSON, project-library filter parts, and extension-checked `.csv`, `.txt`, and `.html` exports named by their tools. Both project tools take absolute paths to `.rfsim` files.

## Connect an agent

A tool call travels from the client, through the bridge, to the open project, and back:

```mermaid
flowchart LR
    CLI["MCP client"] -- "standard input/output" --> BR["rf-sim-mcp bridge"]
    BR -- "reads the private<br/>connection file" --> APP["Tiny RF Simulator,<br/>Agent Server enabled"]
    APP --> PRJ["The open project:<br/>read, edit, measure, save"]
    PRJ -->|"result, epoch, revision"| CLI
```

Keep Tiny RF Simulator open. Select **View > Agent**, then enable **Agent Server**.
The MCP client can connect only while **Agent Server** is on — otherwise every tool call returns `SIMULATOR_UNAVAILABLE` with a message that says so. The setting is remembered between runs. One client is admitted at a time; a second gets `BUSY`.

The client launches the bridge over standard input/output. In the release layout the bridge sits beside the simulator executable, and no extra arguments are needed:

```json
{
  "mcpServers": {
    "rf-sim": {
      "command": "<install dir>/rf-sim-mcp"
    }
  }
}
```

On Windows, use `rf-sim-mcp.exe` in the `command`. For Claude Code:

```sh
claude mcp add rf-sim -- "<install dir>/rf-sim-mcp"
```

While the server is on, the app writes a private connection file in your user profile (never beside the executable) that the bridge reads. Do not edit or share it. If you keep the bridge somewhere other than beside the simulator, pass `--endpoint <file>` to point it at the matching connection file.

The bridge listens on the loopback interface only. It protects the connection from other local accounts and from web pages; it does not protect against other software running as your user, or administrators.

## The Agent panel

**View > Agent** shows:

- **Status** — `Off`, `Waiting for a client`, `Connected: <client>`, `Busy: calls are waiting`, or an error message. The menu bar shows the same state; clicking it opens the panel.
- **Recent calls** — the newest fifty calls with their result and duration.
- **Checkpoints** — one entry per call that changed the project, newest first, each with a **Revert to before this call** button.

Closing the Agent panel does not stop the server.

## The tools

Read-only — they never change the project and never create a checkpoint:

- `circuit_get` and `component_get` — the circuit, its components, positions, parameters, and the Network Analyzer settings. `circuit_get` also reports the project's graph records as `graphs` (names in record order) and `active_graph`, both `null` when the host has no graph state.
- `component_types` and `library_search` — registered types with their fields, and library parts by part number, manufacturer, or description.
- `measure_port` — total power, peak, noise floor, tones, and SNR at one output port, with an optional trace. On a PFB channel output (port 1) the tone and peak frequencies are offsets from the active channel centre; the PFB full-band output (port 2) keeps absolute frequencies and reports input-referred tone levels, so a tone reads its input level, and its SNR is the analyzer's RBW measurement.
- `receiver_measure` — output-power, IIP3, and input/output P1dB sweeps between two points; repeat the call while it reports `in_progress`.
- `requirements_get`, `budget_get`, `budget_cascade` — the receiver requirements, the budget (including its phase-noise blockers) and each mode's predicted verdicts with per-output figures of merit (MDS, noise floor, SFDR, DR2, DR3, output IP3, output P1dB, phase-noise-limited SNR, reciprocal mixing floor), and one mode's per-frequency cascade series, including each stage's frequency plane, for a mixer its LO, LO side, image rejection, spur mode and order, isolations, phase-noise profile flag, image frequency, image-noise contribution, and first in-band spur report, cumulative phase-noise-limited SNR and reciprocal mixing floor, and for an ADC its Nyquist zone, decimated output frequency, spectral inversion, alias collision, and fold noise, plus path model `warnings`.
- `budget_mismatch` — the separate mismatch-aware 2-port S-parameter cascade for one budget mode and output: transducer/available gain, mismatch loss, forward and interstage mismatch, input/output return loss and VSWR, and source-impedance-dependent noise figure, with per-stage S11/S22/noise coverage and per-point missing-data, out-of-band, instability, and singular-cascade flags; paged like `budget_cascade`, read-only, and separate from the power budget. See [Mismatch Analysis](mismatch-analysis.md).
- `data_file_read` — samples from an S-parameter file a component or library part already references.
- `frequency_plan` — evaluates a format-1 frequency plan, or the plan saved with the project: wanted, image, half-IF, and `m·LO ± n·RF` responses, the products at the wanted RF, the optional two-conversion chain (paged), phase-noise and reciprocal-mixing figures, and an optional bounded candidate search. See [Frequency Planner](frequency-planner.md).
- `filter_synthesis` — synthesizes a lowpass, highpass, or bandpass LC ladder and returns its elements, response metrics, and optional minimum order for a rejection target. See [Filter Designer](filter-designer.md).
- `pfb_filter_design` — designs a PFB channelizer prototype and returns its achieved metrics, rejection verdict, recommendation, and quantization result. See [PFB Coefficient Export](pfb-coefficient-export.md).

Changing — each call that changes the project is one checkpoint and one undo step:

- `circuit_edit` — up to 64 ordered operations: add, remove, move, set_params, connect, disconnect, probe_add, probe_remove. A failed batch stops at the first error and keeps the applied prefix.
- `circuit_switch_graph` — switch the live circuit to another stored graph record. Send the current `epoch` and the graph's index in `graphs`; the switch advances the epoch, clears the Agent panel's checkpoints and the undo history, and the next stale call reports the `switched_graph` cause. Creating, renaming, and deleting graphs stays in the GUI. The switch is refused while a test-flow run is in progress.
- `network_analyzer_sweep` — reads gain and noise figure between two points, and can set the analyzer's sweep settings.
- `test_flow_run` — a parameter sweep with measurements, optional measurement bands, and optional min/max checks that add a per-row pass/fail verdict and a `check_summary` to the reply, up to 1000 rows; the circuit is restored afterwards. See [Test Flows](test-flows.md).
- `requirements_edit`, `budget_edit`, and `frequency_plan_edit` — replace the whole requirements, budget, or saved planner inputs.

Library and project files:

- `library_create` — writes a validated JSON-only library part; it does not change the circuit or create a checkpoint.
- `filter_synthesis_export` — synthesizes a filter and writes a project-library part (`.json` plus `.s2p` under `rf-sim-libraries/filters/<manufacturer>/`) and rescans the library; it refuses symlinked or junction library directories and linked destination files, never overwrites, and does not change the circuit or create a checkpoint.
- `frequency_plan_export`, `pfb_export_coefficients`, and `design_report_export` — write the planner CSV table, PFB coefficient text, or the design review HTML report with its CSV and `.dependencies.json` companions.
- `project_save` and `project_load` — save to or load an absolute `.rfsim` path.

## Planning, synthesis, and report

`frequency_plan` takes an optional format-1 `plan` object and evaluates it; without `plan` it uses the saved planner inputs. A plan carries `format: 1`, `rf {start_Hz, stop_Hz}`, `lo_Hz`, `side` (`low` or `high`), `if_center_Hz`, `if_bandwidth_Hz`, `max_order` (1 to 15), optional `two_conversions` with `second_conversion`, a `search` sweep, and a `phase_noise` section with up to 64 mask points and 64 blockers. Omitted fields keep the planner defaults. `run_search: true` adds the ranked candidate sweep, `candidate_limit` caps the returned candidates, and `chain_start_index`/`chain_count` page the two-conversion chain. `frequency_plan_edit {epoch, revision?, plan}` saves the plan as project state with one checkpoint named `frequency plan`; an unchanged plan opens no checkpoint, and a `revision` from an older read returns `BUSY`. `frequency_plan_export {plan?, path, overwrite?}` writes the response and product table, or the chain table in two-conversion mode.

`filter_synthesis` and `filter_synthesis_export` accept the Filter Designer inputs: `family` (`butterworth`, `chebyshev`, `bessel`, `elliptic`), `response` (`lowpass`, `highpass`, `bandpass`), `order` (1 to 10), `cutoff_Hz` or `low_cutoff_Hz`/`high_cutoff_Hz`, `passband_ripple_dB` (0.01 to 3), `stopband_attenuation_dB` (at most 80), `impedance_ohm`, and optional `stopband_Hz`/`rejection_dB` for the order hint. A stopband reading is reported only when `stopband_Hz` lies in the response's stopband and has a finite rejection; otherwise `has_stopband` is false, `stopband_rejection_db` is null, and `order_for_rejection` is 0. Export also takes `part_number` (required), `manufacturer`, and `description`.

`pfb_filter_design` and `pfb_export_coefficients` take `channels_M` (2 to 2048), `taps_per_branch_K` (1 to 64), `kaiser_beta` (0 to 20), and `format` (`float64`, `int16`, or `uint32`); design adds `target_rejection_db` (20 to 140), and export adds `path` and `overwrite`. Integer exports refuse taps outside [-1, 1] instead of clipping.

`design_report_export {path, overwrite?}` writes the report snapshot through the same export path as **File > Export Design Report...**, writing `<stem>.html`, `<stem>.csv`, and `<stem>.dependencies.json`. It does not change the project, epoch, revision, or dirty state and creates no checkpoint.

Export paths must be absolute and end in the tool's extension (`.csv`, `.txt`, or `.html`), contain no control byte and, on Windows, no `:` after the root name, and have an existing parent folder. Replacing an existing output file requires `overwrite: true` (`INVALID_ARGUMENT` at `/overwrite`); the report checks all three companion paths. A write failure or a report output that would overwrite a design dependency returns `INTERNAL`. The full field shapes and error order are in the `using-rf-sim-mcp` skill reference.

## Epoch and revision

Every read that carries state reports the project's `epoch`, `revision`, and `dirty` flag.

- The **epoch** changes only when the project is replaced: a new project, opening one, the tutorial, a checkpoint revert, or a graph switch. Ordinary edits never change it.
- The **revision** advances with every accepted change; `dirty` means the revision is ahead of the last save.

Send the current `epoch` with every edit. If the project was replaced since your last read, the call returns `STALE_EPOCH` naming the cause — read `circuit_get` again and retry. Component ids come from `circuit_get`, not from the label, and they restart at 100 after a replacement. Panning changes reported positions but not the epoch, so re-read positions before moving a component after a pan.

## Checkpoints and undo

Every agent call that changes the circuit, requirements, budget, or saved planner inputs leaves a checkpoint in the Agent panel, and one undo step labelled `Agent: <tool>` in the **Edit** menu.

Select **Revert to before this call** on a checkpoint to restore the project to its state before the edit. The dialog warns that a revert removes every change after the call — including your own later edits — and confirms with **Revert**. A revert also clears the undo history, so Ctrl+Z cannot bring back the circuit from before it, and every checkpoint from that call onward is removed. A project replacement — New, Open, or a load — clears the checkpoints, so a revert cannot undo a load. The bridge itself has no revert tool; reverting happens only in the GUI, after confirmation.

## Create a reusable library entry

Call `component_types` with a `type` to check `authorable` and read `library_fields`. Use non-file fields only when `authorable` is true; runtime `param_info` may use different serialized keys.

```json
{
  "type": "attenuator",
  "part_number": "ATT-10DB",
  "manufacturer": "Example",
  "parameters": { "attenuation_dB": 10.0 },
  "scope": "project"
}
```

`scope` is `project` by default or `global`. Project entries persist under `rf-sim-libraries` in the project file's folder, or in the working directory when no project is open — the same root the app scans. Global entries persist under `$HOME/.rf-sim/libraries` on POSIX or `%USERPROFILE%/.rf-sim/libraries` on Windows. Successful entries are available immediately to `library_search` and can be placed with `circuit_edit`.

Creation writes only a validated JSON definition. Invalid definitions are rejected without publishing an entry; existing type/part-number pairs and destination files are never overwritten. The tool does not accept arbitrary paths, file references, `data_files`, asset uploads, or `.rflib` imports. It does not change circuit epoch, revision, or dirty state, and it does not create an Agent checkpoint; checkpoint reverts cannot undo library creation.

To place the reusable part, use `circuit_edit` with an `add` operation and its `library_part`. Send the latest `epoch` from `circuit_get`:

```json
{
  "epoch": 12,
  "ops": [
    {
      "op": "add",
      "library_part": { "part_number": "ATT-10DB", "type": "attenuator" }
    }
  ]
}
```

This adds an instance to the open circuit; `library_create` itself does not. Moving an existing instance remains the separate `move` operation below.

## Move a component

Call `circuit_get` to read the current circuit and each component's position.
Each position has numeric `x` and `y` values in editor space.
The editor-space values include the current canvas pan.
A new component has a position before the editor shows the component.
A pan changes these values but does not change `epoch`.
After a pan, call `circuit_get` again before you move a component.

Send a `move` operation to `circuit_edit`. The operation uses an absolute position, not a movement offset.
Use the component `id` from `circuit_get`, not its label. A move applies only to components that existed before the current `circuit_edit` call.
Set a new component's position in its `add` operation.

```json
{
  "epoch": 12,
  "ops": [
    {
      "op": "move",
      "component": 101,
      "position": { "x": 420, "y": 220 }
    }
  ]
}
```

Send the current `epoch` from `circuit_get`. The `x` and `y` values must be finite numbers.

A changed move advances `revision`, marks the project dirty, and creates a checkpoint.
A move to the current position returns `unchanged: true`.
The move does not change `revision` or create a checkpoint.

## Save and load a project

`project_save` writes the open project to a file. Without a path, it saves to the file that is already open.
A path must be absolute and end in `.rfsim`. Replacing a different existing file needs `overwrite` set to `true`.
An untitled project needs a path. Saving copies referenced RF data files outside the project folder into `rf_data/` beside the project, so GUI and agent saves include the models needed on reload. The result lists each copied project-relative path in `copied_data_files`; no copies are listed when every reference is already inside the project.
The save fails if a referenced file cannot be copied, if its destination would overwrite a different file or symlink, or, when a referenced file lies outside the project folder, if `rf_data/` is a symbolic link or Windows junction. Failed saves keep the existing `.rfsim` file intact.
A save overwrites a project part file that was changed outside the app after the log warns and names the part — overwrite is the default policy. In the GUI, **File > Reload Parts from Disk** adopts such an edit instead of overwriting it.

`project_load` replaces the open circuit with a `.rfsim` file. Send the `epoch` from the latest circuit read.
The load is refused while the project has unsaved changes. Save first, or ask the user to save or discard the changes in the GUI.
A project whose part file is missing, no longer matches its recorded checksum, or is corrupt fails the load and clears the open circuit instead of restoring half of it; the log names the part, and `circuit_get` shows the empty project.
A successful load clears the Agent panel's checkpoints, so a revert cannot restore the circuit from before the load.

## Limits

Calls are bounded so a runaway client cannot wedge the app: the queues hold at most 64 calls and 8 MiB, a call over the bound gets an immediate `OVERLOADED`, and no reply exceeds 1 MiB. While the app is showing a modal dialog — an ImGui popup or a native file dialog (file dialogs run off the GUI thread and park the agent queue) — calls park and return `BUSY` after 30 seconds with a message asking the user to close it. Known limitation: when the main window is minimized, OS frame-loop throttling can stop the app's frame pump entirely, deferring parking (and replies) until the window is restored, possibly past the client's 120 s deadline; if a call times out there, re-read the circuit with `circuit_get` before retrying, because the timed-out call may still have executed.
