# Promo GIFs

Finished GIFs for the Tiny RF Simulator "TRS Pixel Lab" promo series live here: eight square feature episodes (`trs-01` … `trs-08`) and one landscape hero (`trs-00`), covering the current feature set. Every GIF is produced from a capture of the real app — never from a rebuilt or mocked UI.

The source workspace (palette pipeline, raw captures, HyperFrames projects, font, renders and proof) is an uncommitted sibling checkout `../gif-series-pixel` beside the repository root; the capture harness is the sibling `../gif-series`. Only the finished GIFs and this README are committed here — never commit captures, PNG sequences, HyperFrames projects, MP4 masters or the font.

## Deliverables

Episodes are 1080×1080 and the hero is 960×540; all are 20 fps, loop forever, and stay under 5 MB. The screen band is a **1:1 pixel crop** of the 1920×1080 client area captured with the app UI font **IoskeleyMonoTerm Nerd Font Mono, Medium, 18 px** — no app pixels are downscaled. Crops pad with the frame background when the panel is narrower than the canvas.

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

- **Capture treatment:** 1:1 pixel-crisp crop, palette-locked with `dither=none`; no blur, bloom, smooth scaling or soft vignette. The optional 2× pixel-grid treatment (50 % area downsample then nearest-neighbour 2× upscale) is for hero/social cuts or a 24 px recapture; dense tables keep the 1× grid.
- **Framing:** 196 px episode header (288 px hero title panel), 4 px signal-blue rules, 16 / 24 / 32 px integer typography, 2 px hard-stop scanlines (`#050D1A` at 16 % over the screen), and a deterministic 12×10 block curtain (120 blocks, 0.02 s per block) at open, wipe and close. No fades; first and last frames are byte-identical closed-curtain frames.
- **Semantic colour:** attention accents map to bar amber, passing checks to LED green, neutrals to the blue/navy ramp. Verdicts read from labels and shapes, never colour alone.

### Palette anchors and 16-colour ramp

The palette is extracted from the four Spectrum Bars icons (`assets/icons/spectrum-bars-{16,32,48,256}.png`) by `pipeline/extract_icon_palette.py`. The current extracted palette document is committed at `assets/gifs/icon-palette.json` for the repo gate. Aggregate opaque anchors:

| Anchor | Hex | Role |
|---|---|---|
| deep navy | `#0A1A31` | background / canvas |
| grid navy | `#29445C` | grid / secondary surface / muted text |
| signal blue | `#8AC1DF` | frame, borders, primary text |
| bar amber | `#FFBE56` | accent, chips, active / callout |
| LED green | `#57AA58` | pass / status only |

The derived 16-colour ramp adds tonal steps on the same five hue families (maximum hue drift 6.5°, limit 12°): `#050D1A`, `#0A1A31`, `#122A47`, `#1B3350`, `#29445C`, `#3C6687`, `#5E93B5`, `#8AC1DF`, `#C2E2F2`, `#C47A2E`, `#FFBE56`, `#FFE0AD`, `#2E6A2F`, `#57AA58`, `#A5DCA0`, `#EAF4FA` (paper highlight). Every GIF pixel is in `pipeline/out/icon-palette.json`; `pipeline/out/palette16.png` is the ffmpeg palette input. Transparent icon pixels are `#00000000` and are not a page colour.

### Font and licence

- The composition/overlay font is **Terminess Nerd Font Mono** — Terminus 4.49.3 with the **Nerd Fonts 3.5.1** patch (`TerminessNerdFontMono-Regular.ttf`, 2,747,608 bytes, SHA-256 `1f0b30594e217a4771770dbdcae90ecbf1620b8b15429d01a23481865cce4de8`; upstream `ryanoasis/nerd-fonts/patched-fonts/Terminus/TerminessNerdFontMono-Regular.ttf`), licensed under the **SIL Open Font License 1.1**. Upstream `LICENSE.txt` (SHA-256 `c4cdc41a7fad0782dc23cad18b7cd5aa56814b65520f14e1c72dad14fc2afb55`) carries the Reserved Font Names “Terminus Font” and “Terminus (TTF)”; `Terminess` is the OFL-compliant rename, and the Nerd Fonts icon glyph sets keep their own listed permissive licences in upstream `README.md` (SHA-256 `f03e8e5c82e1bee8bbf919f708d0c37a12eb8bc074f3ee76be148385562cee05`). The compositions draw only the OFL Terminus text glyphs (the Font Logos set is marked unlicensed and is not used).
- The unmodified TTF ships only in the external pixel workspace (`pipeline/assets/fonts/`) and each template or episode project's `assets/fonts/`, always beside upstream `LICENSE.txt` and `README.md`; keep `LICENSE.txt` beside the font when copying and do not commit the font here. The external workspace README records the same source, version, hashes and licence.
- Integer pixel sizes only: **16 px** captions / brand / status, **24 px** chips and hero subheads, **32 px** episode headline. The captured app UI uses its own interface font **IoskeleyMonoTerm Nerd Font Mono, Medium, 18 px** (F2 1× capture preset).

