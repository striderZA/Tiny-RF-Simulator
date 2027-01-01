# Mismatch Analysis

The **Mismatch analysis** mode in [RF Budget](rf-budget.md) cascades complete 2-port S-parameter matrices with power waves. It reports the gain the chain delivers between its reference terminations, the gain available with a conjugate match, the mismatch loss, and the input/output return loss and VSWR, plus a noise figure from part noise-parameter tables when every stage supplies one.

It is a **separate analysis mode**: it reads the same budget stages and evaluated path, but it never writes into or reads from the power-budget series, the Network Analyzer sweep, or the live Spectrum. Switching to it leaves every power-budget number unchanged.

## Open the analysis

1. In **RF Budget**, choose **Analysis > S-parameter mismatch** in the toolbar. The default is **Power budget**.
2. Pick **Mismatch mode** and **Output**. The sweep grid is the selected requirements mode's evaluated output grid, the same frequencies the power-budget cascade uses.
3. **Source R (ohm)** and **Source X (ohm)** set the source impedance used for the noise figure (default 50 + j0 ohm). The gain, loss, return-loss, and VSWR metrics always use 50-ohm source and load terminations.

The stage table lists each stage on the path, the S-parameter source, whether reflection data and noise parameters are present, the file band, and how the stage was modeled. The point slider reads one frequency's metrics and flags; the plots show the same metrics over the sweep.

## Where the S-parameters come from

| Stage | Model in the mismatch cascade |
| --- | --- |
| Library stage with a 2-port `s_parameters` data file | The complete 2-port matrix from the linked Touchstone file, renormalized to 50 ohm by the shared Touchstone reader. Noise parameters come from the part JSON `noise_parameters` table when present. |
| Library stage without a usable 2-port file, any idealized stage, or a multiport stage | A matched gain-only 2-port built from the stage's evaluated gain. `S11`, `S12`, and `S22` are zero placeholders and every point is flagged **missing S11** and **missing S22**. |
| Mixer or any path that changes frequency plane | Refused with a reason: the 2-port cascade is same-frequency only. |

The same standalone loader in `mismatch_analysis` accepts a Touchstone file path directly or a component part JSON path. A part JSON resolves its first `data_files[]` entry with `type` `s_parameters` inside the part's folder (parent traversal and escapes are refused) and reads the optional `noise_parameters` table described in [Component Library](component-library.md#noise-parameters-in-definitions).

## Conventions

All matrices are 2-port scattering matrices in the system's 50-ohm reference impedance. Touchstone files whose declared reference is not 50 ohm are renormalized before analysis. Stages are cascaded in path order with the power-wave Redheffer star product, which includes every interstage multiple reflection and stays defined when a stage has zero transmission.

- **Transducer gain** `G_T` (dB): `10*log10(|S21_cascade|^2)` for a 50-ohm source and a 50-ohm load. This is the delivered load power over the available source power, including all interstage mismatch effects. Zero transmission reads `-inf`.
- **Available gain** `G_A` (dB): `|S21_cascade|^2 / (1 - |S22_cascade|^2)` for a 50-ohm source and a conjugate-matched output. It is unavailable (`N/A`) when `|S22_cascade| >= 1`.
- **Mismatch loss** (dB): `G_A - G_T = -10*log10(1 - |S22_cascade|^2)`, the loss between the available gain and the gain delivered into a 50-ohm load. It is `0 dB` when the output is matched.
- **Forward gain sum** (dB): the sum of each stage's own `10*log10(|S21_i|^2)`, the naive matched cascade gain.
- **Interstage mismatch** (dB): `G_T - forward gain sum`. Negative values are extra interstage mismatch loss; positive values are mismatch peaking. It is `N/A` when either term is not finite.
- **Input/output return loss** (dB): `-20*log10(|Gamma|)` with `Gamma_in = S11_cascade` (50-ohm load) and `Gamma_out = S22_cascade` (50-ohm source). `0` reflection reads `+inf`.
- **Input/output VSWR**: `(1 + |Gamma|) / (1 - |Gamma|)`. It reads `+inf` and flags the point **unstable** when `|Gamma| >= 1`; available gain is also unavailable when the output reflection reaches 1.
- **Interpolation and band edges**: each coefficient is interpolated linearly in its real and imaginary parts between Touchstone points and held at the nearest edge outside the file band, exactly like `SParameterData::interpolate()`. A point outside any stage's band is flagged **out of band**; its values are still shown so the user can see which way the edge value moves them.

Missing reflection coefficients are treated as an ideal 50-ohm match only so the gain numbers remain defined, and every affected point is flagged. They are never applied as if they were measured.

## Noise figure from noise parameters

A part definition may carry a top-level `noise_parameters` table:

```json
"noise_parameters": [
  {
    "frequency_Hz": 1000000000,
    "fmin_dB": 0.9,
    "gamma_opt_mag": 0.42,
    "gamma_opt_angle_deg": -55.0,
    "rn_ohm": 12.0
  }
]
```

`Fmin` is the minimum noise figure in dB, `Rn` is the equivalent noise resistance in ohms, and `Gamma_opt` is the optimum source reflection coefficient in the same 50-ohm reference plane as the part's S-parameters. Rows are sorted by frequency; linear interpolation is applied to `Fmin` (dB), `Rn`, and the real and imaginary parts of `Gamma_opt`, with edge values held outside the table band. Malformed rows are skipped with a warning on the analysis result, and a valid S-parameter file is still used.

For one stage at source reflection `Gamma_S`:

```
F(Gamma_S) = Fmin + (4*Rn/Z0) * |Gamma_S - Gamma_opt|^2
             / ((1 - |Gamma_S|^2) * |1 + Gamma_opt|^2)
```

where `Fmin` is linear (`10^(fmin_dB/10)`) and `Z0 = 50 ohm`. The cascade combines each stage's noise correlation matrix through the chain matrix of the preceding stages, so the reported cascade noise figure is the generalized Friis result with mismatch, evaluated at the configured source impedance. It is shown only when **every** stage on the path supplies noise parameters; otherwise the point is flagged **noise parameters missing** and reads `N/A`. A point outside a stage's noise table uses edge-held values and is flagged **noise out of band**. Zero transmission, a singular noise chain, or a source resistance of zero leaves the noise figure unavailable and flagged.

## Flags

| Flag | Meaning |
| --- | --- |
| **missing S11**, **missing S22** | At least one stage has no reflection/feedback data; zero placeholders were used. |
| **out of band** | At least one stage's S-parameter file does not cover the point; edge-held values were used. |
| **noise parameters missing** | At least one stage has no `noise_parameters` table. |
| **noise out of band** | At least one stage's noise table does not cover the point; edge-held values were used. |
| **noise unavailable** | Zero transmission, a singular noise chain, or a source resistance that is not positive. |
| **unstable** | `|S11|` or `|S22| >= 1`; VSWR is undefined and available gain is unavailable when `|S22| >= 1`. |
| **singular cascade** | A star-product denominator vanished; the point's metrics are unavailable. |

## Related views

The [S-Parameter Viewer](s-parameter-viewer.md) shows the linked files' individual S-parameters as overlays. The [Network Analyzer](network-analyzer.md) still measures the live circuit's power-spectrum gain and noise figure; its numbers are not changed by this analysis mode.
