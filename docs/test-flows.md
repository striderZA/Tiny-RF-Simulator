# Test Flows

A test flow sweeps a live circuit through parameter values and captures measurements at every step. Open **View > Test Flow** to toggle the panel. View items toggle, panel visibility persists between runs, and the panel opens in the [Utility Space](utility-views.md) group beside the main window.

A flow is a small JSON file you can author in the panel, save, and reload later, or hand-edit outside the app. **Export...** writes the captured results as JSON.

In a narrow dock the toolbar wraps and the Conditions and Measurements tables scroll horizontally.

## Author a flow

The **Authoring** section builds the sweep:

1. Click **New from Circuit** to scaffold a draft. It picks the first component that has an output port, adds one `power_dBm` measurement on its port 0, and pre-fills the condition form with the first component that exposes a numeric parameter and that parameter's current value.
2. Pick a **Component** from the list. Each entry shows the component's id and type, for example `100 Amplifier`.
3. Pick a **Key** from the list. The list shows the component's saved parameter keys, with known labels and units, type, and current value. Non-numeric keys are listed but disabled. Picking a key seeds the values field with its current value, so the sweep starts from where the circuit is now. Labels do not change the saved keys.
4. Type the sweep **Values**, for example `-30, -20, -10`. Separate numbers with commas, semicolons, or spaces.
5. Click **Add condition**. The condition appears in the table with its component, path, values, and count. A row's **Edit** button loads it back into the form (**Update condition** replaces it, **Cancel edit** leaves it alone); **Remove** deletes it.

A path uses dots and zero-based array indices, such as `gain_dB` or `tones[0].power_dBm`. Indices must not have leading zeros: `tones[01]` is refused. One component can sweep a key only once — the panel refuses a second condition on the same component and path and asks you to edit the existing one.

## Author a measurement

The **Author a measurement** form adds what the flow records at every row:

1. Pick a **Measure component**. Components without an output port are listed disabled.
2. Pick an output **Port** and a **Metric**:

| Metric | Reads | Unit |
| --- | --- | --- |
| `power_dBm` | Total power at the port, the same reading as the Power Meter | dBm |
| `peak_power_dBm` | Strongest tone's power | dBm |
| `peak_freq_Hz` | Strongest tone's frequency | Hz |
| `noise_floor_dBm_per_Hz` | Mean noise density | dBm/Hz |
| `integrated_power_dBm` | Tone and noise power inside a band (the whole grid when no band is given) | dBm |
| `in_band_noise_dBm` | Integrated noise inside a band, without tones | dBm |
| `peak_to_noise_dB` | Strongest in-band tone over the in-band noise | dB |
| `snr_dB` | Strongest tone over integrated noise across the whole grid, or within an optional band centered on the strongest tone | dB |
| `gain_dB` | Point-to-point gain at `frequency_Hz` from `source_component` to the measured port | dB |
| `noise_figure_dB` | Point-to-point noise figure at `frequency_Hz` (`kt` or `yfactor` mode) | dB |
| `group_delay_s` | Point-to-point group delay at `frequency_Hz` | s |
| `output_power_dBm` | Receiver output power at `frequency_Hz` | dBm |
| `iip3_dBm` | Receiver input-referred IIP3 at `frequency_Hz` from a two-tone power sweep | dBm |
| `input_p1db_dBm` / `output_p1db_dBm` | Receiver input- and output-referred 1 dB compression from a single-tone power sweep | dBm |
| `channel_power_dBm` | Main-channel power from the analyzer channel-power model | dBm |
| `aclr_dBc` | Worst adjacent-channel ratio from the analyzer channel-power model | dBc |
| `occupied_bandwidth_Hz` | Narrowest band holding `occupied_fraction` of the span's power | Hz |
| `harmonic_2_dBc` / `harmonic_3_dBc` | 2nd or 3rd harmonic relative to the fundamental | dBc |
| `im3_dBc` | Worst measured third-order IM3 product relative to its fundamental | dBc |

The fixed **Band start (Hz)** and **Band stop (Hz)** fields apply to `integrated_power_dBm`, `in_band_noise_dBm`, and `peak_to_noise_dB`, and as an optional frequency span to `channel_power_dBm`, `aclr_dBc`, `occupied_bandwidth_Hz`, `harmonic_2_dBc`, `harmonic_3_dBc`, and `im3_dBc`. Give both or neither; the band is inclusive at both ends and selects noise bins whose centres lie inside it. A fixed band on a metric that does not take one is refused. With no fixed band, those metrics use the whole grid.

