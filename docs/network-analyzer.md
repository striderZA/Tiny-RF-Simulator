# Network Analyzer

The Network Analyzer measures the gain and noise figure of the chain between two points you pick. Open it from **View > Network Analyzer**. The panel is a dockable window; the View item toggles it, and its visibility persists between runs.

The analyzer does not read the live signal. It builds an isolated copy of the chain between your two points and drives it with its own stimulus, so the generator's configured tones do not affect the reading, and measuring never disturbs the live circuit.

## Set the measurement points

Two lists pick the points. Each lists the output pins of every node in the graph, as `<node label> OUT1`, `OUT2`, and so on.

- **Point A (Reference)** is the exact output feeding the path to Point B, where the analyzer injects its stimulus. The component at A and everything upstream of it is *not* part of the measurement — the stimulus replaces that output. Selecting an unconnected output gives no data, even if another output of the same component reaches Point B.
- **Point B (Measured)** is the output port read as the response. For a multi-output block, pick the exact port.

A and B must sit on two different components in a forward chain. A and B on the same component, or no path from A to B, gives no data. Leaving either point on `(none)` empties the plot and the averages read **no data**.

## Set the sweep

| Control | Range | Default |
| --- | --- | --- |
| **Start Freq (Hz)** | 0 – 20 GHz | 1 GHz |
| **Stop Freq (Hz)** | 0 – 20 GHz | 6 GHz |
| **Points** | 2 – 2001 | 201 |
| **Stimulus Power (dBm)** | −60 – +10 dBm | −30 dBm |

The sweep is linear from start to stop. Each sweep point is measured at the same stimulus power. The default −30 dBm is the small-signal choice: a nonlinear component reads a compressed gain at higher stimulus levels.

Sweep and point edits mark the project dirty and are one undo step, labelled **Set analyzer points** in the **Edit** menu. The points and sweep are saved with the project.

## Read the results

The plot **Gain / Noise Figure vs Frequency** shows two traces: **Gain (dB)** and **Noise Figure (dB)**. The axes reframe to the current data every frame. Below the plot, **Avg Gain** and **Avg NF** show the mean of the finite points over the sweep, or **no data** when no point produced a value.

A **Group delay** plot below the averages shows the derivative of the unwrapped response phase, `τ(f) = −(1/360)·dφ/df`, in seconds. A known delay line therefore reads its own delay across the sweep; a point with no measured tone has no group delay. In **Single Conversion**, the phase is the coherent selected-product response at Point B and `f` is the converted output frequency after the last mixer; a sample at a difference mixer's LO (the fold) has no group delay, and each side of a fold is differentiated only against samples on that side.

Gain at a point is the response tone at that frequency minus the stimulus power; a point more than 100 dB down is treated as no data. Noise figure is the output noise referred back to the input against thermal noise (kT at 290 K) through the measured gain.

## Noise figure mode

**Noise figure mode** sits with the sweep controls and picks how the analyzer turns output noise into a noise figure.

- **kT (290 K source)** is the default. The analyzer assumes a source at 290 K and reports `NF = 10·log10(P_noise,out / (G·kT))`.
- **Y-factor** switches the analyzer's source between a cold 290 K termination and a hot one. **Source ENR (dB)** sets the hot source's excess noise ratio, so its noise temperature is `290 K · (1 + 10^(ENR/10))`. The analyzer runs the isolated chain twice and reports `Y = P_hot / P_cold` and `NF = ENR − 10·log10(Y − 1)`. A source ENR of 0 dB or less has no hot state, so every point reads no data. With one input frequency per output point, kT and Y-factor agree. Multiple converted images can make them differ; neither mode identifies a mixer conversion path.

The Y-factor source is the analyzer's own synthetic stimulus, not the generator's output, because the analyzer replaces the source at Point A. Its ENR is the analyzer setting above. A generator's **Noise Temp (K)** in the Inspector sets the thermal floor the real generator emits into the live circuit (`k · T`) and is otherwise independent of the analyzer's source. The generator also shows its equivalent ENR over 290 K.

The noise figure mode and source ENR are saved with the project.

## Mixer noise and frequency conversion

