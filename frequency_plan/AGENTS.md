# frequency_plan — AGENTS.md

## Purpose

Frequency-planning and spur calculator: a UI-free engine for the image, half-IF, `m·LO ± n·RF`
products, receiver spurious responses, and two-conversion chains, plus the **Frequency Planner**
panel that presents it in the Utility Space. The panel also carries the phase-noise and
reciprocal-mixing section backed by the `phase_noise` engine.

## Ownership

- `frequency_plan::analyzeConversion()` / `analyzeChain()` / `productsAt()` in
  `include/frequency_plan.h` and `src/frequency_plan.cpp` own all calculation. The module links
  no ImGui, ImPlot, ImNodes, GLFW, or `simulator::app`.
- `FrequencyPlanWidget` (`include/frequency_plan_widget.h`, `src/frequency_plan_widget.cpp`) owns
  the input fields, the candidate-search controls and results, the response and chain tables, the
  charts, and the CSV button callback. It also draws `drawPhaseNoiseSection()` and calls
  `phase_noise::evaluate()` with the planner LO as carrier and the IF bandwidth as channel
  bandwidth. It never touches the circuit.
- `searchCandidates()` (`include/frequency_plan.h`, `src/frequency_plan.cpp`) owns the bounded,
  cancellable LO/IF-centre sweep and ranking; `makeConversionPlan()` is the shared plan builder.
- `RfSimulatorApp` owns one widget and feeds the CSV save dialog through its
  `FileDialogService`. Its inputs are stored in the optional project section
  `frequency_plan` (format 1, `app/src/frequency_plan_project.cpp`, compiled in UI-free
  `simulator::editor_services` so the agent planner tools share the same encoding) and in undo
  app state; the widget calls `Inputs::onChange` (wired to `markDirty()` + `noteWidgetEdit("Edit
  frequency plan")`) on user edits and candidate apply.
- `MixerEngine` (`productsAt()`, [mixer/AGENTS.md](../mixer/AGENTS.md)) and the RF Budget mixer
  spur report (`analyzeConversion()`, [app/AGENTS.md](../app/AGENTS.md)) reuse this module rather
  than duplicating the `m·LO ± n·RF` arithmetic.

## Local Contracts

- Products use `m, n >= 1`; the order is `m + n` and the limit is `1..15`. The engine validates
  the bands, the LO, and the side; an invalid plan returns `valid == false` with an `error`,
  never a guessed result.
- The wanted conversion is the `1×1` difference product on the selected side. The image is the
  other `1×1` root, mirrored about the LO. The half-IF is the `1×2` difference response at
  `(LO ± IF) / 2`. Both named responses are listed even when they fall outside the RF band, with
  `rf_in_band == false`; `has_spurious` and the status line count only non-wanted responses whose
  RF frequency is inside the RF band and whose IF is inside the IF passband.
- The RF band selects the wanted side but may extend across the LO so image frequencies are in
  the sweep. A low-side plan is refused when the whole RF band is below the LO; a high-side plan
  when it is above.
- Responses are sorted by RF frequency, then order, then multiples; products by order, then
  offset, then IF. The list is de-duplicated by `(m, n, RF)`.
- A two-conversion chain feeds the whole IF band of each panel-visible in-band response into the
  next stage and intersects the next stage's response bands with it; a response outside the
  first RF band is rejected there and does not chain. The surviving input band is back-mapped
  through the earlier stages, so a row's stored origin RF band is the sub-band that actually
  produces its final IF. Total order sums the stages. Each stage carries its own
  `ConversionSide`; the panel's second conversion has its own side selector.
- A product at a single RF is classified by its own IF: only a `1×2` difference product that
  lands at the wanted IF is `HalfIf`; other `1×2` products are spurs.
- Planner inputs (plan, second conversion, search sweep settings, and the phase-noise mask,
  blockers, integration band, and spot offset) are optional project data: `frequencyPlanInputsToJson`
  writes format-1 `frequency_plan` (defaults omit the section), `ProjectSerializer` splits it into
  a `frequency_plan` section part, and the container writes version 7 when that part is present.
  Search results are transient view state, never saved. `RfSimulatorApp` still persists the panel
  visibility as `WindowState/FrequencyPlanner` through `SessionState` (Windows only).
- `searchCandidates()` sweeps LO and IF centre from start to stop in step over the RF band, one
  side, one IF bandwidth, and the order limit. Invalid sweep definitions fail with `error`; grid
  points failing `analyzeConversion()` validation are skipped. At most `max_evaluations` grid
  points are visited (`truncated` reports the budget cut) and an optional `should_cancel` callback
  is checked before each point (`cancelled` keeps the partial ranking). Candidates rank fewest
  in-band spurs first, then the highest lowest-order spur, then the largest image-band clearance
  from the RF band, then smaller LO, smaller IF centre, LowSide first. The panel's **Search
  candidates** button runs it synchronously under the persisted budget (default 500, 1–10000) and
  **Use** applies a candidate to the first conversion.
- The phase-noise section's mask, blockers, integration band, and spot offset live on
  `FrequencyPlanWidget::Inputs::phase_noise`; the carrier and channel bandwidth are the planner's
  LO and IF bandwidth (not serialized), and `phaseNoiseResult()` is the test seam. The section
  draws on every `draw()` return path, including an invalid plan, and reads **no blockers** rather
  than `0 dBm`. Its formulas and conventions belong to
  [phase_noise/AGENTS.md](../phase_noise/AGENTS.md).
- `exportCsv()` writes the table currently shown: the response and product rows in
  single-conversion mode, the chain rows in two-conversion mode. The widget never opens a dialog;
  the app's `exportFrequencyPlanDialog()` supplies the path.

## Work Guidance

- Keep the engine UI-free so headless tests drive it directly.
- Use `utils::inputFrequency()` for every frequency field and `utils::inputDouble()` for the
  order limit, per the shared UI input contract in the root AGENTS.md.
- Add a new user-visible control with an exact label the UI test can find.

## Verification

- `ctest --test-dir build -R '^test_frequency_plan$' --output-on-failure` covers image and
  half-IF reporting, high- and low-side mirroring, the monotone order limit, the
  no-in-band-spur result, product classification, the two-conversion image path, validation
  refusals, CSV headers, and the candidate search's ranking, image clearance, evaluation budget,
  cancellation, skipped invalid grid points, and option validation. `-R
  '^test_frequency_plan_widget$'` covers a headless frame of the panel and its exports, the
  candidate search and apply path, and the phase-noise section's LO/IF-bandwidth inputs,
  no-blocker readout, and invalid-mask path. `-R '^test_frequency_plan_project$'` covers the
  format-1 section round trip, container version 7 gate, malformed-section fallbacks, undo, and
  the design report sections, CSV, charts, and dependency-manifest part.

## Child DOX Index

None.
