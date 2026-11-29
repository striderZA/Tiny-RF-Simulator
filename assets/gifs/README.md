# Promo GIFs

Finished GIFs for the Tiny RF Simulator promo series live here: eight square feature episodes
and one landscape hero, covering every user-visible feature since v0.28.2. Each GIF is produced
from a capture of the real app — never from a rebuilt UI.

The source workspace (HyperFrames projects, raw captures, masters) lives outside this repository,
as an uncommitted sibling checkout at `../gif-series` (relative to the repository root). You choose
its location and point `$GIF_SERIES` at it. Only the finished GIFs and this README are committed here.

## Deliverables

Episodes are 1080×1080 and the hero is 960×540. All are 20 fps, loop forever, and must stay under
5 MB — the X mobile cap, and the series budget. GitHub's attachment/image cap is 10 MB, but the
series keeps the single 5 MB limit. The screen band is always a **1:1 crop** of the
1920×1080 client area captured with the series UI font — **IoskeleyMonoTerm Nerd Font Mono,
Medium, 18 px**. The app is not downscaled for a series capture; if the client area cannot be
sized exactly to 1920×1080 the harness logs a Lanczos fallback, and that capture is not used for a
deliverable. Crops are padded with the frame background when the panel is narrower than the canvas.

| GIF | What it shows | App crop (native pixels) | Output | Target | Budget |
|---|---|---|---|---|---|
| `trs-00-whats-new.gif` | Hero montage: align/snap, markers, IM3, single-sided, budget, font size | two 960×540 1:1 crops (node editor, spectrum) | 960×540 | 7 s | ≤5 MB |
| `trs-01-editing.gif` | Undo/redo, align, snap, removal notice | Node Editor region, 1:1 | 1080×1080 | 8 s | ≤5 MB |
| `trs-02-markers.gif` | M1–M4, delta, Marker Table, Peak Table, Measure on | Spectrum Analyzer panel, top 1080×880, 1:1 | 1080x1080 | 9 s | ≤5 MB |
| `trs-03-harmonics-im3.gif` | Two-tone chain, Harmonics (2nd/3rd, dBc), IM3 (both products, dBc, TOI), Use M1 and M2 as tones | Spectrum Analyzer panel, 1:1 crop of y 244–1070 (1080×826) | 1080×1080 | 10 s | ≤5 MB |
| `trs-04-single-sided.gif` | Single-sided fold, complex ADC probe, two-column config, Ref +60 dBm | Spectrum Analyzer panel, 1:1 crop of y 26–906 (1080×880) | 1080×1080 | 8 s | ≤5 MB |
| `trs-05-rf-budget.gif` | Named mode, horizontal chain, cascade, OOB/SNR verdicts | Utility Space window, 1:1 crop of y 26–906 (1080×880, full window), spliced at take 12 s 7.2→8.0 | 1080×1080 | 12 s | ≤5 MB |
| `trs-06-parts.gif` | 62-part library, DSA, S-param splitter, in-place swap, refresh | Component Library + Node Editor, 1:1 | 1080×1080 | 10 s | ≤5 MB |
| `trs-07-agent.gif` | Real MCP terminal beside the app: get/edit/library/budget/save | split: terminal + app, 1:1 crops | 1080×1080 | 8 s | ≤5 MB |
| `trs-08-settings.gif` | Settings menu, font family/style/size, layouts, updates, Utility Space | Settings + Utility Space, 1:1 | 1080×1080 | 8 s | ≤5 MB |

## Regeneration

Run the commands in this section from the repository root. Episode commands run in a subshell,
`( cd DIR && COMMAND )`, so the shell returns to the repository root after each one. The workspace
is an uncommitted sibling checkout at `../gif-series`; if you keep it elsewhere, set `GIF_SERIES` to
its absolute path. The default is worked out when the command runs, so no machine path is written here:

```bash
GIF_SERIES=${GIF_SERIES:-$(cd ../gif-series && (pwd -W 2>/dev/null || pwd))}
```

`pwd -W` prints the Windows form of the directory, which `pwsh` needs under Git Bash; Linux and macOS fall
back to plain `pwd`.

1. Capture the raw footage. The harness cleans `app.ini`/`rf_simulator_layout.ini`, launches the
   app from the repository root, sets the series UI font (IoskeleyMonoTerm Nerd Font Mono, Medium,
   18 px), replays the episode's MCP setup, and records the 1920×1080 client area at 60 fps
   (H.264 CRF 15, yuv420p, SDR, cursor visible):

   ```bash
   pwsh "$GIF_SERIES/scripts/capture.ps1" \
     -Output captures/02-markers.mp4 -Duration 30 \
     -Setup "$GIF_SERIES/scripts/setup/02-markers.json"   # per-episode MCP setup
   ```

   `scripts/setup/demo-circuit.json` is the harness-test setup; each episode adds its own
   `scripts/setup/<number>-<slug>.json` with the circuit, probes and panels that episode needs.

