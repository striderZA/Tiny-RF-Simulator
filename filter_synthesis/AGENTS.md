# filter_synthesis — AGENTS.md

## Purpose

Lowpass, highpass, and bandpass LC-ladder filter synthesis and its Utility Space panel. The
engine turns a Butterworth, Chebyshev type I, Bessel, or elliptic (Cauer) request into
denormalized ladder elements and evaluates the resulting two-port, so the response plot, the
reported metrics, and the exported S2P all describe the same ladder.

## Ownership

- `filter_synthesis::synthesize()`, `sParametersAt()`, `response()`, `metrics()`,
  `isStopbandFrequency()`, `orderForRejection()`, and `touchstoneS2P()` in
  `include/filter_synthesis.h` and `src/filter_synthesis.cpp` own all synthesis and response
  math. The module links no ImGui, ImPlot, or `simulator::app`.
- `FilterSynthesisWidget` (`include/filter_synthesis_widget.h`,
  `src/filter_synthesis_widget.cpp`) owns the inputs, metrics table, response plot, export
  fields, and the export button. It never touches the circuit or the project library root.
- `RfSimulatorApp` owns one widget, supplies the export callback that resolves
  `rf-sim-libraries` beside the project (or the working directory) and rescans the library, and
  persists the panel visibility as `WindowState/FilterDesigner` through `SessionState`.
- `filter_library_export` (`app/include/filter_library_export.h`, compiled in UI-free
  `simulator::editor_services`) owns the file write and its status classification: the
  project-library JSON and its sibling S2P. It preflights the library root, `filters/`, and
  manufacturer directory with `ensureLibraryDirectory()` (no symlink or Windows junction) and
  refuses linked destination files before writing. The agent `filter_synthesis_export` tool
  calls it and asks the app host to rescan the library.

## Local Contracts

- `sParametersAt()` cascades each element's bounded scattering matrix (series, shunt, parallel
  LC trap, or ideal transformer), not its ABCD matrix, so a high-order ladder far in the
  stopband keeps a reciprocal `S12 = S21`. The transformer is reciprocal but asymmetric, and
  `S12 = S21` still holds. When two non-transmitting sub-networks (`s12 = 0`) have
  `s22·s11 = 1`, the cascade takes the regular DC limit: `S11` and `S22` keep their port
  reflections and `S12 = S21 = 0`. This is what keeps elliptic highpass and bandpass DC rows
  passive (`|S11| = |S22| = 1`) instead of returning an empty scattering matrix.
- The normalized lowpass prototype lives at 1 ohm / 1 rad/s on `ProtoBranch` kinds (series
  inductor, shunt capacitor, series parallel-LC trap, ideal transformer) and is transformed
  element-wise to the requested response:
  - Lowpass denormalizes with `L = g·Z0/ωc` and `C = g/(Z0·ωc)`; element kinds and values for
    existing lowpass designs are unchanged.
  - Highpass swaps series and shunt: series L → series C (`C = 1/(ωc·Z0·g)`), shunt C → shunt
    L (`L = Z0/(ωc·g)`), and an elliptic series trap swaps its L and C as `Z0/(ωc·C0)` and
    `1/(ωc·Z0·L0)`.
  - Bandpass at edges `f1 < f2` with `f0 = sqrt(f1·f2)`, `ω0 = 2π·f0`, and
    `W = (f2−f1)/f0` makes each series L a series resonator (`L = g·Z0/(W·ω0)`,
    `C = W/(g·Z0·ω0)`) and each shunt C a shunt resonator (`L = Z0·W/(g·ω0)`,
    `C = g/(Z0·W·ω0)`). An elliptic series trap splits into two series parallel-LC traps around
    the band center, with coefficients from the two roots of `u + 1/u = W²/(L0·C0) + 2`.
- Butterworth uses `g_k = 2·sin((2k−1)π/(2n))` for every order. Bessel uses the standard
  normalized table, orders 1..10, normalized to −3 dB at 1 rad/s.
- Chebyshev uses the Matthaei recurrence and now supports **all orders 1..10**. Odd orders
  are the shunt-first equal-termination ladder. Even orders use the standard series-first
  Chebyshev ladder with unequal terminations; an ideal `Transformer` with turns ratio
  `sqrt(1 + ε²) + ε` (impedance ratio `(sqrt(1 + ε²) + ε)²`) is appended at the load, and
  `Design::note` says so. The response matches the Chebyshev formula for every order.
- Elliptic (Cauer) synthesis computes the elliptic poles and transmission zeros from the
  Orfanidis/Jacobi formulas for the requested order, passband ripple, and
  `stopband_attenuation_dB`, then extracts the normalized Cauer ladder by continued-fraction
  synthesis from the reflection coefficient. Elliptic roots, mapping, and Cauer polynomial
  extraction use extended precision (`long double`): at low selectivity the elliptic modulus
  is within ~1e-8..1e-12 of 1, and double precision misplaces the poles, zeros, and reflection
  zeros near the cutoff. The finite transmission zeros can be removed in any order; the
  synthesizer tries every order (at most 24 for four zeros) and takes the first that leaves
  every element positive. Odd orders produce the standard equal-termination shunt-first ladder
  (shunt C / series parallel-LC traps). Even orders use the modified equal-termination
  response: a Möbius map in `s²` moves the lowest reflection zero to DC and the highest
  transmission zero to infinity while fixing the cutoff and preserving the equiripple passband
  and stopband; `Design::note` says so. Orders 1..10 are supported; `stopband_attenuation_dB`
  must be greater than `passband_ripple_dB` and at most 80 dB. Before `synthesize()` marks an
  elliptic design valid, `ellipticPassbandMatches()` checks the realized cutoff/band-edge
  attenuation, passband variation, and peak against the requested ripple (tolerance 0.03 dB at
  the edges, 0.05 dB for variation/peak). A specification that fails the positive-element
  extraction or this response check returns an invalid `Design` with a reason instead of a
  design that misses its ripple.
