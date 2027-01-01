# Design Review Report

**File > Export Design Report...** writes a self-contained HTML report of the project's
receiver design, plus a CSV companion, so a review can be shared without screenshots. The report
covers the evaluated [Receiver Requirements](receiver-requirements.md), the
[RF Budget](rf-budget.md) cascades, the [Frequency Planner](frequency-planner.md) plan and
phase-noise evidence, and the last [Test Flow](test-flows.md) result.

The command opens a native save dialog for the HTML file. The CSV is written beside it with the
same stem: saving `link-budget.html` also writes `link-budget.csv`. If the chosen name already ends
in `.csv`, the companion is written as `<stem>-report.csv` so neither file replaces the other.
Both files are plain text and hold no external assets, so the HTML opens in any browser and
prints as-is.
Export also writes `<stem>.dependencies.json`, an inventory for handing off the runnable design.
The report does **not** contain the project, flow, or model files themselves.

The report is a snapshot of the project **as evaluated at export time**. It is not project data,
does not mark the project dirty, and does not undo. Markers, hidden traces, and other view state
are not included, so the report reflects the evaluated project rather than the view.

## What the report contains

| Section | Contents |
| --- | --- |
| Receiver requirements — Budget prediction | One block per mode: configured limits, predicted ranges and verdicts across reached budget outputs. Out-of-band points are listed individually. These are not live measurements. |
| Live measured Receiver Requirements | The selected mode's circuit simulation, with Point A/B output pins, the Same Plane sweep, applicable stimulus and test conditions (including P1dB sweep range, SNR bandwidth and input level, and out-of-band points), path correspondence, and reasons for missing or incomplete results. Its Overall covers every configured measured limit: gain, noise figure, output power, IIP3, input P1dB, SNR, and out-of-band suppression. |
| RF budget | One block per mode and reached output: the predicted requirements verdict, the band figures of merit (noise floor, MDS, SFDR, DR2, DR3, OIP3 out, P1dB out, phase-noise-limited SNR, reciprocal mixing floor), every failed limit as a sentence, the stage table, and each spur-mode mixer's first in-band spur report. A path with an LO phase-noise profile also gets phase-noise-limited SNR and reciprocal-mixing floor plots. |
| Frequency plan | The planner's first conversion (RF band, LO, side, IF centre/bandwidth, order limit) and the second conversion when enabled; wanted/image/IF summary; the response table; an inline SVG chart of each response's order against its RF frequency; and the two-conversion chain table when enabled. |
| Phase noise and reciprocal mixing | Derived from the planner LO and IF bandwidth with the saved mask, blockers, integration band, and spot offset: spot L(f), integrated noise, integrated phase, jitter, phase-noise-limited SNR, and reciprocal mixing; the L(f) mask table and log-offset inline SVG chart; and the blocker contribution table. |
| Stage table | Each stage's in and out ports and its band range for gain, noise figure, OIP3, cumulative gain and noise figure, input-referred IIP3, level, noise share, P1dB headroom, MDS, SFDR, DR2, DR3, output OIP3, output P1dB, phase-noise-limited SNR, and reciprocal mixing floor. |
| Plots | Inline SVG charts of the output's cumulative gain, noise figure, and output level against frequency, plus phase-noise-limited SNR and reciprocal-mixing floor charts when the path has an LO phase-noise profile. Each configured limit renders as a dashed red reference line labelled with its value (`Gain min 5 dB`), so a review can see a pass or fail margin directly on the chart. Axes use round major ticks (1/2/5 steps) with minor grid lines between them, tick labels use tabular numerals, and the series legend sits below the plot rather than over the data. The noise-figure series draws dashed to read apart from the gain line. |
| Test flow | The most recent flow run, successful or failed: each row's conditions, metric readings, checks, and verdict, plus a passed and failed count. A failed run shows a Fail badge and its error line. The per-cell text reads as one item per line rather than a semicolon run. |
| Placed component models | The active circuit's component labels and part numbers, the models in use, and each data file's declared origin, use or fallback with band coverage and header metadata, and location. Files inside the project folder show a project-relative location; other files show the linked path. This is separate from the RF Budget stages. A source declaration is not independent verification or evidence about other model parameters. |
| Schematic | The active graph as evaluated: one overview SVG plus one figure per budgeted mode whose cascade reaches an output, with the mode's traversed stages highlighted (a wider accent outline) and everything else dimmed. Nodes carry their abbreviated titles, part numbers, pin labels, and probe badges (`P1`..`P4`); groups draw an outline around their members. Node positions come from the project file in grid space — the canvas pan never changes them — so the drawing matches the canvas; nodes without a saved position are laid out left-to-right by signal depth. The section is rendered from the evaluated project, not the view — zoom, pan, and selection are not included. |

The report opens with a **cover block**: a brand-colour band carrying the title, the project
name, the application version, and the export time.

The executive summary's headline combines budget predictions and test-flow checks only. Read the
live measured verdict separately: a shared mode name does not establish that the A/B path matches a
budget output, and even a user-confirmed path does not verify either verdict. Export captures the
measurement available at that point; it does not wait for an in-progress receiver sweep to finish.
The measured sweep and requirements-band endpoints are written in Hz without rounding, so
nearly coincident endpoints remain distinguishable in both formats.

For a measured digital step attenuator, the placed-model table identifies the selected hardware
code and imported Touchstone payload by SHA-256. An unmapped code reads **Unavailable**; it does
not use ideal loss. The source filename is import provenance only.

## Reproduce a receiver review

1. Save the flow inside the project folder, then save the project to record the flow reference.
   Reopen the project and rerun the flow before exporting. Export the flow result JSON separately
   if the recipient should compare every result row.
