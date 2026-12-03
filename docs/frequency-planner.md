# Frequency Planner

The Frequency Planner checks a mixing plan before you draw the chain. It reports the wanted IF,
the image, the half-IF response, and every `m·LO ± n·RF` product up to an order limit, so you can
see whether an LO/IF choice puts a spur inside the IF passband. It opens in the
[Utility Space](utility-views.md) from **View > Frequency Planner**.

The planner is a calculator. It does not change the circuit, the project, or any simulation
engine, and its inputs are not saved in the project.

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
