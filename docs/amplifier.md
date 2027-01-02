# Amplifier

The Amplifier component adds gain, noise figure, and distortion to a signal. Set **NF (dB)** in the Inspector in either mode. In **Ideal** mode, set **Gain (dB)** directly. In **S-Parameter** mode, the Touchstone response sets the small-signal power gain `G(f) = |S21(f)|²`.

Amplifier noise figure is referred to a 290 K input. For configured noise factor `F = 10^(NF/10)`, each S-parameter bin passes input noise density times `G` and adds `G·k·290 K·(F−1)` W/Hz. With a 290 K input, output noise density is `G·F·k·290 K`, so the stage reads the configured NF wherever gain is nonzero and the file covers the frequency. This applies to both gain and loss bins; 0 dB NF adds no noise. The file supplies gain and phase, not noise parameters. RF Budget uses the same small-signal model.

**Existing projects:** The previous S-parameter amplifier model reported NF equal to insertion loss for a 290 K source. Now it uses the saved **NF (dB)** without rewriting it. For example, S21 gain of +15.822936 dB with a configured NF of 2.3 dB now reports 2.3 dB instead of −15.822936 dB. Noise levels, SNR, and budget verdicts can change in either direction; recheck them after opening an existing project. Small-signal gain, Ideal mode, and passive components are unchanged.
An out-of-range negative saved NF adds no noise, like 0 dB, but its saved value is preserved.

Distortion stays off until you tick **Enable** under **Nonlinearity** in Properties. Then the component makes harmonic and intermodulation products from its OIP2 and OIP3 intercept points. While OIP3 is still at its default of 100 dBm, setting P1dB sets OIP3 9.6 dB above it.

Each intercept can be one value for the whole component. For intercepts that change with frequency, load an amp-f file instead.

## Set single values

1. Select the Amplifier. In the Inspector, set **NF (dB)** and, in **Ideal** mode, **Gain (dB)**.
2. Under **Nonlinearity**, tick **Enable**. The **OIP2 (dBm)**, **OIP3 (dBm)**, **P1dB (dBm)**, and **AM-PM (deg/dB)** fields appear.

