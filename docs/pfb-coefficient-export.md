# PFB Coefficient Export

**View > Filter Calculator** opens the prototype design tool. Choose **Float64**, **Signed int16**, or **Unsigned uint32** under **Coefficient format**, then select **Export coefficients** and choose a text-file destination. The export uses the calculator's current M, K, and Kaiser beta values, whether or not you have applied them to a PFB.

Each output row contains the original tap index, a tab, and the formatted value. Rows are in ascending tap index, matching `PfbFilterDesign::taps()` order. The first header line identifies the representation and documents the scale, rounding, overflow rule, and unsigned encoding. The file is text; it is not a binary image of host-endian integers.

## Numeric representations

- **Float64** writes each tap as a decimal with enough digits to round-trip a `double`. No quantization is applied.
- **Signed int16** computes `round(tap × 32767)`. The valid normalized input interval is [-1, 1], mapping its endpoints to -32767 and 32767; the remaining int16 value -32768 is unused. Ties round away from zero.
- **Unsigned uint32** computes the magnitude as `round(abs(tap) × 2147483647)`. The low 31 bits contain that magnitude; bit 31 is set for a negative tap. Thus -1 is encoded as 4294967295, not as a wrapped unsigned conversion. Ties round away from zero.

Both integer formats reject a non-finite tap or any tap outside [-1, 1], and the export is refused rather than clipping or wrapping. Scaling is fixed and is not peak-normalized to the current tap set. Integer conversion affects only the exported text; the simulator continues to use the original double-precision coefficients.
