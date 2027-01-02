# touchstone — AGENTS.md

## Purpose

Own Touchstone file parsing and the `SParameterData` model that every S-parameter consumer reads.

## Ownership

- `include/` and `src/`: `TouchstoneParser` (`touchstone_parser.h`), `SParameterData` (`s_parameter_data.h`), and `SParameterFileState` (`s_parameter_file_state.h`).
- Consumers read S-parameter files through `SParameterData`; none parses a Touchstone file itself.

## Local Contracts

### Touchstone Parsing Contract

- Two-port Touchstone v2.0 files require `[Two-Port Data Order]`; the parser honors `12_21` and `21_12`. Files with three or more ports use row-major parameter order.
- A Touchstone v2 `[Number of Ports]` declaration must agree with the file suffix. Measured DSA asset import also requires at least one frequency point and finite normalized two-port values.
- Touchstone origin is read from full-line header comments before network data. An explicit `RF Simulator provenance:` tag overrides recognized legacy headers, regardless of order. Values are `measured`, `sourced`, `calculated`, and `synthetic placeholder`; conflicting or unrecognized tags leave origin undeclared. Without a tag, the parser recognizes the existing AM1143 synthetic-placeholder comment, `S<n>P File: Measurements:` VNA export lines and the Analog Devices measured-sample note as measured, and the Filter Designer `Synthesized ` header as calculated. A vendor instrument line supplies header metadata only, never origin. `SParameterData` keeps origin with the loaded samples and clears it on failed or replacement loads. `touchstoneOriginName`, `parseTouchstoneOriginName`, and `touchstoneOriginLabel` are the canonical tag and display-label helpers.
- Leading header comments also fill `TouchstoneHeaderMetadata`: the VNA instrument line (`Vendor,Model,…`), `Device:` or `Model Number:`, `Description:`, and `Date:` values. Values stop at a tab or a run of two spaces so several `Key: value` fields on one vendor line separate. `SParameterData::fileInfo()` returns a `TouchstoneFileInfo` summarizing point count, frequency band, port count, the file's declared reference impedance (before renormalisation to 50 Ω), provenance, and header metadata; `touchstoneCoverageText`, `touchstoneBandText`, `touchstoneFrequencyText`, and `touchstoneHeaderText` format those values for UI surfaces.
- Reference impedance: the option line `R n` sets it; v2.0 `[Reference]` overrides it and may span lines. A `[Reference]` with differing per-port values is refused and logged, since per-port renormalisation is not implemented. `R` is accepted by the parser; `SParameterData::load()` refuses a non-positive R.
- `SParameterData::load()` renormalises a uniform reference R to 50 Ω: Z = R(I−S)⁻¹(I+S), S' = (Z−50)(Z+50)⁻¹. `TouchstoneParser::parse()` returns file values and the file reference unchanged.
- `SParameterData::installGainProfile()` installs an in-memory 2-port response without a file (S21 = the given linear gains, S11/S12/S22 = 0). The S21 Profile component builds its table this way; interpolation, edge hold, and out-of-band marking are the file path's. `gainProfile()` is true only for that installation and false after file/byte loads, so consumers can flag the zero reflection coefficients as missing data.
- The agent `data_file_read` tool reports raw file samples with `reference_impedance_ohm`; it does not renormalise. Read the reference field to interpret them.

### S-parameter Contract

- `SParameterData::toJson()`/`fromJson()` round-trip the exact in-memory response grid, reference impedance, origin, header metadata, file digest, and gain-profile flag without reading a file; `fromJson()` is transactional and rejects malformed, non-finite, or non-monotonic state. `SParamFileState::toJson()` wraps that payload with `mode` and `kind`, and `sparamFileStateFromJson()` restores it for clipboard pastes.
- `SParameterData::interpolate()` evaluates negative frequencies at `|f|` and returns the conjugate response, matching a real-valued network's frequency symmetry.
- `SParameterData::applyToTone()`, `applyPhaseToTone()`, and `SParameterData::applyToBinPhase()` are the single application path for a forward coefficient: tone power and phase, phase only for output-referred nonlinear products whose power already includes the gain, and the per-bin phase `input phase + arg(S)`. File-backed engines, including the RF switches, use them; do not inline `arg(S)`/`10*log10` math in an engine.

## Work Guidance

## Verification

- `tests/test_touchstone.cpp`: Catch2 cases tagged `[touchstone]`, in the `tests` target (see [tests/AGENTS.md](../tests/AGENTS.md)).

## Child DOX Index

None.
