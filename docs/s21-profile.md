# S21 Profile

The S21 Profile component applies a user-defined S21 gain to a signal from a table of frequency and gain points. Use it for custom loss or gain shapes that no built-in model captures, such as a PCB trace's insertion loss against frequency.

## Enter a table

Select the component. In the Inspector, add points with **Add point** and edit each row's **Freq (MHz)** and **Gain (dB)**. Remove a row with its **-** button.

- Each point is one (frequency, S21 gain) pair. The engine sorts points by frequency; writing two points at the same frequency keeps the last gain you entered for it.
- The gain is an S21 magnitude in dB. A negative gain is loss; a positive gain amplifies.
- A component with no points is a pure 0 dB pass-through.

## What the engine applies

Between two points the engine interpolates linearly in linear magnitude — the same rule a loaded Touchstone S-parameter file follows, because the table is applied as an S-parameter response. Outside the table's band the nearest edge value is held, exactly like a file's out-of-band behavior: the held value still sets the signal, and the tone and sweep bins are marked out of band the same way the Amplifier, Attenuator, Equalizer, and Ideal Filter mark theirs (see [Amplifier](amplifier.md#which-values-are-used)).

S11, S12, and S22 contribute nothing: the component is a pass-through for reflection and leakage. For each frequency bin, the default 0 dB NF gives a passive thermal-noise floor of `kT·max(0, 1−G)`, where `G = |S21|²`. A configured NF adds enough noise to meet that figure, but never reduces the physical noise from passive loss.

The Inspector bounds **NF (dB)** edits to 0–30 dB (default 0). A finite stored value outside that range stays visible, flagged, and saved until you edit the field. Older projects without `nf_dB` load with 0 dB.

The Inspector shows the table band and lists the applied gain in dB at each input tone's frequency.
