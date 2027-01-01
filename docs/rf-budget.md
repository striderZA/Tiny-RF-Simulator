# RF Budget

The RF Budget predicts what a receiver chain will do before you wire it. Open it from **View > RF Budget**. The View item toggles the dockable panel, its visibility persists between runs, and the panel opens in the [Utility Space](utility-views.md) group beside the main window.

You describe the chain as a horizontal signal flow — the budget input on the left, one compact block per stage (Amplifier, Attenuator, IdealFilter, Coax Cable, Equalizer, Splitter, SPDT Switch, SPDT Switch (2:1), SP3T Switch (1:3), SP3T Switch (3:1), SP4T Switch (1:4), SP4T Switch (4:1), Digital Step Attenuator, Mixer, ADC, or Antenna), the outputs on the right — give one or more [requirement modes](receiver-requirements.md) a budget record, and the budget predicts each mode's gain, noise figure, output power, IIP3, SNR, and out-of-band suppression at every output, with a verdict per output. It also reports the receiver figures of merit — MDS, noise floor, SFDR, DR2, DR3, output IP3, and output P1dB — on the same grid, plus the EIRP of a chain ending in an antenna.

A budget **Pass** is a prediction, not a verification: the budget evaluates the component models without touching the live circuit. Confirm on the real circuit with the [Network Analyzer](network-analyzer.md) or a [power](power-meter.md) reading.

## Build the signal chain

The **Signal chain** strip lists a **Budget input** block, one block per stage in table order, and an **Outputs** block. Adjacent blocks are not necessarily connected: each input's feed combo names its actual source and output port, and each named output selects its own stage and port. When the dock is narrower than the strip, it scrolls horizontally.

