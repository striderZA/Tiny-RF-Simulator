# Design Review Report

**File > Export Design Report...** writes a self-contained HTML report of the project's
receiver design, plus a CSV companion, so a review can be shared without screenshots. The report
covers the evaluated [Receiver Requirements](receiver-requirements.md), the
[RF Budget](rf-budget.md) cascades, and the last [Test Flow](test-flows.md) result.

The command opens a native save dialog for the HTML file. The CSV is written beside it with the
same stem: saving `link-budget.html` also writes `link-budget.csv`. If the chosen name already ends
in `.csv`, the companion is written as `<stem>-report.csv` so neither file replaces the other.
Both files are plain text and hold no external assets, so the HTML opens in any browser and
prints as-is.

The report is a snapshot of the project **as evaluated at export time**. It is not project data,
does not mark the project dirty, and does not undo. Markers, hidden traces, and other view state
are not included, so the report reflects the evaluated project rather than the view.

## What the report contains

| Section | Contents |
| --- | --- |
| Receiver requirements — Budget prediction | One block per mode: configured limits, predicted ranges and verdicts across reached budget outputs. Out-of-band points are listed individually. These are not live measurements. |
| Live measured Receiver Requirements | The selected mode's circuit simulation, with Point A/B output pins, the Same Plane sweep, applicable stimulus and test conditions, path correspondence, and reasons for missing or incomplete results. Its Overall covers configured gain, noise figure, output power and IIP3 only. SNR and out-of-band suppression are not measured here. |
| RF budget | One block per mode and reached output: the predicted requirements verdict, the band figures of merit (noise floor, MDS, SFDR, DR2, DR3, OIP3 out, P1dB out), every failed limit as a sentence, and the stage table. |
| Stage table | Each stage's in and out ports and its band range for gain, noise figure, OIP3, cumulative gain and noise figure, input-referred IIP3, level, noise share, P1dB headroom, MDS, SFDR, DR2, DR3, output OIP3, and output P1dB. |
| Plots | Inline SVG charts of the output's cumulative gain, noise figure, and output level against frequency. Each configured limit renders as a dashed red reference line labelled with its value (`Gain min 5 dB`), so a review can see a pass or fail margin directly on the chart. Axes use round major ticks (1/2/5 steps) with minor grid lines between them, tick labels use tabular numerals, and the series legend sits below the plot rather than over the data. The noise-figure series draws dashed to read apart from the gain line. |
| Test flow | The most recent flow run, successful or failed: each row's conditions, metric readings, checks, and verdict, plus a passed and failed count. A failed run shows a Fail badge and its error line. The per-cell text reads as one item per line rather than a semicolon run. |
| Placed component models | The active circuit's component labels and part numbers, the models in use, and each data file's declared origin, use or fallback, and location. Files inside the project folder show a project-relative location; other files show the linked path. This is separate from the RF Budget stages. A source declaration is not independent verification or evidence about other model parameters. |
| Schematic | The active graph as evaluated: one overview SVG plus one figure per budgeted mode whose cascade reaches an output, with the mode's traversed stages highlighted (a wider accent outline) and everything else dimmed. Nodes carry their abbreviated titles, part numbers, pin labels, and probe badges (`P1`..`P4`); groups draw an outline around their members. Node positions come from the project file in grid space — the canvas pan never changes them — so the drawing matches the canvas; nodes without a saved position are laid out left-to-right by signal depth. The section is rendered from the evaluated project, not the view — zoom, pan, and selection are not included. |

The report opens with a **cover block**: a brand-colour band carrying the title, the project
name, the application version, and the export time.

The executive summary's headline combines budget predictions and test-flow checks only. Read the
live measured verdict separately: a shared mode name does not establish that the A/B path matches a
budget output, and even a user-confirmed path does not verify either verdict. Export captures the
measurement available at that point; it does not wait for an in-progress receiver sweep to finish.
The measured sweep and requirements-band endpoints are written in Hz without rounding, so
nearly coincident endpoints remain distinguishable in both formats.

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
| `# Budget stages (predicted)` | Mode, output, stage, ports, and each stage metric's band range. |
| `# Failures (budget prediction)` | Mode, output, and the failure sentence. |
| `# Figures of merit (budget prediction)` | Mode, output, metric, minimum, maximum, and unit. |
| `# Flow` | Flow, row, verdict, conditions, metrics, and checks. |
| `# Placed component models (active circuit)` | Component, part number, active model, data source, file name, use or fallback, and file location. |

Fields are quoted only when they contain a comma, quote, or line break, and embedded quotes are
doubled, so the file opens cleanly in a spreadsheet.
In the placed-component table, identifiers that look like spreadsheet formulas are prefixed with an apostrophe so spreadsheet apps read them as text.
