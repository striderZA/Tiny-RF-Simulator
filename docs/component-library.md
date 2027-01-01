# Component Library

The Component Library lists reusable parts you can place on the canvas. Open it from **View > Component Library**. Unlike other panels, its visibility is not remembered between runs — it starts hidden each launch.

## Browse parts

Browse by **type**, then **manufacturer**. Each row represents one type and part number, ignoring letter case in the part number. `[P]`, `[T]`, and `[G]` mark Project, Team, and Global parts; built-in and extension parts are unmarked. Select a row and open **Details** to see its JSON path, data references, and parameters. Expand **Definitions** and **Inspect** to examine shadowed or conflicting copies. Only Project and Global copies can be edited or deleted.

The highest-precedence definition is used for placement: **Project** > **Team** > **Global** > **Built-in** > extension data packs. If multiple definitions tie at the highest scope, the row is marked **ambiguous** and cannot be placed. The diagnostic lists the conflicting files. Remove extra definitions or give them distinct part numbers, then click **Refresh**. The same part number on a different component type is a different part.

**Search parts** shows a numbered list and result count instead of the tree. Search by part number, type, manufacturer, or description. Exact part numbers come first. If a number has multiple roles, such as the `ZFSC-2-2-S+` splitter and combiner, choose the row for the role you need. **Clear** returns to browsing.

Select a part, then click **Add**. The new node is selected in the visible canvas without resetting the view. The library keeps your search and selection so you can add the same part again. Each Add is one undo step, including placement. The panel reports the definition's scope and path, the model in use, and any reason for fallback or refusal. The browser reads each declared S-parameter file's header at scan and shows its band coverage, origin, and header metadata in **Details** and the row tooltip; engine compatibility is still checked when the part is used. Most parts with a missing data file still insert on their ideal model; measured digital step attenuators refuse placement if any declared state cannot be imported and name the failing code and file. The definition's scope is separate from the data's origin (such as measured or synthetic).

When the catalog is empty, use **New Component...** to create and save a part to **Project** or **Global**. To add a definition file outside the app, put it in one of those writable roots and click **Refresh**. A shared, read-only **Team** root can be configured under **View > Preferences > UI Font...**; built-in parts ship with the app, and extension parts are managed under **Tools > Extensions...**.

The canvas also offers **Splitter 1:4** and **Combiner 4:1**. Each ideal path has
6.02 dB loss; the four splitter outputs each carry one quarter of the input power.
The combiner retains tone phase, so coincident tones combine coherently in power
measurements. Both components accept a five-port `.s5p` file in S-parameter mode.
If the file cannot be loaded or is not five-port, the component stays on its ideal model; the error and **Browse** remain visible so you can select another file.

## Measured digital step attenuators

Under **Current code** on a placed attenuator, set **Digital Code**, then click **Import / Replace** to select a two-port `.s2p` file. Repeat for each characterized code. **Reload** imports the selected code's file again; a failed import leaves the previous response intact. **Remove mapping** removes the selected code's response. Remove mappings above the new code range before reducing **Bit Depth**.

With no mappings, the attenuator uses the ideal step size and reference loss. With mappings, it uses the selected file's S21 and passive noise, without adding nominal loss. An unmapped code produces no signal and is reported as unavailable. Outside a file's band, output is marked out of band rather than treated as characterized.

Select **Enable** under **Nonlinearity** to model compression and third-order intermodulation in either mode. Enter output-referred **P1dB (dBm)** or **OIP3 (dBm)**. If OIP3 is left at 100 dBm, a configured P1dB sets the intercept to P1dB + 9.6 dB. Otherwise the entered OIP3 controls the model. These settings apply to all codes, after the selected code's loss, and are off by default.

To author a measured library part, put the `.s2p` files next to the part's JSON or in a subfolder. Enter the mapping list in **Measured states** in the component form, or put it in `parameters.sparam_states` in the definition JSON:

```json
[{"code": 6, "file": "state6.s2p"}, {"code": 12, "file": "state12.s2p"}]
```

Files must stay inside the definition's folder. Placement imports every listed state immediately. Changing or deleting the library files does not affect placed parts. Save and hand off the `.rfsim` file and its `.parts/` folder together; the original Touchstone files are not needed to reopen. Older builds refuse measured projects rather than substituting ideal responses.

## Check a placed part's model

