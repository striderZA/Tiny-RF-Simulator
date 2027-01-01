# Receiver Requirements

Receiver Requirements checks the circuit against named requirement modes — each with its own band, gain, noise-figure, output-power, IIP3, and input P1dB limits, plus its own input level. Open it from **View > Receiver Requirements** or press **Ctrl+Shift+R** to open and focus it. The View item toggles the dockable panel, its visibility persists between runs, and the panel opens in the [Utility Space](utility-views.md) group beside the main window.

The **Measured result** uses the [Network Analyzer](network-analyzer.md)'s points and sweep: Point A is where the circuit measurement starts, Point B is the output, and the sweep is the frequency grid. The analyzer can stay closed; measurement still uses its settings. The separate **Budget prediction** uses the RF Budget, not the measured circuit path. A named budget output can describe a different path, so measured and predicted verdicts can disagree.

## Modes

The panel edits one mode at a time.

- **Mode** picks the mode to view, stretching to the dock's width, with **Remove mode** at the end of its row. A mode with a budget record shows `(budgeted)` in the list, as it does in the RF Budget view. The choice is saved with the project but does not itself mark the project dirty.
- Type a name in **Mode name**, then **Add mode** to create it. The selected mode's applied band, limits, and input level are copied. The new mode's later edits are independent; its RF Budget overrides are not copied. With no selected mode, the new mode starts without limits.
- **Rename mode** renames the selected mode immediately.
- **Remove mode** asks for confirmation, then removes the mode and its limits.

A mode name is up to 64 characters, unique, and without `#`. Up to 64 modes fit. A project saved before modes existed loads its single limit set as one mode named **Default**.

## Limits

Frequencies in the limits form and the measured results (sweep range and failure frequencies) are shown in MHz. Fractional entries retain their precision: for example, `1.000007` MHz is 1,000,007 Hz. The project file and agent interface store and report the same values in Hz.

Related controls use aligned columns sized for the current font. When the dock is narrow, fields wrap or stack instead of extending past the panel. Scroll vertically to reach controls and results that do not fit. Each optional metric is led by its enable checkbox; the band is always set:

| Metric row | Fields |
| --- | --- |
| **Band** | **Band start (MHz)**, **Band stop (MHz)** — start below stop. |
| **Enable gain** | **Gain min (dB)** and **Gain max (dB)**. |
| **Enable noise figure** | **Noise figure max (dB)**. |
| **Enable output power** | **Output power min (dBm)** and **max (dBm)**. The separate **Input level (dBm)** (−174 to +10) stays editable while the limit is off. Output power is measured from this input level, not from a generator tone. |
| **Enable IIP3** | **IIP3 min (dBm)** and the two-tone test: **IIP3 tone spacing (MHz)**, **input start (dBm)**, **input stop (dBm)**, **input step (dB)** — 3 to 101 sweep levels. |
| **Enable P1dB** | **Input P1dB min (dBm)** and the single-tone power sweep: **P1dB input start (dBm)**, **input stop (dBm)**, **input step (dB)** — 3 to 101 sweep levels. |
| **Enable SNR** | **SNR minimum (dB)** and **SNR bandwidth (MHz)**. Both the measured result and the budget use the same **Input level** beside Output power. |

Measured and budget **Overall** both include P1dB, SNR, and out-of-band suppression when configured. The measured SNR uses the mode's SNR bandwidth on the Network Analyzer's A/B sweep; measured out-of-band checks extend that same A/B path to each out-of-band point at the analyzer's stimulus power.

The measured **Input P1dB** sweeps the stimulus power on the same Point A-to-Point B path at each analyzer sweep frequency. At each power level the chain's gain is `P_out − P_in` measured with the analyzer's tone lookup. The gain at the lowest valid sweep level is taken as the small-signal gain, so start the sweep below compression. 1 dB compression is the first level where gain has fallen 1 dB below that small-signal gain, linearly interpolated in input power between the bracketing levels. A sweep whose levels never reach 1 dB compression reports no P1dB at that frequency (the metric reads **Incomplete**). The measured table shows the input-referred P1dB range. Output P1dB is the small-signal output level at compression (`input P1dB + small-signal gain`), the same convention as the RF Budget's **P1dB out** readout; when at least one in-band point reaches compression, the measured section plots gain versus input power for the worst in-band point (the lowest input P1dB), marks its 1 dB compression point, and names that point's input and output P1dB.

Edits are a draft until you click **Apply requirements**; **Cancel** restores the applied values. A refusal appears in red beside the relevant limit or out-of-band point, and the panel scrolls to it. Editing the draft clears the old refusal. Output-power and SNR limits each require the shared input level: if it is missing, Apply reports the refusal beside that field. A rejected draft leaves the applied limits unchanged. While a draft is pending, the mode controls are disabled until you apply or cancel. Applying with every metric off clears the mode's configuration. A retained invalid project configuration is reported even when no modes loaded.

In a wide dock (about 980 px of content width or more), the limits form and the measured results sit side by side, so the verdict stays in view while you edit; in a narrow dock the results sit below the form. Either way the results keep showing the applied limits while a draft is pending, in neutral colours under a note, until you click **Apply requirements** or **Cancel**.

