# Promo GIFs
Finished GIFs for the Tiny RF Simulator "TRS Pixel Lab" promo series: eight square feature episodes (`trs-01` … `trs-08`) and one landscape hero (`trs-00`), covering the current feature set. Every GIF is a capture of the real app — never a rebuilt or mocked UI. The palette pipeline, raw captures, HyperFrames projects, font, renders and proof live in the uncommitted sibling checkout `../gif-series-pixel` beside the repository root; the capture harness is the sibling `../gif-series`. Only the finished GIFs and this README are committed here — never commit captures, PNG sequences, projects, MP4 masters or the font.
## Deliverables
Episodes are 1080×1080 and the hero is 960×540; all are 20 fps, loop forever, and stay under 5 MB. The band is a **1:1 pixel crop** of the 1920×1080 client area captured with the app UI font **IoskeleyMonoTerm Nerd Font Mono, Medium, 18 px** — no app pixels are downscaled; crops pad with the frame background.

| GIF | What it shows | App crop (1:1) | Canvas | Length | Size |
|---|---|---|---|---|---|
| `trs-00-whats-new.gif` | Hero: single-sided spectrum, Ctrl+click ADC probe, Measure on ADC 102 OUT, two probes and two traces | 672×540 at client y 216 | 960×540 | 9.6 s | 544,591 B |
| `trs-01-editing.gif` | Drag + Align Left, snap drag, Remove Amplifier 101, undo/redo and the Redo notice | 1080×880 at client y 0 | 1080×1080 | 9.6 s | 836,160 B |
| `trs-02-markers.gif` | M1–M4 placed and dragged, Ctrl+click delta markers, Marker Table, Peak Table, Measure on Amplifier 101 OUT | 1080×880 at client y 200 | 1080×1080 | 9.6 s | 1,281,785 B |
| `trs-03-harmonics-im3.gif` | Two-tone comb, Harmonics 2nd/3rd dBc, IM3 products and TOI estimate, Use M1/M2 as tones, M1 dragged to 130 MHz | 1080×880 at client y 200 | 1080×1080 | 9.6 s | 1,789,418 B |
| `trs-04-single-sided.gif` | Double-sided → Single-sided fold, Ctrl+click ADC 102 OUT probe, Measure on ADC 102 OUT, Ref 60 dBm, complex-trace note | 1080×880 at client y 26 | 1080×1080 | 9.6 s | 992,925 B |
| `trs-05-rf-budget.gif` | RX 2.4 GHz mode budget, horizontal cascade, Pass badges, worst-case table | 1080×880 at client y 26 | 1080×1080 | 8.0 s | 337,121 B |
| `trs-06-parts.gif` | 62-part library, Refresh, filter `zx76`, insert Digital Step Attenuator DSA 104, inspect DSA, Amplifier 102 Part picker | 1080×880 at client y 26 | 1080×1080 | 9.6 s | 613,324 B |
| `trs-07-agent.gif` | Agent Server connected, recent MCP calls `circuit_get` / `project_save`, checkpoints `budget_edit` and `requirements_edit`, revert | 1080×880 at client y 26 | 1080×1080 | 9.6 s | 176,972 B |
| `trs-08-settings.gif` | View > Preferences > UI font, style Medium, Size 18 px, live preview, Team library root | 1080×880 at client y 0 | 1080×1080 | 9.6 s | 488,477 B |

The series aim is ≤ 1 MB per clip; `trs-02` and `trs-03` exceed the aim because their animated analyzer traces change many pixels per frame, and both stay within the 5 MB hard cap.
## Style: TRS Pixel Lab
- **Capture:** 1:1 pixel-crisp crop, palette-locked with `dither=none`; no blur, bloom, smooth scaling or soft vignette. The optional 2× pixel-grid treatment (50 % area downsample then nearest-neighbour 2× upscale) is for hero/social cuts or a 24 px recapture; dense tables keep 1×.
- **Framing:** 196 px episode header (288 px hero title panel), 4 px rules, 16/24/32 px integer typography, 2 px hard-stop scanlines (`#050D1A` at 16 %), and a deterministic 12×10 block curtain (0.02 s per block) at open, wipe and close. No fades; first and last frames are byte-identical closed-curtain frames.
- **Semantics:** attention accents map to bar amber, passing checks to LED green, neutrals to the blue/navy ramp. Verdicts read from labels and shapes, never colour alone.

### Palette anchors and 16-colour ramp
Extracted from the four Spectrum Bars icons (`assets/icons/spectrum-bars-{16,32,48,256}.png`) by `pipeline/extract_icon_palette.py`; aggregate opaque anchors:

| Anchor | Hex | Role |
|---|---|---|
| deep navy | `#0A1A31` | background / canvas |
| grid navy | `#29445C` | grid / secondary surface / muted text |
| signal blue | `#8AC1DF` | frame, borders, primary text |
| bar amber | `#FFBE56` | accent, chips, active / callout |
| LED green | `#57AA58` | pass / status only |