## Capture settings

Run from the pixel workspace root (`../gif-series-pixel` beside the repository root), calling the sibling harness:

```bash
pwsh -File ../gif-series/scripts/capture.ps1 \
  -Variant 1x -CropPreset 1080x880 -CropOrigin 0,0 -Duration 30 \
  -Setup ../gif-series/scripts/setup/01-editing.json \
  -Actions ../gif-series/scripts/actions/f5-01-editing.ps1 \
  -Output captures/f5-01-editing.mp4
```

`capture.ps1` starts a clean-ini copy of the current build, replays the episode's MCP setup and real mouse/keyboard action script, records the 1920×1080 client area at 60 fps (H.264 CRF 15, yuv420p, SDR, cursor visible), and crops to the requested native rectangle. `-Variant 1x` writes the 18 px app UI font; `-Variant 2x` writes 24 px (the app maximum). The hero uses `-CropPreset 672x540`. Manifests (`captures/f5-*.capture.json`) record variant, font, palette and crop metadata; the matching `captures/f5-*.mp4` holds the raw 60 fps band. Setup files live in `../gif-series/scripts/setup/` and action scripts in `../gif-series/scripts/actions/`.

## Encode

Each episode is authored from the F3 template (`templates/pixel-lab-1x` in `../gif-series-pixel`) with `node templates/new-episode.mjs 1x episodes/<name> <config>`, then rendered as a 20 fps PNG sequence with HyperFrames:

```bash
(cd episodes/f5-01-editing &&
 npx --yes hyperframes@0.9.63 check --no-cache &&
 npx --yes hyperframes@0.9.63 render --format png-sequence --fps 20 \
   --video-frame-format png --output ../../renders/f5-01-seq)
```

The palette-locked band is pre-treated at 20 fps, then the GIF is encoded from the canvas-sized PNG sequence directly against the fixed palette PNG with **no dither**:

```bash
ffmpeg -y -i captures/f5-01-editing.mp4 -i pipeline/out/palette16.png \
  -filter_complex "[0:v]fps=20,format=rgb24[a];[a][1:v]paletteuse=dither=none:diff_mode=rectangle" \
  -c:v libx264 -preset slow -crf 10 -pix_fmt yuv420p -movflags +faststart pretreated/f5-01-band.mp4

# Exact GIF encode (what pipeline/encode-gif.sh runs):
ffmpeg -hide_banner -loglevel error -y \
  -framerate 20 -start_number 1 -i renders/f5-01-seq/frame_%06d.png \
  -i pipeline/out/palette16.png \
  -filter_complex "[0:v][1:v]paletteuse=dither=none:diff_mode=rectangle" \
  -loop 0 renders/trs-01-editing.gif
```

Do not use ffmpeg's default `palettegen` 256-colour + Bayer path: it adds non-palette colours, noise on small text, and larger files. The hero uses the same palette-locked 960×540 sequence with the 672×540 crop and gates at `960 540 9.6 20`.

## Gate

Encode acceptance is the ported `scripts/check-gif.py` gate (the same checks as the pixel workspace `pipeline/check_gif.py`):

```bash
python scripts/check-gif.py assets/gifs/trs-01-editing.gif assets/gifs/icon-palette.json 1080 1080 9.6 20
```

It requires `ok: true` for every check: exact width and height; 20 fps with one uniform **50 ms** frame delay (a mixed 60/70 ms delay fails `uniform_delay`) and the expected duration; `loop == 0`; every pixel inside the 16-colour icon palette (`palette_exact: true`); identical first and last frames (`seam_max_diff: 0`); and size `≤ 5,000,000` bytes (5 MB hard cap). The self-test proves the failure paths with committed fixtures in `scripts/fixtures/gif/`: `off-palette-frame.gif`, `mismatched-seam.gif`, and `mixed-60-70ms-delay.gif` (plus `valid-pass.gif`); run it with:

