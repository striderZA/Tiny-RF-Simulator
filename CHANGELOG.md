## [0.37.0] - 2027-01-02

### Added

- **ADC decimation and band readouts** — decimation accepts any real ratio in [1, 8] with an output rate of Fs/D, an opt-in finite decimation filter (raised-cosine transition and stopband applied before folding), and Inspector readouts for integrated band noise, full-scale dynamic range, and measured SNR. Integral settings keep their existing encoding and ideal behaviour. (#657, #659)
- **Quantized PFB filter analysis** — the Filter Calculator reports far-band and adjacent-channel rejection, ENBW, and DC gain for the exported coefficient format against the float prototype. (#658)
- **Receiver Requirements measured SNR, out-of-band gain, and P1dB** — measures strongest-tone SNR at the configured SNR bandwidth, gain at each out-of-band point, and input/output P1dB from a single-tone power sweep with a worst-case gain-compression plot; results appear in the Requirements table, RF Budget strip, and design report. (#664, #666)
- **RF Budget ADC aliasing and multi-conversion** — the budget cascade tracks ADC Nyquist zones, NCO, decimation, folds, and alias collisions, accounts for image noise across multiple conversions, and adds combiner and S21 Profile stages. (#667)
- **Mixer spurs, leakage, image rejection, and LO phase noise** — mixers can emit bounded spur products and LO/RF-to-IF leakage with image rejection and LO-side selection; an optional LO phase-noise profile feeds RF Budget blockers, phase-noise-limited SNR, and reciprocal-mixing floor in Receiver Requirements and design reports. (#668, #669)
- **Filter synthesis: highpass, bandpass, and elliptic** — lowpass prototypes transform to highpass and bandpass, elliptic (Cauer) prototypes support orders 1–10 with validated passband ripple and stopband attenuation, and even-order Chebyshev ladders add a load transformer; designs plot and export to S2P and the project library. (#670)
- **Test Flow cascade metrics and sensitivity ranking** — metrics cover chain gain, noise figure, group delay, receiver output power, IIP3, P1dB, channel power/ACLR, occupied bandwidth, harmonics, and IM3; Monte Carlo rows rank parameters by correlation and standardized regression sensitivity. (#671)
- **Mismatch-aware S-parameter cascade** — a new RF Budget analysis mode cascades Touchstone and part-JSON 2-ports through Redheffer star products and reports transducer/available gain, mismatch loss, return loss, VSWR, and Fmin/Gamma_opt/Rn noise figure; also exposed as the `budget_mismatch` agent tool. (#672)
- **Circulator, isolator, directional coupler, and phase shifter** — new components route cyclic three-port and isolating paths, couple four ports within passivity limits, and apply wrapped linear phase or true time delay with insertion loss and passive noise. (#673)
- **Network Analyzer multi-mixer Single Conversion** — Single Conversion follows multiple mixers in series, accepts combiners and multi-port passives along the path, expands converted kT noise-figure coverage through image frequencies, and plots converted group delay with LO folds masked. (#674)
- **Frequency Planner candidate search, persistence, and report sections** — bounded, cancelable LO/IF candidate search ranks plans by in-band spurs and image clearance; planner and phase-noise inputs save in project container version 7 and render as design report sections with charts, CSV tables, and dependency manifest entries. (#675)
- **S-Parameter Viewer file sources and reflection plots** — adds an Add File source for any Touchstone `.s1p`–`.s9p` file, return loss and VSWR plot modes, and a square Smith chart with zoom and markers. (#676)
- **Antenna RX noise, polarization mismatch, and TX–RX links** — RX antennas accept radiated output from TX antennas, add noise temperature, polarization mismatch loss, and G/T readouts, and mirror RX behavior in RF Budget. (#677)
- **Amplifier AM-PM and operating conditions** — nonlinear models add AM-PM conversion and coherent distortion-product phases; amplifiers select temperature and supply conditions from AMP-F metadata with provenance and warnings. (#678)
- **Component clipboard and auto-layout** — Copy, Paste, and Auto Layout in the Edit and node context menus preserve links, groups, and file-backed state (including measured DSA assets and AMP/AMP-F tables) across projects, roll back cleanly on refusal, and lay out the graph left-to-right by longest path. (#680)
- **Touchstone metadata and curated library data** — Touchstone headers expose band, point count, reference impedance, and provenance metadata throughout the library browser, Inspector, Viewer, RF Budget, and reports, with band-coverage warnings; the built-in library adds curated Marki S2P data and the ADM-8344PSM. (#665)
- **MCP planner, synthesis, and report tools** — adds `frequency_plan`, `frequency_plan_edit`, `frequency_plan_export`, `filter_synthesis`, `filter_synthesis_export`, `pfb_filter_design`, `pfb_export_coefficients`, and `design_report_export`. (#679)

### Changed

- **RF Budget predictions** — alias-aware ADC folding, multi-conversion image noise, mixer spur/leakage and LO phase-noise stages, antenna RX noise, and amplifier conditions can change predicted noise figure, SNR, and spurious results; predictions without the new settings stay consistent. (#667–#669, #677, #678)
- **FTLC Windows build** — an experimental Windows FTLC toolchain builds the UI-free engine libraries and test executables; the supported GCC/Clang release toolchain is unchanged. (#663)

### Fixed

- **Directional coupler passivity** — coupled and through gains are clamped so no allowed coupling, directivity, and insertion-loss combination exceeds unity. (#673)
- **Converted group delay at LO folds** — phase differentiation is segmented at difference-mixer conjugations so samples at the LO are masked and edge folds do not corrupt neighbouring points. (#674)
- **Smith chart fit** — double-click fit is suppressed so the square complex-plane view and unit-circle framing hold. (#676)

### Documentation

- **Hosted user documentation** — the `docs/` pages deploy to GitHub Pages as a styled MkDocs site, and cover the new components, analyses, planner, filter synthesis, and agent tools. (#661, #662)

## [0.36.4] - 2026-12-18

### Changed

- **Test Flow runs** — a flow is validated and prepared once per session instead of once per row. Sweeps run about 2.5 times faster in the GUI-free harness. Every row starts from the state captured at session start, not from the previous row's restored state; results match unless a component's serialize-deserialize round trip is not exact. (#653)
- **Component Library search** — a search with no match explains how to refine it (spelling, part number, manufacturer, type, or description) and offers to clear the search. The replacement picker suggests **Include other types** when that filter is off. (#654)

### Fixed

- **Mixer models** — **ADL5387** noise figure is now 14.7 dB at 900 MHz (datasheet Rev. C), with RF range 30 MHz–2 GHz and LO 895.5 MHz. **ADL5801** is recorded as SSB at 900 MHz with LO 747 MHz (datasheet Rev. F) and RF range 10 MHz–6 GHz. Noise results that use these built-in parts change. Conversion gain is not yet corrected to the datasheet. (#649)
- **Spectrum Analyzer probe labels** — an unresolved input ahead of a connected probe no longer gives the plotted trace the wrong label or colour. With no connected probe, the Probes line reads `no connected probe`. (#650)
- **Agent port metadata** — `component_types` reports the same input and output ports as `circuit_get` for every built-in part. The Generator no longer advertises a nonexistent IN port. (#651)

## [0.36.3] - 2026-12-18

### Added

- **Properties popup** — press **E** over a component, or with one component selected on the focused canvas, to edit its parameters without changing the selection. The popup shares validation and undo with the docked panel. Press **Esc** or click outside to dismiss it. (#644)
- **RF switch models** — SPDT, SP3T, and SP4T switches can use a Touchstone response instead of fixed loss on the selected path. Optional output-referred P1dB and OIP3 model compression and third-order intermodulation on that path without changing isolation. (#641)
- **Digital step attenuator nonlinearity** — optional output-referred P1dB and OIP3 model compression and third-order intermodulation after the active code’s ideal loss or measured S21. RF Budget uses the effective intercept for ideal-stage intercept and headroom predictions while retaining nominal loss for gain and noise figure. (#642)

### Changed

- **Docked Properties** — common parameters lead, model and file controls are grouped, and labels and repeated fields stack when the dock is too narrow for columns. (#643)
- **Node Editor links** — links now use straight segments with sharp bends and a short straight run out of each pin. Hover, box selection, drag previews, and the minimap follow the same route. (#645)

### Fixed

- **S21 Profile step buttons** — clicking the `+` or `−` buttons for frequency or gain now updates the component. Previously, these clicks changed the field without applying the change to the profile. (#644)

## [0.36.2] - 2026-12-16

### Added

- **Eight Spectrum Analyzer probes** — plot up to eight traces with stable colours shared between the canvas and plot. The analyzer shows how many probe slots are in use. (#631)

### Changed

- **Component Library search and placement** — Add and Replace share exact-first search and part details. Add selects the new part in view without panning the canvas or placing it under the library window. (#634)
- **Component Library feedback** — see the effective definition and the result of Add, Replace, Save, Delete, and Refresh. Delete confirms the scope and path; library-root status and rejected definitions help diagnose missing or invalid Team libraries. (#633, #636)
- **Component Library authoring** — changing part type keeps metadata and compatible parameters. The form previews the save path and checks Touchstone attachments before saving, showing the port count and declared data origin when readable. Saved parts are revealed even when filtered out; saving a definition neither places a node nor changes circuit dirty or undo state. (#636)
- **Documentation demos** — the README and docs feature the TRS Pixel Lab hero and eight pixel-art episodes, with reproducible GIF checks and font provenance. (#635, #637, #638)

### Fixed

- **Component Library scope and resolution** — the Project library stays bound when switching graphs and follows project location changes without moving library files. Add and Replace use the same effective definition and refuse ambiguous matches; shadowed copies can be inspected without changing the circuit. (#632)
- **RF Budget library attachments** — an ignored Touchstone attachment no longer invalidates a stage whose model does not support it. (#633)

## [0.36.1] - 2026-12-14

### Changed

- **Graph activation and storage** — share cleanup when switching graphs or deleting the active graph. Simplify project-store ownership and share parsed records between Git History and the graph overlay. (#622, #626)
- **RF signal routing** — share multi-input change tracking and splitter and switch fanout logic. Unify the two-way combiner’s manual and Touchstone paths and share thermal-noise calculations with the four-way combiner while preserving each model’s arithmetic order. (#623, #629)
- **Inspector** — share RF switch controls and passive-component Touchstone file pickers while retaining each component’s visibility and validation rules. (#625)
- **RF Budget** — use existing cascade samples to attribute limit failures rather than copying the output series. (#624)
- **Agent tools** — share input validation and checkpoint finalization while keeping each tool’s validation order and checkpoint policy. (#627)
- **Spectrum Analyzer** — pass ordered probe records directly from the graph and remove redundant PFB pointer copies while retaining channel translation. (#628)

## [0.36.0] - 2026-12-14

### Added

- **Network Analyzer RF-to-IF sweeps** — Single Conversion measures the selected sum or absolute-difference product through one mixer, one RF stimulus at a time. Bypass paths and multiple mixers are unsupported. Converted kT noise figure includes image noise and requires exact, covered RF and IF samples; converted Y-factor and group delay are unavailable. Same Plane retains its existing measurement method.
- **Measured DSA states** — import a Touchstone response for each hardware code. Projects pin the imported bytes so circuit measurements and handoffs can be replayed without the original files. Unmapped codes have no measured response; RF Budget requires a pinned measured state. Projects saved with measured DSA assets require a reader supporting document v3 and container v6; ideal-only projects retain their existing format.
- **Design handoffs** — design reports distinguish live circuit measurements from RF Budget predictions, show model and data provenance, and export a JSON dependency manifest with hashes and portability diagnostics. Measured DSA reports identify the selected hardware code and verify the saved asset before marking it available.

### Changed

- **Receiver Requirements** — frequencies are edited in MHz without changing their stored Hz values. The editor aligns and wraps controls, shows sampled coverage, and lets you record that a live A/B path corresponds to a budget output without verifying either verdict. Measured verdicts require a Same Plane sweep; Single Conversion does not feed them. Verdicts apply to the available sweep samples, not every frequency between them.
- **RF Budget mixer noise** — supported single-conversion cascades now evaluate the upstream response at the image frequency and apply the configured image rejection once. Noise figure and noise-dependent predictions can change; wanted gain can remain available when image noise cannot be evaluated. The LO-side selector is a label, not a conversion or image-rejection control. Switch-bank predictions still omit leakage noise from other wired throws and now warn when that assumption applies.

- **Release validation** — automatic build and test validation now runs on release tags rather than pushes to master. The Linux AddressSanitizer run must pass before GitHub drafts the release.

### Fixed

- **Receiver Requirements keyboard focus** — opening the panel by shortcut selects its dock tab and starts keyboard navigation even when sibling tabs reappear.
- **S-parameter amplifier noise figure** — configured NF now contributes input-referred noise at 290 K using each bin’s S21 power gain. Existing projects keep their saved NF and gain, but noise floor, measured NF, and SNR can change when the stored NF is nonzero.
- **RF Budget library resolution** — duplicate parts follow library precedence; conflicting definitions at the highest precedence are reported rather than chosen arbitrarily.

## [0.35.4] - 2026-12-13

### Changed

- **Test Flow progress and cancellation** — runs show completed and total rows and can be cancelled during sample preparation or after the current row. Partial results are discarded; loaded component file data stays fixed throughout the run even if files change on disk.
- **Test Flow authoring and results** — edit measurements and their checks by row, inspect failed checks and unavailable measurements, and filter to failed rows. Narrow docks wrap the toolbar and let tables scroll horizontally.
- **Unsaved Test Flow drafts** — opening, reloading, or creating a flow now offers Save, Discard, or Cancel before replacing an unsaved draft.

### Fixed

- **Stale Test Flow results** — changing the committed flow or circuit clears previous results, preventing stale exports and design reports. View-only actions and uncommitted form edits preserve them.

## [0.35.3] - 2026-12-13

### Changed

- **Receiver Requirements** — measured results identify the Network Analyzer path and sweep coverage, explain incomplete measurements, and link to analyzer settings. Failed limits show the worst violating frequency and can open it in the analyzer. The panel distinguishes measured circuit results from RF Budget predictions, shows validation beside invalid inputs, clarifies mode copies and input level, and improves keyboard and large-font access to verdicts.
- **RF Budget** — failure details can open the matching frequency and mark the first cumulative limit crossing. Mode switches retain the output and nearest frequency where available; stage type changes warn before discarding settings or connections. Narrow-dock layouts, verdict and point-table access, chart labels, and signal-chain presentation are clearer.
- **Application icon** — Spectrum Bars artwork now identifies the app on Windows and Linux, including the Linux desktop installation.

### Fixed

- **Default font resizing** — resizing the default UI font keeps the same built-in typeface at every size.
- **Measured receiver path** — measurements reject a Point A output that does not feed the selected path, and analyzer results refresh when settings are edited.

## [0.35.2] - 2026-12-11

### Changed

- **Whole-component rotation** — Rotate 90° now turns ports with the component, and existing wires follow them without changing connections or the signal path. Rotations are saved and undoable; older projects retain their original port positions until rotated.
- **Mixer noise documentation** — the component library, Network Analyzer, and RF Budget guides clarify mixer noise-figure and image conventions, including limitations of the built-in mixer figures and analyzer readouts. Library values are not automatically converted between SSB and DSB conventions.

### Fixed

- **Real-domain mixer noise symmetry** — mixer noise translation now preserves symmetry on signed real-frequency grids, including DC and half-bin ties. Nonuniform-grid deposition conserves retained noise power; products outside the grid are clipped. Complex and nonnegative real grids retain their existing translation behavior.

## [0.35.1] - 2026-12-11

### Added

- **SP3T and SP4T switches** — new 1:3, 3:1, 1:4, and 4:1 switches route the selected throw with insertion loss and model isolation on the other paths. The selected throw is saved with the project; RF Budget and analyzer measurements follow the active path.
- **Four-way splitter and combiner** — new 1:4 and 4:1 components model passive loss and noise, with optional five-port S-parameter files. The RF Budget follows the selected splitter output.
- **RF Budget metrics by stage** — plot local and cumulative metrics along the selected output path at a chosen frequency, with explicit IP3 references. Long stage lists scroll horizontally to keep labels readable.
- **Test Flow SNR bandwidth** — optionally measure SNR in a bandwidth centred on the peak tone, including fractional noise-bin contributions. The panel and agent tool report the bandwidth and basis; existing flows retain full-grid SNR by default.
- **PFB coefficient export formats** — export the current design as indexed float64, int16, or sign-magnitude uint32 coefficients without changing simulator taps.
- **Help with filing issues** — open the GitHub bug-report template and copy a version and environment summary; the URL remains available if browser launch cannot be confirmed.

### Changed

- **Clearer project and canvas feedback** — non-modal notices report open, save, and reload outcomes, and the canvas explains refused connections such as occupied inputs and cycles.
- **Component library empty state** — an empty catalog now explains how to create or add parts, configure a Team root, and refresh, with Project and Global root locations.

## [0.35.0] - 2026-12-10

### Added

- **Antenna RX mode with path loss and received-power readouts** — an antenna now has a persisted **TX/RX** role chosen in **Properties**. TX is unchanged: it radiates, and its readouts stay EIRP and boresight power density. RX treats a generator's output as its EIRP input and applies **Path loss** per tone and noise bin — none, an explicit dB loss, or free-space loss from **Path Distance** (which varies with tone frequency) — and reports circuit-side received power instead of radiated quantities. The Inspector, hover summary, and probe legend follow the role: an RX probe labels its trace `received (circuit-side)` and reports received power, while TX keeps `radiated (isotropic-equiv.)` and the EIRP/density readouts; RX readouts pair the received power with the effective gain and path loss at the strongest input tone's frequency, and **Reference Distance** affects only the TX density display. RX inputs accept generator sources only — disconnect any other source before switching the role — and an invalid role switch is refused. In the RF budget an RX stage applies the path loss and reports its circuit-side received level (never EIRP), while a TX antenna stage keeps its **EIRP (dBm)** column. Antennas from existing projects keep TX behaviour. See [Node editing](docs/node-editing.md) and [RF budget](docs/rf-budget.md).
- **Reload Parts from Disk** — a save now warns, naming the part, when a project part file was changed outside the app and overwrites it with the open project's version (the default policy). **File > Reload Parts from Disk** adopts the external edits instead: the part files are re-read and validated before anything is applied, so a missing, corrupt, or invalid part leaves the open project untouched, an adopted edit is saved back so the project stays openable on its next start, while a project load on the same damage still fails closed and resets. The agent's `project_save` and `project_load` keep their documented overwrite and fail-closed semantics.
- **Test-flow selection saved with the project** — the Test Flow panel's selected flow is recorded in the project container and restored when the project reopens. The flow file stays a plain JSON file where it was saved: inside the project's folder the project references it by a relative path, outside by an absolute path with a non-portable flag, and the panel shows an amber note when the file sits outside the project (the project is then not relocatable as a unit). A flow file that has moved still restores the selection; the panel states why it could not be loaded.

### Fixed

- **Noise figure of generic S-parameter components follows S21 insertion loss** — the Amplifier in **S-Parameter** mode and the S21 Profile now derive their noise figure per frequency bin from the loaded S21: for a kT input the noise factor is `F = 1/G` with `G = |S21|²`, so each bin's figure equals its insertion loss at that frequency, a gain section holds the input's thermal floor instead of scaling it by its gain, and total output noise stays nonnegative. Until now the Amplifier applied its configured **NF** in S-Parameter mode and its hover reported that figure whatever the loaded file said; the **NF** field is now hidden in S-Parameter mode (the hover reads `NF follows insertion loss`), **Ideal** mode keeps its NF field, and the S21 Profile has no NF field. See [Amplifier](docs/amplifier.md) and [S21 Profile](docs/s21-profile.md).
- **Git History and the overlay diff read container projects** — the **View > Git History** summary and the graphical overlay now read a container project through its manifest and per-graph part files instead of the manifest alone, so summarizing or overlaying a v3+ project shows its real components rather than an empty graph; a revision whose declared part is missing, or whose container version this build does not read, is refused with the part or version named. Positions compare in grid space on both sides, so panning the canvas never reports a false move, and v1/v2 single-file projects keep working — including a legacy revision diffed against the container revision that upgraded it.

### Changed

- **Container format version 5: section parts and test-flow references** — a saved project's manifest now carries format version 5 (v0.34.5 wrote version 3). Version 4 moves the receiver requirements and the RF budget out of `document.json` into their own files in `<path>.parts/` while non-empty, so editing one section rewrites only that section's part file and the manifest (graph and document parts stay untouched, so edits to different sections merge cleanly) and an empty section stays omitted; version 5 adds the test-flow reference list that restores the Test Flow panel's selection (see **Test-flow selection saved with the project** above). This build reads manifest versions 3 to 5, so a project saved by the published v0.34.5 opens normally and upgrades to the current version on its next save, with the migration logged. A build that does not know a file's version refuses it at the format-version gate before restoring anything: the published v0.34.5 reads exactly version 3, so it refuses a container this release saves — naming the version instead of dropping its section or flow entries — and a project saved in 0.35.0 cannot be reopened in 0.34.5. Keep a copy of the pre-upgrade project file if you need to roll back.

### Documentation

- **Docs and skills pass for the container project format** — the root, app, and agent AGENTS contracts, CONTRIBUTING's new **Project File Format** section, and the `using-rf-sim-mcp` skill now match the implemented format: the manifest ladder and part split, `project_save`'s container write surface, and the position frames (the project file stores grid space; the agent's `circuit_get`/`circuit_edit` surface stays editor-space and includes the canvas pan).

## [0.34.5] - 2026-12-09

### Added

- **S21 Profile component** — a user-defined S21 gain table (frequency points + dB gains) applied through the S-parameter pipeline: linear-magnitude interpolation between points, nearest-edge hold and out-of-band marking outside the table band, no S11/S12/S22 contribution, and the passive noise rule on loss. The Inspector edits the point table and reads the applied gain at each input tone. See [S21 Profile](docs/s21-profile.md).
- **90-degree component rotation** — select components and press **R**, or right-click and choose **Rotate 90°** (also on the **Edit** menu), to turn the schematic symbols a quarter turn. Only the symbol turns: the connector sides, the wiring, the topology, and the signal path stay unchanged. The rotation is one undo step, is carried by duplicate, and is saved with the project as an optional `rot` key. See [Node editing](docs/node-editing.md).
- **Node-graph viewport persistence** — on Windows, the Node Editor's canvas pan is saved per project and per graph in session state and restored when the project or graph comes back; on other platforms it is not persisted. A viewport at the default position is not stored, and **Save As** carries every graph's viewport.

### Fixed

- **RF Budget sweep graphs stay on screen with a long stage list** — the sweep's plot height is now reserved before the worst-case table is drawn, so a budget with many stages no longer pushes the gain/NF plots past the panel bottom (where only a sliver of the plot area showed). The worst-case table takes what is left, keeps a header and a few rows visible, and scrolls its extra rows inside itself instead of moving the plots; the two plots sit side by side whenever stacking them would not leave room for a readable table — the default 760 x 800 panel included — so both graphs stay legible at any stage count.
- **Antenna hover fallback** — with no input tone the antenna node's hover summary now still names `S_boresight: --` (the radiated part reads unavailable) instead of dropping the radiated tail entirely, matching the documented hover contract.
- **Panning no longer marks the project dirty or shifts saved positions** — node moves are detected against a grid-space baseline, so a canvas pan only changes the view and never records a node move or dirties the project. The project file also stores node positions in grid space, so two saves under two different pans produce identical bytes and a project loaded while panned lands where the file says.

### Changed

- **v3 container project format** — a saved project is now a small container: a manifest file at the `.rfsim` path (format/version, a stable project id, the name, and the document part's file name and SHA-256) with the document and per-graph data in `<path>.parts/`, replacing the single-file store. Writes secure the manifest first, so an interrupted save leaves the previous container intact, and opening a v2 single-file project migrates it on the next save. Graph records carry stable ids; switching to another graph keeps each graph's data in its own part file.
- **Thinner spectrum-analyzer and S-Parameter Viewer marker lines** — markers draw as a 1 px hairline by default (selected or not) so a tone stays visible under and beside the line; identification stays with the marker's colour, dot, label, and the drag tool's end ticks.
- **Library panel labels: part number only, single-letter scope markers** — the library browser's row label is now the part number plus one single-letter scope marker — `[G]` global, `[T]` team, `[P]` project; built-in parts carry no marker — and nothing else: the description, the `[!]` validation marker, the `[DATA]` data-files marker, and the `[DUP]` shadowed badge no longer appear in the label. The hovered tooltip carries the full description, source, data files, issues, and the shadowed note, so no state is lost. Dropdowns and the type → manufacturer grouping are unchanged. See [Component library](docs/component-library.md).
- **Windows toolchain: MSYS2 CLANG64** — the Windows build environment moved from MINGW64 (GCC/libstdc++) to CLANG64 (Clang/lld/libc++). The release workflow's Windows legs compile with `clang++`/`clang` in the `CLANG64` MSYS2 environment, and the shipped runtime DLL set follows the compiler: `libc++.dll` + `libwinpthread-1.dll` (unwind support is inside `libc++.dll`, verified by import scan) instead of the libgcc/libstdc++ pair. `std::cyl_bessel_i` (a libstdc++ extension libc++ does not provide) is replaced by a local modified-Bessel-I0 series in the PFB Kaiser window, and the amplifier noise test's tolerance is a relative 1e-12 rather than bit-exactness. Locally verified under CLANG64: Release and Debug builds green and the full test suite passes in both configurations.
- **Dedicated Antenna widget** — the Properties panel's Antenna drawer is now its own editing surface (`AntennaWidget`): the gain, feed loss, polarization, and reference-distance fields keep their bounds and dirty/undo behaviour, a `TX`/`RX` badge pair shows the link-level direction per frame (a link into the input marks TX, a link out of the output marks RX; both may show on a bistatic node, and neither badge appears while the node is unconnected), and the `P_in`/`EIRP`/`S_boresight(R)` readout row stays. Badge colours use the shared status tokens.
- **CI** — the CI pipeline's tiered policy is documented in CONTRIBUTING.md: the master-push tier runs the AddressSanitizer build on every push that changes code, every release tag re-checks formatting and builds the two Release package legs (the patch fast path), and minor/major tags add the Linux Clang 18 and Windows CLANG64 Debug legs. scripts/AGENTS.md now names the `test_ui_font` exclusion behind `MINGW_TEST_CASE_TOTAL_FLOOR` (1797, matching `release.yml`).
- **CI** — the release workflow's package legs cache the MSYS2 toolchain and compile with ccache: the Windows legs pin the MSYS2 base environment (no `pacman` system-upgrade passes; the pinned installer release and the explicit install list in `.github/actions/build-and-test/action.yml` version the toolchain), and every leg now wraps C++ compiles in ccache (the same `-DCCACHE_PRESET=ON` launcher documented for local builds) with a per-compiler-and-build-type cache keyed like the existing FetchContent cache. A cold cache still produces the same binaries — cache contents never enter the build tree — so the artifacts attached to the release are unchanged.
- **CI** — the AddressSanitizer build and test moved from the release workflow to a new `master-push.yml` workflow that runs on every push to `master` that changes code: every code change is sanitized once before a tag is cut instead of during the release wait, and patch release tags no longer pay for an ASan run at tag time. The release workflow keeps the format check, the version/changelog validation, and the tag-class build and test matrix.
- **CI** — the Master push workflow skips docs-only pushes: `master-push.yml` now carries the same `paths-ignore` list as the Docs workflow (`docs/**`, `**/*.md`, the link gate and its self-test, and `docs.yml` itself), so a push touching only those files runs the Docs workflow's broken-link gate instead of the AddressSanitizer build and tests. A push that touches any other file still runs the sanitizer, and `workflow_dispatch` is unchanged.
- **RF budget antenna stage with EIRP** — the RF budget calculator gains an `antenna` stage type with the antenna's own parameters (`gain_dBi`, `feed_loss_dB`; mode overrides reach them like any engine state field). The stage applies the effective gain (`gain_dBi - feed_loss_dB`) and adds no noise of its own (its noise figure reads 0 dB and its NF share nothing), matching the engine's link semantics. The cascade reports the antenna stage's output level as **EIRP (dBm)** — the antenna's output tones are isotropic-equivalent radiated power — in the worst-case and per-frequency tables, the agent's `budget_get`/`budget_cascade` (`is_antenna`, `eirp_dbm`), and the design report's figures table and CSV. Without an input level the EIRP is unavailable, never attributed downstream of the antenna.

### Documentation

- **Docs sweep after the CLANG64 migration** — README.md's build instructions, CONTRIBUTING.md's patch-tag tier row and release-configure step, scripts/AGENTS.md's release-prepare configure stage, docs/install.md's Windows archive contents, and the bug-report compiler example now match the MSYS2 CLANG64 toolchain, the two-DLL shipped runtime set (`libc++.dll` + `libwinpthread-1.dll`), and `release.sh`'s `CC`/`CXX` compiler selection.

## [0.34.4] - 2026-12-07

### Added

- **Antenna radiated readout: hover, probe line, and reference distance** — the antenna node's hover summary and the Spectrum Analyzer probe list now show the radiated quantities of a probed antenna output: the port power `P_in`, the boresight EIRP (`P_in + effective gain`), and the boresight power density `S_boresight(R)` in W/m² and dBW/m² at an editable reference distance `R` (default 100 m, serialized with the component so it round-trips). The pin and the legend label the trace `radiated (isotropic-equiv.)` — the density lives only in the readout, never in the Spectrum bins.

- **Stable component identity in the project file** — every component now carries a stable GUID that survives saves, loads, undo, and graph switches. Loading an older project assigns GUIDs and the next save persists them. The Git History diff matches components by this identity before its parameter/position heuristics, so a component whose parameters changed completely still reads as one changed row instead of a removal plus an addition; a component removed and re-added reads as a real removal and addition.
- **Graphical overlay diff in the Node Editor** — after summarizing a diff in **View > Git History**, a new **Show overlay diff** checkbox overlays the older revision onto the live canvas: removed components draw as translucent red ghosts at their old positions with their removed links, changed components show an amber badge on the live node, moved components show a faint ghost at the old position with an amber moved cue, and added components show a green cue. A summary line names the compared revisions. The overlay is view state: not project data, not dirty, not undo, and it never writes to git; it re-classifies when the circuit changes or a new diff is summarized.

- **Clickable Git header label opens Git History** — the `Git: <commit>` label at the menu bar's right edge is now a click target: with a project open in a git repository, clicking it opens the **View > Git History** panel (and the Utility Space group when closed), like the Agent status indicator does. A click never closes an already-open history tab, and the label stays passive while no project is open.

### Changed

- **Git History folds position-only moves into a "moved" row** — a component matched between the two revisions with identical parameters at a different editor position now reports as one `> old -> new` table row carrying the old and new `x, y` positions in its detail, instead of reading as nothing (or, with changed parameters, burying the move in a `~` row). Position matching uses the project file's `pos` metadata and the existing same-type matching heuristic; a component with no position on either side never reads as a move, and a pair with any parameter change still reports as a parameter change.

## [0.34.3] - 2026-12-06

### Added

- **Git History panel** — a new read-only **View > Git History** panel in the Utility Space shows the recent commit history of the open project's repository (up to 200 commits) and, for any two chosen revisions, a structural summary of what changed in the `.rfsim` project file: components added or removed, parameter values changed, and links added or removed, per graph. Pick the two revisions, press **Summarize**, and the panel lists the differences with the chosen revisions shown beside them. The panel is strictly read-only — it changes nothing in the repository or the project — and it follows the project: opening, closing, saving under a new name, or switching graphs resets it, and a project moved out of (or back into) a repository is re-detected. Its visibility is remembered across sessions like the other Utility Space panels.

## [0.34.2] - 2026-12-06

### Added

- **Design Report opens with an executive summary and a schematic section** — the exported report now leads with an executive summary: a worst-status headline across the receiver-requirement modes and the test-flow checks, a per-mode verdict dashboard, and a table of contents linking to the requirements, budget, and flow sections. A new **Schematic** section embeds a plain overview of the graph plus one highlighted figure per budgeted mode, with the stages the mode's cascade traverses drawn in a wider accent outline and everything else dimmed. A mode whose cascade reaches no output is skipped, and a missing graph snapshot renders a not-available note instead of a figure.
- **Design Report plots read like instrument plots** — every `svgPlot` draws each configured requirement limit as a dashed reference line labelled with its value (Gain min, Gain max, NF max, Power min/max), widening the axis so a limit is always visible. Axes use nearest 1/2/5 major ticks at the step's own decimal resolution with minor grid lines in between, the legend moved below the plot as HTML rows, a series with no finite point vanishes from drawing and legend alike, and the noise-figure series draws dashed. An off-grid limit (a 5.5 dB gain minimum) labels at its own precision instead of rounding to the tick step.
- **Design Report prints cleanly and opens with a cover band** — **File > Export Design Report...** now opens the report with a brand-colour cover block carrying the title, project, version, and export time, and paginates for Print-to-PDF: A4 with light page colours, a `Design Review Report - <project> … Page x of y` footer, and tables and figures kept whole across page breaks. The 18-column budget stage table is transposed to one metric per row so it reads on paper without horizontal scrolling, and the test-flow cells list their conditions, metrics, and checks one per line instead of semicolon runs. Numeric columns everywhere use tabular numerals, and the report's fonts follow the app's font settings.
- **Shared UI colour tokens** — the app's colour palette (status colours, danger tokens, the node-editor canvas chrome, per-node-kind accents, and the design report's plot series colours) moved into one shared header (`core/include/ui_tokens.h`), consumed by the theme, the status colours, the node canvas, and the report's CSS variables, so a colour used in two places now has one source.

### Changed

- **using-rf-sim-mcp agent skill rewritten for accuracy** — the skill now documents graph discovery and `circuit_switch_graph` (index-not-name, error cases, epoch and checkpoint effects), the `{component, port}` addressing shape, the full budget figures-of-merit list including gain ripple, the frequency-plane scalars and image series in `budget_cascade`, and the timed-call rule (120 s deadline, BUSY's two causes). Verified against the agent sources, with a blind baseline/retest confirming the graph-switch and gain-ripple gaps closed.

## [0.34.1] - 2026-12-05

### Added

- **Installers set up the agent skills** — both install scripts now install the agent skills that ship inside the release archives (`.agents/skills/`) into `~/.agents/skills` (Linux) or `%USERPROFILE%\.agents\skills` (Windows), overridable with `--skills-dir` / `-SkillsDir` or the `RF_SIM_SKILLS_DIR` environment variable. On an upgrade only the skills the release ships are updated — files you added inside a shipped skill's folder survive, third-party skills are untouched, and nothing in the skills directory is deleted. An older release whose archive carries no skills installs with a note instead.
- **One-line installers attached to every release** — each release attaches `install.sh` and `install.ps1` beside the archives, so Linux installs with `curl -fsSL https://github.com/striderZA/Tiny-RF-Simulator/releases/latest/download/install.sh | sh` and Windows with `powershell -ExecutionPolicy ByPass -c "irm https://github.com/striderZA/Tiny-RF-Simulator/releases/latest/download/install.ps1 | iex"`. The scripts download the newest release archive, verify it against the release's `SHA256SUMS`, and install into `~/.local/share/rf-simulator` (Linux, with `~/.local/bin` symlinks) or `%LOCALAPPDATA%\rf-simulator` (Windows, with a user-`PATH` entry and a Start Menu shortcut); the piped form installs with the defaults only, so to pass options download `install.ps1` and run it with `powershell -ExecutionPolicy ByPass -File .\install.ps1 -Version X.Y.Z`. Upgrading with the same command keeps the files the simulator writes beside its executable (layouts, tutorial marker, extension trust, and on Windows the session state `app.ini`), so settings survive.

## [0.34.0] - 2026-12-04

### Added

- **Spectrum Analyzer measures channel power, ACLR, and occupied bandwidth** — **Channel Power** integrates the measured source's stored tones and noise density over a main channel and its lower and upper adjacent channels, reporting each band's power and the adjacent-channel ratio in dBc. **Auto centre** places the main channel on the strongest tone, or set a centre and the main/adjacent bandwidths and spacing by hand; overlapping or out-of-span bands are reported, never guessed. **OBW** reports the narrowest band holding a chosen fraction (default 99%) of the source's power. Both read true band power from the stored spectrum, so they do not move with RBW/VBW (integrating the RBW-normalized trace would overcount noise). The channel-power block is explicitly a tone-model surrogate — an adjacent-channel ratio for the modelled multi-tone signal, not a modulated-waveform ACPR, and it does not measure EVM or draw a constellation. The shared band-power helper also backs the test-flow band metrics, and both blocks are view state persisted like the harmonic and IM3 blocks.

- **Filter Designer synthesizes lowpass filters and exports S2P parts** — a new **View > Filter Designer** panel builds a shunt-first LC ladder as a Butterworth, Chebyshev type I, or Bessel lowpass, plots S21 (insertion loss) and S11 (return loss) from DC to three times the cutoff, and reports insertion loss at cutoff, passband ripple and variation, worst return loss, rejection at a chosen stopband, and group delay. A **Stopband** and **Rejection** target reports the minimum order that meets it. Chebyshev is odd-order only because an equal-termination lowpass ladder passes DC at unity; an even request builds a supported odd order and says so. **Export to Project Library** writes `<part>.s2p` (Touchstone v1.0, dense through the passband and log-spaced to 20 GHz so a placed part reads its real stopband) and a filter JSON entry under `rf-sim-libraries/filters/`, refuses to overwrite an existing part, and rescans the library so the part is ready to place. The panel is view state; the exported files are ordinary project-library files. The UI-free engine reports the same ladder the export contains, so the plot, metrics, and S2P agree.

- **ADC non-idealities** — the RF ADC gains **Full Scale (dBm)**, **Clip at Full Scale**, **Resolution (bits)**, **ENOB**, **Aperture Jitter (fs)**, **SFDR (dBc)**, and **Spur Order** in its Inspector, plus readouts for the ideal SNR, the jitter SNR limit at the current input frequency, the input backoff, and an over-range warning. Quantization noise follows `6.02·ENOB + 1.76 dB` over the Nyquist band, aperture jitter follows `−20·log10(2π·f_in·t_j)` and falls 6.02 dB per input-frequency doubling, an SFDR spur is placed at the aliased harmonic, and a tone above full scale is clamped and flagged when **Clip at Full Scale** is enabled. Clipping is opt-in and off by default, so a project that never enables it keeps its tones unchanged. All seven parameters save with the project; legacy files keep the clipping, quantization, jitter, and spur features off.

- **Generator noise temperature and Y-factor noise figure** — the Generator's Inspector gains **Noise Temp (K)**, the flat thermal floor it emits at every bin (`k · T`, default 290 K, with its ENR over 290 K shown beside it). The Network Analyzer gains a **Noise figure mode** selector: **kT (290 K source)** keeps the direct `P_noise,out / (G·kT)` figure, while **Y-factor** switches its synthetic source between 290 K and a hot state set by **Source ENR (dB)** and reports `NF = ENR − 10·log10(Y − 1)`. A 3.01 dB pad reads its attenuation and a pad-plus-amplifier cascade matches Friis in both modes. The mode and ENR are saved with the project; the analyzer's source is its own synthetic stimulus, so the generator's noise temperature remains independent.

- **Phase, group delay, and flatness across the S-parameter chain** — the S-Parameter Viewer's **Plot** selector switches between magnitude, unwrapped phase, and group delay, so a known delay line reads its own delay and a filter's phase ramp is continuous instead of wrapping at ±180°. The Network Analyzer gains a **Group delay** plot derived from the same measured tone phase, and the RF Budget's worst-case table reports **Gain ripple over the band** (the in-band peak-to-peak of the cumulative gain), also exposed as `gain_ripple_db` in the agent `figures` summary. All six S-parameter engines (amplifier, attenuator, ideal filter, equalizer, splitter, combiner) now apply the forward coefficient through one shared helper (`SParameterData::applyToTone()` / `applyToBinPhase()`), fixing the inconsistent per-bin phase in the amplifier, filter, and equalizer. The shared `common/group_delay.h` math unwraps phase, differentiates it, and measures in-band ripple.

- **Frequency Planner estimates phase noise and reciprocal mixing** — the panel gains a **Phase noise and reciprocal mixing** section with an editable single-sideband **L(f)** mask, a blocker table, an integration band, and a spot offset. It reports spot L(f), integrated noise, RMS phase, RMS jitter, phase-noise-limited SNR, and the reciprocal-mixing floor a blocker list creates in the IF channel. The planner's **LO** is the jitter carrier and its **IF bandwidth** is the channel bandwidth; with no blockers the result reads **Reciprocal mixing: no blockers**, not `0 dBm`. The section is view state: it does not enter the project, mark it dirty, or record undo. The UI-free `phase_noise` engine also publishes the shared aperture-jitter-to-SNR helper used by the later ADC work.

- **Test Flows sample tolerances and report yield** — a condition can now declare a `uniform`, `gaussian`, or `log_normal` distribution instead of explicit values, and a flow-level `monte_carlo` section (`samples`, `seed`, `sampling`) draws them deterministically. The sampler uses its own SplitMix64 streams and inverse-normal transform, so the same seed reproduces every row on every platform and a new seed changes them; Latin hypercube sampling stratifies each parameter. The panel gains a distribution editor, sampling controls, and a results view with yield, mean, sample standard deviation, p1/p5/p50/p95/p99, Cpk, a histogram per metric, and a pass/fail scatter of a parameter against a metric; the exported JSON and the agent `test_flow_run` reply carry the settings, per-row sample index, and statistics. Corner-only flows and their exports are unchanged. The panel's 10 000-row cap and the agent's 1000-row cap include samples.

- **RF Budget crosses a mixer and reports image noise** — the budget stage list gains **Mixer**, with LO, sideband, conversion gain, noise figure, input IP3, and image rejection. The cascade became frequency-plane aware: each mixer maps its input plane to `|f − LO|`, so the IF stages are evaluated at the IF and a two-conversion chain reports **RF → IF1 → IF2** with the cumulative gain and noise figure of the whole path. The image-noise term is `F_before × 10^(−IRR/10)` referred to the budget input (`NF_before − IRR` in dB above kT), so lowering image rejection from 30 dB to 10 dB raises it by 20 dB, and a 0 dB-NF first-stage mixer reads the classic 3.01 dB double-sideband noise figure. The signal-chain blocks and cascade tables show each stage's plane and a mixer's image contribution; the agent `budget_cascade` stages carry `plane`, `is_mixer`, `lo_freq_hz`, `image_rejection_db`, `sideband`, `input_frequency_hz`, `image_frequency_hz`, and `image_noise_db`. A chain with no mixer keeps one RF plane and evaluates unchanged.

- **Design Review Report exports the evaluated design** — **File > Export Design Report...** writes a self-contained HTML report plus a sibling CSV from the open project. The report carries the receiver requirements compliance matrix, each mode's RF budget cascade with its stage table, failed limits, worst-case figures of merit, inline SVG plots of output gain, noise figure and level, and the last test-flow result with its checks and verdict. NaN and infinite budget points read **unavailable** with their reason. The export is a snapshot: it does not change the project or mark it dirty, and it leaves out markers and hidden traces so the report reflects the evaluated design rather than the view.

- **Frequency Planner checks an LO/IF plan before the chain is built** — a new **View > Frequency Planner** panel reports the wanted IF, the image, the half-IF response, and every `m·LO ± n·RF` product up to an order limit. Enter the RF band, LO, side, IF centre and bandwidth, then read the response table, the spurious-response and product charts, and whether any non-wanted response lands inside both the RF band and the IF passband. **Two conversions** chains a second conversion and reports the paths that reach the final IF. **Export CSV...** writes the table. The planner is a calculator: it does not change the circuit, the project, or any simulation engine, and its inputs are view state.

- **Test Flows judge a result, not just record it** — the flow harness gains four metrics: `integrated_power_dBm` (tones and noise inside an optional inclusive band), `in_band_noise_dBm` (noise only), `peak_to_noise_dB` (strongest in-band tone over in-band noise), and `snr_dB` (strongest tone over the whole grid's integrated noise). `integrated_power_dBm`, `in_band_noise_dBm`, and `peak_to_noise_dB` accept `band_start_Hz`/`band_stop_Hz`. A new optional top-level `checks` array sets a `min`, a `max`, or both on a measurement named by `component:port:metric`; every row then carries a pass/fail verdict, the first failed check, and the exported JSON gains `check_summary`. A value exactly on a limit passes, an unreadable metric fails. The panel authors bands and checks, shows per-row **Pass/Fail** with a `Checks: n passed / m failed` summary, and `test_flow_run` returns the same verdicts. Existing flows without checks load and run unchanged.

### Changed

- **Utility Space is a native window** — on Windows (and other platforms with multi-viewport support) the Utility Space group now has a native OS title bar, resize borders, minimize and maximize boxes, responds to Windows snap (Win+Left, Win+Right, Win+Up), and its native close button closes the group, which **View > Utility Space** reopens. Its panels still dock, float, and move between the two windows. On a backend that cannot create separate OS windows (for example Wayland) the in-app title bar, move handle, and close button remain.

## [0.33.3] - 2026-12-03

### Added

- **RF Budget reports receiver figures of merit** — each output now carries MDS, input-referred noise floor, SFDR, DR2, DR3, output IP3, and output P1dB alongside the existing cascade. Input-referred IIP2 joins IIP3 using `1/√IIP2 = Σ √(G_through/OIP2)`, and the noise floor and dynamic ranges use the mode's SNR bandwidth: `MDS = kTB + NF`, `SFDR = DR3 = ⅔(IIP3 − MDS)`, and `DR2 = ½(IIP2 − MDS)`. Without an SNR bandwidth, or without a nonlinear stage for the dynamic ranges, the value is blank and names its reason. The **Worst case over the band** and **At one frequency** tables gain MDS, SFDR, DR3, and output P1dB columns, and the agent `budget_cascade` series plus the `budget_get` per-output `figures` summary expose the same values.

- **S-Parameter Viewer gains markers, zoom, and pan** — the plot now carries four markers, M1 through M4, each with its own checkbox and an analyzer-style vertical line. Drag a marker to the frequency of interest and the readout strip shows its frequency, magnitude in dB, and phase in degrees. Drag across the plot to zoom the frequency axis, **Reset Zoom** returns to the full span, and the middle mouse button pans; the magnitude axis stays auto-fitted. Markers, zoom, and pan are view state: they do not enter the project, do not mark it dirty, and are not undo.

- **Team library root shares a parts folder across a team** — the Settings window gains **Team library root**, with **Browse...** to choose a directory and **Clear** to turn the feature off. A chosen root is scanned on every library refresh between the project root and the Global root, and its definitions appear in the browser with a `[Team]` badge. The choice is saved in the cross-platform `settings.ini`, not the Windows-only `app.ini`, and an empty value means the feature is off.

- **Library parts name their source and can be deleted** — every library browser row now carries a source badge: `[Built-in]`, `[Project]`, `[Global]`, or `[Team]`. When two roots define the same type and part number, the higher-precedence copy wins and the other row is marked `[DUP]` with a tooltip note; clicking a duplicate row inserts the winner. Precedence, highest first: Project, Team, Global, Built-in, then extension data packs. Project and Global parts gain a **Delete** button whose confirmation names the part and states that its JSON and data files are removed from disk; Team and Built-in parts stay read-only.

### Changed

- **S-Parameter Viewer components stack in columns** — each added component now draws as its own column, side by side, so several stages fit in view without scrolling. A column wraps to a new row when the panel width runs out instead of overflowing, and selection and removal behave as before.

- **The project library root follows the project file** — `rf-sim-libraries` is now resolved beside the open project file instead of the folder the simulator was started from, and beside the working directory only when no project is open. The browser scan, **Save To: Project**, and the agent's project-scope library tools all use this root, so a project's own parts travel with the project.

### Fixed

- **File-dialog worker starts after its state is ready** — the background dialog worker is now started only after its queue, mutex, condition variable, and flags are constructed, removing a rare start-up crash that could take down the app or a test process at random.

- **Settings window fits its content at any UI font size** — the window now auto-fits its height to its content at a fixed width, so the font controls and preview stay above the fold with no scrollbar at the largest size on every platform.

- **Agent server explains why a client was dropped** — a client that does not send its hello before the deadline now receives an `AUTH_TIMEOUT` JSON-RPC error before the connection closes, instead of a silent drop, and a failed agent listener logs the exception detail rather than only the generic status.

- **Ideal Equalizer no longer gains above its reference** — the ideal gain profile clamps at the reference gain: with a positive slope, the curve above the reference frequency now flattens at the reference instead of climbing above it, so the equalizer only ever attenuates relative to its reference point. The slope stays visible below the reference frequency, negative slopes are unchanged, and the per-bin noise follows the same clamped profile.

## [0.33.2] - 2026-12-02

### Added

- **S-Parameter Viewer compares every linked component** — a new **View > S-Parameter Viewer** panel lists library parts and placed components that carry an S-parameter data file. Add several to overlay their S11, S21, and other traces, clear a component's box to hide all of its traces without removing it, or clear one S-parameter to hide only that trace. Legend labels and colours stay with each trace through every toggle. The viewer reads files through the same Touchstone reader as the components, and its list and toggles are view state, not project data.

- **Startup check for a newer release, with a title bar notice** — the simulator checks GitHub for a newer release once when it starts, using the same check as **Help > Check for Updates...**. When a newer release is available, the title bar at the top right shows **Update available: vX.Y.Z**; click it to open the release page in your browser. In a narrow window the notice shortens to **Update vX.Y.Z** or **Update**, or is hidden, so the build stamp and FPS stay visible. The check runs in the background, never delays startup, and fails quietly without a network connection (no window, no error). Turn it off with **View > Preferences > Check for Updates at Startup**; the setting is saved on Windows, and on Linux and macOS the check runs at every start.

### Fixed

- **Spectrum Analyzer legend labels stay with their traces** — probing several points no longer lets the probe selection order decide which signal a legend entry names. Each trace's legend label and colour now follow its probe identity (node and output), so adding or removing a probe leaves the remaining entries naming their own traces instead of shifting onto another signal, and the node canvas's probe rings keep their colours too.

- **Graph selector bar is always reachable** — the graph-management bar at the top of the Node Editor no longer floats as a screen-anchored overlay that could vanish (it pinned itself to the editor window's rect even while another dock tab was selected, and a collapsed state could stop it drawing for the rest of the session). It now draws as an ordinary row of the Node Editor window above the canvas: it is visible exactly while the Node Editor is visible, panning the canvas cannot carry it away, and its widgets always receive mouse input.

## [0.33.1] - 2026-12-02

### Added

- **Edit menu carries the node commands** — the Edit menu now holds Duplicate (Ctrl+D), Delete (Del), Select All (Ctrl+A), Align, Distribute, and Snap Selection to Grid, reusing the node context menu's commands through a shared dispatch so the two surfaces stay in sync. Delete stays canvas-scoped exactly as before; the new Ctrl+D / Ctrl+A keys act on the focused canvas.

### Changed

- **Tools > Extensions... opens the Extensions manager and external tools nest in a submenu** — **Extensions...** is now an action item: it always opens the Extensions manager (reopening a closed Utility Space group if needed) instead of toggling it. Extension-declared tool actions moved under **Tools > External Tools**, which shows a disabled "(no external tools)" placeholder while none are declared, so the Tools top level stays short as extensions grow.

- **Shortcut table and unified F1 toggle** — every global keyboard shortcut (File, Edit, and Help bindings) is defined in one table in the app source, so the strings shown on the menu items and the keys the handler accepts can no longer drift. F1 and **Help > How to Use** now share one toggle: when the Utility Space group is closed, either opens the group with the How to Use window shown; when the group is open, either flips the window and leaves the group alone.

- **Snap to Grid moved from View to Edit** — drag snapping is a node-editing mode, not a panel, so its toggle now sits in Edit below Snap Selection to Grid (TRS-21). It stays session-only and off by default.

- **Saved layouts live under View > Layout and the Settings menu is gone** — **View > Layout** now holds Load, Reset Layout (which returns the main window's panels to the factory arrangement; the Utility Space keeps its own layout), Save As..., and Manage..., and **View > Preferences** holds UI Font.... The Settings top-level menu is removed, leaving File / Edit / View / Tools / Help. The settings panel window and the Manage Layouts and Save Layout As windows are unchanged.

- **Node titles are abbreviated** — a node's canvas title shortens its type to the registry abbreviation, so **Amplifier 103** reads **AMP 103** and **SPDT Switch (2:1)** reads **SW 2:1**. A type with no abbreviation keeps its full label, and the node's tooltip still shows the full name on its first line.

- **Part numbers sit below the node body** — a library node's part number is drawn beneath its body instead of as a text row above it, so the node no longer grows by a row. The number is clamped to the body width and never widens the node.

- **Node frames are gone; hover brightens the body** — an unselected node no longer draws an outer frame or title rule, so the body alone marks the node. Hovering a body brightens its fill and draws a heavier inner outline. The amber selection outline is unchanged.

## [0.33.0] - 2026-12-01

### Added

- **Help > About TRS... window and Check for Updates moved to Help** — a new About window shows the app name, the version with the git build hash, and the license (Apache License 2.0), with a **Copy version** button. The update check moved from Settings to **Help > Check for Updates...**; nothing else in the menus changed.

- **Projects can hold several node graphs and save as one file** — adding a second graph (Add in the graph bar) no longer blocks saving: the project now writes version 2 of the file format, which stores every graph as a named record plus which graph is active. Receiver requirements and the RF budget stay shared across graphs. A project with one default graph still saves exactly as before; a renamed single graph or several graphs save in the new format. Version 2 files load in this version, and older releases refuse them with a clear message instead of silently loading an empty project.

- **Graph bar switches and manages graphs** — the Node Editor's graph bar shows the active graph's name and a dropdown of every graph in the project. Choosing a graph switches to it, and Add, Rename, Duplicate and Delete manage the list. Delete asks for confirmation. A rename or delete that is refused (a blank or taken name, the last graph, or a test flow run in progress) keeps its dialog open. A switch clears undo history and the editor selection, because each graph numbers its nodes from the start.

- **Agent lists graphs and switches them** — `circuit_get` reports the project's graphs and which one is active, and the new `circuit_switch_graph` tool switches the live graph. A switch is refused with `BUSY` while an agent test flow is running. The agent catalogue now has 19 tools.

- **RF Budget verdict names the stage behind each failure** — each failed limit gets its own line under the verdict strip, with the limit, its worst value and frequency, and the first stage in the chain that breaks it. This covers gain, noise figure, output power, IIP3, SNR and each out-of-band point.

- **RF Budget cascade shows the input level and SNR bandwidth** — a line under the Cascade selectors states the active mode's input level and SNR bandwidth. Without an input level the line reads amber and says output power and SNR are not predicted.

- **File > Open Recent and Close Project** — **File > Open Recent** lists the last 10 distinct project paths, newest first. Saving or loading a project moves its path to the top, and an entry whose file has gone is removed when it fails to load. **File > Close Project** (Ctrl+W) returns to an untitled project after the usual unsaved-changes check, so a later Save asks for a new path instead of writing to the closed file. The list is remembered between runs on Windows.

### Changed

- **Node connectors sit on the RF body's axis** — a plain node's input and output connectors now sit on the centre line of its body, drawn as rings at the node edges, instead of in the rows below the body. Two connectors on one side split the body height evenly. Port labels sit inside the body beside the symbol, and the node keeps its width. Collapsed group blocks keep their pin rows.

- **Plain nodes draw an RF-style body** — each plain node shows a filled body box, a stroked frame and a rule under its title. A selected node gets an amber outline and amber title, and hovering the body brightens its fill. Unselected titles keep the theme text colour. Node size is unchanged.

- **Destructive and draft edits follow one model** — removing an RF Budget stage asks **Remove stage?** with **Keep stage** and **Remove stage**, as Remove mode does. Receiver Requirements limits stay a draft until **Apply**; while a draft is pending the measured and budget results stay on screen in neutral colours under a note, so a draft never reads as applied.

- **One vocabulary and units across RF Budget and Receiver Requirements** — plot axes and cumulative tables name their unit, as in **Gain (dB)**, **Noise figure (dB)** and **Level (dBm)**. Ranges read `low to high`, and budgeted modes carry a `(budgeted)` tag in their Mode combos. The **NF max (dB)** field is now **Noise figure max (dB)**, dB values keep up to three decimals, and the out-of-band failure line says **Out-of-band suppression**.

- **RF Budget worst-case table sits above the sweep plots** — the worst-case-over-band table moves directly under the verdict. Each sweep plot is now at least 120 px tall, so at the default panel height the stacked plots run below the panel and scroll.

- **ImNodes pin moved to 2d0c280** — the node editor's ImNodes dependency is pinned to upstream master of 2026-10-18, which brings the ImGui 1.93 rounding names. The change is a dependency pin only.

### Fixed

- **The canvas notice is visible again** — the short message the Node Editor shows at its bottom-left after a removal ("Removed Amplifier · Ctrl+Z to undo") and after undo or redo ("Undo: …", "Redo: …") was drawn under the node canvas, so it was never seen. It now paints on the canvas itself, above the grid and the nodes, with the same text and Ctrl+Z hint.

- **Receiver Requirements Overall can read Pass with SNR enabled** — the measured Overall used to stay Incomplete forever once an SNR limit was set, because the measured view has no SNR series. The measured Overall now covers gain, noise figure, output power and IIP3; an SNR limit shows **Budget prediction** on its measured row and is judged by the RF Budget prediction, which still includes SNR. A mode whose only limit is SNR still reads Incomplete.

- **RF Budget verdict strip and Receiver budget table scroll in a narrow dock** — the verdict strip and the Receiver Requirements **Budget prediction** table scroll sideways when the dock is narrower than their columns, so the SNR and out-of-band columns stay reachable instead of clipping.

- **Cascade selectors fit their labels** — the Mode and Output selectors were sized without their labels, so at a 480 or 540 px dock the Output selector ran past the window edge. It now wraps to its own line there and stays inside the window.

- **Receiver measured Limit and Observed cells wrap** — the measured result table wraps its Limit and Observed text inside the columns instead of clipping it, so a 443 px dock shows the full range.

- **RF Budget stage source combo fits its label** — the source combo is as wide as its widest label, where it used to be a fixed 74 px that cut off **Idealized**. Long part and feed previews are elided like block names, with the full text in a tooltip.

- **Single-sided noise folds +3 dB on mixer chains** — in the Spectrum Analyzer's Single-sided view, a generator-to-mixer chain read the same single- and double-sided noise at +10 GHz (LO 15 GHz), and +1.25 dB instead of +3.01 dB at +5 GHz (LO 1 GHz). The mixer's output has empty or uneven bins at −f, and the fold read them. Each folded bin now reads twice its own noise density, as real noise is symmetric, so these chains read +3.01 dB, and a flat real floor reads +3.01 dB on any grid. The exact −73 dBm figure from the report is not reproduced; the chain shows the reported pattern (single equal to double). The mixer's own output asymmetry is not fixed here and still shows in the double-sided view. Complex-baseband (ADC and PFB) traces are unchanged.

- **PFB channel bandwidth is the −3 dB width, so it no longer reads above ENBW** — the inspector and the channel overview showed the nominal `Fs/M` (12.5 MHz at Fs = 400 MHz) as the channel bandwidth beside ENBW (10.94 MHz), which made ENBW look lower than the channel bandwidth. They now show the channel's −3 dB width (10.94 MHz at the default), and ENBW is 0.02% above it. The channel support stays ±Fs/M. The ENBW integral also gave its two end points full weight, which overcounted it by 0.13% at K=1, β=8; it is now a trapezoid. The shipped default is unchanged. Tests check ENBW and the −3 dB width against independent integrals on a grid of M, K and β.

### Documentation

- **RF Budget stage list and Overall wording match the code** — the RF Budget overview now names all nine stage types (it omitted the Digital Step Attenuator and SPDT Switch (2:1)), and the budget's verdict strip states how its Overall counts SNR and out-of-band suppression. The Receiver Requirements page states the measured Overall rule: it covers gain, noise figure, output power and IIP3, and an SNR-only mode reads Incomplete.

- **Feature GIFs in `assets/gifs/`** — short captures of the real app for the node editor, Spectrum Analyzer markers, harmonics and IM3, single-sided spectrum, and the RF Budget. `assets/gifs/README.md` lists each clip and how it was encoded.

## [0.32.2] - 2026-11-29

### Changed

- **PFB channel output is a real channel-relative spectrum** — the PFB's first Spectrum output now carries the active channel as a complex-baseband block centred on 0 Hz instead of an absolute-frequency slice of the input. Its bins span exactly the channel's output rate (`ratio · Fs / M`), derive their count from the channel's input-grid resolution (rounded, so 2x doubles the bin count at the same spacing), and fold input bins and tones with their filter weights; a tone at the channel centre reads 0 Hz, and an input edge tone folds to its alias. Noise stays a power spectral density on the new grid, so integrating the output bins reproduces the channel's weighted input-bin power, and a channel with fewer than two input bins still reads unavailable. The Spectrum Analyzer shifts a probed channel output back to the active channel centre for its trace, markers, peaks and readouts and marks the active channel on both PFB outputs.

- **Agent and Test Flow report PFB channel frequencies as offsets** — on a PFB channel output (port 1) the agent `measure_port` tool reports its tone and peak frequencies as offsets from the active channel centre, and the Test Flow `peak_freq_Hz` metric does the same. The PFB full-band output (port 2) keeps absolute frequencies.

- **PFB oversampling changes only the output rate** — **Sampling Ratio** 2x no longer widens the channel. A centre tone no longer appears about 6 dB down in both neighbouring channels, channel noise power no longer rises 3.01 dB, and the channel filter, ENBW and adjacent-channel rejection are the same as at 1x; only the channel output rate doubles. The Filter Calculator now names the bound PFB's ratio and states that its rejection basis is the same at 1x and 2x.

- **PFB channel views: overview and selected channel** — the **PFB Channels** window replaces the 4×4 Channelizer Grid. It shows one bar per channel, for all M channels fitted to the window width, above the selected channel's spectrum in dBm/Hz against offset from the channel centre. The nominal passband is shaded, and every tone is a stem that stays inside the axis, so a tone is never clipped. A channel with no noise estimate shows its tones, with a note. Changing the active channel or the sampling ratio resets the view.

- **Live IQ window removed** — the PFB IQ Plot window and its `iq_plot` library are gone. Its trace was one static block repeated over time, not a signal, because the channelizer has no time-domain model. The **Show PFB Channels** checkbox in the PFB's Properties panel reopens the channel window.

- **Spectrum Analyzer reference level reaches +60 dBm** — the **Ref (dBm)** field now accepts up to +60 dBm instead of +10 dBm, and the plot's Y axis follows it, so high-power chains can be viewed without clipping the top of the display. **Min level (dBm)** keeps its −174 to +10 dBm range, and the two fields cannot be driven into an inverted or blank axis: an edit that would put **Ref** at or below **Min level** (or **Min level** at or above **Ref**) is ignored until the other field is moved. The shared +10 dBm limit is unchanged for the signal generator and inspector tone amplitudes and for the receiver requirements input level.

### Fixed

- **PFB full-band output keeps input tone levels, and the PFB SNR ignores stopband leaks** — a tone on a channel edge (an even-M DFT bin, the default grid alignment) read 6.02 dB low in the full-band output, so a −30 dBm 0 Hz tone showed −36.02 dBm. Each covering channel's copy now has its response divided back out, so the full-band tone reads its input level. The full-band output is labelled **(channelized reconstruction)** in the Spectrum Analyzer legend and the inspector. The PFB SNR (node hover and inspector) counts only passband tones within `Fs/(2M)` of the channel centre, so an empty channel beside a strong tone reads unavailable (`--`) instead of a negative SNR, and the hover and inspector state the definition.

- **PFB channel window titles follow their PFB** — a PFB's **PFB Channels** window was titled by its position in the list, so adding or removing a PFB renamed the other windows. Each title now carries the PFB's id and stays put.

## [0.32.1] - 2026-11-28

### Added

- **Check for Updates and an update script** — **Settings > Check for Updates...** asks GitHub for the newest release and reports **You have the newest version (X.Y.Z).** or **vX.Y.Z is available.** with the release page, a **Copy release page** button, and the running version. The check runs in the background and uses `curl` or `wget` on `PATH`; when neither is installed, or the network or request fails, the window names the reason instead of failing silently. **The app never checks on its own**: there is no check at startup, no timer, and no first-run prompt, and the app never downloads or installs anything itself. `scripts/update.sh` installs a release by hand on Linux and Windows: it downloads the newest platform archive, verifies its shape and the published SHA-256 checksum when there is one, refuses to run while the Windows app is open, stages the files, keeps the previous ones in a `.rf-sim-backup-<date>-<time>` folder beside the app, and prints the result and the rollback path. `--dry-run` verifies without changing anything, and the script's own test runs it offline against fixture archives.

- **Single-sided spectrum view** — the Spectrum Analyzer gains a **Spectrum** list beside **Reset Zoom** below the plot, with **Double-sided** (the default, as before) and **Single-sided**. Single-sided folds the negative-frequency half of a real-domain trace onto the positive half and starts the axis at 0 Hz, so a real −3 dBm tone at 100 MHz reads −3 dBm at +100 MHz instead of −6 dBm on each side. Coincident tones add as phasors, and independent noise adds as power, so a flat real noise floor reads about +3 dB per bin. Complex-baseband (ADC and PFB) traces have no negative-frequency image and are drawn unchanged, and the panel says so. Peak, the markers, the peak table, the harmonic and IM3 measurements, and the average noise level read the folded trace, and changing the mode clears the hold history. A span that ends at or below 0 Hz is flagged in amber rather than drawn as an inverted axis, and a marker on a negative frequency moves to its folded image when Single-sided is selected. The mode is view state and is not saved with the project. The agent `measure_port` output does not change with the view.

- **Splitter S-parameter mode** — a splitter can load a 3-port Touchstone file (`.s3p`) and drive both outputs from the measured response instead of the ideal −3.01 dB split. Tick **S-parameter mode** in the splitter's Inspector and browse to the file: port 1 is the input, ports 2 and 3 are the outputs, each output's tones are scaled and phase-shifted by its S-parameter (`S2,1` and `S3,1`), and each output follows the passive noise rule `|S|²·noise_in + kT(1−|S|²)` per bin, so a flat −3 dB file reproduces the ideal split exactly. A file that fails to load or is not 3-port keeps the splitter on its ideal model, and the inspector reports the failure. The mode and file persist with the project, out-of-band tones and bins are marked in S-parameter mode, and the Component Library can author splitter parts with an S-parameter file.

- **Settings menu with a UI font picker** — the menu bar gains **Settings**, between **Tools** and **Help**. **Settings > UI Font...** opens a Settings window that lists **Default (built-in)** and every monospaced font the system has installed, sorted by name, each once. Pick a family and it applies to the whole interface at once, with a preview of its name and a sample line in that face. The choice is saved in `app.ini` on Windows, so the next start uses it. A saved font that is no longer installed, or cannot be read, falls back to Default with a note in the Settings window, and the saved name is kept so the font returns once it is installed again. The font list is read from the system on Windows, and through fontconfig on Linux, where that path is untested and the choice is not saved between runs.

- **UI font styles, bold text, and size** — **Settings > UI Font...** now separates the family from its style. Choose a **Style** from the faces the family has (Regular, Light, Italic, Bold Italic, and so on), and the style sets the body text. **Bold text uses** offers **Bold**, and **Medium** where the family has a Medium style. The **Font size** slider sets the size from 10 to 24 px at 100% scale and applies to the whole interface, including Default. While the slider is held, the atlas rebuilds once, when the value settles or on release. A family with no Bold style uses its Regular style for bold text, and the Settings window says so in a note. The style, bold choice, and size are saved in `app.ini` beside the family. A preference saved by the earlier version (family only) loads as that family's Regular and Bold at the built-in size, and a saved style or size that is no longer valid falls back to the nearest valid choice with a note. Default restores the built-in font, style, and size. Styles are read per family through DirectWrite on Windows; the fontconfig path on Linux is untested.

- **Style list shows every face** — on Windows each family's faces come from DirectWrite. A family whose platform names several weights alike lists each one under its own label (for example Regular (100)), and every label applies its own face. A variable font appears as one row, at the weight its file draws by default. Its other named weights are not offered, because the simulator draws the file's default instance. Identical copies of a font file are one row. A family whose italics are separate files, such as SF Mono, offers its Italic styles.

### Changed

- **Saved layouts move into the Settings menu** — the whole Layouts group now sits under **Settings**, below **UI Font...** and a separator: **Load** lists the saved presets, then **Save As...** and **Manage...**. **View** no longer has a **Layouts** entry, so the menu shows no empty submenu when nothing has been saved; with no saved presets **Load** is left out rather than drawn empty. The save, load, and manage windows, the named-layout list, and the menu wording are unchanged; only where the items live moved.

- **Text-sized widths in the receiver requirement fields, PFB calculator readout, and Spectrum Analyzer marker selector** — the receiver requirement numeric fields, the Filter Calculator's second readout column, and the Spectrum Analyzer **Marker** selector size from the measured text of a sample value instead of fixed pixel offsets.

- **Two-column Spectrum Analyzer configuration** — the fields above the plot (Start and Stop, VBW, RBW, Trace Mode, Avg Count, Ref, Min level, and the **Measure on** list) sit in two columns once the panel is about 428 px wide at the default font, so the block is about a third shorter and the plot takes the room back. That covers the usual 440–500 px utility-group width. A narrower panel keeps the single column with the same fields in the same order. The **Start Frequency (MHz)** and **Stop Frequency (MHz)** captions are now **Start (MHz)** and **Stop (MHz)** so both columns fit. No control, range, or behaviour changed.

## [0.32.0] - 2026-11-26

### Added

- **Spectrum Analyzer IM3 measurement** — tick **IM3** beside **Harmonics** to measure the two fundamental tones on the selected **Measure on** source and their third-order products at `2*f1-f2` and `2*f2-f1`, each with frequency, level, and dBc relative to the fundamental it is nearest, plus a **TOI (est.)** output-intercept estimate. The two strongest tone-like peaks are auto-detected (a real-domain `+-f` image counts as one tone; a one-sided complex-baseband trace may name two negative-frequency tones), or tick **Use M1 and M2 as tones** to use the two markers. Fewer than two tones reads `Need two tones`; a product outside the span reads `outside span`, one the RBW or bin spacing cannot separate reads `RBW too wide` or `grid too coarse`, and one below the noise floor reads `not found`. The block follows the measurement source, trace visibility, and the hold modes, and its show/hide state persists between runs on Windows without touching the project.
- **Spectrum Analyzer harmonic measurement** — tick **Harmonics** beside **Peak Table** to measure the fundamental on the selected **Measure on** source and its 2nd and 3rd harmonics, each with frequency, level, and dBc relative to the fundamental. The fundamental is the strongest tone-like peak clear of the noise floor — a raised noise band is not named as one — and on a one-sided complex-baseband ADC or PFB trace a negative-frequency tone is measured at its own frequency. Or tick **Use marker as fundamental** to take the selected marker's frequency instead. A harmonic outside the current span reads `outside span`, one the RBW or the bin spacing cannot separate from its neighbour reads `RBW too wide` or `grid too coarse`, a missing one reads `not found`, and a trace with no clear fundamental says so instead of guessing. The measurement reads the same jitter-free trace as **Peak** and the markers, so it follows trace visibility and the Max Hold, Min Hold, and Video Avg modes, and its show/hide state is view state that persists between runs on Windows without touching the project.
- **Spectrum Analyzer peak table** — **Peak Table** beside the marker controls shows or hides a table of the up to five strongest peaks of the **Measure on** source, strongest first, with each peak's frequency, amplitude, and frequency and dB offsets from the strongest peak. Clicking a row highlights it and moves the selected marker (**M1** to **M4**) onto that peak, switching the marker on if needed; **Prev Row** and **Next Row** step through the rows with wrap-around and move the marker the same way. The table follows the measurement source, trace visibility, and the Max Hold, Min Hold, and Video Avg modes exactly as **Peak** does, and its show/hide state is view state that persists between runs on Windows without touching the project.
- **Measure on one probe in the Spectrum Analyzer** — the panel gains a **Measure on** list. **All visible** keeps today's combined readout; picking a probe scopes **Peak**, **Average noise level**, the markers, **Snap to Peak**, and **Next Peak** to that probe's own trace and frequency grid while every trace stays plotted. Hiding the chosen trace or removing its probe falls back to the visible traces with a readout that names the reason, and showing or probing it again resumes the selection. The selection is view state, so it does not mark the project dirty.
- **Spectrum Analyzer markers** — **View > Spectrum Analyzer** now has four markers, **M1** to **M4**, in distinct colors. Drag a marker line or its dot along the trace, or Ctrl+click the plot, to move it; the compact readout strip under the plot updates live with each enabled marker's frequency and amplitude. **Marker** picks the marker that **Snap to Peak** and **Next Peak** act on, **Delta (vs M1)** makes a marker read its frequency and dB offsets from the reference marker M1, and **Marker Table** shows or hides a table with absolute and delta values. Markers use the same visible-trace, Max Hold/Min Hold, and Video Avg values as **Peak**. They are view state, not project data: they do not dirty the project, and they persist between runs on Windows with the window state.
- **Built-in component library expanded to 62 parts** — the starter catalogue under `component_data/library` now covers common RF chains end to end: 18 filters (low-pass, high-pass, band-pass, and band-stop from 37 MHz to 19 GHz), 11 amplifiers (LNAs, gain blocks, and driver amplifiers), six fixed attenuators, two digital step attenuators, five 2-way splitters, four 2-way combiners, six mixers, four equalizers, and six ADCs. Every definition loads with no validation issues and inserts with its datasheet-typical parameters; `AM1143` remains the only part with a Touchstone file, which is a synthetic placeholder, so every other part starts on its ideal model. The Component Library page lists the shipped parts.
- **The built-in component library ships with the release downloads** — the Linux tarball and the Windows zip now carry `component_data/library` beside the executable (inside `rf-simulator-windows/` on Windows), so a fresh download lists the 62 built-in parts without copying anything from a source checkout. The release workflow fails when a packaged archive is missing the library, malformed definitions, or a declared S-parameter file.
- **Digital Step Attenuator component** — the component menu gains a **Digital Step Attenuator**, the fourteenth component type. An integer digital code selects the applied attenuation, `reference insertion loss + code × step size`, with a bit depth of 1 to 16 (the code runs 0 to 2^bit_depth − 1), a step of 0 to 20 dB, and a reference insertion loss of 0 to 30 dB; lowering the bit depth re-clamps the code into the new range. The Inspector drawer edits the bit depth, step size, reference insertion loss, and code, and the node uses the attenuator's passive model (tones drop by the applied attenuation and output noise adds `kT(1−G)`) with the attenuator symbol and a variable-element arrow labelled **DSA**. It is offered as an **RF Budget** stage type, and the built-in library adds the Mini-Circuits `ZX76-31R5A-PN+` (6 bits, 0.5 dB step, 1.4 dB zero-code insertion loss, DC-4 GHz).

### Fixed

- **Existing catalogue entries now match their datasheets** — `MFLP-00033CSP1` is a Marki Microwave 19 GHz low-pass filter, `AM1143` is a Mercury Systems 20 MHz-6 GHz driver, `ATN01-0040PSM` is a Marki 1 dB DC-40 GHz MMIC attenuator, `MPD-0226CH` is a Marki 2-26.5 GHz divider/combiner, `M1-0218` is a Marki 2-18 GHz mixer rather than a combiner, `MEQ0-20ASM` is a Marki 0-20 GHz negative-slope equalizer, and `ZAD-1-1+` covers 0.1-500 MHz. The undocumented `M1-0002`, `BFC-160+`, `RC-10-10+`, `ZFSC-2-1G-S+`, and `EQ-12` entries are replaced by the real `PD-0R510`, `RBP-160+`, `RCAT-10+`, `ZFSC-2-2500-S+`, and `EQY-15-24+` parts.

### Changed

- **Utility Space is always its own window** — the second docking group is now a separate top-level window beside the main one even when the display is too narrow for it to fit, instead of becoming a pane of the main window. **View > Utility Space** opens and closes it, its docked panels hide and return with it, individual panels still float and move between the windows, and its position and size persist in the layout ini and named layouts.
- **RF budget reads as a horizontal signal chain** — the **View > RF Budget** stage table becomes a left-to-right strip: the budget input on the left, one compact block per stage (type, source with the part picker or idealized **Params...** editor, one inline feed combo per input port, rename/remove), the outputs on the right, joined by flow arrows. The strip scrolls horizontally when the dock is narrower than the chain, so the signal-flow reading survives any dock width. The **Feeds...** modal is gone — the per-port feed combos sit inside each block, with an unfed port drawn as a warning — and the mode-override and cascade selector rows are compacted to one line each.
- **Compact Receiver Requirements view** — the panel's one-field-per-row stack becomes responsive flowing rows: each metric is one row led by its enable checkbox, fields join the line only while they fit (trailing labels included) and wrap otherwise, so nothing clips off the right edge of a narrow dock, and the mode selector and name field stretch to the dock instead of fixed widths. Out-of-band rows gain an n/16 counter, a computed absolute-frequency note per point, a small Remove point button, and the rule as a tooltip instead of two standing hint lines. Above 980 px of content width the limits form and the measured/budget results sit side by side (mirroring the RF Budget view's over-a-threshold arrangement), so the verdict stays visible while limits are edited; below that the view stacks and keeps the same-frame result after Apply. Control labels, the mode-control disabled scope, and all project-file and agent behavior are unchanged.

## [0.31.3] - 2026-11-19

### Added

- **Utility views get a second docking group** — a **Utility Space** window opens as its own OS window (multi-viewport) beside the main one, clamped onto the screen when the display is too narrow for it to fit beside, and holds the auxiliary panels together: Receiver Requirements, RF Budget, Filter Calculator, Test Flow, Agent, How to Use, and Extensions. They open docked there by default instead of floating one by one over the main window, and every view still docks, floats, and moves between the two groups freely. The group itself can be docked into the main window or dragged back out, and cannot be closed or collapsed, so a panel reopened from its **View** item is always visible. Both groups' layouts persist in the layout ini and in **View > Layouts** named presets; the View menu groups the instrument toggles ahead of the utility toggles behind a separator.
- **Tutorial covers the recent features** — the guided tutorial gained steps for undo and redo, align/distribute and snap-to-grid, library part authoring with live refresh, in-place part swapping, named receiver requirement modes with out-of-band suppression and SNR limits, the RF budget stage table with **Budget this mode**, Test Flow authoring, and the MCP agent interface. Each new step says "Open View > <panel> if it is not already on screen" — View items toggle and visibility persists, so a bare "Open" instruction would close an already-open panel; the tutorial start keeps opening only the core panels. The guided-tutorial page follows the new fifteen steps.
- **User documentation moves to a plain `docs/` folder (#192)** — the MkDocs manual under `manual/pages/` is absorbed into a flat `docs/` folder of topic-per-file pages in vanilla Markdown with relative `.md` links, browsed directly on GitHub from a `docs/README.md` index. New pages cover node editing, undo/redo, the Spectrum Analyzer, Network Analyzer, Power Meter, Receiver Requirements, the RF Budget, the Component Library, and Test Flows, continuing the manual's planned coverage; the absorbed install, tutorial, amplifier, and agent pages move across with their absolute GitHub links made relative. MkDocs, `requirements-docs.txt`, `manual/required-pages.txt`, and the GitHub Pages publishing are removed: `.github/workflows/docs.yml` now runs `scripts/check-docs-links.py` as a broken-link lint that also requires every page to be linked from the index, and nothing is published. Pages stay strictly generator-free Markdown, so a site generator can be wrapped around the folder later without touching content. The previously deployed GitHub Pages site keeps serving its last build until Pages is disabled in the repository settings.
- **Flow diagrams in the user docs** — the Spectrum Analyzer, Receiver Requirements, RF Budget, Test Flows, Undo and Redo, and Agent pages gain Mermaid flow diagrams that GitHub renders in place: the analyzer's signal path from the source through the component chain and the probe to the trace, the receiver-requirements verdict path where a violated limit fails a metric before coverage is judged, an example of valid stage and input wiring with a splitter feeding a stage and a second output, the budget record → cascade → verdict flow, a test flow's draft → validation → run → export path, the undo history model, and the MCP request path from the client through `rf-sim-mcp` to the simulator. Each diagram keeps Mermaid's default styling, so it reads the same in GitHub's light and dark themes.

### Changed

- **The README demo video plays for signed-in GitHub users** — the front-page video embed is now a plain GitHub attachment link instead of a raw HTML `<video>` tag.

## [0.31.2] - 2026-11-17

### Added

- **Undo and redo** — Ctrl+Z undoes and Ctrl+Shift+Z or Ctrl+Y redoes the last editor change, up to 100 steps. The **Edit** menu names the step it will undo or redo. Undo covers component adds and removals, links, parameter edits, probes, groups, node layout, library-part swaps, receiver requirements, RF budget edits, network analyzer points, and agent tool calls (one step per call).
- **Removal notice** — removing a component shows a notice that names it and reminds you of Ctrl+Z.

### Changed

- **Delete acts only while the Node Editor has focus**, and never while a text field or popup owns the keyboard.
- **Destructive controls** use one danger style and sit last in their rows. The Properties panel has one **Remove** in its header in place of the per-drawer **Delete** buttons.

### Fixed

- **Windows configure accepts a native MinGW-w64 prefix** — the MinGW runtime DLL lookup now runs `cygpath` only when `MSYSTEM_PREFIX` is an MSYS path such as `/mingw64`. A standalone MinGW-w64 toolchain that exports `MSYSTEM_PREFIX=C:/mingw64` configures without `cygpath`, which only an MSYS2 shell provides. The unset-variable error now names both supported forms.
- Pressing Delete while typing in a Properties field deleted the selected node, with no way to undo it.

## [0.31.1] - 2026-11-12

### Added

- **Out-of-band receiver requirements** — a requirements mode's format-3 config accepts up to 16 `oob_suppression` points anchored to the band edges (`{anchor, offset_hz, min_db}`). The RF budget verdict fails unless the cascade gain at a point is at least `min_db` below `gain_min_db`; deep suppression is judged on the unfloored gain. The points round-trip through project files and `requirements_edit`, and the budget view shows an OOB column. The live Receiver Requirements measurement stays in-band-only.
- **SNR limit for receiver requirements** — a requirements mode's format-3 config accepts `snr: {min_db, bandwidth_hz}`. The RF budget computes output SNR at each in-band point as the input level minus thermal noise (kTB) at `bandwidth_hz` minus the cumulative noise figure, and the verdict fails when any point falls below `min_db`. The limit needs an input level; without one the verdict is Incomplete. The live Receiver Requirements measurement shows SNR as Incomplete, since it has no SNR series. The limit round-trips through project files, `requirements_edit` and `budget_get` accept and report it, and the budget prediction table and RF Budget verdict strip show an SNR column.

## [0.31.0] - 2026-11-12

### Added

- **RF budget view** — **View > RF Budget** opens a dockable table editor for the requirements-driven budget. Stages are added as amplifier, attenuator, filter, coax, equalizer, splitter, or RF switch rows; each row picks a library part or edits the idealized engine settings, and each input port selects the budget input, another stage's output, or unfed. Outputs name a `(stage, port)` pair, the point count sets the shared frequency grid, and a mode selector edits per-mode numeric settings (including the switch throw). **Budget this mode** creates a mode's budget record explicitly, so a budget with no overrides still predicts for that mode; **Clear budget record** removes it. A cascade table shows every stage's gain, noise figure, OIP3, cumulative Friis/IIP3, level, NF share, and P1dB headroom at a selected frequency, with the band totals plotted and every refusal/reason shown. The Receiver Requirements view gains a Budget prediction table per output, coloured independently of the measured status; it shows an invalid/unevaluated budget's reason instead of reporting the mode as unbudgeted. Evaluation reruns only when the budget, requirements, or component library changes.
- **RF budget model (agent only)** — the agent gains `budget_get`, `budget_cascade`, and `budget_edit`. `budget_get` evaluates every receiver requirements mode through the stored RF budget and reports each reached output's gain, noise-figure, output-power, and IIP3 verdict plus any unreached outputs; `budget_cascade` pages one mode/output's per-frequency series (at most 50 points) with an interned reasons table; `budget_edit` replaces the whole format-1 budget with a checkpoint, keeping stable mode ids so a rename keeps its budget. A budget Pass is a prediction, not a verification.
- **The menu bar shows the running build's version** — the right edge of the menu bar ends with the project version from `CMakeLists.txt` and the short commit captured at configure time, for example `0.31.0 (9e8ded4)`. The project and Git labels shorten to keep the stamp visible on a narrow window.

### Changed

- **Receiver requirements use named modes** — the Receiver Requirements view edits one mode at a time. Each mode has its own band, gain, noise-figure, output-power, and IIP3 limits, and its own input level. Output power is measured from that input level, not from a generator tone, so an output-power limit with no input level stays Incomplete until one is set. A project saved with the old single set loads as one mode named "Default". The Network Analyzer checks the selected mode only. The agent gains `requirements_get` and `requirements_edit`. Modes carry stable ids, so a rename keeps a mode's identity; the requirements format is now 3, and format 2 files still load.
- **CPack packages include the Windows MinGW runtime DLLs** — on Windows, CMake installs `libgcc_s_seh-1.dll`, `libstdc++-6.dll` and `libwinpthread-1.dll` beside `tiny-rf-simulator.exe`, the same three the release zip copies by hand, and `CPACK_PACKAGE_EXECUTABLES` names `tiny-rf-simulator`. The `rf-sim-mcp` install rule moved into the top-level `CMakeLists.txt` beside the GUI install, with no change to the installed files. CPack output stays a CI artifact: release assets are still packaged by hand, and the CPack archive still differs from them in layout.
- **Windows DLL lookup reads the MINGW64 bin** — CMake now resolves the three MinGW runtime DLLs from `$MSYSTEM_PREFIX/bin` (`/mingw64/bin` in a MINGW64 shell), the directory `release.yml` copies from, instead of the compiler's directory. Configure then failed outside an MSYS2 shell, since only that shell set `MSYSTEM_PREFIX` and provided `cygpath`. Not built on Windows here; the Windows package job is the first check.

### Fixed

- **CPack packages omit GLFW development files** — the root `CMakeLists.txt` sets `GLFW_INSTALL OFF` before fetching GLFW, so the CPack archive no longer contains `include/GLFW/`, `lib/libglfw3.a`, `lib/cmake/glfw3/` or `lib/pkgconfig/`. GLFW is linked statically, so the runtime files are unchanged.
- **OpenWiki claim files are left out of the CPack archive** — `openwiki/.claims/` (internal JSON) is excluded from `share/doc/rf-simulator/openwiki`, as `.git` and `.last-update.json` already were.
- **Launching outside a repository no longer runs git** — the app checks for a `.git` entry in the project directory or an ancestor before it starts git, so a packaged binary launched from a plain folder no longer prints `fatal: not a git repository` on each refresh.

## [0.30.0] - 2026-10-27

### Added

- **Align and distribute selected nodes (TRS-79)** — with two or more nodes selected, right-click one of them for **Align** (Left, Right, Top, Bottom, Centre on Vertical Line, Centre on Horizontal Line) or **Distribute** (Horizontally, Vertically). Centre on Vertical Line puts the nodes' centres on one vertical line (same x); Centre on Horizontal Line puts them on one horizontal line (same y). Align uses the selection's bounding box. Distribute keeps the outer two nodes fixed and spaces the others with equal gaps between edges. Expanded nodes, including grouped nodes whose group is expanded, move. A selection that includes a collapsed subcircuit block or one of its members is refused with a message that names the subcircuit, including after the subcircuit was collapsed while its members were selected. **Undo Layout** in the same menu reverts the last align or distribute, as long as no other project edit has been made since. There is no keyboard shortcut; snap to grid and auto-arrange are not included.
- **Snap nodes to grid (TRS-80)** — **View > Snap to Grid** makes dragged nodes snap to ImNodes' 24 px grid. It is off by default and lasts for the session only. Right-click a selected node for **Snap selection to grid**, which rounds the selected nodes onto the grid whether or not drag snapping is on. A selection that includes a collapsed subcircuit is refused, as with align.

### Fixed

- **Node colours show the right hue** — the per-type node colour was packed as ARGB but ImGui reads `IM_COL32` (0xAABBGGRR), so red and blue were swapped on every type (the ADC rendered orange). `themeColor()` now returns the `IM_COL32` layout. The new `themeColor uses the IM_COL32 channel order` test fails on the old packing.
- **Node title bars take their type colour** — ImNodes copies the title-bar colour at `BeginNode`, but the widget pushed it after, so every node kept the default grey. The colour is now pushed before `BeginNode` for plain nodes and collapsed group blocks.
- **Schematic symbols are centred on their node body** — symbols were drawn at hard-coded offsets (about 8 px left and 13 px above the body centre). Plain nodes centre the symbol on their 96×64 body, measured from the layout cursor. A collapsed group block has no fixed body: its symbol is centred on the block and in the free slot above its Expand button, so it no longer sits under Expand or touches the "(no external connections)" text.

### Changed

- **Node pins share rows, and long titles are trimmed (#173)** — a plain node puts input *r* and output *r* on the same row, so a node is `max(inputs, outputs)` pin rows tall instead of `inputs + outputs`. A 1-in/1-out node is one pin row shorter than before and the same height as a 0-in/1-out generator. Titles wider than the 96 px body are trimmed with `...`, so the node stays at body width plus node padding. Collapsed group blocks are unchanged.
- **Schematic symbols share one design box (#173)** — every node glyph is drawn inside one 48×32 box centred on the 96×64 body, with the same 2 px stroke and terminal leads to the box edge. The ATT and M labels share one slot below the box. Equalizer, ADC, and Mixer keep a 20 px minimum size at 1x. The Unknown kind now draws a dashed frame with a vector "?" at half alpha, where it drew nothing before. `drawSchematicSymbol()` keeps its signature; `test_schematic_symbols` checks the box, the size floor, and the Unknown glyph.

## [0.29.4] - 2026-10-26

### Fixed

- **PFB recompute is about 5–7× faster at large M and K (#130)** — changing M or K (up to 2048 channels and 64 taps per branch) recomputes the channel weights faster. The prototype response now rotates a phasor per tap instead of calling `cos()` for each tap. Filter values agree with the direct sum to within 1e-10. At M=2048 (Release build) a K=8 recompute drops from about 710 ms to 140 ms, and K=64 from about 6.2 s to 1.0 s.
- **S-parameter out-of-band points are flagged (#285)** — Amplifier, Equalizer, Ideal Filter, and Attenuator S-parameter outputs mark each out-of-band tone (`Tone::out_of_band`) and sweep bin (`Spectrum::out_of_band`). The Network Analyzer reads such points as NaN for gain and NF instead of the held edge value. A Touchstone file's band is shown in the inspectors. The held value still sets the gain in the signal path.
- **PFB calculator hint no longer recommends a change that lowers rejection (#289)** — the hint suggests at most one change, and only when it lowers the far-band rejection (the worst case over x in [1.0, 1.5]) when applied alone: a beta from 0, 4, …, 20 at the current K, or K+1 / K=64 (the slider maximum) at the current beta. The text names the checked candidates when none helps. Designs above M×K = 8192 taps get no suggestion, which keeps the design refresh cost unchanged there.
- **PFB calculator verdict checks the far alias band (#290)** — the Filter Calculator's verdict, hint, and rejection line use the worst case over x in [1.0, 1.5] instead of H(1.0) alone, so a design whose far floor misses the target no longer shows Meets. K=16, β=8 at a 100 dB target: H(1.0) is −109.9 dB, but the far floor is −93.3 dB and now reads as Within 10 dB, not Meets.
- **Touchstone data lines with a non-numeric token are rejected (#286)** — a data line whose tokens are not all complete numbers (for example `junk junk`, a lone `-`, `1e`, or `0.1x`) fails the file to load, instead of silently dropping that line's frequency point and interpolating across the gap. Text lines before the option line are still ignored.
- **Amplifier compression point matches the closed-form cubic (#273)** — each input tone's fundamental is compressed by `20·log10(1 − Pout/OIP3)` at its own output power, against the OIP3 at its frequency, instead of a power sum of the distortion products. The 1 dB point sits 9.64 dB below OIP3. With scalar OIP3 = 20 dBm and unity gain, the input at -1 dB is 10.36 dBm (was 21.34 dBm). Setting P1dB = P, or an amp-f OP1dB column of P, puts the input at -1 dB at P for P = 0, 10 and 15 dBm (was about 10.9 dB high). With per-frequency OIP3, a weaker tone is no longer compressed by a stronger tone's value. Compression still stops at -3.01 dB, the half-fundamental floor that keeps every spur at or below the fundamental. P1dB still sets OIP3 9.6 dB above it.
- **Splitters and combiners add passive thermal noise (#277)** — a splitter output adds `kT(1−gain)` as the attenuator does, so a kT input reads 3.01 dB NF instead of 0 dB. A combiner adds `kT·max(0, 1 − Σgain)` plus `gain·kT` for each absent input, which is a 290 K termination. Manual and S-parameter combiners share this rule: one connected input matches the attenuator, and two matched kT inputs still give kT out. Splitter and combiner output noise rises where the old model dropped the thermal term; tone levels are unchanged.
- **Equalizer reference frequency floor applies when a project loads (#298)** — deserialize clamps `ref_freq_Hz` to the same 1 Hz minimum as the setter. A saved or component-library equalizer with a reference of 0 Hz or a negative value no longer gives NaN, infinite, +360 dB, or flat −300 dB gain; it gives the same finite gain as the setter path with a 1 Hz reference.

### Changed

- **CPack runs in the release package jobs** — the Linux and Windows `package` jobs run `cpack` on their Release build tree, verify the archive contains the installed executable, `component_data/`, `extensions/` and the README, and upload it as the `cpack-linux` / `cpack-windows` workflow artifact. The release assets are still built as before; CPack output is not yet published, and it is not yet a full replacement: the Windows archive omits the MinGW runtime DLLs and both archives include GLFW development files.
- **Mixer noise DSB convention pinned, no behaviour change (#282)** — the mixer already adds each input noise bin to both sidebands at full conversion gain, as tones are. Flat input noise reads `2·G·S` per interior output bin (3.01 dB above `G·S`); an RF band-pass in front of the mixer leaves one image, which reads `G·S`. Output noise is unchanged from 0.29.3. The new regression tests pin the DSB density and the SNR terms: tone +G and noise +G+3.01 dB, so output SNR = input SNR − 3.01 dB for any G. The composed criterion "input SNR + conversion gain" cannot hold under DSB, because the noise also scales with G. Mixer SSB/DSB behaviour depends on LO power, which is not modelled.

## [0.29.3] - 2026-10-25

### Fixed

- **Peak and marker readouts hold Max/Min Hold (#291)** — with Max Hold or Min Hold on, the Peak readout and marker read the held value on the same sum as the plotted trace, not the current frame. Each visible trace holds its own power per bin on its own grid, so hiding a trace drops its contribution from the readout and re-showing it resumes its held value. A steady scene reads the same in Max Hold as in Clear/Write, including tones on finer grids than the readout axis. Video Average and Clear/Write readouts are unchanged.
- **Coincident images add coherently (#305)** — the ADC merges tones that alias to the same output frequency within rounding tolerance, so an NCO setting such as 0.35 at 3 GHz no longer splits one coherent tone into two half-power tones. The analyzer and power meter group tone copies within 4 ulps of the largest tone frequency before summing them as phasors, so mixer sidebands whose rounding differs (`tone ± LO` computed separately, including near DC) add coherently in the analyzer. Copies at bit-identical frequencies were already coherent. The issue's 50/150 MHz example already read coherently on the base analyzer (-22.99 dBm after conjugate-symmetric expansion), so this change does not alter it. Network-analyzer readings and mixer LO = 0 readings are unchanged.
- **Uncalibrated coax presets are refused (#280)** — MT 210, 230, 265, 300 and 480 have no datasheet model (K1 = K2 = 0, zero delay) and used to act as a lossless wire. They can no longer be selected from the Properties panel or agent writes, and a saved project using one keeps its index but outputs nothing, with the reason shown in the hover text and inspector tooltip. MT 340 is unaffected.
- **Combiner refuses mismatched combines (#278)** — inputs on different frequency grids, or one complex-baseband (ADC) and one RF, are no longer summed by bin index. The combiner outputs nothing for that combine, logs a warning, and shows the reason in the hover text and inspector. Matched RF grids still sum per bin with -3 dB loss. The 2:1 RF switch is unchanged.
- **Agent writes respect equalizer bounds (#301)** — agent writes to the equalizer's reference gain (±40 dB), reference frequency (1 Hz–100 GHz) and slope (±100 dB/decade) are rejected outside the inspector ranges, so an out-of-range value can no longer drive the output to infinite noise.
- **Mixer noise follows LO sidebands (#265)** — input noise is scaled by conversion gain and translated to the difference and sum frequencies, so RF-filter/mixer/IF-filter chains retain the expected IF noise and SNR.
- **Inverted BPF/BSF cutoffs are refused (#299)** — a band-pass or band-stop filter whose low cutoff is above its high cutoff is no longer accepted from the Properties panel, agent writes, or project files. An inspector edit that would invert the band is refused and the field keeps its last valid value. A project file holding such a filter does not open, and the open project is left unchanged.
- **S-parameter response at negative frequencies (#266)** — frequency lookups now use the magnitude of negative frequencies and conjugate the response, matching real-valued network symmetry.
- **Passive filter and equalizer noise keeps the thermal term (#297)** — noise through an S-parameter filter or equalizer is `|S21|² × noise_in + kT(1 − |S21|²)`, and the ideal equalizer uses `G × noise_in + kT(1 − G)`, matching the attenuator. Gain (|S21| or G > 1) adds no thermal term. A flat −3 dB S-parameter file, or −10 dB ideal equalizer gain, on a kT input now returns kT.

### Changed

- **clang-format 18 or newer is accepted** — the format check, the pre-commit hook, and `scripts/format.sh` accept any installed clang-format whose major version is 18 or higher, and reject older majors. They previously required the exact `version 18.` string, so a newer system clang-format was refused. Newer majors can flag existing files that CI's 18 accepts (clang-format 21 flags 11 tracked files), so CI's 18 remains the reference. The pinned 18.1.8 install stays as the fallback. The shared discovery is in `scripts/clang-format-resolve.sh`, tested by `scripts/test-format-version.sh`.

## [0.29.2] - 2026-10-21

### Fixed

- **Spectrum Analyzer noise floor follows RBW** — noise power now integrates over the selected effective RBW, including sweep edges and RBWs below source-bin spacing. Tone peaks remain unchanged; changing RBW resets Max Hold, Min Hold, and Video Average history.

## [0.29.1] - 2026-10-20

### Added

- **Create reusable component definitions through MCP (#257)** — use `library_create` to add JSON-only definitions to the Project or Global component library. Required fields, types, enum values and ranges are checked before writing; path/data-file inputs and duplicates are refused, and new entries are available to search and placement immediately.
- **Discover component-library authoring fields (#257)** — `component_types` identifies authorable types and reports their library fields, including keys that differ from runtime parameter names.

## [0.29.0] - 2026-10-18

### Added

- **Agent project save and load (#199)** — the MCP bridge gains `project_save`, which writes the open project to an absolute `.rfsim` path or its current file (replacing a different existing file needs `overwrite`), and `project_load`, which replaces the open circuit with a `.rfsim` file at the current epoch. `project_load` is refused while the project has unsaved changes.
- **amp-f intercept files (#213)** — an Amplifier can load an amp-f file (`.ampf`) whose intercept columns (OIP2, OIP3, IIP2, IIP3, OP1dB, IP1dB) vary with frequency, and select one block by its VAR and COND values. The file reference and block selection are saved with the project. Gain, NF, and S-parameter columns are read but not applied yet.
- **MathWorks AMP intercept files (#220)** — an Amplifier can load a MathWorks AMP file as its intercept source. Its IIP3 and OIP3 sections set the third-order intercept as a scalar or per frequency, and an IIP3-only file converts to OIP3 with the small-signal gain at each frequency. A file with both sections uses its OIP3 section. The file reference is saved with the project. A failed load keeps the path and error, and the scalar OIP3 applies. The inspector adds Browse and Clear controls, and the scalar OIP3 field is disabled while AMP intercepts apply.
- **MCP component positions and moves (#207)** — `circuit_get` reports each component's editor-space position. `circuit_edit` moves existing components to absolute positions. Positions include the current canvas pan. A no-op move does not change the revision or add a checkpoint.
- **Live component-library refresh (#256)** — click **Refresh** in the Component Library to reload definitions so added or edited parts are available without restarting.

### Changed

- **External RF data is copied into the project on save (#227)** — saving copies each external S-parameter and AMP file that a project references into `rf_data/` beside the `.rfsim`, and points the reference at the copy. A save fails and keeps the previous `.rfsim` if a copy fails. Each source must be a regular, non-symlink file of at most 256 MiB, and one save copies at most 256 files and 512 MiB.
- **Agent requests are bounded (#226)** — the MCP bridge queues and the Agent Server inbox each hold at most 64 entries and 8 MiB of payload. A call over either bound gets an immediate `OVERLOADED` error that echoes its request id.
- **Circuit rewiring uses lookup tables (#231)** — rewiring builds its output-pin, input-link, and span lookups once per pass instead of scanning every component and link for each input. Bindings are unchanged.

### Fixed

- **Probe add and remove mark the project unsaved (#204)** — adding or removing a probe now counts as an unsaved change, so New, Open, and Exit ask before discarding it.
- **Agent Server test-flow runs yield between UI frames (#208)** — a test-flow run started through the Agent Server advances in bounded slices and restores the circuit before each yield, instead of blocking the UI for the whole run. A resumed run stops with an error if the project is replaced or the circuit changes during the run.
- **Save refuses a linked `rf_data` folder (#222)** — an `rf_data` folder that is a symbolic link, junction, or other reparse point is refused, so copies no longer land in another folder. The save fails and keeps the previous `.rfsim`.
- **Project save no longer deletes an unrelated temp file (#224, #252)** — a save creates its temp file exclusively and refuses a symbolic link, folder, or other non-regular entry at that path. A failed save removes only the temp object it created.
- **Spectrum RBW and VBW filters handle extreme settings (#243)** — RBW and VBW values large relative to the bin width no longer hit an out-of-range integer conversion, and a non-finite or non-positive RBW, VBW, or bin width leaves the trace unfiltered.
- **Test flow rejects leading-zero condition indices (#130)** — an index such as `tones[01]` is refused with `array index must not have leading zeros`, so it can no longer alias a slot and bypass duplicate-condition detection.
- **Library filtering has no undefined behavior on non-ASCII text (#130)** — each character is passed to `std::tolower` as `unsigned char`.

### Testing

- Add regression coverage for sliced Agent Server test-flow runs and a frame-based responsiveness benchmark (#208).
- Add a UI regression test that edits a library definition on disk and refreshes it through the open Component Library.

## [0.28.2] - 2026-10-12

### Added

- **Swap placed library components in place (#200)** — the Properties panel's Part dropdown replaces a placed library component with another part, taking its parameters from the new part's library definition. The successor keeps its id, canvas position, selection, links (reattached by port index), probes, group membership, and Network Analyzer and Power Meter pins; a swapped PFB keeps its IQ Plot and Channelizer Grid visibility for the current session. A swap is refused, with the reason shown and the circuit unchanged, when the new part lacks a connected, probed, or instrument port, when a link would break the physical link policy, or when the part cannot be built.
- **Active project Git status in the header (#206)** — the menu header shows the active circuit project's commit and counts of staged, unstaged, untracked, and conflicted paths; hover for the branch and full status. The status is read from the saved project's repository, or the working directory for an untitled project. Git queries run off the UI thread and fail soft when Git or the status is unavailable.
- **User manual, part 1 of 3 (#192)** — MkDocs manual source under `manual/pages/` with home, install, and guided tutorial pages, built under a strict gate.

### Changed

- **README download and build sections (#192)** — Quick Start points to the release archives, developer build steps move under their own heading, and the feature list covers receiver requirements and IIP3 checks.

### Testing

- Cover the swap command and its app-level carry-over, including PFB visibility and the Network Analyzer and Power Meter pin remap (`test_component_swap`, `test_component_swap_app`) (#200).
- Restore the window flags `test_project_json` changes in the shared `app.ini`, so `test_ui` no longer depends on the saved layout (#200).
- Add Git parsing, process, monitor, and header-width regression coverage (#206).

## [0.28.1] - 2026-10-12

### Fixed

- **Test flow results show applied condition values (#197)** — result rows and JSON exports report the value a component actually applied after normalization. A requested ADC decimation of 3, for example, now reports the applied value 2.
- **Test flow restores components on applied-state failures (#197)** — if an engine throws while the run reads back its applied state, the run restores the components to their pre-run state and returns a `serialize_failed` error.

### Testing

- Cover normalized condition values in rows and JSON, rollback after an applied-state readback failure, and agent error mapping for `serialize_failed` (#197).
- Add `perf_app`, an opt-in timing harness (`EXCLUDE_FROM_ALL`, not a ctest target) for frame CPU, bounded inputs, startup, project load, and agent tool calls (#196).

## [0.28.0] - 2026-10-11

### Added

- **Agent interface (MCP)** — an MCP client such as Claude Code can read and edit the circuit in an open RF Simulator window. Keep the window running, open `View > Agent`, and enable `Agent Server`, then point the client at the `rf-sim-mcp` bridge that ships beside the simulator. Agents can read the circuit and component parameters, apply up to 64 edits per call with checkpoints, discover component types and library parts, run port measurements, network-analyzer sweeps, receiver measurements, and test flows, and read contained data files. Agents cannot open, save, or name files. The Agent panel lists recent agent activity and checkpoints, and reverts to a checkpoint only after confirmation. (#190)

### Changed

- **Release archives include `rf-sim-mcp`** — the Linux tarball now holds `rf-sim-mcp` beside `rf-simulator-linux` at its root, and the Windows zip adds `rf-sim-mcp.exe` beside `tiny-rf-simulator.exe`.

### Fixed

- **Out-of-range values stay as loaded (#182)** — numeric fields in the inspector and the analyzer and generator widgets show a value outside their limits as it is, flagged with an amber field and a tooltip naming the range, and log it once. Previously the limit replaced the value on the next frame or edit. Edits are still clamped into the limits.
- **Ideal filter cutoffs are required per filter type (#181)** — low-pass and high-pass library definitions must include `fc_low_Hz`, and band-pass and band-stop definitions must include both `fc_low_Hz` and `fc_high_Hz` with the low cutoff below the high one. Definitions that omit them are now refused instead of silently using the 100 and 200 MHz engine defaults. The New/Edit Component form shows only the cutoffs the chosen type uses.
- **S-parameter picker in the component form (#184)** — the component form now exposes the S-parameter picker.
- **Legacy S-parameter entries load their file (#190)** — projects and libraries saved before the `sparam_filepath` rename use their S-parameter file in amplifier, equalizer, and ideal filter components instead of the manual model. A loaded file without a forward index now uses S21, not S11.
- **Agent edits no longer abort on collapsed groups (#190)** — an agent edit that checkpoints a project with a collapsed group no longer aborts the app.

### Testing

- Add agent protocol, API, bridge, and app-host coverage (`ctest --test-dir build -R 'test_agent_|test_mcp_bridge'`), plus the standalone `test_sparam_legacy_key` case for legacy S-parameter keys.
- Pin component parameter serialization mappings (#174).

## [0.27.0] - 2026-10-06

### Added

- **Receiver output power and IIP3 requirements** — add optional output-power limits at a selected reference tone and two-tone IIP3 tests with configurable tone spacing and input-level sweeps. The Receiver Requirements panel evaluates and reports both alongside gain and noise-figure limits, with configuration persisted in project files.

### Fixed

- **Network Analyzer and Receiver Requirements through switched filter banks** — a 1:2 switch feeding parallel branches that rejoin at a 2:1 switch is now measured instead of reporting no data (#169). Analyzer gain follows the selected switch throws (or, where the selected filter passes no tone, any leakage from the other branch), and its noise figure includes the unselected branch's noise leaking through isolation; receiver output power and IIP3 measure the same circuit. Combiners, merges fed by a source outside the measured path, and a Point A component that feeds the bank through more than one output port still report no data.

### Testing

- Cover receiver output-power and IIP3 measurement/evaluation, partial IIP3 sweeps, project persistence, and panel integration.
- Add switched-filter-bank coverage: analyzer gain and noise figure against the live engines (matched, flipped, and mismatched throws; low-isolation noise), an `IdealFilter` bank whose gain reads the other branch's leakage in the selected filter's stopband, the shared path discovery and runner (both branches wired in topological order, rejected topologies, malformed paths), receiver output power and IIP3 through a bank, and the production app clone adapter.
- Make the Receiver Requirements pause/resume UI test deterministic in optimized builds: it caps the receiver engine's chain runs per frame, because a Release build otherwise finished the whole sweep before the test hid the view. Unit coverage pins the per-update cap.

## [0.26.1] - 2026-10-04

### Fixed

- **Component Library Edit action** — clicking Edit on a user-defined component opens it in the editor without inserting a new instance into the circuit.

## [0.26.0] - 2026-10-02

### Added

- **Receiver Requirements panel** — configure a frequency band, acceptable gain range, and maximum noise figure, then compare the analyzer sweep against those limits with per-metric and overall pass, fail, or incomplete status. Requirements persist with the project.

### Changed

- **UI-independent circuit runtime** — move graph/component ownership, topology edits, and signal updates into `CircuitRuntime`, separating editor-specific actions into `GraphEditorActions`. Project loading routes topology changes through the runtime.

### Testing

- Add receiver-requirements evaluation, project-persistence, and panel workflow coverage, plus headless circuit-runtime and graph-editor-action tests.

## [0.25.1] - 2026-10-01

### Added

- **PFB integrated channel noise and SNR** — the PFB inspector reports the active channel's integrated noise power and effective noise bandwidth, and its hover SNR compares the strongest channel tone against that integrated noise, independent of analyzer RBW.

### Fixed

- **Network Analyzer through 2:1 RF switches** — follow the exact linked input and output ports along the measured path, so a singly-fed switch reports the response of the connected throw. Dual-fed switches and combiner paths remain unsupported and report no data.

### Testing

- Add Network Analyzer coverage for both switch throws, unsupported dual-fed switch paths, and the production app clone adapter.
- Add PFB coverage for channel-integrated noise and hover SNR in `test_node_hover_snr` and `test_pfb_filter_design`.

## [0.25.0] - 2026-09-25

### Added

- **Test Flow authoring** — the Test Flow panel (`View > Test Flow`) no longer only runs a hand-written flow; it writes one, closing issue #155. Pick a component and one of its real `serialize()` keys from a combo that lists every key with its JSON type and current value, seed the values from the live circuit, add/update/remove conditions and measurements, `Save Flow...` it, and `Reload` to pick up a hand edit without re-picking the file. `New from Circuit` scaffolds a draft from the live circuit — a measurement on the first component with an output port, port 0, `power_dBm`, the form pre-filled from the first sweepable key and its *current* value — so a working file is one Add-condition click away, and every id and path in the form is read from the circuit rather than invented. A non-numeric key is listed but disabled with its JSON type as the reason, and a condition whose `path` does not resolve is marked red and answered with the sweepable keys that engine's `serialize()` does expose (up to `kMaxPathHints`), because a mistyped `serialize()` key, never an inspector label, is the likeliest authoring mistake.

### Changed

- **Flow authoring rules live in the harness, not the panel** — `test_flow/` gains `describeConditionPaths()` (every scalar leaf of a component's `serialize()` snapshot with its JSON type and current value, containers descended and never listed; only the entries it marks numeric are paths `resolveConditionSlot()` accepts, so a picker built on it cannot offer a path `applyConditionValue()` would refuse), `buildFlowDocument()`/`writeFlowFile()` (the document `LoadFlowFile()` reads back, ids and paths verbatim, written atomically via temp + rename so a failed write cannot truncate a hand-authored flow), and `parseConditionValues()`/`formatConditionValues()` (the values field's grammar and its shortest round-trip inverse, refusing rather than skipping a token that is not a complete finite number). The panel keeps adding no second copy of the document shape, value grammar, or applicability rules, and the harness keeps its no-ImGui/no-`simulator::app` rule.
- **A draft is the single thing edited, validated and run** — edits land in an in-tool draft and `spec()` is the one accessor `preview()`, `run()` and `saveFlow()` read, so the panel cannot validate one flow and run another; `addCondition()`/`updateCondition()`/`addMeasurement()` check each candidate through `ValidateFlow()` and report its own wording, plus the loader's duplicate-target/duplicate-reading rules that `ValidateFlow()` does not check, so a refusal at the form is the verdict Run would give later and a draft the panel runs is also a file that loads back. A load clears the draft (the file is the truth again); a circuit reload keeps it and `preview()` revalidates it against the replacement circuit.
- **`app/AGENTS.md` and `test_flow/AGENTS.md`** document the authoring contract: the `spec()`/draft boundary, circuit-sourced references, the form's use of `ValidateFlow()`, and the values-field buffer growth.

### Fixed

- **A refused authoring edit no longer creates a draft** — the duplicate-target and duplicate-reading checks and the remove/update index checks now run against the effective spec before any draft is materialised, so `draftActive()` keeps meaning "unsaved edits exist" and a rejected click cannot flip the panel into that state.
- **The values field no longer truncates a long sweep** — its ImGui buffer grows from the model text (`kValuesBufferHeadroom` past its end) instead of using a fixed 256 bytes, which had let a long sweep's seeded text be truncated on the next keystroke and the truncation stored back, silently dropping values from a list the harness would then run as if it were complete.
- **Discarding unsaved edits is stated, not silent** — a load (and `reloadFlow()`, which goes through it) reports in the status that the in-tool edits were discarded, and `New from Circuit` reports when it replaced a draft.

### Testing

- Add four `[issue155]` cases to `tests/test_issue87_flow.cpp`: the offered paths are exactly the sweepable leaves of `serialize()` (discovery and resolver agree, including that resolving touches nothing), a built document is the flow `LoadFlowFile()` reads back, a mistyped value list is refused rather than partially accepted, and a failed write leaves the previous file byte-identical.
- Extend `tests/test_test_flow_widget.cpp` with the authoring contract over real headless frames and clicks: a flow scaffolded from the circuit saves, loads back and runs (with registry-id pinning), an authored condition is refused exactly where the harness would refuse it, the form seeds the current value and the draft is what runs, reload re-reads the selected file and drops the draft, a circuit reload keeps the draft and revalidates it, a scaffold needs something to measure, a refused edit never creates a draft, a 200-value list survives the form round trip, and the authoring buttons drive their own actions.

## [0.24.4] - 2026-09-25

### Added

- **Test Flow runner panel** — `View > Test Flow` opens an app-owned panel that runs the JSON test flows of the headless harness (`test_flow/`) against the live circuit: pick a flow file, see its conditions and measurements resolved against the loaded components, run it, read the per-row results, and export them as JSON. The panel never forms its own opinion of a flow — its pre-flight is the harness's own `ValidateFlow()` pass, exhaustive over every condition value and reporting every issue in `RunFlow()`'s check order and wording, with Run disabled until that list is empty — so a flow the panel offers is a flow the harness accepts, and a mistyped `path` (a `serialize()` key such as `atten_dB`, not the inspector's `attenuation_dB` label) or a value the resolved slot cannot take is named before the click instead of failing the run. A run is net-neutral: every engine is serialized before execution and restored afterwards, each independently so one failure cannot strand the rest, the graph's input pointers are rewired, and component state, links and the project's dirty flag are exactly what they were. A restoration failure is the exception — it is latched and reported, the run's result is suppressed, and further runs are refused until the circuit is reloaded (`newProject()`, a successful load, or a failed load that reset the circuit, all clear it). An unmeasurable sample renders as `N/A` and exports as JSON `null` rather than failing the run, and the panel's selection, load state and last result are session-only while the panel toggle persists with the other window states.
- **Node hover SNR** — the node-body hover tooltip now carries the strongest-tone SNR of the hovered component's first output, measured through the new `SpectrumAnalyzerEngine::computeStrongestToneSNRdB()` with the analyzer's **current** RBW, so changing the spectrum analyzer's resolution bandwidth changes the hover row. The tooltip prints `SNR: <value> dB`, or `SNR: --` when the measurement is unavailable (no finite tone, no strictly ascending two-bin grid, a tone outside the swept span, a non-positive RBW); the call is read-only and never touches the analyzer's render caches, VBW or trace history, and a multi-output part still exposes its other outputs through the existing Ctrl+click probe hint. Pin, link and collapsed-subcircuit tooltips are unchanged and carry no SNR row.

### Changed

- **The flow pre-flight is shared, not reimplemented** — `ValidateFlow(spec, components)` is the harness's condition and measurement resolution pass exposed as a reusable call, and `RunFlow()` is now a caller of it that reports the first issue verbatim; an attached UI therefore cannot drift from the harness's verdicts in either order or wording.
- **Value checking is split from writing** — `resolveConditionSlot()` resolves a condition's path once per condition and reports the slot kind it found, and `conditionSlotAccepts()` applies the value rules to that kind with no JSON involved, which are exactly the rules `applyConditionValue()` enforces. Checking a whole sweep therefore costs one path parse plus arithmetic instead of a serialize, clone and patch per value (a 10000-value sweep measures ~0.1 ms, affordable on every frame), and `RunFlow()`'s own pre-flight drops from ~14.7 µs per value to that same check.
- **One click cannot hang the window** — the panel refuses a sweep above `kMaxRunRows` (10000) before it snapshots anything, because the cartesian product executes synchronously on the UI thread (10000 rows measured ~4 s on a two-node circuit in an unoptimized build), and the results table is height-bounded and row-clipped (34 ms per frame at 10000 rows against 0.27 ms bounded). The row ceiling and the current issue are shown in the panel, so a disabled Run always has a visible reason.
- **Flow addressing is documented, not implicit** — flow `conditions[].component` is an `IComponentEngine::id()`, assigned from a base of 100 in saved order, so a clean save/load reproduces the ids while any deletion or re-order shifts every later one; because ids stay dense, a stale reference can silently bind to a different component of the same type. Both `test_flow/AGENTS.md` and `app/AGENTS.md` now state this, along with the pre-flight, row-ceiling and table contracts.

### Testing

- Add three standalone test targets (the established pattern for keeping coverage out of the MinGW `TEST_CASE` registration ceiling): `tests/test_spectrum_analyzer_snr.cpp` (RBW sensitivity, full stored tone power on real-domain and complex-baseband spectra, extreme finite tone levels whose watt conversion underflows or overflows, unavailable-input guards, nonuniform-grid and tie-bin lookup, and the read-only contract against render caches and trace history), `tests/test_node_hover_snr.cpp` (the app's hover adapter: registry summary passthrough, the analyzer SNR of the node's **first** output only — an output-1 read would be ~20 dB off and is asserted against — and the empty-optional fallback), and `tests/test_test_flow_widget.cpp` (the panel contract in full, below).
- Add `tests/test_test_flow_widget.cpp` coverage for the snapshot/restore boundary around `RunFlow()` (a clean sweep and an ordinary failure both leave every component's `serialize()` state, every graph link and the dirty flag untouched; a restoration failure is a distinct latched failure with no result that may leave the throwing component at its swept state, cleared only by `resetAfterCircuitReload()`), the app's failed-load switch, preview id/port resolution, the saturating expected row count, `N/A` rendering, export success/failure, reload revalidation of the retained selection, and draw callback dispatch. The pre-flight is pinned against a mistyped or type-inapplicable `path` — including a fractional value sitting between two acceptable ones, the case a sampled pre-flight would miss — the `kMaxRunRows` refusal is asserted through an engine that counts `deserialize()` calls (nothing may be executed), and frame-cost guards cover both the exhaustive pre-flight over 10000 values and the bounded table.
- Extend `tests/test_issue87_flow.cpp` with the `ValidateFlow()` contract (no issues for a runnable flow, one `FlowError` per failing reference in `RunFlow()`'s order and wording with `RunFlow()` reporting the first verbatim, and a value rejected mid-list rejected the same way) and the `resolveConditionSlot()`/`conditionSlotAccepts()` split it rests on, including a value-by-value equivalence loop asserting the check agrees with the write on outcome, message and the exact JSON type written, and that resolving touches nothing.
- Extend `test_engine/ui_tests.cpp` with the tooltip-window visibility case's node-body data assertions (non-empty summary plus a populated analyzer SNR from the app callback the widget renders) and the `View > Test Flow` menu/window integration; the panel's own model is covered by the headless standalone target.

## [0.24.3] - 2026-09-22

### Fixed

- **Extension menu label ambiguity** — a duplicate (location, label) pair across two extension manifests is now rejected at parse time instead of keeping an entry that cannot be addressed: the menu label is the action's only run-time identifier (`ExternalToolRequest::action_label`) and the ImGui item is keyed on it, so two entries sharing a label could launch the wrong tool. The Tools menu and Extensions panel now also suffix the item id with the manifest id and action index (the pattern the Extensions panel already used) so distinct entries never share one ImGui id, while still handing the raw label to `runExternalTool()` as the dispatch key.
- **S-parameter copy path traversal** — the component-authoring save path joined the raw part number onto the library destination directory, so a part number containing separators or `..` wrote the picked S-param file outside the chosen root. The data-file name now comes from `sanitizePathSegment()` (moved beside the library code so `app.cpp` and `ComponentFormModel` share it) and the copy destination is built by `dataFileCopyDestination()`, which refuses any name that is not a bare file name with a visible form error.

### Documentation

- **Release CRLF-trap recipe** — the release-pipeline guidance in the root `AGENTS.md` is now a runnable recipe: read the committed bytes with `git cat-file blob HEAD~1:CMakeLists.txt`, require `git diff HEAD~1 --stat -- CMakeLists.txt` to print `2 +-`, and restore + byte-replace + `--amend` if the MSYS `sed` had rewritten the file to LF-only.

### Testing

- Add `tests/test_issue130_extension_menu_labels.cpp` as its own standalone executable (matching the existing pattern that keeps extension coverage out of `tests.exe` and the MinGW `TEST_CASE` registration ceiling): duplicate labels are rejected and unique ids are assigned.
- Extend `tests/test_path_containment.cpp` with authoring save-path coverage driven through new `testOpenNewComponentForm`/`testOpenEditComponentForm`/`testSetComponentFormDestinationRoot`/`testComponentFormModel`/`testSaveComponentForm` accessors: the new-entry case asserts the saved JSON path, persisted data-file name, copied bytes, refused traversal target, and an instantiate-with-S-params round trip of the saved entry; the edit case asserts the copy replaces the previous revision in the entry's own directory and that a chosen destination root stays uncreated.

## [0.24.2] - 2026-09-20

### Added

- **Editor hover tooltips** — node, pin, link, and collapsed-subcircuit tooltips now carry the interaction hints beside the signal or parameter summary: Ctrl+click probes a signal for the Spectrum Analyzer, Shift+click removes that probe, right-click opens the node/link/group menu, and an unconnected input pin says how to connect it. The node hint reports the probe slot already held by the output a node-body click targets, and a multi-output part is told to click the specific pin instead. Tooltips are suppressed while a mouse button is dragging or a popup is open, and a pin hover no longer stacks the node tooltip on top of the pin tooltip. `help_widget.cpp` and `tutorial_steps.cpp`, which both claimed a plain click probes a pin, are corrected to match the gesture `handleProbeClick()` actually implements.
- **Spectrum Analyzer RBW/VBW down to 1 kHz** — RBW and VBW now span 1 kHz – 100 MHz and are entered in kHz, so the floor is typeable as `1` instead of only as a fractional `0.001` MHz. Narrower than the display grid spacing the RBW cannot resolve further — `applyRBW` degenerates to a passthrough once `rbw_bins` is far below 1 — which the field tooltip now states instead of leaving the control looking broken; both fields also explain what they do on hover.

### Changed

- **RBW/VBW range ownership** — the 1 kHz – 100 MHz UI range lives at the widget's `utils::inputFrequency()` call; the `SpectrumAnalyzerEngine` setters stay unclamped so unit tests and API callers can still drive any value. `inputFrequency()` grows a trailing `displayUnit_Hz` (default `1e6`, so no existing call site changes) and its step arguments are now display-unit values, because `ImGui::InputDouble` steps whatever the field shows.

### Fixed

- **Collapsed-block probe hint** — the collapsed-subcircuit tooltip printed "Ctrl+click: probe" for every block, but `handleProbeClick()` can only probe a block through its first *output* boundary pin and `rebuildGroupBoundaryPins()` synthesizes none for a subcircuit with no cross-boundary link, so a block in that shape advertised a gesture that silently did nothing. `NodeGraphEngine::firstOutputBoundaryPin()` now owns that rule and both the click handler and the hint read it, and the block hint reports the probe slot that pin already holds instead of always advertising a probe.

### Testing

- Add `hover_tooltips_node_link_subcircuit` to `test_engine/ui_tests.cpp`: a node body, a link, and a collapsed subcircuit block must each raise a tooltip window, while an empty-canvas point verified free of node hover raises none. The check scans every `ImGuiWindowFlags_Tooltip` window for `WasActive` rather than the literal `##Tooltip_00` name, which ImGui shifts when another panel tooltips first in the same frame. The collapsed-block step also asserts its group has no output boundary pin — the shape whose hint is now gated.
- Add `spectrum_analyzer_rbw_vbw_reach_1khz`, driven through a new `testSpectrumAnalyzerEngine()` accessor: typing `1` in the kHz field yields 1000 Hz, and typing `0.5` clamps up to the 1 kHz floor rather than being accepted as-is.
- Add `firstOutputBoundaryPin` cases to `tests/test_node_graph_engine.cpp` — no cross-boundary link, an input-only boundary link, an output boundary link, and the link removed — covering the rule a UI tooltip test cannot query, since ImGui registers text items with id 0 and the test engine cannot read tooltip text.

## [0.24.1] - 2026-09-18

### Added

- **Force-push gate** — [`.githooks/pre-push`](.githooks/pre-push) rejects any push that would update an existing remote ref with a non-fast-forward commit, because that history is what open pull requests, reviews, and other clones point at. Creating a ref, deleting a ref, and every fast-forward pass unchanged; a tip whose ancestry cannot be decided locally (shallow or partial clone) is allowed with a notice rather than guessed at. The escape hatch is per invocation: `RFSIM_ALLOW_FORCE_PUSH=1 git push …`, or `git push --no-verify` to skip every hook. `scripts/test-githooks.sh` covers the ancestry cases plus a real end-to-end push against a bare remote.

### Fixed

- **Parallel test isolation** — scratch files and exe-relative state are now safe under a local `ctest -jN`. `test_project_file` and `test_issue78_multi_output` named their scratch files from a `static` counter, which restarts at 0 in each of the per-`TEST_CASE` processes `catch_discover_tests` registers, so concurrent cases opened the same `test_roundtrip_<n>.rfsim` and clobbered each other's save/load state (`ctest -j2` failed 6 of them, `-j8` failed 8, sequential passed). Every scratch name now carries the process id — `test_temp_paths.h` (`processTag()`), a new shared header — and the standalone targets whose relative names landed in the checkout resolve under `temp_directory_path()` instead. `test_project_file` keeps its relative name deliberately: its S-parameter case stages a fixture beside the project file to exercise relative resolution.
- **Shared exe-relative and extension-root state** — `test_ui` (which drives `<exe_dir>/layouts/UITestLayout.ini` and `<exe_dir>/.tutorial_completed` through the app) and the `test_extensions`/`test_issue45_extension_trust` pair (which share the source-tree built-in extension root that `ExtensionManager` hardcodes as its highest-precedence scan root) are now `RUN_SERIAL`, since neither path is injectable. The three `ScopedRemove` destructors now warn with the path they could not remove instead of discarding the error, which is what let an interrupted run leave a plant behind that then failed `test_extensions` when run alone.

### Testing

- `ctest` passes 261/261 sequentially and at `-j2`, `-j4`, `-j8` (three consecutive runs), and `-j16`; the extension pair passes 10 repeats.
- `bash scripts/test-githooks.sh` reports 37 passed, 0 failed, including a fast-forward push that succeeds, a `git push --force` that is refused with the remote ref left unmoved, and the same force push succeeding under `RFSIM_ALLOW_FORCE_PUSH=1`.

## [0.24.0] - 2026-09-17

### Added

- **SPDT RF switch (1:2)** — a new `rf_switch` component routes one common input (`COM`) to exactly one of two throws (`T1`/`T2`): the selected throw passes at the configured insertion loss, while the unselected throw still emits the input at the isolation floor. Each throw is an independent passive two-port using the Attenuator/Combiner noise model (`G·noise_in + kT(1−G)`), the schematic symbol carries `COM`/`T1`/`T2` pin labels, and the inspector exposes an Active Throw radio pair (`T1`/`T2`), Insertion Loss (0–60 dB, default 0.5 dB), and Isolation (0–120 dB, default 40 dB), while the registry descriptor types `active_throw` as an enum (`T1`/`T2`) for the authoring form. `active_throw` round-trips through save/load as either the authored name or the serialized integer.
- **2:1 SPDT RF switch** — the mirrored `rf_switch_2to1` component sums two throw inputs (`T1`/`T2`) into one common output (`COM`): the active throw arrives at the insertion loss, the other leaks in at the isolation floor, and the two paths are superposed the way the Combiner's manual mode does (per-tone power adjustment, tones concatenated rather than vector-summed). Its added-noise term is `kT·max(0, 1 − G_IL − G_ISO)`, and it carries the same inspector fields and serialization form as the 1:2 switch.
- **Local git hooks** — `.githooks/pre-commit` rejects staged C++ that fails clang-format 18, and `.githooks/commit-msg` enforces the `<type>[(<scope>)][!]: <summary>` subject format (under 70 characters), exempting Git-generated `Merge …`/`Revert …`/`fixup! …`/`squash! …` subjects and an in-progress merge. `scripts/test-githooks.sh` covers both hooks.

### Changed

- **Component dispatch table** — `ComponentTypeRegistry` grows from 11 to 13 rows (SPDT Switch, SPDT Switch (2:1)); both are authorable, ship defaults for their three fields, and drive the canvas menu, add/duplicate, save/load, and inspector drawing like every other row.
- **Node label to `NodeKind` resolution** — `kindForLabel()` now resolves the longest matching label prefix, so the overlapping `SPDT Switch` / `SPDT Switch (2:1)` prefixes no longer depend on registry order; the two new kinds share the switch family's fuchsia theme colour.
- **Network Analyzer path rule** — the walk now rejects any path entering a node with more than one input pin, replacing the `type_name() == "combiner"` special case. The rule is structural because the private clone chain always feeds a clone's `inputs[0]` and the DFS records only the port a node departs by, never the input it was entered through, so a multi-input node would be measured on a branch the probed path never used. Combiner behaviour is unchanged; the start node stays exempt as the injection point.

### Fixed

- **Network Analyzer through a 2:1 switch** — a path entering the switch through `T2` with throw 2 active previously reported the isolation floor instead of the insertion loss, a wrong number with no NaN to signal it; such multi-input paths now degrade to no-data.
- **Pre-commit hook mode** — `.githooks/pre-commit` is stored `100755`, so POSIX clones no longer skip it silently (git ignores a non-executable hook without any error).

### Testing

- Add 22 cases across `tests/test_rf_switch.cpp` (10), `tests/test_rf_switch_2to1.cpp` (11), and `tests/test_rf_switch_project.cpp` (1): insertion-loss/isolation levels, per-throw noise, throw switching, pin labels, unique theme colour, clamping, dirty-flag skipping, registry authoring by throw name, and project round-trip of the `T2` link.
- Extend the registry/dispatch coverage to all 13 types, add `kindForLabel` longest-prefix and 1:2-vs-2:1 separation cases, and assert that a Network Analyzer path through the 2:1 switch yields all-NaN.

## [0.23.4] - 2026-09-13

### Fixed

- **Amplifier ideal-mode distortion** — ideal-mode nonlinear distortion now applies the configured gain as a voltage ratio (`sqrt(10^(G/10))`) instead of a power ratio, so ideal-mode H2/H3 levels match the S-parameter branch instead of being inflated by 2G/3G dB.
- **Ideal filter passband symmetry** — LPF, HPF, BPF, and BSF compare the magnitude of each bin, so complex-baseband (ADC) spectra are filtered symmetrically: a negative-frequency blocker is now rejected by an LPF, and the BSF mirror is no longer left in band.
- **Ideal filter stale noise** — out-of-band bins are cleared when the passband shrinks (`assign` rather than `resize`), so a 1 GHz → 3 GHz → 1 GHz retune no longer keeps the wider band's noise density.
- **Signal generator sample-rate edits** — `setFs_Hz()` now marks the engine dirty, so an inspector sample-rate change propagates to `out.fs_Hz` instead of silently no-op'ing until another setter runs.
- **Signed-frequency DSP** — the equalizer slope is computed from `|freq|`, so negative (complex-baseband) bins are no longer evaluated at 1 Hz, and the mixer keeps the signed difference product for complex baseband instead of folding it to a positive image.
- **Combiner added-noise term** — the added-noise contribution is clamped at zero and S-parameter mode requires a valid 3-port file; a 2-port file now falls through to manual mode instead of resolving identity S-parameters and producing a negative `-kT` term that the power meter reported as `InvalidNoise`.
- **Combiner S-parameter mode selection** — a fresh Combiner node can once again be switched into S-parameter mode from the inspector (regression from the combiner fix above): the mode flag is UI state, the 3-port requirement is enforced in `update()`, and the picker gains a Browse button, loaded point/port counts, and a failed-load message like the other S-parameter inspectors.

### Changed

- **Release pipeline** — `scripts/release.sh` prepares a release (branch, version bump, local gates, commit) and, with `--tag`, cuts and pushes the annotated tag on `master`; `scripts/release-notes.sh` is the single changelog-section extractor shared with the release workflow. The clang-format file set moved into `scripts/format-dirs.sh`, the patch-tag test leg is now a `strict-build` matrix leg chosen by `classify-release`, `MINGW_TEST_CASE_FLOOR` is defined once at workflow scope, and the unused `cliff.toml` and release template were removed.

### Testing

- Add standalone issue #117 numeric-correctness coverage (ideal amplifier nonlinear voltage gain, magnitude-symmetric ideal filtering, stale-noise clearing, generator sample-rate dirty propagation, equalizer/mixer signed-frequency behavior, and three-port combiner validation/noise clamping) plus issue #137 combiner S-param mode-latch and runtime 3-port guard regressions.

## [0.23.3] - 2026-09-13

### Fixed

- **Project load/save failure safety** — saving now uses an atomic replace that cannot delete the existing project before the new one is durable, and a failed save preserves the dirty state and current project path; a failed load resets to an untitled project and re-roots extension discovery instead of leaving the old project's tools and data packs active.
- **Collapsed subcircuit blocks** — collapsed groups render their block from a cached pan-independent grid position, and links between two collapsed groups are no longer dropped as internal.
- **Graph link policy** — the editor and project loader now reject a second link into a single-source input and any link that would create a cycle; `NodeGraphEngine` exposes read-only input-has-link, cycle, and add-link queries that are applied alongside the physical ADC-to-PFB rule at every commit point.

### Changed

- **Release packaging** — the Linux and Windows package jobs build `Release` binaries (previously Debug) and validate each shipped configuration with the non-UI test suite, plus the MinGW `TEST_CASE` registration floor on Windows. CI does not launch the packaged GUI executable.

### Testing

- Add standalone project load/save regression coverage, and issue-116 graph-topology coverage for collapsed-block rendering, cross-group link drawing, and duplicate-input/cycle rejection at the engine, app callback, and project-load boundaries.

## [0.23.2] - 2026-09-12

### Fixed

- **Spectrum Analyzer tone stability** — keep cosmetic noise-floor jitter from moving deterministic tone peaks in spectrum displays.

### Testing

- Add standalone regression coverage for noisy tone traces, combined-spectrum rendering, tone-only determinism, and disabled/invalid jitter settings.

## [0.23.1] - 2026-09-12

### Fixed

- **Network Analyzer plot autoscaling** — automatically scale the gain and noise-figure plots to the visible data range while preserving useful bounds for stable display.

### Testing

- Add regression coverage for gain and noise-figure plot autoscaling.

## [0.23.0] - 2026-09-11

### Added

- **GUI-free test-flow (ATP) harness** — a new `test_flow` library runs a JSON flow file against an already-built circuit with no GUI or app dependency: the flow sweeps persisted component parameters and captures measurements, while the caller supplies the engines and graph.
  - Conditions address persisted `serialize()` keys, including nested and indexed paths such as `tones[0].power_dBm`, and patch them with type-preserving writes that reject mismatched slots.
  - Built-in metrics report total `power_dBm`, `peak_power_dBm`, `peak_freq_Hz`, and `noise_floor_dBm_per_Hz` from any component output port.
  - Results export as one JSON row per condition combination; non-measurable readings encode as `null` with a `valid` flag, and a failed load resets the spec instead of leaking partially parsed conditions.
  - Ship example flow files under `tests/flows/` plus a standalone `test_issue87_flow` end-to-end executable.

### Changed

- **Shared graph link policy** — move `graphLinkAllowed` out of `app/` into `common/graph_link_policy.h` and extract the per-frame input rewiring into `node_graph`'s `rewireComponentInputs()`, giving the app and tests one shared wiring implementation.

### Documentation

- Document the PFB channelizer's 1x/2x oversampling contract — `outputFs_Hz = ratio · Fs / M` with channel centers unchanged — and state its spectral-only limitation, replacing an incorrect channel-overlap claim.

### Testing

- Correct the PFB critical-sampling expectation and add grid-invariance plus sampling-ratio coverage.

## [0.22.4] - 2026-09-10

### Fixed

- **Spectrum Analyzer sizing** — the plot now fills the panel's remaining height instead of sitting at ImPlot's fixed 300 px default, keeps a 180 px usable floor, and reserves the readout rows drawn below it (including the marker block while the marker is enabled). The window's minimum height drops from 400 px to 240 px, so a docked analyzer no longer forces its dock node to grow into neighbouring panels.

### Testing

- Add a UI regression test that reads the analyzer plot rect to verify it tracks the window size, respects the floor, yields room to the marker controls, and survives close/reopen.

## [0.22.3] - 2026-09-10

### Security

- **Extension trust gate** — project-local extensions must now be explicitly trusted before they run. Approvals persist per canonical extension root in `<exe_dir>/extension_trust.json`, fail closed on every degraded path, and keep trust and run as separate user actions; untrusted tools are absent from the Tools menu and gain `Trust...`/`Revoke trust` controls in the Extensions panel.
- **Duplicate extension IDs** — a project-local extension can no longer silently override a built-in or global extension with the same ID. The first root in scan order wins and the loser is reported as `Shadowed` instead of taking effect.

### Changed

- **Behavior change for existing users** — a project-local tool that ran before now needs one **Trust...** click, and a project-local extension that previously overrode a built-in or global ID stops working (by design).

### Documentation

- Point agent guidance at `build/_deps` for dependency sources and forbid filesystem-wide header searches.

### Testing

- Initialize the ImGui context in the extension-trust symlink case so it exercises the project-local trust gate instead of crashing the Linux test legs.

## [0.22.2] - 2026-09-08

### Changed

- **Release pipeline** — releases are now prepared through a `release/vX.Y.Z` pull request and tagged only after merge; the pull-request CI pipeline was replaced by tag-time validation (format check and AddressSanitizer on every release tag, plus a Linux GCC Debug full-test-suite leg for patch releases).

## [0.22.1] - 2026-09-08

### Fixed

- **Graph node removal** — safely remove nodes by their signal identity and immediately rewire surviving components, preventing stale downstream references after deletion.

### Changed

- **DSP frame-loop performance** — reduce per-frame dispatch and allocation overhead in component updates and PFB channelizer tone processing.

### Testing

- Add regression coverage for graph-node removal and multi-generation PFB frequency handling.

## [0.22.0] - 2026-09-08

### Added

- **Power Meter instrument** — measure total signal power in dBm from any signal-node output, including tone-only, noise-only, and combined signals.
  - Select a live graph output pin as the measurement source.
  - Report clear invalid-input states for unavailable or malformed spectra.

### Testing

- Add power-meter engine and application regression coverage for tone/noise measurement and project-load source handling.

## [0.21.2] - 2026-09-06

### Fixed

- **Project saves** — failed writes now preserve the dirty state and current project path so they can be retried safely.
- **Multi-output persistence** — splitter and PFB output-2 links and probes now survive project save/load round trips.

### Security

- **Extension execution** — validate extension IDs, isolate invocation workspaces, limit result-file size, enforce temporary-root containment, and terminate descendant processes on timeout.

## [0.21.1] - 2026-09-06

### Fixed

- **Component-library definitions** — reject invalid types and parameters before instantiation, prevent deserialization failures from leaving partial graph nodes, and keep S-parameter paths within the library root.
- **Signal-generator noise accounting** — distinguish source-generated thermal noise (`noise_added_W`) from input noise while preserving total output noise.
- **PFB channelizer tone handling** — reduce duplicate-tone processing while preserving strongest representations and ordering.

### Changed

- Pin dependency fetches to immutable commits and expand pull-request CI and formatting coverage.

## [0.21.0] - 2026-09-04

### Features

- **PFB filter calculator and real-prototype model** — add a dockable filter-design tool that plots the synthesized Kaiser prototype, reports achieved filter metrics against the rejection target, and applies designs to selected PFB channelizers.
  - Share one real windowed-sinc Kaiser prototype implementation between the calculator and PFB engine.
  - Add tap synthesis, DTFT response evaluation, filter metrics, rejection comparison, and design guidance.
  - Add integer channel-count entry, target-aware plot scaling, and graph-ID-safe Apply behavior.

### Testing

- Add standalone PFB filter-design and calculator test coverage, including guidance and prototype metric regressions.

## [0.20.1] - 2026-08-28

### Security

- Harden privileged npm workflow installs with exact package versions, disabled install scripts, and checkout credential isolation.

## [0.11.0] - 2026-07-23

### Documentation

- Update ROADMAP with v0.10.0 library data file support
- Spectrum analyzer trace modes design spec Adds MaxHold, MinHold, VideoAverage trace modes with per-trace history buffers. Detectors deferred (requires display-points decimation to be meaningful).
- Spectrum analyzer trace modes implementation plan

### Features

- _(spectrum)_Add TraceMode enum, state, and ClearWrite baseline test
- _(spectrum)_Add MaxHold trace mode with per-trace history
- _(spectrum)_Add MinHold trace mode
- _(spectrum)_Add VideoAverage trace mode with EWMA
- _(spectrum)_Add resetTraceHistory, pruneHistory, mode-switch reset
- _(spectrum)_Add trace mode UI controls and peak status line

## [0.10.0] - 2026-07-21

### Features

- **S-parameter data file import for component library** — library components can now reference Touchstone S-parameter files for frequency-dependent simulation
  - JSON schema version 2 with `data_files` array for referencing external data files
  - Auto-loading of S-param files when instantiating amplifiers from library definitions
  - Graceful fallback to single-point parameters if data file missing or invalid (with warning logged)
  - Library browser UI shows `[DATA]` indicator on components with data files; tooltip lists available files
  - Relative path resolution against the JSON file's directory
  - AM1143 example updated to schema v2 with S-param file reference

### Testing

- 4 new component library tests: v2 schema parsing, backward compatibility, S-param auto-loading, fallback on missing file
- 15 total ComponentLibrary tests, all passing
- 144/145 total tests pass (1 pre-existing CTest configuration issue unrelated to this release)

## [0.9.2] - 2026-07-21

### Bug Fixes

- **Component placement** — components added via right-click context menu now appear at the cursor position instead of at the origin (0,0). This fixes the issue where components appeared off-screen when the node editor was panned.


## [0.9.1] - 2026-07-21

### Features

- **Part number display** — component blocks in the node editor show the library part number as a subtitle below the title bar
- **7 new component categories** — attenuators, splitters, filters, mixers, equalizers, combiners, and ADCs added to the component library with JSON definitions and instantiation code

### Testing

- Part number propagation test verifies instantiation sets the graph node field
- 131 total tests pass, zero regressions

## [0.9.0] - 2026-07-21

### Features

- **Component library manager** — file-based library browser with global and per-project libraries
  - JSON-based component definitions with datasheet parameters (gain, NF, OIP3, P1dB)
  - Library browser panel with tree view (grouped by type → manufacturer) and text filter
  - Three scan roots: built-in examples, global (~/.rf-sim/libraries/), per-project (./rf-sim-libraries/)
  - One-click insert into node graph via View menu
- **P1dB parameter** — first-class 1-dB compression point support
  - Added to NonlinearModel with automatic OIP3 ↔ P1dB derivation (OIP3 = P1dB + 9.6 dB)
  - AmplifierEngine exposes P1dB with serialize/deserialize for project save/load
  - Inspector panel: editable P1dB field (no longer an estimate)
- **Example components** — 3 real-world amplifier definitions
  - AM1143 (Anatech Electronics) — 30 dB LNA, NF 1.5 dB
  - ZX60-33LN+ (Mini-Circuits) — 28 dB gain block, NF 1.1 dB
  - MGA-62563 (Broadcom) — 15 dB LNA, NF 1.3 dB

### Bug Fixes

- _(ci)_ Upgrade GitHub Actions to resolve Node.js 20 deprecation

### Testing

- 12 new tests (190 total, 65 398 assertions, zero regressions)
- P1dB round-trip test verifies save/load persistence

## [0.8.4] - 2026-07-20

### Features

- **Duplicate components** — right-click any component in the node graph to duplicate it with all parameters. The duplicate appears offset from the original. Connections are not copied. Supports all 12 component types including PFB Channelizer (creates associated IQ plot and grid widgets).

## [0.8.2] - 2026-07-17

### Bug Fixes

- Fix marker applying to hidden signals in spectrum analyzer. Marker now only considers actively displayed traces when snapping to peaks. Added per-trace visibility tracking that syncs with ImPlot legend state.

## [0.8.1] - 2026-07-16

### Bug Fixes

- Fix crash when adding components via right-click context menu in the node graph. `detectNodeMoves()` called `GetNodeEditorSpacePos()` on newly-added nodes not yet registered with imnodes, hitting an assertion. Clear `m_node_screen_positions` each frame so only nodes drawn by imnodes are queried.

## [0.8.0] - 2026-07-16

### Features

- **Project save/load** — persist entire circuits to `.rfsim` JSON files
  - File menu with New (Ctrl+N), Open (Ctrl+O), Save (Ctrl+S)
  - Unsaved-changes dialog with Save/Discard/Cancel on close or new/open
  - Dirty tracking: parameter edits, node moves, link changes, component add/remove
  - Full round-trip fidelity for all 12 component types
  - Graph state restoration: node positions, wiring, probe visibility
  - 9 project file round-trip tests (55 assertions)
- Serialize/deserialize on all engine types: SignalGenerator, Amplifier, Splitter, Mixer, ADC, PFB Channelizer, Coax Cable, Ideal Filter, Attenuator, Combiner, Equalizer
- Amplifier and IdealFilter S-parameter mode state preserved across save/load
- Graph state helpers: `setNextIds`, `removeAllLinks`, group/boundary-pin ID restore

### Bug Fixes

- Fix link restoration when unknown component types are skipped during load
- Fix deserialize defaults to match constructor defaults (ADC, Mixer, PFB)
- Fix PFB active_channel clamping safety (bounds check, M=0 guard)
- Add FilterType enum validation on IdealFilter deserialize
- Clear position cache on node deletion to prevent stale entries
- Fire onLinkChanged when node deletion implicitly removes links

### Tests

- 178 test cases, 65,368 assertions (up from 166)
- Parameter value round-trip verification (gen/amp/mixer/coax)
- Group save/load round-trip test
- Attenuator/Combiner/Equalizer round-trip test
- Invalid JSON load test, unique temp paths for parallel safety

## [0.7.1] - 2026-07-14

### Bug Fixes

- Fix CI test failures: use PROJECT_SOURCE_DIR for S-param file paths in standalone test executables
- Set WORKING_DIRECTORY for test_attenuator and test_combiner ctest registrations

## [0.7.0] - 2026-07-14

### Features

- Add passive attenuator component with manual dB control and S-parameter mode
  - Physically accurate noise model (NF = attenuation)
  - Touchstone S-param support (2-port .s2p files)
  - Zigzag schematic symbol in node graph
  - Inspector panel with attenuation slider and S-param file picker
  - 10 unit tests
- Add combiner component (2-input → 1-output passive RF combiner)
  - Wilkinson model with -3 dB loss per input (exact dual of splitter)
  - Coherent signal combination with phase preservation
  - S-parameter mode with 3-port Touchstone support (.s3p files)
  - Y-shaped schematic symbol in node graph
  - Inspector panel with S-param mode toggle
  - 6 unit tests

### Documentation

- Prepare repository for open source release
- Add MIT license, README, CONTRIBUTING.md, AGENTS.md
- Update ROADMAP with attenuator and combiner as completed

## [0.6.0] - 2026-07-13

### Bug Fixes

- Stale binary name in runbook, uncalibrated coax preset comments
- Replace MSVC with MinGW-w64 in bug report template
- Gitignore `.agents/` and scope Testing pattern to root only

### Documentation

- Clean up AGENTS.md child DOX index for public release
- Mark PFB channelizer as completed in roadmap
- Update test counts (73 → 166) and track testing guidance

### CI

- Fix openwiki workflow description (manual, not scheduled)

## [0.5.1] - 2026-07-12

### Bug Fixes

- Correct window title

### Documentation

- Update docs to reflect exe rename

### Miscellaneous Tasks

- Remove CLAUDE.md from openwiki workflow
- Add release template
- Update build artifacts
- Bump version to 0.5.1

### Refactoring

- Change exe name
## [0.5.0] - 2026-07-12

### Bug Fixes

- Change touchstone test path to match current repo layout

### Documentation

- Add openwiki framework for documentation

### Features

- Add openwiki to git workflows

### Miscellaneous Tasks

- Delete stale design docs
- Bump version to 0.5.0

### Adc

- Remove dead bits/v_fs params, clamp Fs, use dbToLinear

### Coax

- Fix phase calculation (remove redundant 1e-3), clamp connector loss, correct MT 340 preset

### Equalizer

- Add NaN guards for log10(0), clamp ref freq

### Iq-plot

- Extract DSP to testable function, add Fs guard, add tests

### Touchstone

- Add input validation, clamp log10(0), use lower_bound
## [0.4.0] - 2026-07-06

### Bug Fixes

- _(node-graph)_Balance setupDarkTheme PopStyleColor at frame end
- Address final code review findings (NF scaling, fs_Hz, includes, tests)
- Enable S-param mode switching on amplifier mode combo The amplifier mode combo only called setSParamMode(false) when switching to Ideal, but did nothing when switching to S-Parameter. Filter and equalizer combos handled both directions correctly.

### Documentation

- Project save/load design spec
- Project save/load implementation plan
- Ponytail cleanup design spec
- Ponytail cleanup implementation plans (1-4)
- Node graph appearance design spec
- Node graph appearance implementation plan
- Add S-param rework spec and implementation plan

### Features

- _(node-graph)_Add NodeKind enum and label lookup
- _(node-graph)_Add themeColor helper with palette
- _(node-graph)_Apply dark theme to node editor canvas
- _(node-graph)_Color-code nodes by component type
- _(node-graph)_Add 10 schematic symbol helpers (vector)
- _(node-graph)_Draw schematic symbol on each node body
- _(node-graph)_Themed collapsed group block with symbol
- _(amplifier)_Add S-parameter mode to AmplifierEngine Add S-parameter mode as an alternative gain path alongside the existing ideal gain mode. Key changes: - Add SParameterData member, filepath, mode flag, and S21 index - Add setSParamFilepath(), sparamMode(), setSParamMode(), sparamLoaded(), sparamFilepath(), sparamData() accessors - Insert S-parameter processing branch in update() that applies complex S21 gain, S21-based nonlinearity, and |S21|² noise scaling - Update hoverSummary() to show S-Param Amp when in S-param mode - Add link to simulator::touchstone_parser in CMakeLists - Update inspector panel UI with Mode combo, file browser, and disabled gain control in S-param mode Design note: S-param branch syncs m_cached_input_ptr alongside m_cached_sparam_input to prevent the outer cache check from short-circuiting the S-param path after the first frame.
- _(ideal_filter)_Add S-parameter mode Add S-parameter mode to IdealFilterEngine, following the same pattern as AmplifierEngine (Task 2). When enabled, the filter applies S21 complex gain from a Touchstone file instead of the ideal passband response. - Add SParameterData fields, setSParamFilepath(), sparamMode(), etc. - Insert S-param branch in update() that applies |S21|^2 noise scaling and S21 complex gain to tones (no NF, no nonlinearity — filter is passive) - Update hoverSummary() to show S-Param Filter with point count - Add mode toggle + file browser to inspector panel in drawIdealFilterProperties - Disable ideal-mode filter controls when S-param mode is active - Link simulator::touchstone_parser in ideal_filter/CMakeLists.txt - Add tests/test_ideal_filter_sparam.cpp with 2 test cases - Register test file in tests/CMakeLists.txt
- _(equalizer)_Add EqualizerEngine with ideal gain-slope and S-param modes Create new EqualizerEngine component with: - Ideal mode: G(f) = G_ref + slope * log10(f/f_ref) frequency-dependent gain - S-param mode: load .sNp files, apply S21 complex gain (same pattern as amp/filter) - Node graph symbol: diagonal line with markers - Inspector panel: mode toggle, ref gain, ref frequency, slope controls, S-param file browser - Context menu: Add Equalizer in canvas - 4 unit tests: flat gain, slope, combined, S-param Part of s-param-rework (Task 5).

### Styling

- Address code-reviewer feedback (redundant cast, comment count, default switch guard, include order)

### Testing

- _(amplifier)_Add S-parameter mode tests
## [0.3.0] - 2026-06-21

### Bug Fixes

- _(coax)_Remove unused include, add explicit string include
- _(coax)_ASCII-safe test name for CTest on Windows
- _(coax)_Add Loss@fc readout to hoverSummary per spec
- Use no-arg inputPinId() for legacy engines in routing loop
- Add override to SplitterEngine::outputPinId(int)
- Zero-height title bar in expanded group rendering ImVec2(180, -16) made br_screen.y == tl_screen.y, producing an invisible title bar and an unclickable collapse button. Fixed to ImVec2(180, 8).
- Rebuild boundary pins after node deletion, add pin tooltips, batch cache rebuild
- Clear stale boundary pins on group expand to prevent imnodes assertion When a collapsed group's Expand button is clicked, setGroupCollapsed(false) must clear the boundary pins. Otherwise rebuildSynthMaps() still maps real pin IDs to synthetic boundary pin IDs, drawLinks() translates them, and ImNodes::Link() is called with unregistered attribute IDs — causing an assertion in EndNodeEditor (imnodes.cpp:118). Guard against this at both layers: - Engine: clear g.boundary_pins on expand (setGroupCollapsed) - Widget: skip expanded groups in rebuildSynthMaps() Also fix the position cache update in drawNodes: the old check (m_node_screen_positions.size() == 1) only matched on the very first frame, freezing the grid-to-screen offset forever. Use a per-frame first_visible flag instead so the offset tracks canvas panning.

### Documentation

- Add generic S-parameter component design spec
- Add generic S-parameter component implementation plan
- Add multi-port S-parameter component design spec
- Add multi-port SParamEngine implementation plan
- Add missing dox section to main agents file
- Add revised multi-port mode spec and implementation plan
- Add subcircuit groups design spec
- Add subcircuit groups implementation plan
- Tighten plan - fix unique IDs test in Task 7
- Imnodes spike report + plan updates for actual imnodes API - Spike confirms GetNodeGridSpacePos(int) (not GetNodeGridPos(int, ImVec2*)) - No ScreenToGrid/GridToScreen; use EditorContextGetPanning + screen-space rect - Phantom node workaround not needed; imnodes position pool is stable - Plan updated: rubber-band uses screen-space hit-test, gridToScreen calls replaced with manual panning transform, Task 14 becomes a no-op verification
- Fix groupsContainingNode signature in plan (const correctness) The plan's implementation used unordered_map::operator[] in a const member function, which does not compile. Fixed to use find() + static empty vector.
- Fix removeNode cascade algorithm in plan The plan's code incorrectly added the group's id to groups_to_remove whenever any member was removed, rather than first removing the node from the group's member list and then checking if the group should survive. Found by Task 8 implementer who correctly identified and fixed the issue during TDD.
- Document subcircuit groups in ARCHITECTURE.md
- Document subcircuit groups in README.md
- Mark subcircuit groups as completed in ROADMAP.md
- DOX pass for subcircuit groups

### Features

- _(coax)_Add CableSpec struct and MilTech preset table
- _(coax)_Add CoaxCableEngine with pass-through update
- _(coax)_Per-tone insertion loss with K1/K2 formula
- _(coax)_Per-bin noise scaling by inverse linear loss
- _(coax)_Per-tone and per-bin phase shift
- _(coax)_InspectorPanel properties for CoaxCable
- _(coax)_Add 'Add Coax Cable' to node graph context menu
- _(coax)_Wire onAddCoaxCable in RfSimulatorApp
- Unified SParamEngine replaces SParamFilter/SParamAmp
- Add some basic components for testing
- Add basic (1 setting) step attenuator
- Add multi-pin virtuals to IComponentEngine
- Add pin label vectors to GraphNode
- Render GraphNode pin labels in node widget
- Multi-port SParamEngine with dynamic pins and full matrix evaluation
- Route all input pins for multi-port S-param engines
- Inspector shows multi-port info for SParamEngine
- Add numInputPins/numOutputPins to IComponentEngine
- Add Splitter/Combiner modes with mode-aware pin layout
- Generic numInputPins routing, base inputPinId(int) forwards to inputPinId()
- Inspector shows mode/common port dropdowns for multi-port S-param
- Add Group and GroupBoundaryPin data types
- Add group collection and accessors to NodeGraphEngine
- Add addGroup with validation
- Add removeGroup
- Add renameGroup, setGroupCollapsed, isGroupCollapsed
- Add rebuildGroupBoundaryPins
- Cascade group cleanup in removeNode
- Add widget state for subcircuit groups
- Render expanded group backgrounds and title bars
- Render collapsed group as a single imnodes node
- Skip rendering internal nodes and internal links when group is collapsed
- Detect Shift+drag rubber-band on empty editor space
- Create Subcircuit popup with member list and name field
- Select group on group block click
- Inspector group panel
- Right-click context menu on groups
- Probe translation for boundary pins and group-block clicks
- Link creation through boundary pins with translation
- Link destruction with boundary pin rebuild
- Subcircuit groups - expandable/collapsible node groups with synthesized boundary pins

### Miscellaneous Tasks

- No-op — app wiring already supports multi-port SParamEngine
- Add common/include to common's INTERFACE include path Task 2 placed common/include/group.h but the existing common/CMakeLists.txt only exposed common/ (not common/include/) to consumers. Task 3's node_graph_engine.h will #include "group.h"; without this fix the build would fail with 'group.h: No such file or directory'. Reviewer flagged this in Task 2 review. Future headers in common/include/ (e.g. relocations) will also work with this path.

### Testing

- _(coax)_Connector loss, length clamping, freq clamping, zero-K preset
- _(coax)_Empty input, dirty flag, generation bump
- _(coax)_End-to-end gen → cable → amp chain
- Add multi-port SParamEngine tests with .s3p data
- New test case for sparam engine
- Integration tests for groups preserving signal flow and topology
- UI tests for subcircuit groups
- Update group test assertions and add expand/collapse UI regression test Groups default to collapsed now; update test_group.cpp assertions from collapsed==false to collapsed==true and adjust expand/collapse order. Add UI test that creates a subcircuit then clicks the Expand button to catch crashes on the expand transition (EndNodeEditor assertion from stale synthetic boundary pins, fixed in prior commit).

### Bench

- Add benchmarks for group operations

### Release

- V0.3.0
## [0.2.0] - 2026-06-15

### Bug Fixes

- _(sparam)_Table flags type, preserve vis on delete, add delete log
- _(sparam)_1-port default, empty file guard, log10 guard
- Use MHz consistently in pin tooltip freq display
- _(adc)_Stack params vertically in collapsible tree nodes
- _(adc)_Add units to parameter labels in widget
- _(adc)_Populate diagnostic FFT output as PSD in noise_W
- _(adc)_Sort FFT diagnostic frequency axis ascending
- _(adc)_Remove hard 1GHz upper limit on BW parameter
- _(adc)_Null-guard kiss_fft_alloc and D=1 edge cases
- _(core)_Enable 32-bit vertex indices for large ImPlot traces
- Properly brace sparam removal, unnest ADC loop in removeComponent
- Add onAddAdc to NodeGraphWidget context menu
- Noise jitter on individual probe traces, ctrl+click probes only
- Shift+click removes probe, ctrl+click adds
- Update spectrum widget sizing constraints
- Add pfd file dialog to S-parameter inspector panels
- Restrict PFB channelizer to ADC sources with explicit Fs
- IQ plot auto-scale y-axis to data range
- Guard ViewManager logging against null input pointers
- Cache input pointer address in dirty-flag check for correctness
- _(sa)_Use dedicated PFB colors independent of probe index palette
- _(pfb)_Use input noise directly in full spectrum output (fixes ~9 dB noise floor drop)
- _(pfb)_Reconstruct full-spectrum noise using per-bin channel weight sum (shows correct FFT gain)
- _(pfb)_Use flat per-channel noise density with effective noise bandwidth (eliminates filter scallop ripple)
- Resolve input pin probes to upstream source output
- Remove wayland dep for linux build
- Increase window size to default 1080p
- Dynamic INI buffer, deduplicate path, add amp NF/nonlinearity and SessionState tests - Replace fixed 256-byte stack buffer in SessionState::load() with dynamically-growing buffer (up to 32KB) to prevent silent truncation - Use SessionState::fileExists() in core.cpp instead of duplicating path derivation logic - Document PFB noise_W convention on full spectrum output (outputs[1]) - Add 5 tests for S-param amp NF, harmonics, IMD, compression - Add 7 tests for SessionState save/load round-trip and edge cases
- Derive PFB Fs_Hz from input spectrum grid
- Propagate ADC sample rate via Spectrum::fs_Hz
- Show PFB channelized output (outputs[0]) in spectrum analyzer
- PFB outputs[1] noise uses per-bin psd*weight^2, not channel-average
- Accumulate overlapping channel noise (sum not overwrite) for flat PFB band
- Flat PFB noise floor via overlap-averaged channel density
- Clamp m_active_channel when channel count reduced
- IQ plot persistence keys use PFB engine ID not array index
- Recompute channels on M change, extend max to 2048
- Use < not <= for tone DDC filter, NSD to noise_added_W
- Use per-spectrum frequency axis in spectrum widget
- Call update_dsp before draw_ui so first frame is valid
- Remove default S2P path from SParameterFilterEngine
- Use local graphs in benchmarks to avoid cross-case contamination
- Use size_t instead of int in buildDefaultFrequencyGrid
- BumpGeneration on splitter early-return paths
- Guard Win32 API calls in SessionState for cross-platform build
- Use graph outputPinId API, add cstdio header
- Gate <windows.h> includes with #ifdef _WIN32 for Linux build

### Documentation

- Add roadmap for future development
- Update roadmap — items 1 and 9 completed
- Add pfb channelizer reference
- Update roadmap — ADC sub-project complete
- Add inspector panel spec
- Update README with usage, architecture, and changelog
- Add banner image to README header
- Resize README banner to 70% width
- Center banner in readme
- Clean up readme
- Update README with new components, benchmarks, and performance features
- Expand build instructions and requirements in README
- Add reference, spec and plan for nonlinear amplifier model
- Update AGENTS.md — fix outdated typedef, add git guidelines
- Update README — fix test count, probe behavior, amp/PFB features
- Add benchmark table to README
- Clarify noise_W units in PFB outputs[1] accumulation
- Integrate dox
- Add MIT LICENSE
- Add CONTRIBUTING.md, slim AGENTS.md to pointer
- Add docs/README.md index for surviving resources
- _(readme)_Fix Windows build, add CI badge, link LICENSE

### Features

- Add drag interaction and update marker controls
- _(spectrum)_Add phase member to Tone and per-bin vectors
- Add mixer component with frequency conversion - MixerEngine: internal LO, produces sum + difference sidebands - Editable LO frequency (MHz) and conversion gain (dB) in widget - Noise scaled by linear conversion gain, phase preserved on sidebands - Integrated into app DSP loop, node graph, and removal logic - 4 test cases covering sidebands, phase, noise, and empty input - Design spec: docs/superpowers/specs/2026-04-30-mixer-design.md All 38 tests pass.
- Add Touchstone v1.0 parser for S-parameter files - New touchstone/ module with TouchstoneParser class - Parses option line (freq unit, parameter, format, reference Z) - Supports DB, MA, RI formats - Handles 1-port and 2-port v1.0 files - Port count inferred from .sNp extension - Frequencies normalized to Hz internally - Tested with real ADM-8344PSM .s2p (2650 pts, 10 MHz-26.5 GHz) - Synthetic tests for 1-port MA and 2-port DB formats - ROADMAP: feature #1 marked In Progress
- Add S-parameter amplifier with frequency-dependent gain - New s_parameter_amplifier/ module: engine + widget - Loads 2-port Touchstone .s2p on construction - Extracts |S21| vs frequency, linearly interpolates at runtime - Applies interpolated |S21| as gain (dB) to each tone - Scales noise density by |S21|² per frequency bin - Phase preserved from input (no phase rotation from S-params yet) - Gracefully handles missing/bad files (logs warning, acts as unity gain) - Integrated into app: node graph, DSP loop, widget panel, removal - Tests: real .s2p gain at 1 GHz, interpolation, out-of-band clamp, bad file - 47/47 tests pass
- Add |S21| visualization to S-parameter amplifier widget - SParameterAmplifierEngine exposes s21Freqs() and s21Mag() getters - Widget draws ImPlot showing |S21| in dB vs frequency (GHz) - Each loaded amplifier rendered as separate line with legend - Plot only shown when at least one S-param amp is loaded - Links implot target in CMakeLists
- _(sparam)_N-port storage, reload, phase rotation
- _(sparam)_N-port storage, reload, phase rotation
- _(sparam)_File browse, forward param selector, param plot toggles
- Add pin tooltips showing signal summary in node graph
- Add IQStream type for digital time-domain signals
- _(adc)_Add engine header with 8 params and IQStream output
- _(adc)_Implement utilities, tone synthesis, and noise generation
- _(adc)_Implement DDC, LPF, decimation, and diagnostic FFT
- _(adc)_Add widget with 8-parameter table
- _(adc)_Wire ADC into app with graph + DSP + UI
- _(docs)_Add RF ADC reference description
- _(adc)_Replace custom FFT with KissFFT + Hann window
- RF ADC component (digital chain sub-project 1)
- Add hoverSummary() to all engine types
- Add node hover tooltip infrastructure
- Add InspectorPanel class with per-type property drawers
- Replace per-type widget windows with Inspector Panel
- Add component-type vector symbols to graph nodes
- Extend freq range to +/-20GHz, enforce min widget height
- Multi-probe API on NodeGraphEngine (up to 4)
- Multi-probe pin colors with per-slot palette
- Multi-trace spectrum display with per-probe colors
- Add noise figure to mixer model
- Add version and git hash to UI
- Extract SParameterData helper and add S-parameter filter component
- Add drag-to-zoom on spectrum plot with reset
- Add pfb channelizer module skeleton
- Implement pfb channelizer engine DSP core
- Wire pfb channelizer into app layer
- Add frequency-domain PFB channelizer component
- Add IQ time-domain plot via kissFFT IDFT on PFB channel output
- Add x-axis drag-to-zoom with reset on IQ time plot
- Add generation counter to Spectrum for dirty tracking
- Change SignalNode inputs to const Spectrum pointers
- Wire SignalNode inputs as pointers in app layer
- Add dirty-flag short-circuit to SignalGeneratorEngine
- Add dirty-flag and pointer inputs to AmplifierEngine
- Add dirty-flag and pointer inputs to MixerEngine
- Add dirty-flag and pointer inputs to SplitterEngine
- Add dirty-flag and pointer inputs to AdcEngine
- Add dirty-flag and pointer inputs to SParameterAmplifierEngine
- Add dirty-flag and pointer inputs to SParameterFilterEngine
- Add dirty-flag and pointer inputs to PFBChannelizerEngine
- Add generation-keyed trace cache to spectrum analyzer widget Individual traces and combined spectrum are now cached per (Spectrum* + generation + RBW + VBW + jitter) key. Eliminates unnecessary RBW reconvolution on every frame for static scenes. Also adds const getters for jitter settings on SpectrumAnalyzerEngine.
- Cache PFB channel maps to avoid recompute on every frame
- Add topological sort and PFB channel map caching - NodeGraphEngine: add nodeIdForPin() and topologicalOrder() (Kahn's algorithm) for correct DAG evaluation order - App: replace hardcoded component update order with graph-derived topological traversal via a node_id -> update function map - PFB: cache frequency grid + Fs to skip recomputeChannels when grid hasn't changed (common case) - Skip SpectrumPool -- pointer-based wiring from branch 1 already eliminated the heap churn a pool would address
- Add IconRegistry module for pixel art node icons Creates a new icon_registry module with OpenGL texture loader wrapping stb_image and IconRegistry class mapping component prefix to texture. NodeGraphWidget updated to display icons via ImGui::Image; falls back to empty dummy area when no icon is loaded (no vector shape fallback).
- Add nonlinear model coefficients to AmplifierEngine (OIP2/OIP3)
- _(amplifier)_Add nonlinear processing pipeline (harmonics, IMD, compression) Harmonics (2nd/3rd), IM2/IM3 intermodulation from tone pairs, and power compression computed from total distortion power relative to fundamental. Gated by m_enable_nonlinear flag (defaults to off).
- _(ui)_Add amplifier nonlinear controls (checkbox, OIP2/OIP3, P1dB estimate)
- _(pfb)_Add second output with full spectrum and active-channel query API
- _(sa)_Add PFB dual-trace rendering (full spectrum + active channel highlight)
- _(app)_Wire PFB to spectrum analyzer for dual-trace display
- _(sparam-amp)_Add noise figure and nonlinearity (OIP2/OIP3) with frequency-dependent gain
- Add SessionState class for INI persistence
- Add window visibility flags and SessionState to RfSimulatorApp
- Load/save window visibility via SessionState, pass p_open
- Add View toggles in Inspector Panel for window visibility
- Set default docking layout on first run
- Change spectrum widget to vector of PFB pointers
- Change inspector panel to vector of PFB pointers with combo selector
- Vector-ify PFB, IQ plot, and visibility members in app
- Implement DDC with NCO=-Fs/4 and decimate-by-2 in ADC
- Add sample rate to generator for PFB chain support
- Add ideal filter module skeleton
- Add Ideal Filter to node graph context menu
- Wire IdealFilterEngine into app lifecycle
- _(inspector)_Wire ideal filter into inspector panel Add IdealFilter to ComponentType enum, findSelected, label and properties switches, and drawIdealFilterProperties method with filter type/cutoff controls and Measure toggle.
- Add IComponentEngine polymorphic base
- Add ComponentRegistry class
- Add PFB channelizer widget header and CMake target
- Implement PFB channelizer grid widget
- Wire PFB channelizer grid widget into app

### Miscellaneous Tasks

- Add portable-file-dialogs for native file browser
- Add adc module with engine + widget targets
- Remove unused KissFFT dependency
- Ignore graphify knowledge graph
- Clean up tracked pollution files and update gitignore
- Ignore .worktrees directory
- Add GitHub workflows, issue/PR templates
- Add doc filters to prevent unnecessary CI triggers
- Add Windows MinGW-w64 matrix, install g++-14
- Run on v* tag push
- Install libgl1-mesa-dev to fix OpenGL find_package failure
- Change version string formatting
- Install cmake and pkg-config for portability
- Gitignore .actrc (developer-local Docker socket config)
- Exclude catch_discover_tests concatenation quirk on Windows
- Bump actions/checkout to v6 for Node.js 24 compat
- Only run on tag push, not every master push

### Performance

- _(adc)_Dirty-flag skipping, FFT, lower default N_samples
- Precompute PFB lookup map to avoid O(N*M) per frame
- Cache kissFFT config to avoid per-frame allocation in IQ plot

### Refactoring

- _(node_graph)_Vectorize SignalNode and GraphNode for multi-port support
- _(sparam)_Update engine header for N-port data model
- _(sparam)_Update engine header for N-port data model
- _(adc)_Remove BW param, compute LPF cutoff from Fs/(2D)
- _(adc)_Pure frequency-domain processing, remove time-domain pipeline
- _(adc)_Remove f_channel param, ADC is pure sampler+aliaser
- Deduplicate pin lookups, grid builder, and signal wiring; remove dead code
- Move RBW cache into engine to preserve noise jitter animation Widget-level trace caching bypassed renderSpectrum entirely, freezing the noise jitter animation. Instead, renderSpectrum now internally caches the expensive integrate+applyRBW step keyed by (spectrum*, generation, RBW, bin_width). The dBm conversion, noise jitter, and VBW smoothing still run every frame so the spectrum display looks like a real instrument. Widget header cleaned up: removed TraceCacheEntry, CombinedCacheKey, and associated helper declarations that were part of the reverted widget-level cache.
- Remove redundant ComponentType::PFB guard
- Fold PFB update wiring into addWiredUpdate
- Extract NonlinearModel class from amplifier and S-param amp
- Engines inherit IComponentEngine base
- App uses ComponentRegistry for engine lifecycle

### Testing

- _(sparam)_Update tests for N-port engine API
- _(sparam)_Tighten gain bound, document magic numbers
- _(adc)_Add 6 test cases for ADC engine
- Add pfb channelizer engine tests
- Update test suites for const Spectrum pointer inputs
- Add DSP micro-benchmarks for all engine types Benchmarks cover dirty vs clean (cached) update cycles for generator, amplifier, mixer, splitter, PFB channelizer, and spectrum analyzer. Key result: renderSpectrum RBW cache saves ~37 us per call (185 vs 148 us) on a 401-bin grid. Engine-level dirty flags show trivial overhead (~5 ns) for the cached path. Run: ./build/bin/tests.exe [bench]
- Add 5 nonlinear amplifier tests (passthrough, harmonics, IMD, compression, no-IMD)
- _(pfb)_Add tests for second output and active channel query API
- Add flat noise floor overlap-boundary regression test
- Rewrite ADC tests for DDC + decimation-by-2
- Fix makeInput UB, tighten grid assertion, validate NSD level
- Add ideal filter engine tests
- Add ComponentRegistry unit tests
