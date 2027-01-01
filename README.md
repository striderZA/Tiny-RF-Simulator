# Tiny RF Simulator

<p align="center">
  <strong>Modular RF signal chain simulator with real-time spectrum display</strong><br>
  <em>Design a cascade of RF components and probe any node to see the spectrum.</em>
</p>

<p align="center">
  <img src="assets/banner.png" alt="RF Simulator Banner" width="70%">
</p>

<p align="center">
  <a href="https://github.com/striderZA/Tiny-RF-Simulator/actions/workflows/release.yml"><img src="https://github.com/striderZA/Tiny-RF-Simulator/actions/workflows/release.yml/badge.svg" alt="Release Build & Test"></a>
  <img src="https://img.shields.io/badge/license-Apache--2.0-blue.svg" alt="License">
  <img src="https://img.shields.io/badge/C%2B%2B-20-blue.svg" alt="C++20">
</p>

---

## 🎬 Demo

<p align="center">
  <img src="assets/gifs/trs-00-whats-new.gif" alt="Tiny RF Simulator: folding the spectrum to single-sided, probing ADC 102 OUT, and comparing two traces" width="960">
</p>

<p align="center">
  <em>Building a signal chain, probing nodes, and reading the spectrum in real time.</em>
</p>

<table>
  <tr>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-01-editing.gif" alt="Drag and align components, snap a drag, remove an amplifier, and undo and redo" width="100%"><br>
      <sub><strong>Editing</strong> — drag, align, snap, remove, undo/redo</sub>
    </td>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-02-markers.gif" alt="M1–M4 placed and dragged, delta markers, Marker Table, Peak Table, and Measure on Amplifier 101 OUT" width="100%"><br>
      <sub><strong>Markers &amp; Peak Table</strong> — M1–M4, delta markers, Measure on a probe</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-03-harmonics-im3.gif" alt="Two-tone comb with harmonics, IM3 products, TOI estimate, and marker tones" width="100%"><br>
      <sub><strong>Harmonics &amp; IM3</strong> — 2nd/3rd harmonics, IM3 products, TOI estimate</sub>
    </td>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-04-single-sided.gif" alt="Single-sided spectrum fold, complex ADC probe, Measure on, and Ref 60 dBm" width="100%"><br>
      <sub><strong>Single-sided spectrum</strong> — fold, complex ADC probe, Measure on, Ref</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-05-rf-budget.gif" alt="RX 2.4 GHz mode budget, horizontal cascade, Pass badges, and worst-case table" width="100%"><br>
      <sub><strong>RF Budget</strong> — mode budget, cascade, Pass badges, worst-case table</sub>
    </td>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-06-parts.gif" alt="Filter the component library, insert a Digital Step Attenuator, inspect it, and use the Part picker" width="100%"><br>
      <sub><strong>Parts &amp; DSA</strong> — library filter, insert DSA, inspect, Part picker</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-07-agent.gif" alt="Agent Server connected with recent MCP calls, checkpoints, and revert" width="100%"><br>
      <sub><strong>Agent &amp; MCP</strong> — connect, recent calls, checkpoints, revert</sub>
    </td>
    <td width="50%" align="center">
      <img src="assets/gifs/trs-08-settings.gif" alt="Preferences dialog showing UI font family, style, size, live preview, and library root" width="100%"><br>
      <sub><strong>Settings &amp; fonts</strong> — UI font, style, size, live preview, library root</sub>
    </td>
  </tr>
</table>

<p align="center">
  <a href="assets/gifs/README.md">More episode GIFs</a> — full Pixel Lab notes, encoding, and gates.
</p>

## ✨ Features

- 🔧 **26 component types** — Amplifiers, attenuators, digital step attenuators, equalizers, S21 profiles, mixers, filters, splitters, combiners, directional couplers, circulators and isolators, phase shifters, RF switches (1:2 and 2:1), coax cable, RF ADC, signal generator, antenna, and PFB channelizer
- 📊 **Real-time spectrum display** — probe any node in the signal chain with ImPlot
- 📐 **S-parameter support** — Touchstone file import for accurate component modeling
- 🧮 **DSP pipeline** — Polyphase filter bank channelizer, noise PSD analysis
- 🏗️ **Dirty-flag caching** — Efficient recomputation only when parameters change
- 🔀 **Subcircuits** — collapse part of the schematic into a block for reuse
- 🗂️ **Multi-graph projects** — a project holds named graphs, each with its own circuit; switch between them in the Node Editor's graph bar
- 📐 **S-Parameter Viewer** — overlay the Touchstone files linked to parts and placed components, with magnitude, unwrapped phase, group delay, markers, zoom, and pan (`View > S-Parameter Viewer`)
- 📊 **Spectrum Analyzer measurements** — harmonics, IM3 with TOI estimate, channel power / ACLR, and occupied bandwidth, alongside peak table, four markers, and hold/average trace modes
- 🧩 **Extensible architecture** — Clean engine+widget pattern for adding new components
- 🖥️ **Network Analyzer** — measures gain and noise figure of the chain between two probe points
- ⚡ **Power Meter** — total power readout at any node in the chain
- 🔌 **Extensions** — manifest-based plugins for data packs and external Tools-menu actions
- 📘 **Guided tutorial** — first-run walkthrough with panel highlighting
- 🧪 **Test Flow** — author repeatable parameter sweeps on a live circuit, capture built-in measurements, preview results, and export them as JSON (`View > Test Flow`)
- 🧮 **PFB Filter Calculator** — plot the Kaiser prototype response, compare filter metrics with a rejection target, and apply designs to PFB channelizers (`View > Filter Calculator`)
- 🎛️ **Filter Designer** — synthesize a Butterworth, Chebyshev, or Bessel lowpass ladder, read its insertion loss, ripple, return loss, and rejection, and export it as an S2P part into the project library (`View > Filter Designer`)
- 📐 **Receiver Requirements** — band, gain, and noise-figure limits, with a pass, fail, or incomplete status for each check (`View > Receiver Requirements`)
- ⚡ **Receiver output power and IIP3 checks** — output power measured at each mode's input level, and two-tone IIP3 sweeps, reported alongside gain and noise figure
- 📄 **Design Review Report** — export the requirements, budget cascades, figures of merit, plots, and flow results as one self-contained HTML report and CSV (`File > Export Design Report...`)