2. Author or update the episode in `$GIF_SERIES/episodes/<number>-<slug>/` and check it:

   ```bash
   (cd "$GIF_SERIES/episodes/02-markers" && npm run check)
   ```

3. Render the MP4 master (full chroma for UI text) and encode the GIF:

   ```bash
   (cd "$GIF_SERIES/episodes/02-markers" &&
    npx --yes hyperframes@0.9.63 render --quality delivery --fps 30 \
      --video-frame-format png --chroma-subsampling 444 \
      --output ../../renders/trs-02-master.mp4 &&
    bash "$GIF_SERIES/scripts/encode-gif.sh" \
      ../../renders/trs-02-master.mp4 ../../renders/trs-02-markers.gif 1080:1080)
   ```

   The default encoder is: Lanczos scale, `palettegen=stats_mode=diff:max_colors=256`,
   `paletteuse=dither=bayer:bayer_scale=5:diff_mode=rectangle`, `-loop 0`, 20 fps. The hero uses
   `960:540`.

   Encode overrides: `trs-02-markers.gif` and `trs-03-harmonics-im3.gif` both use a non-default
   encode, because the default Bayer, 256-colour encode came to 6.0 MB for trs-02 (and 8.3 MB for
   trs-03). trs-02 uses `palettegen=stats_mode=diff:max_colors=96` with
   `paletteuse=dither=none:diff_mode=rectangle` (3.89 MB; the 96-colour and 256-colour frames were
   compared at 1:1 on the readout text). trs-03 uses `max_colors=40` with the same paletteuse (3.60 MB).
   The overrides are `GIF_MAX_COLORS` and `GIF_DITHER` in `scripts/encode-gif.sh` in the GIF workspace,
   which defaults to the 256-colour Bayer chain.

   trs-04 uses `max_colors=128` with `paletteuse=dither=bayer:bayer_scale=5` (3.74 MB; the default 256-colour
   Bayer chain came to 4.47 MB, over the 4 MB gate). Its 128-colour frames were read at 1:1 on the readout and axis text.

   trs-03's 40-colour frames were read at 1:1 on the readout and table text, and 48 colours with no
   dither already came to 4.57 MB.

   An episode that needs an exact loop renders a PNG sequence and encodes from a trim, so the
   gate's 8.0 s and the seam both hold: `trs-01-editing` keeps a 0.2 s pre-roll (band and labels
   start at 0.2 s in an 8.2 s root) so the renderer's first painted frame is not used:

   ```bash
   (cd "$GIF_SERIES/episodes/01-editing" &&
    npx --yes hyperframes@0.9.63 render --format png-sequence --fps 30 \
      --video-frame-format png --output ../../renders/seq &&
    ffmpeg -framerate 30 -start_number 7 -i ../../renders/seq/frame_%06d.png -an \
      -vf "fps=20,scale=1080:1080:flags=lanczos,format=rgb24,split[s0][s1];[s0]palettegen=stats_mode=diff:max_colors=256[p];[s1][p]paletteuse=dither=bayer:bayer_scale=5:diff_mode=rectangle" \
      -loop 0 ../../renders/trs-01-editing.gif)
   ```

   Frame 7 is the 0.2 s trim and frames 7-246 are the 8.0 s. The seam is exact only on this path:
   an H.264 master re-encode leaves a few edge pixels different between the first and last frame.

4. Gate the result (resolution, 20 fps, duration, loop forever, ≤5 MB), then copy it here:

   ```bash
   pwsh "$GIF_SERIES/scripts/check-gifs.ps1" -Path "$GIF_SERIES/renders/trs-02-markers.gif"
   cp "$GIF_SERIES/renders/trs-02-markers.gif" assets/gifs/
   ```

## Rules

- Font contract: every capture uses IoskeleyMonoTerm Nerd Font Mono, style Medium, size 18 px
  (`scripts/capture.ps1` writes it into `app.ini`). The series owner set this, superseding report
  28's 20 px default-family baseline.
- Rendered size, measured: `UiFontSize=18` is ImGui's font *pixel height* (ascent+descent mapped
  by `stbtt_ScaleForPixelHeight`), not the em. IoskeleyMonoTerm Medium is ~1.24 em tall, so 18 px
  draws a **14.5 px em** on this 96-DPI display (advance 0.60 em, cap 0.69 em), and 1:1 glyphs
  measure about 8.7 px advance and **10 px cap height** — `File` and the canvas `Undo:` notice
  both. ImPlot axis
  ticks render at about 0.8x (≈11.6 px em). The 11 px legibility floor is therefore met on
  **em size** at 1:1 (smallest ≈11.6 px, UI text 14.5 px), not on cap height (10 px). At 75% zoom
  the smallest ticks fall to ≈8.7 px em: legible in the inspected frame but below the floor,
  which is binding at 1:1 only. The 960×540 hero needs no larger capture; a mobile-only cut below
  about 0.63x would need the 24 px capture report 28 measured.
- No rebuilt app UI, no mocked readouts, no claims beyond the visible interface.
- Do not commit raw captures, MP4 masters or the HyperFrames projects; they stay in the external
  workspace.
