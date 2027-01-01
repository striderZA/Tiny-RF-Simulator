# Passive RF Components

The canvas includes circulating, coupling, and phase-shifting components for duplexers, PA protection, signal sampling, phased arrays, and delay matching.

## Circulator and Isolator

A **Circulator** has three physical ports, each with an input pin and an output pin labelled `1`, `2`, and `3`. A wave entering port 1 leaves port 2 at the **Insertion Loss**, port 2 feeds port 3, and port 3 feeds port 1. The reverse direction leaks at the **Isolation** level (port 1 to 3, port 2 to 1, and port 3 to 2); each port's own output is matched.

An **Isolator** is the two-port form: port 1 feeds port 2 with insertion loss, and a wave entering port 2 leaks back to port 1 only at the isolation floor. Use input `1` and output `2` for a forward chain; the reverse pair exposes the isolation.

## Directional Coupler

A **Directional Coupler** has four physical ports, each with an input pin and an output pin labelled `1` to `4`. Ports 1 and 2 are the main line; ports 3 and 4 are the coupled and isolated ports. A wave entering port 1 leaves port 2 at the **Insertion Loss**, port 3 at the **Coupling** level, and port 4 at the isolated level, which sits `Coupling + Directivity` below the input. The other three input ports use the same reciprocal rotation, so a reflection entering port 2 couples to port 4.

## Phase Shifter and Delay Line

A **Phase Shifter** has one input and one output. Its **Phase** is a constant shift in degrees; its **Time Delay** is a true time delay in seconds, whose phase is linear versus frequency: `phi(f) = phase_deg - 360 * f * delay_s`, wrapped to ±180° for each tone and grid bin. A positive delay lowers the phase at positive frequencies and raises it at negative frequencies. **Insertion Loss** attenuates every tone and bin.

## Noise and incompatible inputs

These components are passive: each path with power gain `g` passes `g` of the input noise and adds `kT * (1 - g)` of thermal noise; unconnected input ports act as 290 K terminations. When two connected inputs have different frequency grids, or one is complex baseband and the other RF, the outputs are refused (empty, with `REFUSED` in the node hover summary) rather than resampled or mixed.
