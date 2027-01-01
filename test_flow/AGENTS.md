# test_flow — AGENTS.md

## Purpose

Own the GUI-free test-flow (automated test / ATP) harness: load a machine-readable flow file that
sweeps simulator parameters, run the addressed circuit, and capture measurements from selected
component output ports.

## Ownership

- `include/flow_types.h` — `FlowSpec`, `Condition`, `Measurement`, `Check`, `metricRef()`, `FlowError`/`FlowErrorCode`
- `include/flow_params.h` — `applyConditionValue()`: type-preserving write into a component's
  `serialize()` snapshot, plus `resolveConditionSlot()`/`conditionSlotAccepts()` — the same path and
  value rules split so a sweep can be checked by resolving the slot once instead of writing per value
  — and `describeConditionPaths()`, the discovery pass an authoring UI offers instead of making the
  author guess `atten_dB` from the inspector's `attenuation_dB`
- `include/flow_author.h` — `buildFlowDocument()` (the document `LoadFlowFile()` reads back),
  `parseConditionValues()`/`formatConditionValues()` (the value text field's grammar and its inverse),
  `writeFlowFile()` (atomic pretty-JSON write)
- `include/flow_metrics.h` — `MetricSample`, `MetricDefinition` (whole-grid, optional fixed-band, tone-centered SNR-bandwidth, and circuit-aware `MetricContext` evaluation), `MetricRegistry` (spectrum and cascade metrics), `validateMeasurementContext()`
- `src/flow_cascade_metrics.cpp` — circuit- and measurement-aware metrics reusing `NetworkAnalyzerEngine`/`IsolatedChainRunner`, `ReceiverPerformanceMeasurementEngine`, the channel-power/OBW models, `HarmonicModel`, and `Im3Model`, plus an internal `IMeasurementChainHost` that clones through `ComponentTypeRegistry`
- `include/flow_statistics.h` — `computeStatistics()`, histograms/scatter, and `computeSensitivity()`/`sensitivityToJson()` (per-parameter correlation and standardized regression ranking); `src/flow_sensitivity.cpp` implements the ranking
- `include/flow_result.h` — `ConditionValue`, `CheckResult`, `FlowRow` (with `passed()` and
  `firstFailedCheck()`), `FlowResult`, `evaluateCheck()`, `toJson()`
- `include/flow_runner.h` — `LoadFlowFile()`, `ValidateFlow()`, `RunFlow()`
- `include/flow_boundary.h` — `RunFlowWithinBoundary()` for one-shot callers and `FlowRunSession` for bounded resumable callers; both own all-engine snapshot/restore and rewiring in `src/flow_boundary.cpp`. The session prepares once (`PreparedFlow`) and runs each row through `PreparedFlow::runRow()`, never through `RunFlow()`.
- `include/flow_prepared_run.h` — `PreparedFlow`, the once-per-run half of `RunFlow()` (cycle check, baselines, slot kinds, topological order) and `runRow()`, implemented in `src/flow_runner.cpp` beside `RunFlow()`
- `CMakeLists.txt` — `simulator::test_flow` STATIC target

## Local Contracts

- Flow files are JSON objects: `version` (required, must be `1`), optional `name` (defaults to the file stem), optional `conditions[]`, required `measure[]`, optional `checks[]`, and optional `monte_carlo`. The version stays `1` for Monte Carlo flows: `distribution`, `monte_carlo`, and the result's new keys are additive, so an unset-bandwidth flow keeps its prior result shape. A condition is `{component, path, values}` or `{component, path, distribution, ...}`; a measurement is `{component, port, metric}` with optional static `band_start_Hz`/`band_stop_Hz`, optional `snr_bandwidth_Hz`, optional `source_component`/`source_port` (Point A), and optional `settings` object; a check is `{metric_ref, min?, max?}` where `metric_ref` is `component:port:metric`. `component` is an `IComponentEngine::id()`, never a graph node id. A measurement's identity is `(component, port, metric)`, so one port can report each metric once; static bands and tone-centered SNR bandwidth are mutually exclusive.
- `settings` is validated by the metric definition (`MetricDefinition::validate`); unknown keys and out-of-range values are refused with `InvalidMeasurement`, and a metric without a validator refuses any settings. Cross-point metrics set `uses_source` and require `source_component`; metrics without it refuse a source. The validation is shared by the loader, `ValidateFlow()`, and the agent parser. `ValidateFlow()` additionally requires the source component to exist, its output port to be in range, and Point A and Point B components to differ.
- Cascade metrics (`gain_dB`, `noise_figure_dB`, `group_delay_s`, `output_power_dBm`, `iip3_dBm`, `input_p1db_dBm`, `output_p1db_dBm`) measure through the isolated chain runner (clones via `ComponentTypeRegistry`, never the live engines) and take `settings.frequency_Hz`; `noise_figure_dB` accepts `noise_figure_mode` `kt|yfactor` and `source_enr_dB`; receiver metrics take input-level or two-tone/single-tone sweep settings. `group_delay_s` evaluates a ±0.1% local sweep around `frequency_Hz`. Port metrics `channel_power_dBm`, `aclr_dBc`, `occupied_bandwidth_Hz`, `harmonic_2_dBc`, `harmonic_3_dBc`, and `im3_dBc` reuse the UI-free analyzer models on the measured port's spectrum, accept the static band as their optional span, and read their model settings from `settings` (`main_bandwidth_Hz`/`adjacent_bandwidth_Hz`/`channel_spacing_Hz`, `occupied_fraction`, `fundamental_Hz`/`tone1_Hz`/`tone2_Hz`/`rbw_Hz`). An unavailable contextual metric records the model/engine reason in `unavailable_reason`.
- **Addressing is positional and volatile.** A load re-creates components in saved order from the counter's base of 100 (`ProjectSerializer::reset()`), so ids assigned in save order survive a clean save/load, but any deletion or reorder shifts every later id — and because ids stay dense, a stale flow reference can then *silently bind to a different component* (often the same type, so the path still applies) instead of failing. Only `ValidateFlow()`/`RunFlow()`'s resolution decides; a flow file is not portable across a circuit edit until flows address something stable.
- `ValidateFlow(spec, components)` is the single pre-flight: every condition's component and path/value compatibility, then every measurement's component, output port, metric, static band (both ends, finite, start below stop, metric accepts a band), optional positive finite `snr_bandwidth_Hz` (only on unbanded `snr_dB`), metric-specific source/settings validation, source component/port resolution and distinct Point A/B, then every check (names a measurement in this flow, has at least one finite limit, `min` not above `max`, no duplicate target), as a `FlowError` list in the order `RunFlow()` checks them. `RunFlow()` runs this same pass and reports the first issue verbatim, so an attached UI can never call a flow runnable that the harness refuses. It strictly reads the circuit. `RunFlow()` takes `const NodeGraphEngine &` and uses topology/order for reads plus the shared const-graph rewire pass; it never mutates graph topology or editor state.
- `ValidateFlow()` is exhaustive — every value of every condition, not a sample — and stays affordable per frame because it resolves each condition's `path` once with `resolveConditionSlot()` and then checks the values arithmetically with `conditionSlotAccepts()`, with no JSON write per candidate.
- Execution runs the corner product of every non-sampled condition's `values` times the Monte Carlo sample count; one `FlowRow` is emitted per combination, with the applied values, its sample index, and each measurement. The underlying `RunFlow()` is synchronous and unbounded. `FlowRunSession` runs bounded row slices, restores every original engine state and rewires after each row before it can yield, and leaves a single row indivisible. The Test Flow panel uses the session and refuses above `TestFlowWidget::kMaxRunRows`; the Agent Server caps requests at 1000 rows.
- This library must not link `simulator::app`, ImGui, implot, or imnodes. It takes
  `std::span<IComponentEngine *const>` rather than `ComponentRegistry`, which lives in `app/`. Contextual
  cascade metrics link the UI-free `simulator::editor_services`, `simulator::circuit_runtime`,
  `simulator::network_analyzer_engine`, and analyzer model libraries to clone and measure chains;
  the internal chain host still takes the caller's `IComponentEngine` span and never mutates live engines.
- Condition `path`s address the target engine's **`serialize()` keys**, not inspector field keys
  (`atten_dB`, not `attenuation_dB`).
- Condition `path`s are dot-separated keys with optional zero-based array indices, e.g. `gain_dB` or
  `tones[0].power_dBm`. Array indices must not have leading zeros.
- Slot kinds come from `conditionSnapshot()`, not `serialize()`: runner baselines, slot kinds, and the pre-flight read it. A slot that takes fractional values (ADC `decimation`) is therefore a float slot even while its value is integral. Boundary capture (`flow_boundary.cpp`) still pins `serialize()`; the runner's baselines and rollback use the same widened snapshot, which the engine reads back unchanged.
- Patches are type-preserving: a signed integer slot requires an integral value; an unsigned slot
  requires a finite, non-negative, integral value and stays unsigned; a float slot requires a finite
  value. Boolean, string, null, object and array slots are rejected. `conditionSlotAccepts()` is
  exactly these value rules, which is what lets the pre-flight check a value without writing it.
- Built-in metrics: `power_dBm` (total power, the same measurement the GUI power meter reports),
  `peak_power_dBm` and `peak_freq_Hz` (strongest tone), `noise_floor_dBm_per_Hz` (mean noise
  density), `integrated_power_dBm` (tone plus noise power in an optional band), `in_band_noise_dBm`
  (noise only in an optional band), `peak_to_noise_dB` (strongest in-band tone over in-band noise),
  and `snr_dB` (strongest tone over whole-grid integrated noise unless `snr_bandwidth_Hz` is set;
  then it integrates each output noise cell by its fractional overlap with a band centered on the
  strongest output tone per row, normalizing available cells to the requested bandwidth at grid
  edges).
  Configured SNR results include `snr_bandwidth_Hz` and `snr_basis: "peak_tone_centered_band"`;
  unconfigured flows retain their previous result shape and whole-grid calculation. Context-aware
  metrics (see the cascade contract above) use `compute_context` and reuse the existing engines rather
  than spectrum callbacks. A metric returns `NaN` when the input is not measurable. A static band is
  `[band_start_Hz, band_stop_Hz]`, inclusive at both ends and selecting noise bins by their centre; it
  must be given as both ends on a metric whose `MetricDefinition::compute_band` or
  `accepts_context_band` is set. For a PFB channel output (port 1) `peak_freq_Hz` is an offset from
  the active channel centre; the PFB full-band output keeps absolute frequencies.
- `describeConditionPaths(snapshot)` lists every scalar leaf of a snapshot in nlohmann's sorted key
  order, containers descended and never listed (`tones` yields `tones[0].freq_Hz`; an empty container
  yields nothing), so a picker built on it cannot offer a container, a missing key or a non-numeric
  slot as if it were sweepable. Non-numeric leaves are still listed with `numeric == false` and their
  JSON type, because "the key exists but cannot be swept" is the answer the author needs; `numeric`
  entries resolve to the same `ConditionSlotKind` they report, and writing an entry's own `value` back
  at its `path` is a no-op.
- `buildFlowDocument(spec)` writes the document `LoadFlowFile()` reads back — `version` 1, `name`
  only when non-empty (absent means the file stem), `conditions` only when there is one, and `measure`
  always, even when empty so the loader's own "must not be empty" rule is what answers. Ids and paths
  are copied from `spec` verbatim: nothing is invented, so a caller must have taken them from the
  live circuit (`id()` and `describeConditionPaths()`).
- `writeFlowFile()` mirrors `ProjectSerializer::save()`'s atomic discipline (issue #113): pretty JSON
  plus a trailing newline into a sibling `<path>.tmp`, renamed over the target only after write,
  flush and close all succeed, so a failed write never truncates a hand-authored flow and never leaves
  the temp file behind.
- `parseConditionValues()` accepts numbers separated by commas, semicolons or whitespace and rejects
  (rather than skips) a token that is not a complete finite number, and an empty list;
  `formatConditionValues()` is its inverse in `std::to_chars`' shortest round-trip form, so editing
  one value of a list cannot perturb the value the author did not touch.
- Non-finite metric values encode as JSON `null`; `valid` distinguishes a measurement from a
  failure.
- An invalid fixed-band `peak_to_noise_dB` sample records `unavailable_reason` when its validated band power has no in-band tone; JSON exports that field only when present. A malformed spectrum is not labelled as a missing tone.
- A check is evaluated per row against that row's own `MetricSample`: a value exactly on `min` or
  `max` passes, an unreadable metric fails, and the first failed check is named. `FlowRow::passed()`
  is true when there are no checks; the JSON row's `passed` is `null` in that case. `toJson()` adds
  each row's `checks`, `passed`, and `first_failure`, plus a root `check_summary` counting check
  evaluations (not rows). Checks are a verdict, never a run failure: `FlowResult::ok` stays true.
- `buildFlowDocument(spec)` writes an optional `checks` section only when checks exist, writes a
  measurement's band only when `has_band`, and writes `source_component`/`source_port` only when a
  source is set and `settings` only when non-empty, so an unchecked, unbanded, uncontextual flow's
  file shape is unchanged.
- A condition is exactly one of `values` (corner/case mode) or `distribution`. A distribution is
  `{"distribution": "uniform|gaussian|log_normal", ...}` with `min`/`max` for uniform and
  `mean`/`sigma` (log-space for log-normal) plus optional `min`/`max` clamps otherwise. Every sampled
  condition requires the flow-level `monte_carlo` object: `{"samples": 1..10000, "seed": uint64,
  "sampling": "random|latin_hypercube"}`; defaults are seed 0 and random. `validateDistribution()` and
  `validateMonteCarlo()` are the shared rule, used by the loader, pre-flight, agent tool, and widget.
- `flow_monte_carlo.h` owns deterministic sampling and row planning. `flowRowCount()` is corner values times samples (saturating, one row without conditions). `FlowRowPlanner` prepares the same rows incrementally; `buildFlowRows()` uses it to completion for synchronous callers. Corner rows are the outer loop and every corner runs all samples. Sampling uses SplitMix64 and an inverse-normal CDF, never `std::` distributions, so a seed reproduces across platforms. Integer slots round (away from zero on a tie) and unsigned slots clamp at zero before `applyConditionValue()`.
- Monte Carlo row counts are `corner product × samples`. The panel caps a run at `TestFlowWidget::kMaxRunRows` (10000); the agent caps a request at 1000 rows including samples.
- `flow_statistics.h` is UI-free: `computeStatistics()` reports per-metric count, mean, sample SD,
  min/max, p1/p5/p50/p95/p99, yield, and Cpk, plus the run's overall yield; `metricHistogram()` and
  `metricScatter()` feed the panel. Yield is `passed / checked` rows and is absent (not 100%) without
  checks; Cpk is absent when SD is zero or no limit exists.
- `computeSensitivity(result)` ranks each condition's influence on each metric from the existing rows:
  Pearson correlation, standardized OLS coefficients when the parameters are not collinear and there
  are more complete rows than varying parameters, and `effect_per_sigma` (beta × metric SD, or
  correlation × SD when regression is unavailable). Entries are sorted by descending |effect|, ties by
  condition index; a constant parameter has invalid flags and no effect. `sensitivityToJson()` encodes
  invalid or non-finite values as null. The panel draws a per-metric sensitivity table.
- Only a Monte Carlo result's JSON gains `monte_carlo`, per-row `sample`, `statistics`, and
  `sensitivity`; a corner-only result otherwise keeps its previous shape except for an applicable
  `unavailable_reason`.
- A fatal flow error yields `ok = false` with zero rows, and the loaded spec is reset — a failed load
  never leaks partially parsed conditions.
- `RunFlow()` converts component `deserialize()` exceptions into `DeserializeFailed`, attempts to restore
  targeted baseline snapshots, reports rollback failure details, and returns no rows.
- `RunFlowWithinBoundary()` is the one-shot boundary for synchronous callers. It snapshots every engine before execution (snapshot failure refuses the run), runs `RunFlow()` (exceptions become `ExecutionFailed`), restores snapshots independently by id (including missing-id diagnostics), and always rewires. `RestoreFailed` outranks the run outcome and discards rows; the caller owns the latch.
- `FlowRunSession` is the resumable form: it prevalidates the complete spec once, builds one `PreparedFlow` (cycle check, baselines, slot kinds, order), prepares the sample plan in bounded slices, runs each row through `PreparedFlow::runRow()` from that captured baseline, and restores every engine plus wiring before returning from an advance. Rows never re-run the pre-flight, cycle check or baseline capture; `RunFlow()` is the same two steps in one call, so both paths produce identical rows. Loaded file-backed data is pinned at snapshot and reinstated after deserialization, even when the file changes or disappears. Advances obey the caller's row/time budget; a single row is indivisible. A caller must cancel while the captured circuit is still current, or abandon after an epoch/revision change without touching stale state.
- `test_flow` is one of the mirrored format-check directory lists in `scripts/format.sh`,
  `.githooks/pre-commit`, and `.github/workflows/release.yml`; keep all three in lockstep when
  directories are added or removed.

## Work Guidance

- Add a metric: one function in `src/flow_metrics.cpp` returning `NaN` when not computable, plus one
  `m_defs.emplace(...)` registration. A circuit-aware metric goes in `src/flow_cascade_metrics.cpp`
  with its `MetricContext` compute, settings validator, `uses_source`/`accepts_context_band` flags,
  and `flow_cascade::registerMetrics()` registration; keep loader, `ValidateFlow()`, and agent tool
  validation on the shared `validateMeasurementContext()` rule.
- Add a condition capability: extend the path grammar and patch in `src/flow_params.cpp`.
- Add an authoring aid (issue #155): a UI-free helper in `src/flow_author.cpp` (or
  `src/flow_params.cpp` when it is path/slot rule work) with its own unit test here, and let the
  widget in `app/` drive it. The panel must not carry a second copy of the document shape, the value
  grammar or the applicability rules: it calls `ValidateFlow()` for every verdict it shows.
- Flow fixtures live in `tests/flows/`; the circuit a flow addresses is built by the test in C++.

## Verification

- `ctest --test-dir build -R '^test_flow_harness$' --output-on-failure` — the harness, the pre-flight and
  the authoring helpers (`[issue155]` runs just the authoring aids).

## Child DOX Index

No child docs.
