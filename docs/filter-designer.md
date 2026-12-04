# Filter Designer

**View > Filter Designer** opens a Utility Space panel that synthesizes a lowpass LC ladder from a standard prototype and exports it as a project-library part.

Use it before you place a filter in the chain: choose the approximation, order, and cutoff, read the response and its metrics, then export the design as an S2P file the Component Library can load.

## Design inputs

- **Family** — **Butterworth** (maximally flat magnitude), **Chebyshev** (equiripple passband), or **Bessel** (maximally flat group delay).
- **Order** — 1 to 10. The panel builds a shunt-first ladder (shunt capacitor, series inductor, and so on).
- **Cutoff (MHz)** — the −3 dB frequency for Butterworth and Bessel. For Chebyshev it is the passband ripple-band edge, where the response sits at the requested ripple.
- **Passband ripple (dB)** — Chebyshev only, 0.01 to 3 dB.

Chebyshev supports odd orders only. A lowpass ladder passes DC at unity, while an even-order equiripple Chebyshev passband must be below unity at DC, so an even request builds a supported odd order (the next one up, or the one below at the 10 limit) and the panel says which order it used. Butterworth and Bessel build every order from 1 to 10.

## Rejection target

**Stopband (MHz)** and **Rejection (dB)** set the rejection you need above the cutoff. The panel reports the **Minimum order** for the current family that reaches it. The hint and the response use the same ladder, so the number matches the plot.

## Response and metrics

The plot draws **S21** (insertion loss) and **S11** (return loss) from DC to three times the cutoff. The metrics table reports:

| Row | Meaning |
|-----|---------|
| Realized order | The order actually built (differs from the request only for even-order Chebyshev) |
| Insertion loss at cutoff | Attenuation at the cutoff frequency |
| DC loss | Attenuation at DC |
| Passband ripple | Chebyshev's equiripple amplitude; 0 for Butterworth and Bessel |
| Passband variation | Measured peak-to-peak of S21 from DC to the cutoff |
| Worst return loss | The smallest return loss in the passband |
| Rejection at stopband | Attenuation at **Stopband (MHz)** |
| Group delay at DC | Delay at DC from the ladder's phase |

An invalid input (a cutoff of zero, an order outside 1 to 10, or a ripple outside its range) shows its reason instead of a design. A stopband at or below the cutoff shows an amber reason and omits the rejection row.

## Export to the project library

Enter the **Part number**, **Manufacturer**, and **Description**, then press **Export to Project Library**. The panel writes two files beside the project:

- `rf-sim-libraries/filters/<manufacturer>/<part>.s2p` — a Touchstone v1.0 two-port file with S11, S21, S12, and S22. It is dense and linear through the passband and transition, then log-spaced out to 20 GHz, so a placed filter reads its real stopband across the simulator band instead of a clamped edge value.
- `rf-sim-libraries/filters/<manufacturer>/<part>.json` — a **filter** library entry with `filter_type: LPF`, the cutoff, and the S2P as its data file.

The library is rescanned after a successful export, so the part appears in the Component Library at once and can be placed like any other part. An existing part with the same name is never overwritten; change the part number instead.

The panel's inputs are view state: they do not enter the project file, do not mark the project dirty, and are not undo records. The exported files are ordinary project-library files.