2. Read the **Design dependency handoff** warnings in the HTML and check the manifest. Its app
   version, source revision (when available), and build environment identify the build. Each file
   row says what the file is, its location, and the SHA-256 of its exact disk bytes when readable.
   The inventory covers the `.rfsim` file and its declared parts, the saved and selected flow,
   placed component data, and the definitions and data referenced by the budget. Placed engine
   settings themselves are stored in the project; their part labels aren't library references.
   An on-disk flow that differs from the loaded flow, or a definition that now declares different
   model inputs, also needs a reopen or library refresh before rerunning the review.
   For a placed Touchstone, AMP, or amp-f file that changed on disk, the manifest includes the loaded digest
   as well as the disk digest. A data-pack part also requires the listed `plugin.json`.
3. Resolve missing or ambiguous dependencies before sending. Paths inside the project are relative
   to the folder containing the `.rfsim`, **not** to the report. For an out-of-root dependency, move
   the flow into the project, save placed data with the project, or install the same budget part in
   the project `rf-sim-libraries` and refresh the library. Reopen, rerun, and export again after
   making changes. Review paths before sharing: external entries can expose local folder names.
4. Copy the `.rfsim`, its `.parts` directory, and the listed flow, library, and model files with
   their relative layout intact. Share the report, manifest, and result separately. Under a clean
   user profile with the same app build, check the copied hashes, open the copied project, and rerun
   the referenced flow. Compare results and coverage, not report timestamps. Hashes describe disk
   bytes, not necessarily the data already loaded in the app; a matching hash alone is not a rerun.

For measured DSA assets, the manifest's `measured_dsa` entries list the code-to-payload mappings
and selected codes for saved graphs (including inactive graphs) and the live circuit. The payload
SHA-256 identifies the original imported bytes; the file inventory hashes the encoded project
parts separately. Copy the `.rfsim`, its `.parts` tree and the applicable flow. Do not copy the
original DSA Touchstone files or the library used to import them: reopening uses the project parts.

### Worked example: single-stage, same-plane receiver

Use a 1 GHz generator into an amplifier. Link a **synthetic placeholder** 50 Ω Touchstone file
with linear S21 = 3 and S11/S12/S22 = 0 at both 1 and 2 GHz. Place the data and a definition for
the amplifier in `rf-sim-libraries`; point the placed amplifier to the data, and build a separate
budget with a stage using that definition and one `RX` output. Set Point A to the generator output
and B to the amplifier output. Use two sweep points from 1000 to 1001 MHz, an 8–12 dB gain limit,
and a 10 dB minimum SNR in 1 MHz at −30 dBm input.

| Evidence | Scope |
| --- | --- |
| Live measured Requirements | The modelled A/B circuit should show about 9.54 dB gain at both points, and the measured SNR in 1 MHz should reflect the modelled amplifier noise. Its Overall covers both gain and SNR. |
| RF Budget prediction | The separately wired `RX` budget should give the same nominal gain. Its verdict also judges the configured SNR. This does not characterize device noise or establish hardware compliance. |
| Flow rerun | Sweep the generator tone power at −30, −20 and −10 dBm and record `power_dBm` at amplifier output 0. Compare the three exported rows with the original flow result. This checks those conditions only, not full-band performance. |

The handoff should list the saved project and parts, flow, amplifier definition JSON, and synthetic
S2P. Removing the S2P should produce a missing dependency warning even if the authoring app still
has the old model loaded. Matching simulations are evidence of reproducibility, not independent RF
verification.

## Printing

Print or Print-to-PDF renders the same document with a light page scheme on A4: a footer line
carries `Design Review Report - <project>` on the left and `Page x of y` on the right, and
tables and figures keep whole across page breaks. The wide stage table is transposed — one
metric per row under a `Metric | In-band range` head — so it needs no horizontal scrolling on
paper or screen.

A budget point that is NaN or infinite is not a usable readout, so the report prints
**unavailable** with the reason the cascade recorded, exactly as the budget view explains a
blank cell. Unreached outputs and orphaned budget records are listed with their reasons.

## CSV companion

The CSV mirrors the report in sections introduced by `#` comment lines:

| Section | Rows |
| --- | --- |
| `# Requirements — Budget prediction` | Mode, metric, predicted verdict, limit, and predicted range. |
| `# Live measured Receiver Requirements context` | Mode and measurement context, or why no result is available. |
| `# Live measured Receiver Requirements` | When present, mode, metric, measured verdict, limit, and measured range. |
| `# Budget stages (predicted)` | Mode, output, stage, ports, ADC zone/inversion/collision/output/fold noise, spur report, phase-noise-limited SNR, reciprocal mixing floor, and each stage metric's band range. |
| `# Failures (budget prediction)` | Mode, output, and the failure sentence. |
| `# Figures of merit (budget prediction)` | Mode, output, metric, minimum, maximum, and unit. |
| `# Frequency plan` | Plan status and summary, then each response's kind, order, LO/RF multiples, RF and IF frequencies, IF offset, and RF-in-band flag. |
| `# Frequency plan chain` | When two conversions are enabled and the plan is valid, each chain path's kind, total order, RF frequency, final IF, and stage multiples. |
| `# Phase noise and reciprocal mixing` | Spot L(f), integrated noise/phase/jitter, phase-noise-limited SNR, reciprocal mixing, then the L(f) mask points and blocker contributions. |
| `# Flow` | Flow, row, verdict, conditions, metrics, and checks. |
| `# Placed component models (active circuit)` | Component, part number, active model, data source, file name, use or fallback (including band coverage and header metadata), and file location. |

Fields are quoted only when they contain a comma, quote, or line break, and embedded quotes are
doubled, so the file opens cleanly in a spreadsheet.
In the placed-component table, identifiers that look like spreadsheet formulas are prefixed with an apostrophe so spreadsheet apps read them as text.
