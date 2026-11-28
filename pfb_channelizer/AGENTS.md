# pfb_channelizer — AGENTS.md

## Purpose

PFB channelizer engine: splits an input into channels and reports each channel's sampling rate and noise readout.

## Ownership

- `pfb_channelizer/include/` and `pfb_channelizer/src/`: the channelizer engine, filter design, and sampling-ratio math.
- The node, inspector, and hover presentation are app-owned ([app/AGENTS.md](../app/AGENTS.md)). This doc owns the numbers they show.

## Local Contracts

- The PFB channelizer is physically downstream of an RF ADC only. Direct RF-chain-to-PFB links must be rejected.
- Critical sampling (1x) is the default. A persisted 2x oversampling ratio is supported. The ratio sets only the channel output rate `fs_Hz = ratio * input Fs / M` (decimation `M / ratio`); channel centres, spacing, support (`±Fs/M`), prototype response, ENBW, adjacent-channel rejection, and per-channel noise power are identical at 1x and 2x. Channel centers stay at `-Fs/2 + (k + 1/2) * Fs/M`, which is half a channel off DFT bins for even M and coincides with them for odd M. At 1x and 2x with the default K=8, β=8, a DC or DFT-bin tone on an even-M channel edge reads -6.02 dB in each of the two adjacent channels; other K and β give other edge levels.
- The active channel's integrated noise readout is `ENBW × P̄` in dBm, with ENBW the continuous channel-response integral (grid-independent) and `P̄` the `|H|²`-weighted mean input PSD over the channel's grid support. Channels with fewer than two input bins read unavailable (NaN).
- `outputs[0]` is the active channel's own complex-baseband spectrum, not a slice of the input grid: ascending frequencies centred on 0 Hz in FFT-shift order, with a bin count derived from the channel's input-grid resolution (rounded to an integer, so the spacing is close to but not always equal to the input spacing), spanning exactly `fs_Hz = ratio * Fs / M`, and doubling their bin count at 2x. Input bins and tones are folded into `[-outputFs/2, +outputFs/2)` with their filter weights, and `noise_W`/`noise_total_W` are a PSD on that grid, so `sum(PSD * df) = the channel's weighted input-bin power`. A channel with no usable estimate (fewer than two input bins) writes NaN densities, which the Power Meter rejects.
- The Spectrum Analyzer shifts a probed `outputs[0]` trace and its readouts back to the active channel centre for display; every other spectrum keeps its own grid. The IQ plot reorders the ascending channel grid into FFT order before its inverse transform, uses `dt = 1/fs_Hz`, and scales the block by N so a tone's time-domain amplitude does not depend on the block length.
- Agent `measure_port` and Test Flow metrics report an `outputs[0]` tone or peak frequency as an offset from the channel centre; the full-band output keeps absolute frequencies.
- The PFB node-hover and inspector SNR compare the strongest active-channel tone with `|offset| <= Fs/(2M)` (edges included, so a channel-edge tone counts) against that integrated noise. Stopband leaks of a neighbouring tone do not count, so an empty channel beside a strong tone is unavailable, never a negative SNR. It is independent of analyzer RBW. Ordinary analyzer traces and SNR remain RBW-based.
- The full-band output (`outputs[1]`) is a channelized reconstruction. Each covering channel's copy of a tone has its prototype response divided back out (`PFBChannel::tone_weights`), so a tone reads its input level, including on a channel edge; duplicate input frequencies keep the stronger input tone. Its noise is the overlap-averaged channel density (ENBW/(Fs/M) times the input PSD), not the input PSD. The Spectrum Analyzer legend and the inspector label it so.
- The UI-free channel view model (`pfb_channel_view.h`, in this library) owns the PFB views' numbers. `summarizeChannel`/`summarizeOverview` give per channel the power (`ch.noise_W` plus every filtered tone, stopband leaks included), the noise in dBm, the passband SNR, and occupancy (`snr >= threshold`, default 6 dB). A passband tone on a zero-noise channel reads SNR +inf and is occupied; a channel with NaN noise reads unavailable and unoccupied. `buildSelectedChannel` gives the selected channel: the trace is the input PSD through the channel weights (`psd·|H|²` per input bin), the reference is `noise_W/ENBW·|H|²` (its integral over the channel is `noise_W`; NaN when the channel has zero or no usable noise), and the stems are the channel's tones. x is the offset from the channel centre over `±Fs/M`; the nominal passband is `±Fs/(2M)`.
- View units: `DbmPerHz` (default) puts the trace in dBm/Hz (grid independent) and a tone stem at its power over one input bin (`P/df`), which rises 3.01 dB per halving of the bin width. `DbmPerBin` puts a stem at the tone power (grid independent) and the trace at the PSD times the bin width, which falls 3.01 dB per halving. The y range (`selectYRange`) covers every finite stem, so a tone is never clipped; its bottom follows the passband, at most 80 dB below the top.
- `PfbChannelView::refresh()` rebuilds only when its key changes: engine id, M, K, β, Fs, ratio, active channel, the input's identity, and the engine's output generation (`outputs[0].generation`, bumped by every `update()` that recomputes the channel table and outputs, so a refresh after `update()` always sees a new key). Call it after the engine's `update()`. While the engine still holds channels for a different channel count, `refresh()` returns false, leaves the view unchanged, and records no key, so the first refresh after `update()` rebuilds it. A repeat call with an unchanged key allocates nothing.

## Work Guidance

- None beyond the contracts above.

## Verification

- `tests/test_issue70_pfb_reconnect.cpp` (standalone): the PFB accepts only ADC input across reconnects, and a project load rejects direct PFB input links.
- `tests/test_issue37_pfb_input_removal.cpp` (standalone): removing an upstream node nulls the PFB's dangling input pointer.
- `tests/test_pfb.cpp` (main `tests` binary): channelizer behavior and output generation, including the channel-relative OUT1 grid (centred, `fs_Hz`-consistent), tone folding, and weighted-power conservation; and the Spectrum Analyzer's absolute display copy for OUT1 (bins and tones shifted, OUT2 and other spectra unchanged, cache token follows the channel centre).
- `tests/test_iq_plot.cpp` (main `tests` binary): the channel block's FFT-order mapping (centre to constant I/Q), offset phase increment, 1x/2x sample period, and block-length-independent amplitude.
- `tests/test_pfb_filter_design.cpp`, `tests/test_pfb_calculator.cpp`, and `tests/test_pfb_sampling_ratio.cpp` (standalone): filter design, channel math, the sampling-ratio contract (ratio changes leave geometry, ENBW, noise, adjacent rejection, and the DC edge split unchanged), the input-referred full-band tone level (an even-M edge tone reads its input level in `outputs[1]`), the passband-only channel SNR, and the Power Meter reading the channel output grid.
- `tests/test_node_hover_snr.cpp` (main `tests` binary): the PFB hover and SNR definition, and an empty channel beside a strong tone reading unavailable.
- `test_pfb_channel_view` (standalone target, sources `tests/test_pfb_channel_view.cpp`, `tests/test_pfb_channel_view_tones.cpp`, `tests/test_pfb_channel_view_reset.cpp`, shared fixture `tests/pfb_channel_view_fixture.h`): unit conversion, the axis mapping and clipping, the selected-channel x and reference, a tone above the noise inside the y range, the passband-only occupancy threshold, the M=2048 overview with no per-channel allocation, and the reset key.

## Child DOX Index

- None.