The derived ramp adds tonal steps on the same five hue families (maximum hue drift 6.5°, limit 12°): `#050D1A`, `#0A1A31`, `#122A47`, `#1B3350`, `#29445C`, `#3C6687`, `#5E93B5`, `#8AC1DF`, `#C2E2F2`, `#C47A2E`, `#FFBE56`, `#FFE0AD`, `#2E6A2F`, `#57AA58`, `#A5DCA0`, `#EAF4FA` (paper highlight). Every GIF pixel is in `pipeline/out/icon-palette.json` (`pipeline/out/palette16.png` is the ffmpeg palette input); transparent icon pixels are `#00000000` and are not a page colour.

### Font and licence
- The composition/overlay font is **Terminess Nerd Font Mono** — Terminus 4.49.3 with the Nerd Fonts 3.5.1 patch (`TerminessNerdFontMono-Regular.ttf`), **SIL Open Font License 1.1**. The unmodified TTF ships only in the workspace and each episode's `assets/fonts/` beside upstream `LICENSE.txt` and `README.md`; keep `LICENSE.txt` beside the font and do not commit the font here. Integer sizes only: 16 px captions/brand/status, 24 px chips and hero subheads, 32 px episode headline.
- The captured app UI uses its own interface font **IoskeleyMonoTerm Nerd Font Mono, Medium, 18 px** (F2 1× capture preset).

## Capture settings
Run from `../gif-series-pixel`, calling the sibling harness:
```bash
pwsh -File ../gif-series/scripts/capture.ps1 -Variant 1x -CropPreset 1080x880 \
  -CropOrigin 0,0 -Duration 30 -Setup ../gif-series/scripts/setup/01-editing.json \
  -Actions ../gif-series/scripts/actions/f5-01-editing.ps1 -Output captures/f5-01-editing.mp4
```
`capture.ps1` starts a clean-ini copy of the current build, replays the episode's MCP setup and real mouse/keyboard actions, records the 1920×1080 client area at 60 fps (H.264 CRF 15, yuv420p, SDR, cursor visible), and crops to the requested 1:1 rectangle. `-Variant 1x` writes the 18 px app font; `-Variant 2x` writes 24 px (app maximum). The hero uses `-CropPreset 672x540`. Manifests (`captures/f5-*.capture.json`) record variant, font, palette and crop metadata; setup files live in `../gif-series/scripts/setup/` and action scripts in `../gif-series/scripts/actions/`.

## Encode
Each episode is authored from `templates/pixel-lab-1x` with `node templates/new-episode.mjs 1x episodes/<name> <config>`, then rendered as a 20 fps PNG sequence:
```bash
(cd episodes/f5-01-editing && npx --yes hyperframes@0.9.63 check --no-cache &&
 npx --yes hyperframes@0.9.63 render --format png-sequence --fps 20 \
   --video-frame-format png --output ../../renders/f5-01-seq)
```
Pre-treat the captured band to the palette at 20 fps, then encode the canvas-sized PNG sequence directly against the fixed 16-colour palette PNG with **no dither** (the exact command `pipeline/encode-gif.sh` runs):
```bash
ffmpeg -y -i captures/f5-01-editing.mp4 -i pipeline/out/palette16.png \
  -filter_complex "[0:v]fps=20,format=rgb24[a];[a][1:v]paletteuse=dither=none:diff_mode=rectangle" \
  -c:v libx264 -preset slow -crf 10 -pix_fmt yuv420p -movflags +faststart pretreated/f5-01-band.mp4
ffmpeg -hide_banner -loglevel error -y -framerate 20 -start_number 1 \
  -i renders/f5-01-seq/frame_%06d.png -i pipeline/out/palette16.png \
  -filter_complex "[0:v][1:v]paletteuse=dither=none:diff_mode=rectangle" \
  -loop 0 renders/trs-01-editing.gif
```
Do not use ffmpeg's default `palettegen` 256-colour + Bayer path: it adds non-palette colours, noise on small text, and larger files. The hero uses the same 960×540 sequence with the 672×540 crop.

## Gate
Encode acceptance is `pipeline/check_gif.py`:
```bash
python pipeline/check_gif.py renders/trs-01-editing.gif pipeline/out/icon-palette.json 1080 1080 9.6 20
```
It requires `ok: true` for every check: exact width and height; 20 fps with one uniform **50 ms** frame delay and the expected duration; `loop == 0`; every pixel inside the 16-colour icon palette (`palette_exact: true`); identical first and last frames (`seam_max_diff: 0`); and size `≤ 5,000,000` bytes. The docs gate rejects stale links and absolute machine paths in tracked Markdown:
```bash
python scripts/check-docs-links.py docs
python scripts/test-check-docs-links.py
```
Every GIF linked from the README or docs must exist in `assets/gifs/` and stay under 5 MB.

## Rules
- Replace the whole set atomically: do not mix old-style and Pixel Lab GIFs in `assets/gifs/`. Every referenced GIF must exist and stay under 5 MB.
- Every GIF comes from a real capture of the current build: no rebuilt UI, no mocked readouts, no claims beyond the visible interface.
- Captions are uppercase, one action per beat, and match the visible action. Keep captures, PNG sequences, projects, masters, font files and proof in the external workspace.