Select the node and read **Model** and **Data** in the Inspector. The active model is shown separately from the file's origin. A loaded but disabled file does not drive the model. If the file is missing, unreadable or has the wrong number of ports, the Inspector shows the file and the model still in use.

Neither a part number nor a readable Touchstone file establishes characterization. Files without an origin declaration read **Source not declared**. The bundled AM1143 file declares that it is synthetic. Without an explicit tag, the parser recognizes `S<n>P File: Measurements:` VNA export lines and the Analog Devices measured-sample note as measured, the Filter Designer `Synthesized ` header as calculated, and the AM1143 synthetic-placeholder note as synthetic. A vendor instrument line such as `!Keysight Technologies,N5247B,...` and a `Date:` line supply header metadata only; they do not declare origin. To declare origin, add a full-line Touchstone header comment such as `! RF Simulator provenance: sourced`. The supported values are `measured`, `sourced`, `calculated`, and `synthetic placeholder`. This tag takes precedence over legacy headers regardless of order. Conflicting or unrecognized tags leave the source undeclared. These labels describe the data, not the validity of the device model or its other parameters.

For a loaded S-parameter file, **Model and data** also reports its frequency coverage, point count, port count, reference impedance (the file's declared reference before the 50 ohm renormalisation), and recognized header metadata (instrument, device or model number, description, and capture date). The same coverage appears under a stage block in [RF Budget](rf-budget.md) and on each added component in the [S-Parameter Viewer](s-parameter-viewer.md).

The [Design Review Report](design-report.md) records this same information for placed components in the active circuit.

## Built-in parts

The download ships 63 built-in definitions under `component_data/library` beside the executable (`rf-simulator-windows/component_data/library` in the Windows zip): 18 filters, 12 amplifiers, 6 fixed attenuators, 2 digital step attenuators, 5 splitters, 4 combiners, 6 mixers, 4 equalizers, and 6 ADCs. A fresh download lists them in the browser; no source checkout is needed.

Five built-in parts declare Touchstone data and insert in S-parameter mode. `ADM-8344PSM`, `ATN01-0040PSM`, `MEQ0-20ASM`, and `MFLP-00033CSP1` carry measured vendor files; their browser entry and Inspector report the actual file band, origin, and header metadata. `AM1143`'s bundled file is a synthetic placeholder and stays labelled **Synthetic placeholder**. Every other built-in part inserts on its ideal model. Sample Touchstone files that are not a complete part model (the `MPD-0226CH` three-port file and the single-state `ADRF5703` files) remain under `component_data/` for reference and are not linked to the built-in definitions.

| Type | Part | Manufacturer | Description |
|---|---|---|---|
| Filter | `MFLP-00033CSP1` | Marki Microwave | Low-pass, 19 GHz cutoff |
| Filter | `SLP-50+` | Mini-Circuits | Low-pass, DC-48 MHz |
| Filter | `SLP-100+` | Mini-Circuits | Low-pass, DC-98 MHz |
| Filter | `SLP-450+` | Mini-Circuits | Low-pass, DC-400 MHz |
| Filter | `SLP-1000+` | Mini-Circuits | Low-pass, DC-900 MHz |
| Filter | `SLP-2400+` | Mini-Circuits | Low-pass, DC-2200 MHz |
| Filter | `BHP-500+` | Mini-Circuits | High-pass, 500-3200 MHz passband |
| Filter | `SHP-50+` | Mini-Circuits | High-pass, 41-800 MHz passband |
| Filter | `SHP-100+` | Mini-Circuits | High-pass, 90-2000 MHz passband |
| Filter | `SHP-250+` | Mini-Circuits | High-pass, 225-3000 MHz passband |
| Filter | `SHP-1000+` | Mini-Circuits | High-pass, 1000-3000 MHz passband |
| Filter | `RBP-160+` | Mini-Circuits | Band-pass, 120-210 MHz |
| Filter | `SBP-70+` | Mini-Circuits | Band-pass, 63-77 MHz |
| Filter | `VBFZ-925-S+` | Mini-Circuits | Band-pass, 800-1050 MHz |
| Filter | `VBFZ-2000+` | Mini-Circuits | Band-pass, 1730-2270 MHz |
| Filter | `BSF-C75+` | Mini-Circuits | Band-stop, 65-85 MHz |
| Filter | `BSF-C100+` | Mini-Circuits | Band-stop, 90.365-109.635 MHz |
| Filter | `BSF-C160+` | Mini-Circuits | Band-stop, 150.3-169.7 MHz |
| Amplifier | `ADM-8344PSM` | Marki Microwave | DC-18 GHz distributed low-noise amplifier, measured S2P |
| Amplifier | `AM1143` | Mercury Systems | 20 MHz-6 GHz driver, synthetic Touchstone placeholder |
| Amplifier | `MGA-62563` | Broadcom | Low-noise LNA, 900 MHz |
| Amplifier | `ZX60-33LN+` | Mini-Circuits | Low-noise gain block, 1 GHz |
| Amplifier | `PGA-103+` | Mini-Circuits | Ultra-low-noise gain block, 0.05-4 GHz |
| Amplifier | `ZX60-83LN+` | Mini-Circuits | Wideband LNA, 0.5-8 GHz |
| Amplifier | `GALI-39+` | Mini-Circuits | MMIC gain block, DC-7 GHz |
| Amplifier | `ERA-5SM+` | Mini-Circuits | MMIC gain block, DC-4 GHz |
| Amplifier | `MAR-6SM+` | Mini-Circuits | Low-current MMIC gain block, DC-2 GHz |
| Amplifier | `SBB5089Z` | Qorvo | InGaP HBT gain block, 50 MHz-6 GHz |
| Amplifier | `ZHL-2-8+` | Mini-Circuits | Driver amplifier, 10-1000 MHz |
| Amplifier | `ZHL-42W+` | Mini-Circuits | Driver amplifier, 10-4200 MHz |
| Attenuator | `ATN01-0040PSM` | Marki Microwave | Fixed MMIC, 1 dB, DC-40 GHz |
| Attenuator | `RCAT-10+` | Mini-Circuits | Fixed SMT, 10 dB, DC-20 GHz |
| Attenuator | `RCAT-03+` | Mini-Circuits | Fixed SMT, 3 dB, DC-20 GHz |
| Attenuator | `RCAT-06+` | Mini-Circuits | Fixed SMT, 6 dB, DC-20 GHz |
| Attenuator | `RCAT-20+` | Mini-Circuits | Fixed SMT, 20 dB, DC-20 GHz |
| Attenuator | `RCAT-30+` | Mini-Circuits | Fixed SMT, 30 dB, DC-20 GHz |
| Digital step attenuator | `ZX76-31R5A-PN+` | Mini-Circuits | 6-bit, 0.5 dB steps, DC-4 GHz |
| Digital step attenuator | `DAT-31R5A-PP+` | Mini-Circuits | 6-bit, 0.5 dB steps, DC-4 GHz |
| Splitter | `PD-0R510` | Marki Microwave | 2-way, 0.5-10 GHz |
| Splitter | `MPD-0226CH` | Marki Microwave | 2-way MMIC, 2-26.5 GHz |
| Splitter | `ZFSC-2-2-S+` | Mini-Circuits | 2-way, 10-1000 MHz |
| Splitter | `ZFSC-2-4-S+` | Mini-Circuits | 2-way, 0.2-1000 MHz |
| Splitter | `ZN2PD2-63-S+` | Mini-Circuits | 2-way, 350-6000 MHz, 25 W |
| Combiner | `PD-0218` | Marki Microwave | 2-way Wilkinson, 2-18 GHz |
| Combiner | `ZFSC-2-2500-S+` | Mini-Circuits | 2-way, 10-2500 MHz |
| Combiner | `ZFSC-2-2-S+` | Mini-Circuits | 2-way, 10-1000 MHz |
| Combiner | `ZN2PD2-63-S+` | Mini-Circuits | 2-way, 350-6000 MHz |
| Mixer | `ADL5387` | Analog Devices | I/Q demodulator, 30 MHz-2 GHz |
| Mixer | `ZAD-1-1+` | Mini-Circuits | Double-balanced, 0.1-500 MHz |
| Mixer | `M1-0218` | Marki Microwave | Double-balanced, 2-18 GHz |
| Mixer | `ZEM-4300+` | Mini-Circuits | Double-balanced, 300-4300 MHz |
| Mixer | `ZX05-73L+` | Mini-Circuits | Wideband, 2400-7000 MHz |
| Mixer | `ADL5801` | Analog Devices | Active, 10 MHz-6 GHz |
| Equalizer | `EQY-15-24+` | Mini-Circuits | 15.7 dB fixed slope, 6-20 GHz |
| Equalizer | `MEQ0-20ASM` | Marki Microwave | 0-20 GHz, negative slope |
| Equalizer | `EQY-4-123+` | Mini-Circuits | 4 dB fixed slope, DC-12 GHz |
| Equalizer | `EQY-9-123+` | Mini-Circuits | 9 dB fixed slope, DC-12 GHz |
| ADC | `AD9226` | Analog Devices | 12-bit, 65 MSPS |
| ADC | `ADC12D1600` | Texas Instruments | 12-bit, 3.2 GSPS |
| ADC | `AD9680` | Analog Devices | 14-bit, 1.25 GSPS dual |
| ADC | `AD9208` | Analog Devices | 14-bit, 3 GSPS dual |
| ADC | `LTC2208` | Analog Devices | 16-bit, 130 MSPS |
| ADC | `ADS54J60` | Texas Instruments | 16-bit, 1 GSPS dual |

Built-in definitions have no **Edit** button; they cannot be changed in place.

Mixer NF entries are model inputs, not automatically converted datasheet figures. A datasheet NF varies with RF frequency, so each built-in entry is one stated point of that curve: its `test_conditions` (`nf_rf_frequency_Hz`, `nf_if_frequency_Hz`, and for the ADL5801 `nf_vset_V` and `nf_sideband`) and `notes` give the RF frequency, IF, bias, and sideband label. The [ADL5801 data sheet, Rev. F](https://www.analog.com/media/en/technical-documentation/data-sheets/ADL5801.pdf) gives an SSB noise figure of 9.75 dB at fRF = 900 MHz, fLO = fRF − 153 MHz, and VSET = 2.0 V (Table 1; 11.5 dB at 1900 MHz). The simulator adds retained image noise separately from that figure. The [ADL5387 data sheet, Rev. C](https://www.analog.com/media/en/technical-documentation/data-sheets/ADL5387.pdf) gives 14.7 dB at fRF = 900 MHz and fIF = 4.5 MHz (Table 1 and Features; 12.0 dB at 140 MHz, 16.5 dB at 1900 MHz); it does not label the figure SSB or DSB, so the entry carries it unchanged. The four passive mixer entries do not identify an NF sideband convention in their cited manufacturer data. Check the original conditions and conventions before using any part as a prediction. See [mixer noise conventions](network-analyzer.md#mixer-noise-and-frequency-conversion).

## S-parameter metadata in definitions

A definition's `data_files[]` entry may carry an optional `metadata` snapshot of the Touchstone file:

```json
{
  "type": "s_parameters",
  "path": "part.s2p",
  "metadata": {
    "frequency_range_Hz": [10000000, 40000000000],
    "num_ports": 2,
    "reference_impedance_ohm": 50,
    "provenance": "measured",
    "points": 1000,
    "instrument": "Keysight Technologies N5247B",
    "capture_date": "Friday, September 05, 2025 09:46:26"
  }
}
```

The scanner reads every declared `s_parameters` file through the shared Touchstone reader and keeps the parsed band, port count, reference impedance, provenance, and header metadata (instrument, device/model, description, capture date). The file header is authoritative: a declaration that disagrees with the file is logged and the file's values are shown, never the declaration. A malformed `metadata` block is ignored without rejecting the definition, and a missing or unreadable file leaves coverage unavailable. `provenance` uses the same tags as the file declaration: `measured`, `sourced`, `calculated`, `synthetic placeholder`, or `undeclared`.

## Noise parameters in definitions

An amplifier or other two-port definition may carry a top-level `noise_parameters` array for the source-impedance-dependent noise figure in [Mismatch Analysis](mismatch-analysis.md#noise-figure-from-noise-parameters):

```json
"noise_parameters": [
  {
    "frequency_Hz": 1000000000,
    "fmin_dB": 0.9,
    "gamma_opt_mag": 0.42,
    "gamma_opt_angle_deg": -55.0,
    "rn_ohm": 12.0
  }
]
```

Each row needs finite `frequency_Hz` (> 0), `fmin_dB` (>= 0), `gamma_opt_mag` in `[0, 1)`, `gamma_opt_angle_deg`, and `rn_ohm` (>= 0). `Gamma_opt` uses the same 50-ohm reference plane as the part's S-parameters. Rows are sorted by frequency; a malformed row is skipped and recorded as a warning on the mismatch analysis result without discarding the part or its S-parameter file. The component library scanner does not parse this table, no separate log line is emitted, and the component library form does not edit it; author it in the part JSON.

## Author a part

**New Component...** opens the **Component Form**:

1. Pick a **Type**. Changing type keeps the part number, manufacturer, description, notes, and compatible parameter values. A retained Touchstone pick is checked against the new type.
2. Fill **Part Number** (required), and optionally **Manufacturer**, **Description**, and **Notes** — the description and notes show in the tooltip.
3. Set the type's parameters, for example **Gain (dB)** for an amplifier, or the filter type and cutoffs for a filter. Each field shows its range; a field outside it is flagged in red, and **Save** stays disabled until every issue is fixed.
4. For types with **S-parameter File**, use **Browse...** to pick a Touchstone file. Preflight uses the same loader as placement and reports the port count, declared data origin, and band coverage when readable. Fix a refused file or **Clear** the attachment before saving. A new pick is copied beside the part's JSON.
5. Pick **Save To**: **Project** or **Global**. The form shows the full JSON path before writing, including the actual manufacturer folder and filename.

**Save** selects the part in the library immediately, even if the current search would hide it. The library shows the saved scope and path; if the saved copy is shadowed or ambiguous, it identifies that copy separately from the Add target. No **Refresh** is needed. Save does not place a node, change the circuit's dirty state, or add a circuit undo step. [Circuit undo](undo-redo.md) does not remove or restore library files.

A Project or Global part's **Edit** button shows its existing attachment and saves back to the same JSON. **Clear** removes the S-parameter reference on Save, not the file on disk. Parts already on the canvas keep their copied parameters.

**Open** binds the Project library to the opened project's folder. **New** returns it to the working directory. **Save As** across folders binds to the destination's `rf-sim-libraries` without copying definitions from the previous folder. Switching graphs keeps the same Project library.

### Delete a part

Open the **...** menu on a Project or Global definition and choose **Delete...**. The **Delete part?** popup names the exact scope and JSON path and explains that it removes the JSON and its data files. **Cancel** keeps it. The library panel reports any failure; if the JSON could not be removed, the row stays for retry. Read-only definitions do not offer this action. Deleting a library part never touches placed components: they keep their copied parameters.

## Refresh

Click **Refresh** to rescan every library root — global, team, project, built-in, and extension data packs. The panel reports the number of definitions loaded and rejected. Expand **Rejected definitions** to find each rejected file's scope, path, and reason. Use Refresh after editing or deleting definition files outside the app, or after adding an extension data pack. Refresh never touches placed components or the project's dirty state.

## Team library root

Expand **Library roots** in the browser to see the resolved Project, Global, Team, and Built-in paths and the Team status. **Disabled** means no folder is configured; **Missing** means it cannot be found; **Empty** means it has no part definitions; **Invalid** means the folder cannot be scanned or at least one definition was rejected. Valid siblings remain usable. Expand **Rejected definitions** for file-specific reasons.

**Team settings...** opens the existing Settings window. Under **Team library root**, **Browse...** chooses the shared checkout and **Clear** disables it. Team parts have the `[T]` badge and are read-only in the app, like Built-in parts. Commit and publish definitions and their data through Git, update the local checkout, then click **Refresh**. The simulator does not sync or publish Team files.


## Swap a placed part

Select a node that was inserted from the library and click **Replace...** in Properties. The picker starts with alternatives of the same type. To look at other types, select **Include other types**. Search or browse the results, select a part, and inspect **Details**. Click **Replace** to apply; selecting a row does not edit the circuit. The current part is not offered as a replacement.

The successor keeps:

- the component's id, canvas position, and selection;
- its links, reattached by port index — input 1 to input 1, output 1 to output 1;
- its probes, group membership, and the [Network Analyzer](network-analyzer.md) and [Power Meter](power-meter.md) points that name it;
- one undo step, named `Change <old part> to <new part>`.

It starts from the new part's library parameters, not the old part's edited values. Under **Part**, Properties reports the definition's scope and path and what model the replacement uses, or why it was refused. For example, a linked splitter output blocks a change to a one-output part, and invalid measured states block a change to a measured step attenuator.

## Extensions and agents

Extension data packs can contribute library roots of their own; manage extensions under **Tools > Extensions...**. An [agent](agent-mcp.md) can create validated JSON-only parts with `library_create` — they appear in the browser immediately.
