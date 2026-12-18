---
type: Domain reference
title: RF Components — DSP Engines, Channelizers, and Instruments
description: Reference for the RF simulator's graph-attached component engines, ADC/PFB signal path, port/noise behavior, spectrum analysis, and network-analyzer measurements.
tags: [rf-components, dsp-engine, adc, pfb, signal-chain, instruments]
sources:
  - id: openwiki-source-1ca8709b7fe126ed6c1c336c
    resource: repo://adc/AGENTS.md
  - id: openwiki-source-e0fd99a5ab1663ac9509bb7f
    resource: repo://adc/include/adc_engine.h
  - id: openwiki-source-3b7269741963097c808f1c17
    resource: repo://amplifier/src/amplifier_engine.cpp
  - id: openwiki-source-566e993351b4fc9de152907f
    resource: repo://app/AGENTS.md
  - id: openwiki-source-bc033392c5f8ce0dd75226a2
    resource: repo://app/src/circuit_runtime.cpp
  - id: openwiki-source-dd0234525c20fcc7f7d85a35
    resource: repo://app/src/component_library.cpp
  - id: openwiki-source-12d90ca6eb6eefd9b169f36a
    resource: repo://app/src/component_type_registry.cpp
  - id: openwiki-source-4913e16466a3d5781b608721
    resource: repo://app/src/inspector_panel.cpp
  - id: openwiki-source-8d4941df53ba82a77f01e014
    resource: repo://app/src/output_snr.cpp
  - id: openwiki-source-baedf8f3f47fa931244e3545
    resource: repo://app/src/project_serializer.cpp
  - id: openwiki-source-08c1f1d06fd7f97af3fd1d4b
    resource: repo://attenuator/include/attenuator_engine.h
  - id: openwiki-source-a03296b080a6c815ee427e8b
    resource: repo://coax/include/coax_cable_engine.h
  - id: openwiki-source-6e88c62d1cda3b5f0227e31f
    resource: repo://combiner/include/combiner_engine.h
  - id: openwiki-source-7b823169e7d9d2e1c569101e
    resource: repo://combiner/src/combiner_bin_noise.h
  - id: openwiki-source-e83e99f47c11c31e339b7c5d
    resource: repo://common/component_engine_base.h
  - id: openwiki-source-d7839e83f1db8019b777d76e
    resource: repo://common/graph_link_policy.h
  - id: openwiki-source-c6d983453df6753f7e0bf928
    resource: repo://common/nonlinear_model.h
  - id: openwiki-source-06fabb405d59fd0718569cdc
    resource: repo://common/spectrum.h
  - id: openwiki-source-96e834ec392460eeb8420f37
    resource: repo://core/include/utils.h
  - id: openwiki-source-5b93bae6a9f587bf84e00f46
    resource: repo://equalizer/include/equalizer_engine.h
  - id: openwiki-source-15ca33de130b29fa444fea9f
    resource: repo://ideal_filter/include/ideal_filter_engine.h
  - id: openwiki-source-5ee0da670319981d7296cd44
    resource: repo://mixer/include/mixer_engine.h
  - id: openwiki-source-5565fa9652878818852a9c63
    resource: repo://mixer/src/mixer_engine.cpp
  - id: openwiki-source-b28cfd6787af0436a1efadec
    resource: repo://network_analyzer/src/measurement_chain_runner.cpp
  - id: openwiki-source-9a250414ad94d8c41379ca9b
    resource: repo://network_analyzer/src/network_analyzer_engine.cpp
  - id: openwiki-source-f801eaa7f3072123a21d8838
    resource: repo://pfb_channelizer/AGENTS.md
  - id: openwiki-source-605cee387bb8dd9c0595ad81
    resource: repo://pfb_channelizer/include/pfb_channelizer_engine.h
  - id: openwiki-source-da71d99de250f4d21ae4f02e
    resource: repo://pfb_channelizer/src/pfb_channelizer_engine.cpp
  - id: openwiki-source-909bb791ee540622e8e8fe57
    resource: repo://rf_switch_2to1/include/rf_switch_2to1_engine.h
  - id: openwiki-source-64c6f93d218530e040a0cfb5
    resource: repo://rf_switch_2to1/src/rf_switch_2to1_engine.cpp
  - id: openwiki-source-e71632abeee075d666c4535f
    resource: repo://rf_switch/src/rf_switch_engine_base.cpp
  - id: openwiki-source-123f11149508e1339bd8b89f
    resource: repo://rf_switch/src/rf_switch_engine.cpp
  - id: openwiki-source-84fbdbdffa4a2a9345d30e13
    resource: repo://spectrum_analyzer/include/spectrum_analyzer_engine.h
  - id: openwiki-source-780e7a4e845be6b88f4db38b
    resource: repo://spectrum_analyzer/src/spectrum_analyzer_engine.cpp
  - id: openwiki-source-e9e03e69fc798aa353d98b03
    resource: repo://spectrum_analyzer/src/spectrum_analyzer_widget.cpp
  - id: openwiki-source-c063649ec628c2c23017fa79
    resource: repo://splitter/include/splitter_engine.h
  - id: openwiki-source-ecb15a7eb4f3649a39cc8699
    resource: repo://splitter/src/splitter_dsp.h
  - id: openwiki-source-2394c03133ac41a39b442be4
    resource: repo://tests/test_circuit_runtime.cpp
  - id: openwiki-source-569a2ee434d4f95a6ce49c33
    resource: repo://tests/test_component_authoring.cpp
  - id: openwiki-source-a3ea98aec0fcd00783847b01
    resource: repo://tests/test_issue182_bounded_inputs.cpp
  - id: openwiki-source-b7db63ed89e897f943bf619a
    resource: repo://tests/test_issue70_pfb_reconnect.cpp
  - id: openwiki-source-a63c004bd18a88209a4fa853
    resource: repo://tests/test_node_hover_snr.cpp
  - id: openwiki-source-029597cc1988c81067bbf602
    resource: repo://tests/test_pfb_filter_design.cpp
  - id: openwiki-source-e8e73733267c7421abe36ed4
    resource: repo://tests/test_rf_switch_2to1.cpp
  - id: openwiki-source-09e6dca847dd12f249df12a2
    resource: repo://tests/test_rf_switch.cpp
  - id: openwiki-source-e2bb8f29e378f71c1aa407c0
    resource: repo://tests/test_spectrum_jitter.cpp
