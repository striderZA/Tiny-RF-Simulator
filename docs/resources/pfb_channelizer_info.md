
# Polyphase Filterbank (PFB) Channelizer

## What Problem It Solves

A channelizer takes a wideband input signal sampled at rate `Fs` and splits it into `M` narrowband subchannels, each with bandwidth `Fs/M` and decimated to sample rate `Fs/M`. The naïve approach — apply `M` separate bandpass filters and decimate each — is computationally expensive. The PFB channelizer achieves the same result in `O(N log M)` operations instead of `O(N·M)` by exploiting the Noble identity and the FFT.

---

## Core Concepts

### 1. Prototype Lowpass Filter

Design a single FIR lowpass filter `h[n]` with:
- Cutoff frequency: `Fs / (2M)` (half a channel width)
- Length: `N = K·M` taps (typically `K` = 8–16 taps per polyphase branch)
- Window: Kaiser or Parks-McClellan for good stopband rejection

This is the **prototype filter**. All channel filters are modulated versions of it.

### 2. Polyphase Decomposition

Split `h[n]` into `M` subsequences called **polyphase branches**:

```
E_k[n] = h[n·M + k]    for k = 0, 1, ..., M-1
```

Each branch `E_k` has `K` taps. Branch `k` captures every M-th sample of `h`, offset by `k`. This decomposition is exact — no information is lost.

### 3. The Channelizer Structure

The analysis channelizer (input → channels) works as follows:

```
Input stream x[n]  (rate Fs)
        |
        v
   Commutator / serial-to-parallel
   (collect M new samples into a buffer)
        |
        v
   Apply polyphase branches E_0 ... E_{M-1}
   (each branch filters its portion of the buffer)
        |
        v
   M filter outputs (one per branch)
        |
        v
   M-point IFFT  (or FFT, depending on convention)
        |
        v
   M channel outputs  (rate Fs/M each)
```

**Key insight:** The commutator routes each new input sample to a different polyphase branch in rotation. After every `M` input samples, one output sample is produced per channel. The FFT mixes the branch outputs to form the frequency-shifted channels.

### 4. Why the FFT Appears

By the Noble identity, decimation commutes with filtering when the filter is polyphase-decomposed. After decomposition, each branch runs at the output rate (`Fs/M`). The DFT then simultaneously computes the `M` branch outputs — equivalent to multiplying by `M` complex exponentials `exp(j·2π·k·n/M)` for `k = 0 … M-1`, but at the cost of a single FFT. For even M the RF Simulator channel centres are offset by half a channel from these DFT bins; for odd M they coincide (see Frequency Channel Mapping).

---

## Detailed Implementation Steps

### Step 1 — Design the Prototype Filter

```python
import numpy as np
from scipy.signal import firwin

M = 32        # number of channels
K = 8         # taps per polyphase branch
N = K * M     # total prototype filter length

h = firwin(N, cutoff=1.0/M, window=('kaiser', 8.0))
# cutoff=1/M normalises to Nyquist=1; this gives Fs/(2M) cutoff
```

### Step 2 — Build the Polyphase Matrix

Reshape `h` into an `(M, K)` matrix where row `k` is branch `E_k`:

```python
# Pad to length N if needed, then reshape
h_padded = np.append(h, np.zeros(M - len(h) % M) if len(h) % M else h)
poly_matrix = h_padded.reshape(M, K)  # shape (M, K)
# Row k = E_k = h[k], h[k+M], h[k+2M], ...
```

> Note: Some references flip the branch indexing or the tap ordering. Be consistent and verify with a known input.

### Step 3 — Maintain a Delay Buffer

The filter state is an `(M, K)` buffer that shifts in `M` new samples per output cycle:

```python
buf = np.zeros((M, K), dtype=complex)

def process_block(x_new):
    """
    x_new : array of M new input samples (newest last)
    Returns: M channel output samples
    """
    # Shift buffer: drop oldest column, insert new samples as newest column
    buf[:, :-1] = buf[:, 1:]
    buf[:, -1] = x_new[::-1]   # reverse so oldest sample aligns with longest delay

    # Apply polyphase filter: element-wise multiply and sum across taps
    branch_out = np.sum(poly_matrix * buf, axis=1)  # shape (M,)

    # FFT across branches to produce channel outputs
    channel_out = np.fft.ifft(branch_out)            # or fft, see convention note
    return channel_out
```

### Step 4 — Drive the Channelizer

```python
channels = np.zeros((M, len(x) // M), dtype=complex)

for i, start in enumerate(range(0, len(x) - M + 1, M)):
    channels[:, i] = process_block(x[start:start + M])
```

Each column of `channels` is one output time step; each row is one subband.

---

## FFT vs IFFT Convention

| Convention | When to use |
|---|---|
| `np.fft.fft` | Channel `k` maps to positive-frequency bin `k` (standard analysis) |
| `np.fft.ifft` | Flips frequency order; common in some DSP textbook derivations |

Pick one and verify: inject a tone at a channel centre, `-Fs/2 + (k + 1/2)·Fs/M` Hz, and confirm it peaks in channel `k`.

---

## Frequency Channel Mapping

The RF Simulator channel centres sit at `(k - (M-1)/2) · Fs/M`, which is the same as the formula below. For even M this is half a channel off the DFT bins `k · Fs/M`, so each DFT bin lies on a channel edge. For odd M the centres coincide with the DFT bins, so DC is a channel centre. Channel `k` is centred at

```
f_k = -Fs/2 + (k + 1/2) · Fs/M        (for k = 0, 1, ..., M-1)
```