```bash
python scripts/test-check-gif.py
```

### Retired CapPx legibility gate

The legacy connected-component `CapPx` measure from `../gif-series/scripts/check-gifs.ps1` is **not** a pass/fail authority for pixel art and must not gate these GIFs. Measured on the TRS-114 pilots it reports inverted results: **5 px FAIL** on the crisp 1× 1080×1080 GIF, **10 px PASS** on the 2× 1080×1080 GIF, and **540 px PASS** on the 960×540 hero. Its tall-stroke heuristic breaks on palette-quantised strokes and full-frame layouts; all three pilots pass the format/palette/seam gate and visual review. Legibility is now checked by the checklist below, not a pixel-height number.

### Visual review checklist

Review the rendered GIF at 1:1 and at ~81% display (the GitHub README column scale for a 1080 px GIF):

- **Readouts:** signal, marker, and measurement readouts remain legible and unclipped.
- **Tables:** peak/marker tables, RF Budget worst-case tables, library lists and preferences rows stay readable.
- **Status text:** Pass badges, notices, callouts, dialogs and checkpoints are readable; verdicts are clear from labels and shapes, not colour alone.
- **Text quality:** glyphs are crisp (no blur, soft scaling or dither noise); captions match the visible action.
- **Framing:** the app band stays 1:1 (the hero uses its native 672×540 crop), with no app pixels downscaled.

The docs gate rejects stale links and absolute machine paths in tracked Markdown:

```bash
python scripts/check-docs-links.py docs
python scripts/test-check-docs-links.py
```

Every GIF linked from the README or docs must exist in `assets/gifs/` and stay under 5 MB. `trs-02-markers.gif` and `trs-03-harmonics-im3.gif` exceed the 1 MB aim but pass the 5 MB gate.

## Regenerate one episode

Commands run from `../gif-series-pixel` (the workspace root): capture the band, pre-treat it, then author and render from the template; copy the result to `assets/gifs/` and run the docs gate. `new-episode.mjs` applies the config's variables and assets only, so patch each beat's declarative `data-start` / `data-duration` and `alt` text in the copied `index.html` from the delivered `episodes/f5-*` project (or render that project directly) before rendering:

```bash
node templates/new-episode.mjs 1x episodes/<name> episodes/configs/f5-01-editing.json
# patch data-start / data-duration and alt attributes in episodes/<name>/index.html
(cd episodes/<name> &&
 npx --yes hyperframes@0.9.63 check --no-cache &&
 npx --yes hyperframes@0.9.63 render --format png-sequence --fps 20 \
   --video-frame-format png --output ../../renders/<name>-seq)
bash pipeline/encode-gif.sh renders/<name>-seq pipeline/out/palette16.png renders/trs-01-editing.gif 20
python pipeline/check_gif.py renders/trs-01-editing.gif pipeline/out/icon-palette.json 1080 1080 9.6 20
cp renders/trs-01-editing.gif <repo-root>/assets/gifs/
python <repo-root>/scripts/check-docs-links.py <repo-root>/docs
```

Rebuild the palette from the repository icons when they change: `python pipeline/extract_icon_palette.py <repo-root> pipeline/out`.

## Rules

- Replace the whole set atomically: do not mix old-style and Pixel Lab GIFs in `assets/gifs/`. Every referenced GIF must exist and stay under 5 MB.
- Every GIF comes from a real capture of the current build: no rebuilt UI, no mocked readouts, no claims beyond what is visible in the interface.
- Captions are uppercase, one action per beat, and match the visible action.
- Only the final GIFs, `icon-palette.json` and this README are committed here; keep raw captures, pretreated bands, PNG sequences, HyperFrames projects, masters, proof and font files in the external workspace. The repository must list no `*.mp4`/`*.mov`/`*.webm`/`*.mkv` capture, `frame_*.png` PNG sequence, `hyperframes.json`/`index.html` project, `renders/` or `captures/` path, or `*.ttf`/`*.otf`/`*.woff*` font in `git ls-files`; the four GIFs under `scripts/fixtures/gif/` are gate self-test fixtures, not promo deliverables.