The form shows only the band controls applicable to the selected metric. Changing the metric clears the uncommitted band fields.

For `snr_dB`, use the separate **SNR bandwidth (Hz)** field to optionally limit the integrated noise to a band of that width centered on the strongest tone. Noise is integrated by each frequency cell's overlap with that band; if part of the band extends past the output grid, the available noise is normalized to the requested bandwidth. Leave it empty for whole-grid noise; the field's hint is **full grid**. In the Measurements table's **Band** column, the configured value is shown as `<bandwidth> Hz about peak tone`; without a band or SNR bandwidth, it reads `full grid`. The fixed band fields cannot be combined with `snr_dB`.
3. Click **Add measurement**.

A metric reads `N/A` when the port's signal cannot be measured that way, for example a peak metric on a node with no tones.

### Cascade and frequency-domain metrics

A measurement can carry a cross-point target and metric-specific options in its JSON entry:

```json
{
  "component": 102, "port": 0, "metric": "gain_dB",
  "source_component": 100, "source_port": 0,
  "settings": { "frequency_Hz": 1000000000, "stimulus_power_dBm": -30 }
}
```

`component` and `port` are always Point B (the measured output). `source_component` and `source_port` name Point A and are required by the cross-point metrics: `gain_dB`, `noise_figure_dB`, `group_delay_s`, `output_power_dBm`, `iip3_dBm`, `input_p1db_dBm`, and `output_p1db_dBm`. Point A and Point B must be different components. Chain measurements clone the circuit through the network analyzer's isolated chain runner, so they never modify the live components. The panel preserves a loaded measurement's `source_component`/`source_port`/`settings` when an edit leaves its target unchanged; author or change those fields in the flow JSON and reload the flow.

`settings` is an object whose accepted keys depend on the metric; any other key is refused. All frequencies are Hz, powers dBm, and bandwidths Hz:

| Metric | Required `settings` | Optional `settings` |
| --- | --- | --- |
| `gain_dB`, `group_delay_s` | `frequency_Hz` | `stimulus_power_dBm` (default −30) |
| `noise_figure_dB` | `frequency_Hz` | `stimulus_power_dBm` (−30), `noise_figure_mode` (`kt` default or `yfactor`), `source_enr_dB` (15) |
| `output_power_dBm` | `frequency_Hz` | `input_level_dBm` (otherwise Point A's sole generator tone, or `reference_tone_Hz`), `reference_tone_Hz` |
| `iip3_dBm` | `frequency_Hz`, `tone_spacing_Hz`, `input_start_dBm`, `input_stop_dBm`, `input_step_dB` | — |
| `input_p1db_dBm`, `output_p1db_dBm` | `frequency_Hz`, `input_start_dBm`, `input_stop_dBm`, `input_step_dB` | — |
| `channel_power_dBm`, `aclr_dBc` | `main_bandwidth_Hz`, `adjacent_bandwidth_Hz`, `channel_spacing_Hz` | `centre_Hz` (default: strongest tone in the span) |
| `occupied_bandwidth_Hz` | — | `occupied_fraction` (default 0.99, in (0, 1]) |
| `harmonic_2_dBc`, `harmonic_3_dBc` | — | `fundamental_Hz` (default strongest tone), `rbw_Hz` (default bin width) |
| `im3_dBc` | — | `tone1_Hz` and `tone2_Hz` together (default two strongest tones), `rbw_Hz` |

The receiver IIP3 and P1dB input sweeps must have 3–101 advancing levels (start below stop, positive step). `channel_spacing_Hz` must be at least half the sum of the main and adjacent bandwidths. `channel_power_dBm`, `aclr_dBc`, `occupied_bandwidth_Hz`, `harmonic_2_dBc`, `harmonic_3_dBc` and `im3_dBc` read the measured port's spectrum; an optional fixed band restricts their frequency span (the default is the spectrum's own grid). `group_delay_s` evaluates the phase slope on a ±0.1% local sweep around `frequency_Hz`. A measurement that cannot be computed reports `N/A` with an `unavailable_reason` explaining the missing tone, span, path or compression point.

## Add an acceptance check

