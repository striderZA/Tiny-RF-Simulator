# Install

## Install with one command

The installers are attached to each release as `install.sh` and `install.ps1`, so you can install from the newest release without downloading anything by hand.

**Linux (or Windows Subsystem for Linux):**

```bash
curl -fsSL https://github.com/striderZA/Tiny-RF-Simulator/releases/latest/download/install.sh | sh
```

**Windows (PowerShell):**

```powershell
powershell -ExecutionPolicy ByPass -c "irm https://github.com/striderZA/Tiny-RF-Simulator/releases/latest/download/install.ps1 | iex"
```

The commands install the newest release into a per-user location — `~/.local/share/rf-simulator` on Linux (with `rf-simulator` and `rf-sim-mcp` linked into `~/.local/bin`; create `~/.local/bin` and put it on your `PATH` if it is not there yet) and `%LOCALAPPDATA%\rf-simulator` on Windows (with a user-`PATH` entry and a Start Menu shortcut unless you pass `-NoPath` / `-NoShortcut`). Running the same command again upgrades in place and preserves your settings: the files the simulator writes beside its executable (the window layout, named layouts, the tutorial marker, extension trust records, and on Windows the session state `app.ini`) are kept. Each installer also sets up the release's agent skills in `~/.agents/skills` (Linux) or `%USERPROFILE%\.agents\skills` (Windows) — see [Agent skills](#agent-skills) below.

The piped form installs with the defaults only. To pass options, download `install.ps1` from the release page and run it as a file:

```powershell
powershell -ExecutionPolicy ByPass -File .\install.ps1 -Version X.Y.Z
```

## Install from an archive

Alternatively, download the archive for your system from the newest release on the [GitHub Releases page](https://github.com/striderZA/Tiny-RF-Simulator/releases). Every release also publishes a `SHA256SUMS` file you can use to check your download:

```bash
sha256sum -c SHA256SUMS --ignore-missing
```

| System | Archive | Contents |
| --- | --- | --- |
| Linux (x86_64) | `rf-simulator-linux-x86_64.tar.gz` | Two executables at the top level, `rf-simulator-linux` and `rf-sim-mcp`, plus `component_data/`, `.agents/skills/`, and `share/` containing the desktop entry and icons |
| Windows (x86_64) | `rf-simulator-windows-x86_64.zip` | A folder, `rf-simulator-windows`, with `tiny-rf-simulator.exe`, the agent bridge `rf-sim-mcp.exe`, the two runtime DLLs (`libc++.dll` and `libwinpthread-1.dll`), the `component_data/` folder with the built-in component library, and the `.agents/skills/` folder with the agent skills |

## Install with a script

You can also download the installer from the repository (`scripts/install/`) and run it with its options. Both download the release archive and its `SHA256SUMS` file, verify the checksum, install the app into the locations described above, and keep the files listed there across an upgrade.

**Linux:** run `scripts/install/install.sh` with `sh` or `bash`. It refuses to run on macOS. Options: `--version X.Y.Z` installs a specific release instead of the newest, `--prefix DIR` installs under a different folder, `--skills-dir DIR` installs the agent skills somewhere other than `~/.agents/skills`, `--dry-run` verifies the download without changing anything.

**Windows:** run `scripts/install/install.ps1` with PowerShell (right-click, **Run with PowerShell**, or `powershell -ExecutionPolicy ByPass -File install.ps1`). It refuses to run while `tiny-rf-simulator.exe` or `rf-sim-mcp.exe` is running. Options: `-Version X.Y.Z` installs a specific release instead of the newest, `-InstallDir DIR` picks a different folder, `-SkillsDir DIR` installs the agent skills somewhere other than `%USERPROFILE%\.agents\skills`, `-DryRun` verifies the download without changing anything, `-NoPath` skips the user-`PATH` entry, `-NoShortcut` skips the Start Menu shortcut.

Both scripts are idempotent: running them again upgrades the installed copy in place and keeps the files listed under *Files the app writes* below.

## Linux

The installer puts the executables and `component_data/` in `~/.local/share/rf-simulator` and links `rf-simulator` and `rf-sim-mcp` into `~/.local/bin`, so the simulator starts from any terminal:

```bash
rf-simulator
```

The installer also installs a **Tiny RF Simulator** desktop entry and icons under `~/.local/share`; `--prefix` places them under that prefix instead. Desktop environments discover applications from their configured data directories.

Running from an archive instead: extract it, then start the simulator from the folder you extracted into:

```bash
tar -xzf rf-simulator-linux-x86_64.tar.gz
./rf-simulator-linux
```

Both executables in the archive are already marked executable. `rf-sim-mcp` is the bridge that an AI agent client starts for you. See [Agent (MCP)](agent-mcp.md).

## Windows

The installer puts the app in `%LOCALAPPDATA%\rf-simulator`, adds that folder to your user `PATH`, and creates a Start Menu shortcut (unless you passed `-NoPath` or `-NoShortcut`; restart your terminal, or sign out and back in, for the `PATH` change to take effect), so **Tiny RF Simulator** appears in the Start Menu and `tiny-rf-simulator` runs from any new terminal.

Running from an archive instead: extract `rf-simulator-windows-x86_64.zip`, open the `rf-simulator-windows` folder, and run `tiny-rf-simulator.exe`.

Keep the DLL files, `rf-sim-mcp.exe`, and the `component_data` folder in the same folder as `tiny-rf-simulator.exe`. They are part of the archive. The Agent panel looks for the bridge in that folder, and the built-in parts are read from `component_data/library` there.

## Files the app writes

The app keeps these files beside the executable: the window layout (`rf_simulator_layout.ini`), named layouts (in `layouts/`), the tutorial marker (`.tutorial_completed`), extension trust records (`extension_trust.json`), and on Windows the session state (`app.ini`). The installers keep exactly this list on an upgrade, so all of it survives.

When **Agent Server** is on, the app also writes a connection file for the bridge. The file is kept in your user profile, not beside the executable. See [Agent (MCP)](agent-mcp.md).

## Agent skills

Each release ships the agent skills an MCP client uses when working with the simulator (see [Agent (MCP)](agent-mcp.md)). The installers copy them from the release archive into `~/.agents/skills` (Linux) or `%USERPROFILE%\.agents\skills` (Windows). A different destination: `--skills-dir DIR` / `-SkillsDir DIR`, or the `RF_SIM_SKILLS_DIR` environment variable.

The copy updates only the skills this release ships: their files are overwritten, and files you added inside a shipped skill's folder stay. Skills you or anyone else added that the release does not ship are never touched, and nothing in the skills directory is deleted. An older release whose archive has no skills is installed with a note instead.

## Built-in parts

The release archives include the built-in component library beside the executable, so a fresh download lists the 62 built-in parts in **View > Component Library**. The definitions and their S-parameter files live in `component_data/library` (`rf-simulator-windows/component_data/library` in the Windows zip); keep that folder beside the executable.

## First run

On the first launch, a **Welcome to Tiny RF Simulator** dialog offers the guided tutorial. Choose **Start Tutorial** to begin, or **Not Now** to skip it. The dialog also points to **Help > Tutorial** for running the tutorial again.