The mixer **Conversion Gain** is the power gain `G` of each sum and difference path, not their combined power. Its configured **Noise Figure** defines `F = 10^(NF/10)` and adds flat output noise density `G·k·290 K·(F−1)`. The default −6 dB conversion gain and 0 dB NF describe an idealized block: it applies conversion loss without adding mixer noise, not a thermodynamic guarantee for a passive mixer. **Image rejection** (0 dB default) attenuates real image-side tones and noise bins by `10^(-IRR/10)`, using **LO side** to choose the wanted side of the LO; **Spur mode**, **Spur order limit**, and the two isolation settings add distortion-flagged tones described in [RF Budget](rf-budget.md#mixer-spurs-and-leakage).

Each retained, independent input image contributes converted noise. On a uniform grid, when two distinct input bins at temperatures `T1` and `T2` each deposit one full product into the IF bin, its output density is `G·k·(T1 + T2 + 290 K·(F−1))`; omit an image when it is absent or filtered out. On a nonuniform signed real grid, each deposited input density is weighted by its source-bin width divided by the destination-bin width, even for an exact-bin hit; a split deposit carries its corresponding fraction. The flat mixer-added term is not width-weighted. Grid coverage, deposition, and filter response affect the result.

An SSB noise figure refers the output noise to one wanted signal conversion path; noise from the other image can still contribute. A DSB signal reference counts usable wanted signal in both sidebands, with the corresponding two-path gain; it is not merely a different choice of which noise bands are heated. Published SSB and DSB figures depend on the manufacturer's signal, image, and measurement conventions.

For the uniform-grid example above with two equal 290 K images and a single wanted signal, the kT-referred factor is `F+1`. If both noise images are heated equally, the ideal Y-factor formula gives `(F+1)/2`, the same numerical factor as an equal-gain two-sideband reference under these assumptions. Heating both noise bands does not itself supply two wanted signals or make this analyzer track them. At configured 0 dB these factors are 3.01 dB and 0 dB respectively; at 6 dB they are about 6.97 dB and 3.96 dB. With one 290 K image both methods give the configured NF. These are model calculations at a controlled IF, not necessarily readings from this analyzer. Do not assume a published value can be entered unchanged without accounting for its conventions. Saved and library values are not automatically converted.

**Same Plane** (the default) uses the same frequency for stimulus and readback. It matches the first output tone within 1 Hz of that frequency; a finite reading through a mixer can come from another comb tone. Use **Single Conversion** for an RF-to-IF measurement instead. Mixer spur-mode products and LO/RF leakage tones are flagged `Tone::is_distortion`, so Single Conversion ignores them and still reads the wanted 1×1 conversion product; ordinary power and spectrum consumers count them.

### Measure one conversion

1. Set **Measurement mode** to **Single Conversion**. The path may contain one or more mixers in series, each crossed by every branch, with no complex-baseband conversion. Combiners and other multi-port passives are allowed when every connected input traces back to Point A; branches that rejoin are summed coherently at Point B. A branch that bypasses a mixer, an input fed from outside the circuit, a cycle, or a second live source gives no data.
2. Set **Conversion product** to **Difference (|RF - LO|)** or **Sum (RF + LO)**. The analyzer uses each mixer’s configured LO and applies the selected product at every mixer in series: each mixer reads the wanted tone on its input plane and passes the selected product to the next plane.
3. Set the sweep to the input RF band. The analyzer injects one tone per point and retains only its selected mixer product at each mixer for the downstream stages. It does not measure compression or intermodulation caused by other products in the IF chain.
   When branches carry copies of that same stimulus, the analyzer adds their selected output tones coherently, using phase as well as level.
   Harmonics and intermodulation are excluded from converted gain even when they land exactly at the wanted RF or IF. Compression of the wanted tone still applies.
4. Read the plot versus input RF and the **Conversion results** table for the input RF, converted output frequency after the last mixer, gain, and NF at each point. Hover **Unavailable** for the reason. A tone can have valid gain outside the sampled noise grid. Converted group delay is measured from the coherent response phase against the converted frequency.

Converted kT-referred NF uses a 290 K synthetic source on Point A's frequency grid and reads the IF noise sample against the selected path gain. It includes modeled image noise at every mixer and needs in-band samples at the final IF and every contributing image frequency on each plane along the chain; it does not interpolate across missing samples. If the sweep does not align with those samples, NF is unavailable even when gain is valid. Converted Y-factor NF is unavailable because the broadband hot source also heats the mixer image. Keep **Noise figure mode** at **kT (290 K source)** for a conversion NF reading.

The mode and product are saved with the graph. Each mixer maps the wanted tone to the next frequency plane, so stages after a mixer are evaluated at the converted frequency, matching the [RF Budget](rf-budget.md#cross-a-mixer) plane convention while the budget prediction stays separate.

## No data

Points with no data are absent from the traces and skipped by the averages. In **Single Conversion**, the result table distinguishes missing gain from missing NF. No data happens when:

- there is no forward path from A to B, or the topology is unsupported — for example a cycle, a second live source feeding the chain, or (in Single Conversion) a branch that bypasses a mixer or mixers on parallel branches;
- an input pin carries two links;
- no tone arrives at B at that frequency, or it is more than 100 dB below the stimulus;
- the point is outside a Touchstone file's frequency band. The Amplifier, Attenuator, Equalizer, and Ideal Filter hold the edge value outside the band — that held value still sets the live signal — and the Splitter's S-parameter mode marks its outputs the same way — but the analyzer reads such points as no data. The inspector shows each file's band.

The panel has no general-purpose markers, hold, or single-shot controls; it recomputes live while it is visible. A measured failure selected in Receiver Requirements can show its frequency on the gain/noise-figure plot. The selection is cleared when the circuit is replaced or you switch graphs. Output power, IIP3, SNR, and out-of-band points are not plotted there.

## Receiver requirements use this sweep

The [Receiver Requirements](receiver-requirements.md) panel reuses the Network Analyzer's points and sweep. Each requirement mode is judged only when this sweep covers the mode's whole band with at least one in-band point and no in-band no-data gaps — otherwise the mode reads **Incomplete**. If a mode reads Incomplete, widen the analyzer's start and stop frequencies.

Measured requirements need **Same Plane**. The conversion sweep does not feed the measured verdict; the budget prediction stays available. Measured SNR uses the mode's SNR bandwidth on the same A/B sweep, measured out-of-band points extend the same A/B path to each point at the analyzer's stimulus power without changing the plotted sweep, and measured input P1dB sweeps the stimulus power on that same A/B path at each sweep frequency (it is not plotted on the analyzer's frequency plots; Receiver Requirements plots its gain-vs-input-power curve).
