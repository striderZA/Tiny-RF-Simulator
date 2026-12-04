# filter_synthesis — AGENTS.md

## Purpose

Lowpass LC-ladder filter synthesis and its Utility Space panel. The engine turns a
Butterworth, Chebyshev type I, or Bessel request into denormalized series-L/shunt-C element
values and evaluates the resulting two-port, so the response plot, the reported metrics, and
the exported S2P all describe the same ladder.

## Ownership

- `filter_synthesis::synthesize()`, `sParametersAt()`, `response()`, `metrics()`,
  `orderForRejection()`, and `touchstoneS2P()` in `include/filter_synthesis.h` and
  `src/filter_synthesis.cpp` own all synthesis and response math. The module links no ImGui,
  ImPlot, or `simulator::app`.
- `FilterSynthesisWidget` (`include/filter_synthesis_widget.h`,
  `src/filter_synthesis_widget.cpp`) owns the inputs, metrics table, response plot, export
  fields, and the export button. It never touches the circuit or the project library root.
- `RfSimulatorApp` owns one widget, supplies the export callback that resolves
  `rf-sim-libraries` beside the project (or the working directory) and rescans the library, and
  persists the panel visibility as `WindowState/FilterDesigner` through `SessionState`.
- `filter_library_export` (`app/include/filter_library_export.h`) owns the file write: the
  project-library JSON and its sibling S2P.

## Local Contracts

- `sParametersAt()` cascades each element's bounded scattering matrix, not its ABCD matrix, so
  a high-order ladder far in the stopband keeps a reciprocal `S12 = S21`. The ABCD form
  cancelled two huge products in `2(AD-BC)/denominator` and produced nonphysical reverse
  transmission.
- The ladder is shunt-first: element 0 is a shunt capacitor, element 1 a series inductor.
  Element values denormalize as `L = g·Z0/ωc` and `C = g/(Z0·ωc)` at `ωc = 2π·cutoff_Hz`.
- Butterworth uses `g_k = 2·sin((2k−1)π/(2n))` for every order. Chebyshev uses the Matthaei
  recurrence and is **odd-order only**: at DC a lowpass ladder is a through connection, so
  `S11(0)=0`, while an even-order equiripple Chebyshev passband needs `|S11(0)|>0`. An even
  request rounds up to the next odd order (down at the 10 limit), and `Design::note` says so;
  `requested_order` keeps the request. Bessel uses the standard normalized prototype table,
  orders 1..10, normalized to −3 dB at 1 rad/s.
- `cutoff_Hz` is the −3 dB frequency for Butterworth and Bessel and the ripple-band edge for
  Chebyshev. `Metrics::passband_ripple_db` is the requested Chebyshev ripple and 0 for the
  monotonic families; `passband_variation_db` is the measured peak-to-peak of |S21| over
  `[0, cutoff]`. `min_return_loss_db` is the worst return loss in that band.
- `orderForRejection()` synthesizes supported orders 1..10 and returns the first whose computed
  attenuation at the stopband meets the target; 0 means none does. It uses the same ladder
  evaluation as the plot, so the hint cannot disagree with the response.
- `touchstoneS2P()` writes v1.0 `# Hz S RI R <impedance>` with S11 S21 S12 S22 and a DC row.
  Real/imaginary values keep a zero S11 finite where a dB column would write `-inf`. The grid
  is 401 linear points from DC to 4·cutoff, then 200 log-spaced points to 20 GHz (the whole
  grid is linear when 4·cutoff is above 20 GHz), so the Touchstone reader never clamps a
  placed filter to an edge value inside the simulator band.
- The panel is view state: no project field, no dirty flag, no undo record. A stopband at
  or below the cutoff passes no stopband to `metrics()`, so the rejection row is omitted and
  the panel shows an amber reason; `orderForRejection()` still returns 0.
- The export refuses an existing part and a blank part number, sanitizes the part and
  manufacturer into path segments, and writes the S2P before the JSON. A failed JSON write
  removes both files. The JSON is a `filter` definition with `filter_type: LPF`,
  `fc_low_Hz`/`fc_high_Hz`, and one `s_parameters` data file.

## Work Guidance

- Keep the engine UI-free so headless tests drive it directly.
- Use `utils::inputFrequency()` and `utils::inputDouble()` for the panel's numeric fields, per
  the shared UI input contract in the root AGENTS.md.
- Keep the plot, the metrics, and the S2P on one element list; never re-derive the response
  from a closed-form approximation in the widget.

## Verification

- `ctest --test-dir build -R '^test_filter_synthesis$' --output-on-failure` covers the
  Butterworth element values and −3 dB point, Chebyshev ripple and odd-order rounding, the
  Bessel table at every order, the minimum-order search, the stopband metric, invalid
  requests, the response sweep, and an S2P round trip through `SParameterData`.
- `-R '^test_filter_synthesis_widget$'` covers a headless frame, the metric seams, the
  response samples, the order hint, invalid input, and the export request.
- `-R '^test_component_library$'` includes the project-library export: file layout, JSON
  contents, a refused duplicate, and a `ComponentLibrary` rescan that finds the data file.

## Child DOX Index

None.