**AM-PM (deg/dB)** is optional and defaults to 0 (off). A positive value advances the phase of a compressed tone by `-AM-PM × compression_dB` degrees, where compression is negative dB (so 1 dB of compression advances the phase by the coefficient's value). The same phase feeds the harmonic and intermodulation products, so the compressed fundamental and its distortion products stay phase-coherent. No AM-PM data is supplied by the component library or a data file; enter a measured or assumed coefficient you intend to use. Distortion products also carry the phase combination of their input tones when AM-PM is off.

## Load an amp-f file

An amp-f file (`.ampf`) is a text table of intercepts against frequency. A file can hold several blocks, one for each operating condition, such as a gate voltage or temperature. The format is described in the [amp-f v1 specification](resources/ampf_v1_spec.md).

The **amp-f File** section appears only while **Enable** under **Nonlinearity** is on.

1. Click **Browse** and choose a `.ampf` or `.txt` file. The path appears after **File:**.
2. Pick a block in the **Block** list. Each entry lists the block's identity in key order, such as `TEMP=-40 VG=2.5`. The identity holds the block's VAR and COND values and any DEVICE defaults it inherits. A block with no identity values reads `(no VAR or COND)`.
3. A file with one block selects it automatically. **(automatic)** clears your choice, and it works only for a file with one block.
4. To remove the file, click **Clear**.

To select a block by operating condition instead, use **Conditions**. Tick **Temperature** to match the block's `TEMP` key (or `temperature_C`), and tick **Supply** to match `VDD`, `VCC`, `VEE`, or `vdd_V` (the first of those keys present in the file; negative supply values are allowed for negative rails such as `VEE`). Condition entries join the block's VAR/COND selection. Condition values compare by value with a 1e-12 relative tolerance, so a spinner value such as 4.80 V still matches a block's decimal `4.8`; explicit VAR/COND entries still compare exactly. If no block matches, or more than one matches, the message says so and no block is active. Picking a block in the **Block** list clears the condition fields. Unticking **Temperature** or **Supply** keeps the stored value and displays it disabled; ticking it again restores that value. The component's stored test-condition metadata is not applied automatically; set the operating point you want to simulate. The condition fields are saved with the project and are available as library parameters.

## Which values are used

Each intercept is read at a tone's frequency, not at the product's own frequency: a harmonic uses the tone it is a harmonic of, and an IM3 product (`2f1 ± f2`) uses the fundamental it squares (`f1`). A missing value (`NaN`) passes to the next source at that frequency. Gain below means the amplifier's gain at that same frequency.

**OIP3** (third-order products) comes from the first source with a value:

- With an amp-f block active: `OIP3_dBm`, then `IIP3_dBm` plus gain, then `OP1dB_dBm` plus 9.6 dB, then `IP1dB_dBm` plus gain plus 9.6 dB. Values are interpolated linearly between the file's rows, and the nearest row is held outside the file's range. An active block replaces the AMP file (`.amp`) entirely. If none of these has a value at that frequency, the **OIP3 (dBm)** field is used, never the AMP file.
- With no amp-f block active and an AMP file (`.amp`) loaded that has an OIP3 or IIP3 section: its OIP3 section, or else its IIP3 section plus gain.
- Otherwise: the **OIP3 (dBm)** field.

**OIP2** (second-order products) comes from the first source with a value:

- With an amp-f block active: `OIP2_dBm`, then `IIP2_dBm` plus gain. If neither has a value at that frequency, the **OIP2 (dBm)** field is used.
- Otherwise: the **OIP2 (dBm)** field. An AMP file (`.amp`) does not supply OIP2.

Second-order intermodulation (IM2) products, at the sum and difference of two tones, use the lower of the two tones' OIP2 values to set the cross-term coefficient. Each OIP2 is read at its own tone's frequency, so the product's frequency does not change the value used. This is the worst-case choice: it gives the larger IM2 product.

Only the six intercept columns above affect the signal. Gain, NF, S-parameter, and VSWR columns are read but not applied yet.

## Touchstone S-parameter band

A Touchstone file (`.s2p`) covers a frequency band. Inside the band, S-parameters are interpolated between its points. Outside the band they hold the value of the nearest edge point, which is not a measurement. The inspector shows the file's band. The Amplifier, Attenuator, Equalizer, and Ideal Filter mark each out-of-band tone and sweep bin, and keep those marks through their S-parameter and manual modes. The Splitter's S-parameter mode marks its outputs the same way, and back in manual mode its outputs carry the input's marks through instead. Other blocks do not copy the marks, so a mark is lost after them. The held value still sets the gain in the signal path, and the Network Analyzer shows such points as NaN. In S-parameter mode the compressor adds the file's forward phase at each tone's frequency, and each distortion product also takes the forward phase at its own frequency.

## Errors

- A file that cannot be read, or does not follow the format, is not used. Its path stays in the **File** line, and the error appears in red below the section. The message names the file and, for a problem on one line, that line.
- If no block, or more than one block, matches the selection, the error says so, and no block is active. The same applies when a temperature or supply condition matches no block, when the file declares no matching condition key, or when a condition conflicts with the selected VAR/COND values.
- When no block is active, the rules above apply without an amp-f block. So an AMP file (`.amp`) still supplies OIP3 when one is loaded.
- Files over 256 MiB are rejected before they are read.

## Save and load

- The project keeps the file reference, the selected block, and the temperature and supply condition fields.
- A file inside the project folder is saved as a path relative to the project file.
- A file outside the project folder is copied into the `rf_data` folder beside the project when you save. If a copy cannot be made, for example because the file is missing, is a symbolic link, or is over 256 MiB, the save fails and the existing project file is left unchanged.