- **Add Stage** appends a block, named `Stage 1`, `Stage 2`, and so on. The first stage is fed from the **Budget input** automatically.
- Each block's **Type** list offers **Amplifier, Attenuator, IdealFilter, Coax Cable, Equalizer, Splitter, SPDT Switch, SPDT Switch (2:1), SP3T Switch (1:3), SP3T Switch (3:1), SP4T Switch (1:4), SP4T Switch (4:1), Digital Step Attenuator, Mixer, ADC, Antenna**.
- A type change that discards a part, parameters, mode overrides, input feeds, downstream feeds, or named outputs lists the losses and asks for confirmation. **Cancel** leaves the budget unchanged. Feeds and outputs on ports that still exist are kept.
- **Source** picks **Idealized** or **Library**. An idealized stage edits its numbers through the **Params...** editor — each field starts at its default and an **Override** button sets it. A library stage instead picks a part from the [Component Library](component-library.md).
- Library stages match type and part number (case-insensitive for the part number) and use the highest-precedence library source. A Global copy cannot override a Project copy. If multiple definitions tie at the highest precedence, the budget is **Incomplete** and lists the conflicting JSON files. Remove the extra definitions or give them distinct part numbers, then refresh the Component Library. Existing projects need no changes.
- Ideal digital step attenuator stages use nominal loss for gain and noise figure and the configured effective OIP3 for intercept and compression headroom when nonlinearity is enabled. Measured per-code DSA library parts are refused in the budget because it does not bind a saved asset revision. Measure those parts in the live circuit instead.
- Each input port has its own feed combo right in the block: **Unfed** (drawn as a warning, since an unfed stage never reaches the cascade), the **Budget input**, or another stage's output. A splitter feeds all of its outputs; a switch follows its active throw.
- **Splitter 1:4** routes the budget to all four outputs, with 6.02 dB ideal loss per output.
- **Rename...** and **Remove** act on the block. **Remove** asks first, and removing a stage unfeds whatever it drove.
- A block's plane label reads **RF** before the first mixer, then **IF1**, **IF2**, and so on; a mixer block shows **RF -> IF1** and a one-line summary of its LO, sideband, IRR, and IIP3.
- An **ADC** stage is flat: gain 0 dB and its own internal noise figure at every frequency — the configured noise spectral density plus the quantization noise (from **Full Scale** and **Resolution**/**ENOB**) plus the aperture-jitter noise at that frequency (from **Full Scale** and **Aperture Jitter**). Its SNR limit `6.02·ENOB + 1.76 dB` applies to a full-scale tone, so a smaller signal degrades further. Nyquist aliasing is not modelled: the stage keeps the plane's frequencies, and the live ADC component's aliased, decimated output can differ from the prediction.
- An **Antenna** stage defaults to **TX**. Choose **RX** when its source is generator EIRP; the RX role applies no path loss, an explicit dB loss, or free-space loss per frequency. If a non-generator input is linked, switch to **RX** only after disconnecting it. Its **Level** is received circuit-side power, not EIRP. **Reference Distance** affects only the TX boresight-density display; it is not propagation distance.

The budget needs one stage fed from the budget input, every stage reachable from it, and no loops. Up to 32 stages fit.

## Add outputs

The **Outputs** block on the right names where the cascade ends: **Add Output** appends `OUT1`, `OUT2`, and so on, each picking a stage and one of its ports. Every reached output gets its own cascade and verdict. Up to 8 outputs fit, and each output port can feed at most one thing.

A budget might be wired like this — one chain from the budget input, a splitter feeding both a stage and a second output, and a cascade at every reached output:

```mermaid
flowchart LR
    IN[Budget input] --> S1["Stage 1: Amplifier"]
    S1 --> S2["Stage 2: Splitter"]
    S2 --> S3["Stage 3: Filter"]
    S3 --> OUT1[Output OUT1]
    S2 --> OUT2[Output OUT2]
```

**Points** (2 to 401, default 201) sets the shared frequency grid, which runs over the selected mode's band.

## Cross a mixer

A **Mixer** stage converts the chain from one frequency plane to the next. Its **Params...** editor offers the engine settings — **LO Frequency**, **Conversion Gain**, **Noise Figure** — and three budget-only settings:

- **Input IP3** is the mixer's input-referred intercept; the cascade uses it as the output intercept plus the conversion gain. Leaving it unset makes the mixer linear.
- **Image rejection** (dB) is additional rejection inside the mixer. Use 0 dB if the mixer has no independent rejection. If you previously used this setting to approximate a preselector already in a single-conversion budget, remove that correction so the filter is not counted twice.
- **LO side (label only)** records the intended LO placement: **Low side** means the LO is below the wanted input; **High side** means it is above. The budget does not enforce this label, even when a sweep crosses the LO. Changing it does not change the wanted IF, image frequency, image noise, or intrinsic image rejection. It does not select or suppress any circuit mixer product.

A library mixer takes LO, conversion gain, and NF from the part, but still accepts the three settings above in its **Params...** editor and in mode overrides.

The cascade maps each stage's input frequencies through the mixer: the IF stages are evaluated at `|f - LO|`, not at the RF grid. A second mixer maps the first IF to the second, so a two-conversion chain reports **RF -> IF1 -> IF2** with the cumulative gain and noise figure of the whole path.

For a single-conversion output, the budget evaluates the selected pre-mixer stages at the image frequency `|2·LO − f|`. It starts with 290 K thermal noise and includes both transmitted and stage-added noise. A noiseless ideal stopband can remove the image contribution entirely; a lossy passive filter still emits thermal noise. The result is referred to the budget input through the wanted pre-mixer gain and scaled once by `10^(-IRR/10)`. This budget-only setting does not change the circuit mixer or its configured NF.

An image outside the requirements band is evaluated if the component data covers it. Missing data, coincident wanted/image frequencies, and DC wanted or image frequencies make cumulative NF unavailable at that point without changing the wanted gain. The model assumes distinct continuous-frequency contributions; it does not predict circuit grid clipping or bin redistribution. Multiple conversions and paths with an ADC before the mixer retain the previous approximation (`NF before the mixer − IRR` for the image term); ADC aliasing is not modeled.

For a first-stage mixer with two equal 290 K images on a uniform grid, no image rejection, and configured factor `F`, the budget's input-referred factor is `F + 1`. It matches the circuit's single-signal kT calculation only under those same assumptions, with each image depositing one full product on the IF grid. For `NF = 0 dB` it reads 3.01 dB; for `NF = 6 dB` it reads about 6.97 dB. Image rejection changes the image term, not the configured mixer NF. See [Network Analyzer](network-analyzer.md#mixer-noise-and-frequency-conversion) for the circuit convention and measurement limits.

The **Image noise (dB)** column shows that contribution for a mixer, and **At one frequency** names the mixer's LO, sideband, input and image frequencies, IRR, and image-noise contribution at the selected point. Out-of-band suppression points stay on the RF band; the cascade evaluates them through the same plane mapping.

A chain with no mixer keeps one RF plane and evaluates exactly as before.

## Budget a mode

The **Mode overrides** section lists every requirement mode, marking budgeted ones `(budgeted)`.

From a mode to its predicted verdicts:

```mermaid
flowchart LR
    MODE[Requirement mode] -- "Budget this mode" --> REC[Budget record]
    REC --> OV["Mode overrides<br/>(optional, this mode only)"]
    OV --> CAS["Cascade per output:<br/>gain, noise figure, output power, IIP3, SNR, out-of-band suppression"]
    CAS --> VERD[Verdict per output]
```

- **Budget this mode** gives the selected mode a budget record, so it is predicted even with no overrides. Without a record the mode is not predicted at all.
- **Clear budget record** removes the record — after you remove that mode's overrides first.
- The overrides table pins one setting of one stage for this mode only, for example a switch's active throw. Each override starts from the stage's current value and can be edited or removed in its row. Drag a column boundary to reveal a longer name; in a narrow dock, scroll the table horizontally to reach the value and **Remove** controls.

## Read the cascade

The **Cascade** section evaluates the selected mode:

**Override mode** selects which record and overrides you edit; **Cascade mode** independently selects the prediction shown below. Selecting a mode in Receiver Requirements moves both selectors to that mode.

When Cascade mode changes, the view keeps the selected output by name and selects the nearest available frequency on the new grid. If the output is unavailable, it shows the first reached output and says so; if the previous frequency or a valid new point is unavailable, it reports the fallback. Selecting another point clears the frequency fallback notice. A mode with no reached output reports that the previous context is unavailable.

- Under the selectors, one line names the mode's **Input level** and **SNR bandwidth**, the values output power and SNR are predicted from. Without an input level the line reads amber, and output power and SNR are not predicted.
- The **verdict strip** shows one pill per metric — **Overall, Gain, NF, Output power, IIP3, SNR, OOB** — for the selected output. Hover a header for its full name: NF is noise figure, OOB is out-of-band suppression. When the dock is narrower than the strip, it scrolls horizontally instead of clipping, so the SNR and OOB pills stay reachable.
- A warning names each switch on the selected path with another wired input. The budget excludes noise from those unselected branches, regardless of the isolation setting. This does not change the predicted verdict. Compare against the full switched circuit's noise figure when the difference could consume your NF margin. The warning is also included in HTML and CSV design reports.
- A library stage whose active S-parameter file does not cover the sweep also warns, naming the stage, the file band, and the sweep band; out-of-band points have no gain or noise-figure value. The stage block shows the selected part's S-parameter band below the part picker, with the origin and header metadata in its hover tooltip. These warnings are included in the HTML and CSV design reports.
- **Overall** fails if any enabled metric fails, passes only if every enabled metric passes, and is otherwise **Incomplete**. Unlike the measured Overall on [Receiver Requirements](receiver-requirements.md), it counts SNR and out-of-band suppression.
- Under the strip, each failed limit gets one red line: the limit (min or max with its unit), the output's worst value and the frequency where it sits, and the first stage whose cumulative value breaks the limit at that frequency. An out-of-band point names its own frequency and the suppression at that stage. **Show point detail** opens the sampled point for the selected mode and output and marks the first-crossing stage. The first cumulative crossing is not necessarily the root cause of the full shortfall. If no matching sample exists, the button is disabled; if the stage is unavailable, the detail says so. An out-of-band point uses the nearest sample within 1 Hz.
- **Worst case over the band** tabulates each stage's plane, gain and noise figure, mixer image-noise contribution, cumulative gain/noise figure, level, P1dB headroom, TX-antenna EIRP, and figures of merit as in-band minimum to maximum. RX antenna levels remain ordinary circuit-side received power in the level column and do not produce EIRP. The table sits below failure lines; long stage lists scroll internally. Below it, **Gain ripple over the band** reports the cumulative gain peak-to-peak.
- The **Sweep** plots total gain and total noise figure across the band with the mode's requirement limits drawn as reference lines. Frequencies use engineering units. The plots stack in a narrow dock and share a row when there is enough width for both; scroll the panel to reach the lower plot and point detail.
- **At one frequency** reports each stage's plane, gain, noise figure, image-noise contribution, OIP3, cumulative Friis and IIP3, level, noise-figure share, headroom, TX-antenna EIRP, and figures of merit. Scroll the panel down to reach the table without closing **Plot by stage**; scroll the table horizontally for the remaining columns. RX antenna output appears as received level only. Below the table, each mixer names its LO, sideband, image frequency, IRR, and image-noise contribution.
- Inside **At one frequency**, **Plot by stage** charts the selected metric at the same frequency. Its stage labels follow the selected output's active path, including switches and branches; scroll horizontally to read longer paths. The metric picker distinguishes individual-stage figures from cumulative figures and labels IP3's reference. The plot names the corresponding point-table column, or says when no dedicated column exists (SNR, DR2, and cumulative output-referred OIP3). P1dB headroom is individual to each stage. Missing and infinite values leave gaps. SNR uses the mode's input level and SNR bandwidth; without either it is unavailable.

A stage or metric that cannot be evaluated shows its reason instead of a number — for example a chain with no nonlinear stage reports that IIP3 cannot be measured and reads **Incomplete**.

Output power and SNR are predicted from the mode's **Input level**: output power is input level plus cumulative gain, and SNR is input level minus thermal noise in the **SNR bandwidth** minus the cumulative noise figure. A mode without an input level reads **Incomplete** for both. Input P1dB is predicted as the output's P1dB out minus its cumulative gain; a path with no nonlinear stage has no predicted P1dB and reads **Incomplete**. Out-of-band suppression is judged at each of the mode's configured points on the budget's grid.

## Figures of merit

The budget derives these per output from the same cumulative gain, noise figure, and intercepts it already uses:

- **Noise floor and MDS** are the input-referred thermal noise integrated over the mode's **SNR bandwidth** B: `−174 dBm/Hz + 10·log10(B) + NF`. MDS is that floor at a 0 dB detection threshold; a required SNR would add to it. Without an SNR limit there is no B, so both read `-` with the reason.
- **IIP2** is input-referred and cascades as `1/√IIP2 = Σ √(G_through/OIP2)`, where `G_through` is the power gain through each nonlinear stage. A single stage reads its output OIP2 less its gain.
- **SFDR and DR3** are `⅔(IIP3 − MDS)`; **DR2** is `½(IIP2 − MDS)`. A chain with no nonlinear stage reports `-` with the reason instead of a number.
- **Output IP3** is the input-referred IIP3 plus the cumulative gain. **Output P1dB** is the engine's inverse-compression law at 1 dB applied to that output intercept.
- **EIRP** appears only at a TX **Antenna** stage: its output level is isotropic-equivalent radiated power. It is unavailable without an input level. An RX antenna's level is received circuit-side power and does not populate EIRP; downstream gain never radiates.

The figures are available in the agent `budget_cascade` series and as a per-output minimum/maximum summary under `figures` in `budget_get`. That summary also carries `gain_ripple_db`, the flatness described above.
