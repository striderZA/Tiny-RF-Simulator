# Frequency Planner

The Frequency Planner checks a mixing plan before you draw the chain. It reports the wanted IF,
the image, the half-IF response, and every `m·LO ± n·RF` product up to an order limit, so you can
see whether an LO/IF choice puts a spur inside the IF passband. It opens in the
[Utility Space](utility-views.md) from **View > Frequency Planner**.

The planner is a calculator. It does not change the circuit or any simulation engine. Its inputs
— the plan, the second conversion, the candidate-search sweep, and the phase-noise mask and
blockers — are saved with the project as an optional `frequency_plan` section and take part in
undo. The live mixer's **Spur mode** and the
[RF Budget](rf-budget.md#mixer-spurs-and-leakage) mixer spur report reuse the same product and
response calculations, so the planner's `m·LO ± n·RF` conventions match the modeled circuit.

## Inputs

| Field | Meaning |
| --- | --- |
| **RF start / RF stop (MHz)** | The receive band. **Side** chooses which side of the LO the wanted conversion uses; the band must be consistent with that choice (low-side needs part of the band above the LO, high-side below). The band may also extend across the LO so image frequencies are included in the sweep. |
| **LO (MHz)** | The local-oscillator frequency. |
| **Side** | **Low-side** puts the LO below the wanted RF (`IF = RF − LO`); **High-side** puts it above (`IF = LO − RF`). |
| **IF centre (MHz)** | The wanted IF frequency. The image is mirrored about the LO at the same offset. |
| **IF bandwidth (MHz)** | The IF passband, centred on the IF centre. A product is in band when it lands inside it. |
| **Order limit** | The highest product order `m + n` to report, from 1 to 15. |

**Two conversions** reveals a second conversion. Its RF input is the first conversion's IF, so
it needs only the second LO, its side, and the IF centre/bandwidth. The table then lists the
paths that reach the final IF.

## Products

For a product with `m` LO multiples and `n` RF multiples, the response frequencies solve

```
|m·LO − n·RF| = IF      and      m·LO + n·RF = IF
```

and the order is `m + n`. The wanted conversion is the `1×1` difference product on the chosen
side. The image is the other `1×1` root, mirrored about the LO. The half-IF response is the
`1×2` product at `(LO ± IF) / 2`, of order 3. Everything else is reported as a spur.

The table lists every response in the sweep, with its kind, order, LO and RF multiples, RF
frequency, resulting IF, offset from the wanted IF, and whether the RF frequency is inside the
RF band. The image and half-IF are listed even when they fall outside the RF band, because those
are the frequencies the plan is being checked against; **RF in band** says whether a front-end
filter covering the RF band would pass them.

The status line says **No in-band spurious responses** when no non-wanted response lies inside
both the RF band and the IF passband. Otherwise it names the lowest-order spur, its RF frequency,
and how many spurious responses are in band.

## Candidate search

The **Candidate search** controls sweep LO and IF centre over the current RF band, side, IF
bandwidth, and order limit:

| Field | Meaning |
| --- | --- |
| **Sweep LO start / stop (MHz)** | The LO range visited in the sweep. |
| **Sweep LO step (MHz)** | The spacing between LO grid points. |
| **Sweep IF start / stop (MHz)** | The IF centre range visited in the sweep. |
| **Sweep IF step (MHz)** | The spacing between IF-centre grid points. |
| **Search budget** | The maximum number of grid points visited, from 1 to 10000 (default 500). |

**Search candidates** walks the grid and skips points that fail the plan validation (for example
an LO on the wrong side of the RF band). It ranks the surviving plans by fewest in-band spurs
first, then by the highest lowest-order in-band spur, then by the largest clear gap between the
image band and the RF band, then by smaller LO, smaller IF centre, and Low-side first. The results
table lists rank, LO, IF centre, in-band spur count, lowest spur order, and image distance;
**Use** applies a row to the first conversion. The sweep is bounded by its budget and stops
promptly when cancelled by its caller; a partial ranking reports the cancellation or the budget
cut.

## Charts and export

Two charts accompany the single-conversion table:

- **Spurious responses** plots each response's RF frequency against its order.
- **Products at the wanted RF** plots the mixing products at the wanted RF against their order,
  marking whether each product lands in the IF passband.

In two-conversion mode one **Chain responses** chart plots the original RF against the total
order, coloured by whether the path is the wanted conversion or spurious.

**Export CSV...** writes the table currently shown: the response table with its product rows, or
the chain table in two-conversion mode. The panel's visibility is remembered with the other
window toggles on Windows.

## Phase noise and reciprocal mixing

The bottom of the panel carries a **Phase noise and reciprocal mixing** section. It is an
analytic calculator: it reads the planner's **LO (MHz)** as the carrier and its **IF bandwidth
(MHz)** as the channel bandwidth, and its own inputs are saved with the planner inputs in the
project and undo state.

| Field | Meaning |
| --- | --- |
| **L(f) mask** | Offsets in Hz and single-sideband phase noise in dBc/Hz. The value between two points is a straight line on a dB-versus-log-offset plot, and the nearest endpoint holds outside the mask. **Add L(f) point** and **Remove** edit the table. |
| **Blockers** | Each blocker's offset from the wanted channel in Hz and its level in dBm. **Add blocker** adds a row. |
| **Integration low/high (Hz)** | The offset band integrated for RMS phase, jitter, and phase-noise-limited SNR. |
| **Spot offset (Hz)** | The offset whose spot L(f) is reported. |

The section reports the spot L(f), the integrated noise in dBc, the integrated phase in degrees
RMS, the integrated jitter in fs, ps, or ns, the phase-noise-limited SNR, and the reciprocal
mixing floor in the IF channel. With no blockers it reads **Reciprocal mixing: no blockers**
rather than a dBm value. The **Phase-noise mask** chart plots L(f) against offset on a
logarithmic offset axis.

The conventions are single-sideband. For a mask `L(f)` integrated over the band, the
double-sideband mean-square phase error is `σφ² = 2∫L(f)df`, the RMS jitter is
`σφ / (2π·f_LO)`, and the phase-noise-limited SNR is `-10·log10(σφ²)`. A blocker at offset `Δf`
contributes `P_block + L(Δf) + 10·log10(B_IF)` to the IF, and several blockers add in linear
power. Changing the planner's LO changes the jitter; changing its IF bandwidth changes the
reciprocal-mixing floor by `10·log10` of the bandwidth ratio.

The [RF Budget](rf-budget.md#lo-phase-noise-and-reciprocal-mixing) uses the same single-sideband
conventions for a mixer's stored LO phase-noise profile and analytic reciprocal-mixing floor.