- `DesignRequest` defaults to a lowpass Butterworth 100 MHz request, so existing callers stay
  valid. For bandpass requests `low_cutoff_Hz < high_cutoff_Hz`, both within (0, 20 GHz];
  `Design::cutoff_Hz` stores the geometric center, and `low_cutoff_Hz`/`high_cutoff_Hz` store
  the edges (0 for lowpass/highpass). For lowpass/highpass `cutoff_Hz` is the cutoff.
- `cutoff_Hz` is the −3 dB frequency for Butterworth and Bessel and the ripple-band edge for
  Chebyshev and elliptic. `Metrics::passband_ripple_db` is the requested Chebyshev/elliptic
  ripple and 0 for Butterworth/Bessel; `passband_variation_db` is the measured peak-to-peak of
  |S21| over the passband (DC..cutoff for lowpass, prototype-mapped samples for highpass and
  bandpass). `min_return_loss_db` is the worst return loss in that passband.
  `Metrics::dc_loss_db` is finite for lowpass only (measured at DC; 0 dB except even-order
  Chebyshev, which sits at its passband ripple); highpass and bandpass block DC and report
  +infinity. `group_delay_s` is reported at DC for lowpass, at the cutoff for highpass, and at
  the geometric center for bandpass; `group_delay_frequency_Hz` names that frequency.
  `insertion_loss_db` is measured at the cutoff (lowpass/highpass) or the low band edge
  (bandpass; the high edge reads the same prototype attenuation).
- `isStopbandFrequency()` accepts frequencies above cutoff for lowpass, below cutoff for
  highpass, and outside `[low_cutoff, high_cutoff]` for bandpass. The panel passes no stopband
  to `metrics()` when the input is not a stopband, so the rejection row is omitted and the
  panel shows a response-specific amber reason; `orderForRejection()` returns 0 for the same
  case.
- `orderForRejection()` synthesizes supported orders 1..10 and returns the first whose computed
  attenuation at the stopband meets the target; 0 means none does. It uses the same ladder
  evaluation as the plot, so the hint cannot disagree with the response.
- `touchstoneS2P()` writes v1.0 `# Hz S RI R <impedance>` with S11 S21 S12 S22 and a DC row.
  Real/imaginary values keep a zero S11 finite where a dB column would write `-inf`. Lowpass
  and highpass keep the 401 linear points from DC to 4·cutoff then 200 log-spaced points to
  20 GHz (the whole grid is linear when 4·cutoff is above 20 GHz). Bandpass uses a dense
  401-point linear span around the band center plus log-spaced lower/upper stopbands out to
  20 GHz, so the Touchstone reader never clamps a placed filter to an edge value inside the
  simulator band. The header names the response and the cutoff or band edges.
- The panel is view state: no project field, no dirty flag, no undo record. Its response,
  family, order, cutoff/edges, ripple, elliptic stopband attenuation, and rejection target
  feed the request; the plot sweeps DC to 3·cutoff for lowpass/highpass and DC to 2·upper
  cutoff for bandpass.
- The export refuses an existing part and a blank part number, sanitizes the part and
  manufacturer into path segments, and writes the S2P before the JSON. A failed JSON write
  removes both files. The JSON is a `filter` definition with `filter_type` `LPF`, `HPF`, or
  `BPF`, `fc_low_Hz`/`fc_high_Hz` (both equal to cutoff for lowpass/highpass; the two band
  edges for bandpass), and one `s_parameters` data file.

## Work Guidance

- Keep the engine UI-free so headless tests drive it directly.
- Use `utils::inputFrequency()` and `utils::inputDouble()` for the panel's numeric fields, per
  the shared UI input contract in the root AGENTS.md.
- Keep the plot, the metrics, and the S2P on one element list; never re-derive the response
  from a closed-form approximation in the widget.

## Verification

- `ctest --test-dir build -R '^test_filter_synthesis$' --output-on-failure` covers the
  Butterworth, Chebyshev (all orders including even with transformer), Bessel, and elliptic
  element values and response properties, highpass swapping, bandpass resonators and elliptic
  trap splitting, stopband-side order search, validation refusals, multi-response S2P round
  trips through `SParameterData`, and the response sweep.
- `-R '^test_filter_synthesis_widget$'` covers a headless frame, the metric seams, the
  response samples, the order hint, even-order Chebyshev/Elliptic notes, highpass/bandpass
  inputs, invalid input, and the export request.
- `-R '^test_component_library$'` includes the project-library export: file layout, JSON
  contents, a refused duplicate, and a `ComponentLibrary` rescan that finds the data file.

## Child DOX Index

None.