## 🚀 Quick Start

### Download

Install the newest release with one command:

**Linux (or WSL):**

```bash
curl -fsSL https://github.com/striderZA/Tiny-RF-Simulator/releases/latest/download/install.sh | sh
```

**Windows (PowerShell):**

```powershell
powershell -ExecutionPolicy ByPass -c "irm https://github.com/striderZA/Tiny-RF-Simulator/releases/latest/download/install.ps1 | iex"
```

The scripts download the release archive, verify it against the release's `SHA256SUMS`, install into `~/.local/share/rf-simulator` (Linux, with `~/.local/bin` symlinks) or `%LOCALAPPDATA%\rf-simulator` (Windows, with a user-`PATH` entry and a Start Menu shortcut), and set up the agent skills. Or download the archive for your system from the [Releases page](https://github.com/striderZA/Tiny-RF-Simulator/releases) — `rf-simulator-linux-x86_64.tar.gz` on Linux or `rf-simulator-windows-x86_64.zip` on Windows. The [user documentation](docs/README.md) covers installing, the first run, and the guided tutorial.

### Build from source (developers)

```bash
# Clone and build — run the configure line for your platform
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc          # Linux
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang    # Windows: MSYS2 CLANG64 (the toolchain CI and releases use)
cmake --build build

# Run
build/bin/tiny-rf-simulator.exe    # Windows; on Linux the binary has no .exe suffix
```

> 💡 **First build** takes 60-90s (FetchContent downloads all dependencies).
> For detailed setup, prerequisites, and per-platform instructions see the [Quickstart Guide](openwiki/quickstart.md).

## 🤖 Connect an Agent

An MCP client launches the local `rf-sim-mcp` bridge over standard input/output. Keep the RF Simulator GUI running, then open `View > Agent` and enable `Agent Server`; the client can connect only while the server is enabled.

Add this generic MCP server configuration to your client:

```json
{
  "mcpServers": {
    "rf-sim": {
      "command": "<install dir>/rf-sim-mcp"
    }
  }
}
```

For Claude Code, run:

```sh
claude mcp add rf-sim -- "<install dir>/rf-sim-mcp"
```

Replace `<install dir>` with the directory containing the simulator executables. On Windows, use `rf-sim-mcp.exe` in the JSON `command` and Claude Code command. The release archives ship the repo's agent skills (`.agents/skills/`), and the install scripts put them in `~/.agents/skills` (Linux) or `%USERPROFILE%\.agents\skills` (Windows); see the [user documentation](docs/install.md#agent-skills).

Agents can save and load `.rfsim` projects with `project_save` and `project_load`, which take absolute paths. They can also create validated reusable component-library JSON entries with `library_create`, then find and place them through `library_search` and `circuit_edit`. Project entries persist under `rf-sim-libraries` beside the open project file (or the working directory when no project is open); global entries persist under `$HOME/.rf-sim/libraries` or `%USERPROFILE%/.rf-sim/libraries`. Library creation does not change the circuit and accepts no arbitrary paths or asset files. Agents cannot open file dialogs.

The local bridge protects the GUI endpoint against access from other local accounts and web pages. It does not protect against software running as the same user or administrators.

---


## 📖 Documentation

| Topic | Link |
| :--- | :--- |
| User documentation | [Install, tutorial, and reference](docs/README.md) · [hosted site](https://striderza.github.io/Tiny-RF-Simulator/) |
| 🚀 Quickstart & Build | [Quickstart Guide](openwiki/quickstart.md) |
| 🏛️ Architecture | [Architecture Overview](openwiki/architecture/overview.md) |
| 📡 RF Components | [Components Reference](openwiki/domains/rf-components.md) |
| 📐 S-Parameter System | [S-Parameter System](openwiki/integrations/s-param-system.md) |
| 🧪 Testing | [Testing Guide](openwiki/testing/guidance.md) · [Test Flow (ATP)](test_flow/AGENTS.md) |
| ⚙️ Operations | [Build & Operations](openwiki/operations/build-runbook.md) |
| 📈 DSP Pipeline | [DSP Pipeline & Workflows](openwiki/workflows/dsp-pipeline.md) |
| 📚 Engineering Refs | [Amplifier model](docs/resources/amplifier_nonlinear_model.md) · [PFB channelizer](docs/resources/pfb_channelizer_info.md) · [RF ADC](docs/resources/rf_adc_info.md) · [Touchstone parser](docs/resources/touchstone_v2_parser_spec.md) |
| 🗺️ Roadmap | [ROADMAP.md](ROADMAP.md) |


## 🤝 Contributing

Contributions welcome! See [CONTRIBUTING.md](CONTRIBUTING.md) for guidelines.

Additional resources:
- [OpenWiki](openwiki/) — Generated documentation
- [AGENTS.md](AGENTS.md) — AI agent conventions

---

## 📄 License

This project is licensed under the [Apache-2.0 License](LICENSE).