See [RF Simulator Contract](#rf-simulator-contract-1x--2x-oversampling). Do not use `np.fft.fftfreq(M, d=1.0/Fs)` as the centre list: it gives the DFT bins `k · Fs/M` in DFT order, which match the centres only for odd M. For even M they are edges.

---

## RF Simulator Contract: 1x / 2x Oversampling

The RF Simulator PFB channelizer supports a persisted `Sampling Ratio` control: `1x` (critical
sampling, the default) or `2x` (oversampled). The value is clamped to `[1, 2]`, saved per PFB
channelizer in project files, and defaults to `1x` when absent from a legacy file.

Oversampling changes **only the channel output rate**. The analogue prototype, the channel
spacing, the filter response, the channel ENBW, the adjacent-channel rejection, the per-channel
noise power, and the full-band noise density are identical at both ratios.

For an input stream at `Fs` split into `M` channels with spacing `Fs/M`:

| Quantity | 1x (critical) | 2x (oversampled) |
|---|---|---|
| Channel output rate (`outputFs_Hz`) | `Fs / M` | `2 · Fs / M` |
| Channel spacing / filter basis | `Fs / M` | **unchanged** |
| Nominal passband width (`±Fs / (2M)` half-width) | `Fs / M` | **unchanged** |
| Channel support used by the engine model | `±Fs / M` | **unchanged** |
| Channel ENBW | `(Fs/M) · ∫ H² dx` | **unchanged** |
| Channel noise power, flat PSD | `PSD · ENBW` | **unchanged** |
| Adjacent-channel rejection | `H(1.0)` of the prototype | **unchanged** |
| Channel center `f_k` | `-Fs/2 + Fs/(2M) + k · Fs/M` | **unchanged** |
| Full-band output rate | `Fs` | `Fs` |

General form: `outputFs_Hz = ratio · Fs / M` and `channel_bw = Fs / M` at every ratio, while
every channel center stays at `-Fs/2 + Fs/(2M) + k · Fs/M`. Equivalently, the channel decimation
factor is `M / ratio`; the ratio buys output samples, not bandwidth.

### DC and DFT-bin tones

At 1x, a DC or other DFT-bin tone `k·Fs/M` lands on a channel edge when M is even, so its reported level depends on the parity of M. For odd M, DC is a channel centre: a −30 dBm tone reads −30.00 dBm. For even M, DC is shared by the two channels either side. At the default K=8, β=8 each reads H(1/2) = −6.02 dB, so −36.02 dBm. Other K and β give a different edge level (K=1 gives −3.41 dB at β=0 and −1.03 dB at β=8; K=2 at β=0 gives −8.34 dB). The centres above are the contract; the grid is not moved to `k·Fs/M` to remove this effect. This level is the same at 1x and 2x.

The full-band output (Spectrum output 2) reads the input level for such a tone, so it does not inherit this edge loss; see [Full-band output](#full-band-output-spectrum-output-2).

### Implementation model and limitation

The engine maps **input spectrum bins** into each channel using the shared prototype response: a
bin is included when `|f_bin − f_k| <= channel_bw` and is weighted by
`responseAt((f_bin − f_k)/channel_bw)`, with `channel_bw = Fs/M`. Raising the ratio therefore
does not move a bin between channels and does not change any channel weight. A full-band output
that averages overlapping channel contributions keeps its flat PSD.

The engine also reports per-channel effective noise bandwidth as
`ENBW = (Fs/M) × ∫_{-1}^{1} |H(x)|² dx`, the continuous integral of the
prototype response over the channel. It does not depend on the input grid and
does not depend on the sampling ratio. Channel noise power is `ENBW × P̄`, where
`P̄` is the `|H|²`-weighted mean input PSD over the channel's grid support. For flat
input noise density, channel noise power equals that density times the effective ENBW
on any grid, at either ratio. A channel with fewer than two input bins has no usable estimate: its
noise is NaN and reads as unavailable. The PFB properties inspector displays the
active channel's integrated noise in dBm and its ENBW in MHz. Both PFB Spectrum
outputs remain spectral densities (W/Hz), so the Spectrum Analyzer continues to
display them integrated over its configured RBW.

The channel bandwidth the inspector and the overview show is the **−3 dB width** (`minus3dBWidth() × Fs/M`), not the nominal `Fs/M` that the channel support uses. At the default (M=32, K=8, β=8) ENBW = 0.8755·Fs/M against a −3 dB width of 0.8753·Fs/M, so ENBW is 0.02% above the displayed bandwidth. ENBW ≥ −3 dB width holds on the tested grid (M 8, 32, 128; K 2, 4, 8, 16; β 0, 4, 8) but is not a general law. ENBW falls below it for K=1 at β≥4 (0.890 at β=8, where the ±1 integral truncates the wide lobe), for K=2 at β=20 (0.985), and for K=8, 16 and 32 at β≥10 (0.997 at K=8, β=16).

The PFB node-hover SNR and the inspector's **SNR** line use the strongest **passband** tone on the
active-channel output, relative to that channel's integrated noise power. Passband means
`|f − f_k| <= Fs/(2M)`, the nominal half channel with its edges included. A stopband leak of a
neighbouring tone sits outside it and does not count, so an empty channel beside a strong tone reads
unavailable (`--`) rather than a negative SNR. The SNR is independent of the Spectrum Analyzer's RBW;
ordinary node SNR measurements continue to use the analyzer RBW.

### Channel output spectrum

The active channel's output (Spectrum output 1) is a genuine **channel-relative complex
baseband spectrum**, not a slice of the input grid. Its frequencies are centred on 0 Hz in
ascending FFT-shift order, its bin count is derived from the channel's input-grid resolution (rounded to an
integer, so the spacing is close to but not always equal to the input spacing), and it
spans exactly `outputFs_Hz = ratio · Fs / M`, so the bin count doubles at `2x`. Each input bin
and tone in the channel's support folds into `[-outputFs/2, +outputFs/2)` with its prototype
weight; a tone at the channel centre reads 0 Hz, and an input tone above the output Nyquist folds
to its alias. Noise is a power spectral density (W/Hz) on that grid, so integrating the output
bins reproduces the channel's weighted input-bin power. A channel with fewer than two input bins
has no usable estimate: its output densities are unavailable (NaN) and the Power Meter reports
the spectrum as invalid.

The Spectrum Analyzer shifts a probed channel output back to its active channel centre before
plotting and for its readouts, so the trace lines up with the input band and with the full-band
output. The PFB window shows every channel's power as a bar and the selected channel's spectrum
in dBm/Hz against offset from its centre; there is no IQ view, because the channelizer has no
time-domain model. The window's contract is in [PFB channel views](#pfb-channel-views).

### Full-band output (Spectrum output 2)

The full-band output is a **channelized reconstruction**, not a copy of the input. It keeps the
input's frequency grid, and:

- **Tones are input-referred.** Each covering channel's copy of a tone has its prototype response
  divided back out, so a tone reads the power it had at the input, including a tone on a channel
  edge. When two input tones share a frequency, the stronger one is kept.
- **Noise is the channel-filter average.** Each bin is the mean of the channel noise densities
  (`ENBW / (Fs/M)` times the input PSD) of the channels that cover it. For a flat input this is the
  input PSD times `∫|H(x)|² dx` over the channel, a fixed factor below the input PSD (about −0.6 dB at
  the default M=32, K=8, β=8), not the input PSD itself.

No synthesis filter bank runs, so this is a spectral view, not a time-domain reconstruction
(ROADMAP item 17).

### PFB channel views

Each PFB has one **PFB Channels** window, titled `PFB Channels - PFB <id>` with the PFB's engine id. Open it with the PFB's **Show PFB Channels** checkbox in the Properties panel. Its visibility persists per PFB on Windows (`WindowState/PFBGrid_<id>`).

- **Channel overview (top).** One bar per channel, placed at its centre frequency, for all M channels. The window width is split into M equal slots, so every channel fits and nothing scrolls. A bar is at least 1 px wide, so at large M neighbouring bars can overlap by under a pixel. The bar height is the channel power in dBm: integrated noise plus every filtered tone, stopband leaks included. With no noise estimate the bar shows the tones alone; with neither, the channel has no bar. A green bar is occupied (passband SNR at least 6 dB). The selected channel is outlined in orange, and a click selects the channel under the pointer.
- **Selected channel (below).** x is the offset from the channel centre across `±Fs/M`. The nominal passband `±Fs/(2M)`, edges included, is shaded. y is in **dBm/Hz**, which does not depend on the input grid's bin width. The solid trace is the input PSD through the channel weights, one point per input bin. The dashed curve is the mean input PSD times `|H|²`. Each tone is a stem at its power divided by the channel ENBW, so the stem integrates back to the tone power over the ENBW.
- **Readouts.** The channel index and centre, integrated power, noise, strongest passband tone, passband SNR, −3 dB bandwidth, and ENBW. A channel without a noise estimate says that its power is the tones alone.
- **Y ranges.** The overview range covers every finite channel power. The spectrum range covers every finite trace, reference, and stem value, so no tone is clipped. Its bottom sits at most 80 dB below its top, and its span is at least 10 dB.
- **Reset.** The view is rebuilt when the engine id, M, K, β, Fs, sampling ratio, active channel, the input, or the engine's output generation changes. Changing the active channel or the ratio resets the view once; an unchanged frame rebuilds nothing.
- **Full-band output.** The PFB window draws only the channel's own data. The full-band output (output 2) is drawn in the Spectrum Analyzer, where an orange **Active Ch** trace marks the active channel's `±Fs/(2M)` band on both PFB outputs.

### Prototype coefficient export

The Filter Calculator exports the prototype's `PfbFilterDesign::taps()` in ascending original index as text rows `index<TAB>value`; the header declares the format and its conversion rules. Float64 uses `max_digits10`. Integer conversion maps the inclusive `[-1, 1]` interval with a fixed scale (32767 for int16, 2147483647 for uint32), rounds nearest with ties away from zero, and refuses non-finite or out-of-range coefficients rather than clipping or wrapping. UInt32 is sign-magnitude: bit 31 is set for negative coefficients, and bits 0..30 hold magnitude. The export only formats a read-only copy of the design data; it never changes the engine's floating-point coefficients. The user guide is [PFB Coefficient Export](../pfb-coefficient-export.md).

### Limitations

- **Spectral model, not temporal.** `Sampling Ratio` sets the declared channel output rate only. There is no time-domain commutator at `2·Fs/M` and no `M/2`-stride polyphase overlap-add.
- **Ratio range.** The ratio is clamped to `[1, 2]`. Ratios above 2x are unsupported.
- **No synthesis.** Output 2 is a spectral reconstruction, not a time-domain one. Polyphase synthesis is out of scope (ROADMAP item 17).
- **No IQ or time view.** The PFB has no time-domain model, so the IQ window was removed (ROADMAP items 15 and 17).
- **Thin channels.** A channel with fewer than two input bins has no noise estimate: its noise, SNR and occupancy are unavailable, its power is the tones alone, and its output 1 noise is NaN.
- **Edge tones.** At the default K=8, β=8, a DFT-bin tone on an even-M channel edge reads −6.02 dB in each neighbouring channel of output 1. Output 2 reads the input level.

---

## Critical Implementation Details

| Detail | Recommendation |
|---|---|
| Filter length | Use `N = K·M` exactly; pad `h` to this length if your design returns fewer taps |
| Buffer shift direction | Oldest sample at index 0 or K-1 — pick one and be consistent with poly_matrix orientation |
| Input ordering | Pass samples newest-last; reverse before loading into buffer column |
| Channel 0 content | DC + aliases; may need post-processing depending on use case |
| Overlapping channels | Conventional time-domain oversampled PFBs use a raised-cosine prototype and an `M/2` stride; the RF Simulator does **not** implement that path — see the 1x/2x spectral contract above |
| Output scaling | `np.fft.ifft` divides by `M`; multiply back if you need unity gain per channel |

---

## Validation Checklist

1. **Single tone test**: Input `exp(j·2π·f0·n/Fs)` with `f0` at the centre of channel `k`, `-Fs/2 + (k + 1/2)·Fs/M`. Channel `k` should have near-unity power; all others near zero. A tone at `k·Fs/M` (a DFT bin) lies on a channel edge for even M; at the default K=8, β=8 it reads −6.02 dB in each of the two adjacent channels at 1x (see the RF Simulator Contract).
2. **White noise test**: All `M` channel powers should be approximately equal.
3. **Reconstruction test** (if implementing synthesis PFB): Sum all channel outputs through the synthesis bank; verify the round-trip signal matches the original (up to group delay).
4. **Spectral leakage**: Check that a tone does not leak more than `−stopband_dB` into non-adjacent channels. Increase `K` if leakage is excessive.

---

## Synthesis (Inverse) PFB

The synthesis channelizer reconstructs a wideband signal from `M` subbands. It is the time-reverse of analysis:

```
M channel inputs (rate Fs/M each)
        |
        v
   M-point IFFT  (or FFT)
        |
        v
   Apply polyphase branches (upsampling path)
        |
        v
   Commutator (parallel-to-serial, interleave M outputs)
        |
        v
   Wideband output (rate Fs)
```

The same prototype filter `h` is used; branch ordering is the same. The key difference: after the FFT, each branch output is inserted into the output stream with stride `M`, then the prototype filter accumulates (overlap-add style).

---

## Complexity Summary

| Method | Multiplications per output sample per channel |
|---|---|
| Naïve (M separate FIR + decimate) | `N` |
| PFB channelizer | `K + log2(M)/M` ≈ `K` |

For `M=32`, `K=8`: naïve costs `256` mults/sample vs PFB's `~8` — a **32× reduction**.

---

## Quick Reference: Minimal Working Parameters

```python
M  = 32          # channels
K  = 8           # taps per branch (increase for better rejection)
N  = K * M       # = 256 prototype filter taps
Fs = 1.0         # normalised sample rate (or set to actual Hz)
h  = firwin(N, cutoff=1.0/M, window=('kaiser', 8.0))
E  = h.reshape(M, K)   # polyphase matrix
```