generated: { by: "omp", at: "2026-12-18T11:15:26.321Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T11:15:26.321Z
---

# RF Components — DSP Engines, Channelizers, and Instruments

RF signal chains are graphs of component engines. Graph-attached engines implement `IComponentEngine`, own a `SignalNode`, and normally derive from `ComponentEngineBase`. The base class owns engine/graph identity and a single-input dirty check keyed by input pointer and spectrum generation. Two-input engines must compare both pointers and generations themselves; otherwise an update on the second input can leave their output stale.

```mermaid
flowchart LR
    SRC["Signal source"] --> RF["RF processing engines"]
    RF --> TOPO["Splitter or RF switch"]
    TOPO --> ADC["RF ADC"]
    ADC --> PFB["PFB channelizer"]
    PFB --> PROBE["Graph probe"]
    PROBE --> SA["Spectrum Analyzer"]
    PROBE --> NA["Network Analyzer endpoints"]
```

*The Spectrum Analyzer observes probed live outputs; the Network Analyzer runs the selected chain on private clones.*

## Component dispatch and lifecycle

`ComponentTypeRegistry` describes graph-attached engine types, including generators, amplifiers, ADCs, PFBs, antennas, splitters, combiners, and RF switches in several port configurations. A descriptor supplies canonical and project-file keys, labels, a node kind, a factory, inspector metadata, S-parameter capability, and an `authorable` flag. That flag selects the subset shown in the New Component authoring form. Spectrum and Network Analyzers are separate instruments, not graph components.

Each engine serializes its own parameters through `serialize()` and `deserialize()`. The app persists graph topology separately, and `ProjectSerializer` reconstructs engine types through the shared type registry. Descriptor fields carry requiredness, numeric bounds, and enum values; `ComponentLibrary` validates definitions against them before instantiation. Library JSON uses canonical descriptor keys (for example `attenuation_dB` and `conversion_gain_dB`) rather than UI labels or legacy aliases.

Bounded numeric fields in the inspector and instrument panels use `utils::inputDouble()` and `utils::inputFrequency()`. They limit user edits rather than the values they show: an engine value outside the field's limits stays as it is, is flagged in amber with a tooltip naming the range, and is logged once. A user edit clamps into the limits. An edit that clamping would reverse is ignored, and an edit that leaves the value unchanged commits nothing.

## Signal sources and sampling

### Signal Generator (`signal_generator/`)

The signal generator has no input pin and emits a `Spectrum` with editable tones (`freq_Hz`, `power_dBm`, `phase_deg`) and sample rate. As a source without an RF input, its thermal floor is represented as added noise density. Tone and noise components remain separate in the common `Spectrum` representation.

### RF ADC (`adc/`)

`AdcEngine` is a one-input/one-output real-RF sampling and DDC boundary. It configures input sample rate, noise spectral density, decimation, and an NCO as a normalized fraction of the ADC input sample rate. Decimation snaps to `{1, 2, 4, 8}` (nearest, with ties downward); the NCO fraction is clamped to `[-0.5, 0.5]`; sample rate is clamped to at least 1 Hz. Output `fs_Hz` is input `Fs / decimation`, and its complex-baseband frequency grid spans `[-Fs/(2D), Fs/(2D))`. Optional quantization, clipping, jitter and spur parameters model ADC non-idealities.

Tone conversion aliases `f_in - f_NCO` modulo the input sample rate, drops tones outside the decimated complex passband, and coherently combines coincident images. Real-domain input tones are conjugate-expanded before conversion; already-complex input stays unexpanded. The ADC maps input noise onto the output grid and adds its configured NSD. The serialized legacy defaults are decimation 2 and NCO `+0.25 × Fs`; the ADC also accepts the older `fs_Hz` field when `sample_rate_Hz` is absent.

### PFB input constraint

The PFB channelizer is physically downstream of an RF ADC only. The runtime link policy rejects a direct RF-chain-to-PFB connection and accepts the ADC's output 0 to the PFB's input 0. This is enforced at connection time and when persisted links are restored, not by a cosmetic widget restriction.

## RF processing

### Amplifier (`amplifier/`)

`AmplifierEngine` applies `gain_dB` and `nf_dB`, optionally loads Touchstone data, and can enable the reusable nonlinear model with `oip2_dBm`, `oip3_dBm`, and `p1db_dBm`. Ideal mode uses flat gain; S-parameter mode applies complex S21 to tones and uses the configured `nf_dB` as the noise figure at every frequency. Nonlinear processing adds harmonic/intermodulation tones and compression, with compression distortion capped at half the fundamental power. Missing or invalid RF data falls back to the ordinary parameter model.

### Mixer (`mixer/`)

The one-input/one-output mixer uses `lo_freq_Hz`, `conversion_gain_dB`, and `nf_dB`. Its idealized model emits one tone per sideband at `abs(f - LO)` and `f + LO`, propagates complex-baseband/sample-rate metadata, and maps input noise to both sidebands at full conversion gain. Images beyond the output grid are dropped. For real input the absolute-value difference term makes positive and negative bins asymmetric; LO power and its real sideband split are not modelled. Copies that differ only by rounding are grouped coherently by the analyzer and power meter.

### Ideal Filter (`ideal_filter/`)

The filter selects `LPF`, `HPF`, `BPF`, or `BSF`, with `fc_low_Hz` and `fc_high_Hz`; optional S-parameter mode applies interpolated S21 instead of the ideal decision. Exact cutoff comparisons are test-defined: an edge tone passes for LPF and is rejected for HPF.

### Equalizer (`equalizer/`)

The ideal gain profile is `ref_gain_dB + min(0, slope_dB_per_decade * log10(f / ref_freq_Hz))`; positive slope flattens at the reference gain above the reference frequency. S-parameter mode applies complex S21 to tones and magnitude-squared S21 to noise.

### Attenuator (`attenuator/`)

The passive one-input/one-output attenuator applies `Pout = Pin - attenuation_dB`, with bounded manual loss or optional S21 data. Its thermal-noise equation is `noise_out = G * noise_in + kT * (1 - G)`, so a high-loss stage approaches the thermal floor rather than dropping to zero or producing negative noise.

### Coaxial cable (`coax/`)

`CoaxCableEngine` combines a cable preset, `length_m`, and connector loss. Its loss is frequency dependent, `(K1 * sqrt(f) + K2 * f) * length + connector_loss`, and phase models propagation delay. Length is bounded; frequencies above a preset's maximum are clamped with a warning. The preset table contains fully populated MT 340 data; other MilTech entries are explicitly uncalibrated.

## Multi-port and topology components

### Splitter and combiner

`SplitterEngine` is one input to two outputs. In manual mode each output applies a 3.0103 dB power split and adds passive thermal noise `kT * (1 - g)` with `g = 0.5`; a kT input reads a 3.01 dB noise figure. A loaded three-port S-parameter file supplies per-output gains. Outputs retain distinct port identity.

`CombinerEngine` is two inputs to one output. Manual mode appends each input's tones with 3.0103 dB loss per path. In both modes noise follows one passive rule per bin: each connected input contributes `g_i * noise_i`, `kT * max(0, 1 - g_0 - g_1)` is added as thermal noise, and each absent input adds `g_i * kT` as a 290 K termination. Manual mode uses `g = 0.5` per input; S-parameter mode uses `|S21|^2` and `|S31|^2`. In S-parameter mode a valid three-port Touchstone file maps input 0 through S21 and input 1 through S31. The combiner caches both input pointers and generations. A two-port file does not enter its three-port S-parameter path.

### RF switches (`rf_switch/`, `rf_switch_2to1/`)

Both orientations persist `active_throw`, `insertion_loss_dB`, and `isolation_dB`; component-library authoring uses `T1`/`T2` names, while engine/project serialization stores the integer throw index and deserialization accepts either form. Defaults are 0.5 dB insertion loss and 40 dB isolation; insertion loss is bounded to 0–60 dB and isolation to 0–120 dB. Both orientations share `RFSwitchEngineBase`, which also provides the optional S-parameter mode (`sparam_filepath`, directional Touchstone transfer that replaces only the selected-path insertion loss; the fixed isolation (`G_ISO`) still applies to unselected throws) and the P1dB and OIP3 nonlinear controls.

- `rf_switch/` is COM input to T1/T2 outputs. The selected throw uses insertion loss; the other output carries leakage at the isolation loss. The outputs have independent spectra and generations.
- `rf_switch_2to1/` is T1/T2 inputs to COM. It routes the selected input through insertion loss and the other through isolation. It concatenates tones, combines noise from both paths plus bounded passive thermal noise, and tracks both input generations.

### PFB Channelizer (`pfb_channelizer/`)

`PFBChannelizerEngine` accepts the ADC output and exposes two indexed outputs: output 0 is the active channel view, and output 1 is a reconstructed full-band spectrum. Its shared prototype design uses `M` channels, `K` taps per branch, and Kaiser `beta`. A positive input `fs_Hz` is adopted automatically; the `Fs_Hz` setter also supports standalone configurations without upstream sample-rate metadata.

PFB sampling defaults to critical sampling (`sampling_ratio = 1`) and persists a supported 2x oversampling ratio. Channel centers remain on the `Fs/M` grid; the displayed bandwidth is the prototype's −3 dB width times `Fs/M`. The ratio changes the channel output rate, `ratio * input Fs / M`, without changing channel geometry or noise. Legacy PFB state without `sampling_ratio` defaults to 1x.

For each channel, the engine takes the `|H|²`-weighted mean of the current input noise density over the channel's bins. Channel noise is that mean times the channel's effective noise bandwidth, `Fs/M` times the prototype's normalized noise bandwidth. A channel with fewer than two bins reads NaN (unavailable). The inspector reports active-channel noise in dBm and effective ENBW. PFB hover SNR compares the strongest finite active-channel tone against this integrated channel noise; it does not use analyzer RBW. Ordinary analyzer traces and analyzer SNR remain RBW-based.

The full-spectrum output reconstructs channel noise density by overlap averaging and divides each covering channel's tone response back out; duplicate input frequencies keep the stronger input tone. The channelizer clears both output spectra when its input becomes unusable.

## Analyzer and instrument roles

### Spectrum Analyzer (`spectrum_analyzer/`)

The Spectrum Analyzer consumes probed `Spectrum` objects and renders dBm traces. It separates per-bin noise power from tone impulses, applies RBW filtering to both, then VBW and trace mode. The RBW cache keys on spectrum pointer, generation, RBW, and bin width; jitter and VBW run per frame. Optional noise jitter affects only the noise floor, so deterministic tone peaks do not move between frames.

The widget exposes RBW and VBW over 1 kHz–100 MHz in kHz units so the 1 kHz floor is directly typeable. This display range is a widget-level constraint; engine setters stay unclamped for tests and API callers. The analyzer reports noise power integrated over its effective RBW; its sampled noise kernel is normalized per output bin, including sweep edges and RBWs below source-bin spacing, while the tone kernel stays peak-normalized. Trace modes are Clear/Write, Max Hold, Min Hold, and Video Average; hold/average histories are keyed by `Spectrum*` and pruned on every widget draw to the output spectra of the currently active nodes, and changing RBW, VBW, or Avg Count clears Max Hold, Min Hold, and Video Average history. Analyzer strongest-tone SNR uses its current RBW-filtered noise power and does not alter render caches or trace history.

### Network Analyzer (`network_analyzer/`)

The Network Analyzer is a singleton floating instrument, not an `IComponentEngine`, and it has no graph node. Point A and Point B are real output pins. It measures the forward chain returned by `findMeasurementChainPath()` on private scratch clones driven by a synthetic tone comb. Switched filter banks rejoining at supported 2:1, 3:1, or 4:1 RF switches are measured, while combiners and other multi-input components are refused. See [Measurement Chains](../domains/measurement-chains.md).

Gain and noise figure are derived from the response, and unavailable results are NaN. A signature over the path and sweep settings skips recomputation when inputs have not changed.

## Shared signal and noise invariants

`Spectrum` carries noise density in W/Hz, separate from discrete tone powers. Passive stages scale input noise by power gain and add thermal noise where their model requires it; amplifiers and mixers add noise from their NF models; the ADC injects configured NSD. Preserve `fs_Hz` and `is_complex_baseband` metadata through downstream components. A real-domain tone is stored at full power inside the RF chain; the analyzer expands its display into a conjugate-symmetric pair without changing the engine's tone.

## Focused tests and change checklist

- `tests/test_component_dispatch.cpp` checks registry factories, inspector drawers, node kinds, S-parameter capability, project keys, and descriptor-to-engine construction.
- `tests/test_adc_configuration.cpp` covers DDC rates/grid, supported decimation, NCO tuning, serialization, legacy defaults, and input-noise mapping.
- `tests/test_circuit_runtime.cpp`, `tests/test_issue70_pfb_reconnect.cpp`, and `tests/test_issue37_pfb_input_removal.cpp` cover the ADC-only PFB connection rule, reconnect behavior, and synchronous input clearing after removal.
- `tests/test_pfb_sampling_ratio.cpp`, `tests/test_pfb_filter_design.cpp`, and `tests/test_node_hover_snr.cpp` cover ratio persistence, channel centers/bandwidth, integrated noise/ENBW, and RBW-independent active-channel hover SNR.
- `tests/test_rf_switch.cpp`, `tests/test_rf_switch_2to1.cpp`, `tests/test_combiner.cpp`, and `tests/test_issue78_multi_output.cpp` cover path loss, port identity, noise, two-input updates, and project round trips.
- `tests/test_spectrum_jitter.cpp` proves jitter varies the noise floor but not tone peaks; `tests/test_spectrum_analyzer_snr.cpp` covers RBW-based SNR and read-only measurement behavior.
- `tests/test_issue182_bounded_inputs.cpp` covers the bounded-edit clamp rules.
- `tests/test_network_analyzer.cpp` covers isolated chain runs, exact ports, singly-fed switches, switched filter banks, and the rejected combiner, cycle, and multi-feed topologies; see [Measurement Chains](../domains/measurement-chains.md).

For a model change, check limiting values, noise units, missing/invalid input, dirty invalidation, and serialization. For topology changes, verify every indexed input/output and the actual accepted link paths. For analyzer changes, distinguish display-only noise jitter from deterministic tones and distinguish RBW-based analyzer SNR from PFB integrated-noise SNR.
