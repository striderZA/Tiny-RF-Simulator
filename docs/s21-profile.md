# S21 Profile

The S21 Profile component applies a user-defined S21 gain to a signal from a table of frequency and gain points. Use it for custom loss or gain shapes that no built-in model captures, such as a PCB trace's insertion loss against frequency.

## Enter a table

Select the component. Under **Gain profile** in Properties, click **Add point** and edit each point's **Frequency (MHz)** and **Gain (dB)**. To delete a point, click **Remove** next to its number.

- Each point is one (frequency, S21 gain) pair. The engine sorts points by frequency; writing two points at the same frequency keeps the last gain you entered for it.
- The gain is an S21 magnitude in dB. A negative gain is loss; a positive gain amplifies.
- A component with no points is a pure 0 dB pass-through.

## What the engine applies

Between two points the engine interpolates linearly in linear magnitude — the same rule a loaded Touchstone S-parameter file follows, because the table is applied as an S-parameter response. Outside the table's band the nearest edge value is held, exactly like a file's out-of-band behavior: the held value still sets the signal, and the tone and sweep bins are marked out of band the same way the Amplifier, Attenuator, Equalizer, and Ideal Filter mark theirs (see [Amplifier](amplifier.md#which-values-are-used)).

S11, S12, and S22 contribute nothing: the component is a pass-through for reflection and leakage. For each frequency bin, its noise figure follows S21 insertion loss. With power gain `G = |S21|²`, the component uses `max(kT·(1−G), −noise_W)` as its signed thermal term, so total noise stays nonnegative while `F = 1/G` and NF equals insertion loss for a kT input at every frequency. The Inspector has no separate noise-figure control.

Older project files may contain an `nf_dB` value from an earlier S21 Profile version. It is ignored on load and omitted on the next save; the frequency-dependent S21-derived factor always applies.

The Inspector shows the table band and lists the applied gain in dB at each input tone's frequency.