An optional **check** judges a measurement on every row. In the **Acceptance check** fields, type a **Check min** and/or a **Check max** for the measurement currently selected in the measurement form, then click **Add check**. At least one limit is required; a value exactly on a limit passes. The measurement must already be in the flow. The check appears in the **Check** column of the Measurements table, where **clear check** removes it; adding a second check on the same measurement replaces the first.

Use a measurement row's **Edit** to load its target, band and current check limits into the form. **Update measurement** preserves the check when the target remains the same; use **Add check** to apply edited limits. Changing component, port or metric, or opening, reloading, saving or creating a flow clears the form's check limits. Changing the measurement target warns that its check will be lost and requires **Update and discard check**. Removing a checked measurement also asks for confirmation.

## Sample tolerances (Monte Carlo)

A condition can sweep explicit values (corner mode) or sample a distribution. In the condition form, set **Definition** to **Uniform**, **Gaussian**, or **Log-normal**, then fill the fields: **Min** and **Max** for uniform, **Mean** and **Sigma** for the others (for log-normal these are the mean and sigma of the logarithm), and optional **Min (optional)**/**Max (optional)** clamps. A distribution condition requires the flow-level sampling switch, so enable **Sample distributions** first.

The **Monte Carlo** controls set:

- **Samples**: how many draws to run, 1 to 10 000.
- **Seed**: the deterministic seed. The same seed and flow reproduce every row and every statistic; a different seed gives different draws.
- **Sampling**: `Random` independent draws, or `Latin hypercube`, which stratifies each sampled parameter so every stratum is used once.

Each sampled condition draws one value per sample, and any explicit-value conditions still multiply the run as corners. **Expected rows** is the corner product times the sample count. The panel's 10 000-row limit and the agent's 1 000-row limit count those rows, so reduce samples or corners to fit.

The sampler is built into the flow engine: it uses its own random streams and transforms rather than the platform's random library, so a seed is reproducible across runs and machines.

## Run the flow

The panel previews the sweep before it runs: **Expected rows: N** counts every combination of all conditions' values (times the sample count for a Monte Carlo flow), and every validation problem is listed in red above **Run**. **Run** stays disabled until the flow is valid and the row count is within the panel's 10 000-row limit.

**Run** applies the sweep row by row: each row sets the conditions, takes the measurements, then restores the circuit's parameters, links, and dirty flag exactly as they were before the next row. A clean run leaves the circuit untouched. On success the status reads `Flow completed: N row(s).`

During a run the panel shows completed and total rows, starting at zero while samples are prepared. **Cancel run** stops preparation or stops after the current row and discards all partial results; they cannot be exported or included in a design report. Changing the flow or circuit also stops the run and discards partial results. A graph switch is refused while the run is active. The run keeps the circuit's already-loaded file data even if its files change on disk. Work is divided between UI updates, but a single expensive row cannot be interrupted.

A run walks the sweep like this, from draft to exported JSON:

```mermaid
flowchart TD
    DRAFT["Draft flow:<br/>conditions + measurements"] --> VAL{"Valid and within<br/>the 10 000-row limit?"}
    VAL -- No --> DIS["Problems listed in red;<br/>Run stays disabled"]
    VAL -- Yes --> ROW["Run applies the sweep row by row"]
    ROW --> STEP["Set the row's conditions,<br/>take the measurements,<br/>restore the circuit"]
    STEP --> MORE{"More rows?"}
    MORE -- Yes --> ROW
    MORE -- No --> RES["Results table:<br/>one row per combination"]
    RES --> EXP["Export... writes JSON"]
```

If the circuit could not be restored, the panel latches: `Restore failed: <reason> — reload the circuit to run flows again.` Every later run is refused until the circuit is reloaded.

## Read the results

The **Results** table appears after a successful run. One row per sweep combination: the **Row** number, one column per condition (`100:tones[0].power_dBm = -30`), and one column per measurement (`101:0:power_dBm = 12.5 dBm`). **Unavailable measurements** names each unavailable metric, its measurement prerequisites and whether a check applies, including metrics without checks. With checks, row and check-evaluation totals are shown separately. **Show failed rows only** filters the table; **Failed checks** lists each failed evaluation with its value, unit, limits, and unavailable or out-of-range reason. The table scrolls instead of growing the window.

Changing the committed flow definition or circuit clears the previous result. Run again before exporting; uncommitted form edits and view-only actions keep the current result. The design report also omits a cleared result.

Click **Export...** to save the complete results as JSON, regardless of the row filter. Each row lists the conditions it applied — the value the component actually took after normalization — and each metric's value, unit, and validity. When a fixed-band peak-to-noise reading has no in-band tone, its metric also has an `unavailable_reason`. With checks, each row also carries its `checks` array, a `passed` verdict (`null` when the flow has no checks), and the `first_failure` metric reference, and the root carries a `check_summary`. Non-finite readings export as `null`.

A Monte Carlo result also shows **Yield** (rows whose checks all passed) and a statistics table per metric: count, valid count, mean, sample standard deviation, min, max, p1/p5/p50/p95/p99, the metric's own yield, and Cpk where a limit exists. Summary values carry the metric's units. A histogram is drawn for every metric, and the **Scatter** controls identify conditions by component and path and plot a chosen condition against a chosen metric, colouring failing rows separately. A **Sensitivity** table ranks every swept parameter per metric by its effect on the metric: the standardized regression coefficient from all parameters together when the sample set solves, otherwise the Pearson correlation. `Effect / SD` is the signed metric change for a +1 SD change in the parameter (in the metric's units). The JSON export gains a `monte_carlo` object, a per-row `sample` index, a `statistics` object, and a `sensitivity` object with the per-metric parameter ranking (`correlation`, `standardized_coefficient`, `effect_per_sigma`, and their validity flags; unavailable values are `null`); a corner-only flow's export keeps its previous shape.

## Save, reload, and open

- **Save Flow...** writes the flow as JSON (`JSON flow (*.json)`), then loads the saved file straight back so the panel and the file agree. A flow needs at least one measurement before it can be saved.
- **Open Flow...** loads a saved flow.
- **Reload** re-reads the selected file, so a hand edit outside the app is picked up without reopening the dialog.
- The selected flow is saved with the project and restored when the project reopens. The project stores a reference to the flow file, not a copy: a file inside the project's folder is kept by its relative path, a file outside by an absolute path, and the panel then shows an amber note that the project is not relocatable as a unit. If the file has moved or cannot be parsed when the project reopens, the selection still comes back and the status line says why the flow could not be loaded.

The selection line marks an unsaved draft, including edits to a loaded file. Before **Open Flow...**, **Reload**, or **New from Circuit** replaces it, choose **Save**, **Discard**, or **Cancel**. A cancelled or failed save keeps the draft and selection; a successful save continues the requested action.

A flow file is plain JSON:

```json
{
  "version": 1,
  "name": "amp power sweep",
  "conditions": [
    { "component": 100, "path": "tones[0].power_dBm", "values": [-30, -20, -10] }
  ],
  "measure": [
    { "component": 101, "port": 0, "metric": "power_dBm" },
    { "component": 101, "port": 0, "metric": "in_band_noise_dBm",
      "band_start_Hz": 1000000000, "band_stop_Hz": 2000000000 },
    { "component": 101, "port": 0, "metric": "snr_dB", "snr_bandwidth_Hz": 1000000 }
  ],
  "checks": [
    { "metric_ref": "101:0:power_dBm", "min": -20, "max": 10 },
    { "metric_ref": "101:0:in_band_noise_dBm", "max": -80 }
  ],
  "monte_carlo": { "samples": 500, "seed": 42, "sampling": "latin_hypercube" }
}
```

A sampled condition replaces `values` with a distribution and requires `monte_carlo`:

```json
{ "component": 100, "path": "gain_dB", "distribution": "gaussian",
  "mean": 20, "sigma": 1.5, "min": 10, "max": 30 }
```

Conditions are optional; `measure` must have at least one entry. A band is optional and needs both `band_start_Hz` and `band_stop_Hz`, start below stop. A measurement may also add `source_component`, `source_port`, and `settings` for the cascade and frequency-domain metrics above; flows without them load and run unchanged. `checks` is optional and additive: a flow without it loads and runs exactly as before. Each check names a measurement by `metric_ref` and needs `min`, `max`, or both. The file is written atomically, so a failed save never truncates a hand-authored flow.

A flow refers to components by id. Ids are assigned when the project is saved, so a deletion or reorder in the circuit can shift them. Treat a saved flow as valid for the circuit it was authored on; if a flow's component or key no longer resolves, the offending row shows in red and the panel lists the component's sweepable keys.

Agents can run flows through the bridge; see [Agent (MCP)](agent-mcp.md).
