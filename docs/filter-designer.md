# Filter Designer

**View > Filter Designer** opens a Utility Space panel that synthesizes a lowpass, highpass, or bandpass LC ladder from a standard prototype and exports it as a project-library part.

Use it before you place a filter in the chain: choose the response, approximation, order, and passband, read the response and its metrics, then export the design as an S2P file the Component Library can load.

## Design inputs

- **Response** — **Lowpass**, **Highpass**, or **Bandpass**.
- **Family** — **Butterworth** (maximally flat magnitude), **Chebyshev** (equiripple passband), **Bessel** (maximally flat group delay), or **Elliptic** (Cauer, equiripple in both passband and stopband with finite transmission zeros).
- **Order** — 1 to 10 for every family. Butterworth, Bessel, and odd-order Chebyshev lowpass ladders are shunt-first (shunt capacitor, series inductor, and so on). Even-order Chebyshev uses the standard series-first Chebyshev ladder with unequal terminations and an ideal transformer at the load; the panel says so, and the transformer is included in the S2P.
- **Cutoff (MHz)** — for **Lowpass** and **Highpass**: the −3 dB frequency for Butterworth and Bessel, or the passband ripple-band edge for Chebyshev and elliptic. For **Bandpass**, the panel shows **Low cutoff (MHz)** and **High cutoff (MHz)** instead; both edges carry the same prototype attenuation.
- **Passband ripple (dB)** — Chebyshev and elliptic only, 0.01 to 3 dB.
- **Stopband attenuation (dB)** — elliptic only, greater than the passband ripple and at most 80 dB. It sets the elliptic selectivity; the resulting stopband edge and finite transmission zeros follow from the order, ripple, and this attenuation. Some extreme combinations (very small ripple with very low attenuation) have no positive-valued LC ladder or cannot meet the requested ripple accurately; the panel shows that reason instead of a design.

Elliptic designs of odd order use the standard equal-termination ladder. Even-order elliptic uses the modified equal-termination response: the lowest reflection zero is moved to DC and the highest transmission zero to infinity, so the ladder stays all-LC with equal terminations and keeps the passband ripple and stopband attenuation.

## Response transformations

Lowpass prototypes are transformed to the requested response:

- **Highpass** swaps series and shunt elements: a series inductor becomes a series capacitor, a shunt capacitor becomes a shunt inductor, and an elliptic series trap swaps its inductance and capacitance.
- **Bandpass** replaces each prototype reactance with a resonator at the geometric band center, and splits an elliptic series trap into two parallel LC traps in series around the band center.

## Rejection target

**Stopband (MHz)** and **Rejection (dB)** set the rejection you need outside the passband. The panel reports the **Minimum order** for the current family that reaches it. The hint and the response use the same ladder, so the number matches the plot. The stopband frequency must be above the cutoff for **Lowpass**, below the cutoff for **Highpass**, and outside the band for **Bandpass**; an invalid stopband shows an amber reason and omits the rejection row.

## Response and metrics

The plot draws **S21** (insertion loss) and **S11** (return loss) from DC to three times the cutoff for lowpass and highpass, and from DC to twice the upper band edge for bandpass. The metrics table reports:

| Row | Meaning |
|-----|---------|
| Realized order | The order that was built |
| Insertion loss at cutoff / band edge | Attenuation at the cutoff (lowpass, highpass) or band edge (bandpass) |
| DC loss | Lowpass only: measured attenuation at DC (0 dB except even-order Chebyshev, which sits at its passband ripple) |
| Passband ripple | Requested Chebyshev or elliptic equiripple amplitude; 0 for Butterworth and Bessel |
| Passband variation | Measured peak-to-peak of S21 over the passband |
| Worst return loss | The smallest return loss in the passband |
| Rejection at stopband | Attenuation at **Stopband (MHz)** |
| Group delay at DC / cutoff / center | Delay at DC for lowpass, at the cutoff for highpass, or at the geometric center for bandpass |

A highpass or bandpass ladder blocks DC, so it has infinite DC attenuation. An invalid input (a cutoff of zero, an inverted bandpass band, an order outside 1 to 10, a ripple outside its range, or an elliptic stopband attenuation not above the ripple) shows its reason instead of a design.

## Export to the project library

Enter the **Part number**, **Manufacturer**, and **Description**, then press **Export to Project Library**. The panel writes two files beside the project:

- `rf-sim-libraries/filters/<manufacturer>/<part>.s2p` — a Touchstone v1.0 two-port file with S11, S21, S12, and S22. Lowpass and highpass grids are dense and linear through the passband and transition, then log-spaced out to 20 GHz. Bandpass grids are dense through the passband and transitions with log-spaced stopbands out to 20 GHz, so a placed filter reads its real stopband across the simulator band instead of a clamped edge value.
- `rf-sim-libraries/filters/<manufacturer>/<part>.json` — a **filter** library entry with `filter_type: LPF`, `HPF`, or `BPF`, the cutoff (both cutoffs for bandpass), and the S2P as its data file.

The library is rescanned after a successful export, so the part appears in the Component Library at once and can be placed like any other part. An existing part with the same name is never overwritten; change the part number instead.

The panel's inputs are view state: they do not enter the project file, do not mark the project dirty, and are not undo records. The exported files are ordinary project-library files.