## Out-of-band suppression

Each point says how far below the in-band **Gain min** the cascade must fall outside the band. Choose **Add OOB point**, then pick the **Anchor** (**Band start** or **Band stop**), an **Offset (MHz)**, and a **Min (dB)**; the row shows the absolute frequency the point names in MHz. In a narrow dock, the offset field wraps long values onto multiple lines while remaining editable. The point sits at the band edge plus the offset, outside the band, and requires gain limits to be enabled. The counter tracks the point count; up to 16 points fit.

Out-of-band points are judged by both the [RF Budget](rf-budget.md) prediction and the live measurement. The measured check uses the same Point A-to-Point B path and the analyzer's stimulus power, sampling each point even when it lies outside the analyzer sweep; a point with no usable sample reads **Incomplete**, and a gain above **Gain min** minus **Min** reads **Fail**.

## The measured verdict

The **Measured result** table shows one row per metric: the **Limit** as configured, the in-band worst-case **Observed** range, and a **Status** pill.
In a narrow dock the **Limit** and **Observed** cells wrap onto more lines, so the full range stays readable.
The section names the analyzer's Point A and Point B and the actual sweep grid's frequency range and point count. An unset or stale point is identified, and an incomplete measurement explains whether the path, sweep coverage, or samples are unavailable or the receiver measurement is still running. **Open Network Analyzer** opens its settings. Widen its sweep to cover the full requirements band when needed; sweep coverage alone does not guarantee every measurement sample is available.
For each measured failure, the worst violating sample on each limit side is shown with its frequency. **Show in Network Analyzer** opens the analyzer at that frequency; output power and IIP3 are not plotted there. If the frequency is unavailable, no location is guessed. These are circuit measurements, not the budget's separate first-crossing stage prediction.
Point A must be the output actually connected to the path reaching Point B. Selecting a different output on the same component gives no measured result.

Each in-band metric's **Status** pill (gain, noise figure, output power, IIP3, input P1dB, and SNR) follows one decision path over the analyzer's sweep of the mode's band:

```mermaid
flowchart TD
    SW["Analyzer sweep fills the mode's band"] --> VIO{"Any in-band sample<br/>violates the limit?"}
    VIO -- "Yes — even while coverage fills in" --> FAIL[Fail]
    VIO -- No --> COV{"Band fully covered,<br/>at least one sample,<br/>none still measuring?"}
    COV -- No --> INC[Incomplete]
    COV -- Yes --> PASS[Pass]
```

- **Fail** — at least one in-band sample violates a limit. A single violating sample fails the metric even if coverage is still filling in.
- **Incomplete** — no violation, but the analyzer sweep does not cover the whole band, or no in-band sample exists yet, or a sample is still being measured.
- **Pass** — full band coverage, at least one sample, and no violation.
- **Not configured** — the metric's checkbox is off.

**Overall** covers the measured gain, noise-figure, output-power, IIP3, input-P1dB, SNR, and out-of-band metrics. It fails if any enabled one fails, passes only if every enabled one passes, and is otherwise **Incomplete**. Out-of-band points are judged individually and combined: any failing point fails the metric, and a missing sample with no failure reads **Incomplete**.

Three metrics have extra conditions:

- **Output power** stays **Incomplete** until the mode has an **Input level**.
- **Input P1dB** stays **Incomplete** at any in-band frequency whose power sweep never reaches 1 dB compression, and while the sweep is running.
- **SNR** stays **Incomplete** until the mode has an **Input level** and a positive **SNR bandwidth**. It is measured as the strongest output tone over the noise in that bandwidth, on the same A/B sweep; when the input level is missing, SNR is left out of the measured samples and the measured Overall stays **Incomplete**.

A freshly applied limit can read **Incomplete** for a moment while the measurement fills in.

## Budget prediction

Below the measured table, the **Budget prediction** section shows each reached output's predicted verdict from the [RF Budget](rf-budget.md) — with gain, NF, output power, IIP3, input P1dB, SNR, and OOB columns; hover a column header for its full name. The predicted input P1dB is the cascade's P1dB out less its cumulative gain; a path with no nonlinear stage has no predicted P1dB and reads **Incomplete**. Each output has its own **Overall**, combining its applicable predicted metrics, including P1dB, SNR, and OOB when configured. Its budget path need not match the measured Point A-to-Point B circuit path; for example, measured gain can fail while predicted gain passes, or vice versa. Scroll the panel down to reach the table. When the dock is narrower than the table, scroll it horizontally; the Output column stays visible beside the verdicts. Output names display on one line; hover a shortened or multiline name to see it in full. `Not budgeted for this mode` means the mode needs a budget record first: open **View > RF Budget** and click **Budget this mode**.

Use **Previous verdicts** and **Next verdicts** to scroll an overflowing verdict table with the keyboard. The controls remain available when the table fits.

When a budgeted path has a mixer with an LO phase-noise profile, a **Phase-noise prediction** section lists each output's phase-noise-limited SNR and reciprocal-mixing floor from the [RF Budget](rf-budget.md#lo-phase-noise-and-reciprocal-mixing). Reciprocal mixing needs blockers entered in the RF Budget and a mode SNR bandwidth.
