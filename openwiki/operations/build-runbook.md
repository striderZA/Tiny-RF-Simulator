---
type: Runbook
title: Build & Operations
description: Reliable contributor and release-operator procedures for configuring, building, testing, formatting, installing, packaging, and troubleshooting Tiny RF Simulator. Covers pinned dependency fetching, platform constraints, executable-relative runtime data, CI gates, and release publication.
tags: [build, testing, packaging, ci, operations, release]
sources:
  - id: openwiki-source-bf5be0c9253ed1d07b502e10
    resource: repo://.githooks/pre-commit
  - id: openwiki-source-baf30c604828cfde90a8ab63
    resource: repo://.githooks/pre-push
  - id: openwiki-source-17e3636a8122b268d25b0c21
    resource: repo://.github/actions/build-and-test/action.yml
  - id: openwiki-source-4d1d392666be6dfdd7a91a2e
    resource: repo://.github/workflows/release.yml
  - id: openwiki-source-5f1fbd4979e8254a53e79f25
    resource: repo://app/src/app.cpp
  - id: openwiki-source-f8c30b6d300fb033e11282e7
    resource: repo://app/src/extension_manager.cpp
  - id: openwiki-source-d44494ef3e497fea81240ef8
    resource: repo://CMakeLists.txt
  - id: openwiki-source-3ce882f1e6c92c2ec4ddc6c9
    resource: repo://common/session_state.h
  - id: openwiki-source-f317ee207e1653d2033c81a4
    resource: repo://CONTRIBUTING.md
  - id: openwiki-source-6236844d67c4b6a4f4573508
    resource: repo://layout/src/layout_manager.cpp
  - id: openwiki-source-c5119c072dddff32b56e1e2e
    resource: repo://scripts/format.sh
  - id: openwiki-source-d86f2b14681b2024bcf52a41
    resource: repo://scripts/install-clang-format.sh
  - id: openwiki-source-76478c25db28b99104e23105
    resource: repo://scripts/release.sh
  - id: openwiki-source-84d4847b3b591b7a766682c8
    resource: repo://scripts/test-githooks.sh
  - id: openwiki-source-5063b6aa8934c32dd8a94ee1
    resource: repo://tests/AGENTS.md
  - id: openwiki-source-fa68239bf614d837d7e5522c
    resource: repo://tests/CMakeLists.txt
  - id: openwiki-source-08f846c8582718824d718b09
    resource: repo://tutorial/src/tutorial_state.cpp
generated: { by: "omp", at: "2026-12-18T11:15:26.321Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T11:15:26.321Z
---

# Build & Operations

The project is a C++20 CMake build. The application version comes from the `project (RfSimulator VERSION ...)` value in `CMakeLists.txt`. Build artifacts go to `build/bin`, libraries to `build/lib`, and FetchContent sources to `build/_deps`.

## Build lifecycle

```mermaid
flowchart TD
    A["Choose compiler and build directory"] --> B["Configure with CMake"]
    B --> C["Fetch pinned dependencies"]
    C --> D["Build targets"]
    D --> E["Run CTest and focused checks"]
    E --> F{"Release tag?"}
    F -- "No" --> G["Format and review changes"]
    F -- "Yes" --> H["Validate version and changelog"]
    H --> I["Run the selected release matrix"]
    I --> J["Package Linux and Windows artifacts"]
    J --> K["Create draft GitHub release"]
```

This shows the local build path and the tag-triggered release path; publication follows draft review.

## Prerequisites and platform rules

- CMake 3.20 or newer, Ninja, Git, and a C++20 compiler are required. OpenGL development libraries and GLFW's platform dependencies are required on Linux/macOS.
- Windows CI uses MSYS2 **CLANG64** and clang; MinGW-w64 GCC is also supported, but MSVC `cl.exe` is not. Configure requires `MSYSTEM_PREFIX` to locate the toolchain runtime DLLs, and a missing DLL fails configure. Clear the build directory when changing compiler.
- Linux release legs use GCC 14, and the minor/major matrix adds Clang 18; see [CI and release operations](#ci-and-release-operations). Linux legs configure with `-DGLFW_BUILD_WAYLAND=OFF`; use that option on Linux when X11 compatibility is needed.
- Enable hooks once per clone if you want commit-time checks:

```bash
git config core.hooksPath .githooks
```

CI checks with clang-format 18; the resolver accepts newer majors but their output may differ. See [CONTRIBUTING.md](../../CONTRIBUTING.md) for the pinned installer and current setup.

## Configure and build

Configure with the platform's compiler pair; use `clang++` and `clang` in the Windows MSYS2 CLANG64 shell:

```bash
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
cmake --build build
```

For an optimized build:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
cmake --build build
```

Subsequent builds reuse `build/_deps` and the CMake cache. The root project enables `compile_commands.json` export, so `build/compile_commands.json` is available to clangd.

### When to reconfigure or clean

- Source edits normally need only `cmake --build build`.
- Re-run `cmake -B build` after adding or removing sources, targets, subdirectories, or CMake options.
- Delete `build/` and configure again when switching compilers or generators, or when the dependency cache is broken. On Unix:

```bash
rm -rf build
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
cmake --build build
```

Do not clean merely because a normal source change was made; cleaning discards fetched sources and the configure cache.

## FetchContent and reproducibility

The root `CMakeLists.txt` fetches dependencies into the active build tree. The pinned references are:

| Dependency | Repository | Reference |
|---|---|---|
| imgui | `ocornut/imgui` | `7e1b65d26d52e9dd199d889c148c72184de647b4` |
| implot | `epezent/implot` | `7eeb9168d2e5e6b14e266d8782ecf7e649dfc3a4` |
| GLFW | `glfw/glfw` | `92dcf4ce74f2e2554a98fea09be7c705c17daa5a` |
| Catch2 | `catchorg/Catch2` | `v3.4.0` |
| imgui_test_engine | `ocornut/imgui_test_engine` | `fdc1cb0930fa9bc2bef1d884bf2c10b570d29170` |
| imnodes | `Nelarius/imnodes` | `2d0c280b07b2f62b120034811cc6e41251673961` |
| portable-file-dialogs | `samhocevar/portable-file-dialogs` | `c12ea8c9a727f5320a2b4570aee863bbede2a204` |
| kissFFT | `mborgerding/kissfft` | `131.1.0` |
| nlohmann/json | `nlohmann/json` | `v3.11.3` |

imgui, implot, GLFW, imgui_test_engine, imnodes, and portable-file-dialogs use commit pins; Catch2, kissFFT, and nlohmann/json use tags. imnodes, portable-file-dialogs, and kissFFT are fetched with `FetchContent_Populate`, so their upstream CMake files are not used. Change pins only deliberately and reconfigure a clean build when validating such a change.

## Running the application

The executable is emitted as follows:

```text
build/bin/tiny-rf-simulator
build/bin/tiny-rf-simulator.exe   # Windows
```

Runtime assets use executable-relative paths:

- `component_data/` and `extensions/` are installed beside the executable. Build-tree runs use source-tree fallbacks; component-data lookup prefers the installed executable-relative root when present.
- `LayoutManager` stores the default layout at `<exe_dir>/rf_simulator_layout.ini` and named layouts under `<exe_dir>/layouts`.
- Tutorial completion is stored at `<exe_dir>/.tutorial_completed`.
- `SessionState` persists window preferences to `<exe_dir>/app.ini` on Windows only; it is a no-op on non-Windows platforms. Project files separately store a subset of window flags.
- Extension discovery also considers user and project-local roots. Source-tree built-ins take precedence over executable-relative, global, and project-local duplicates; project-local external tools remain trust-gated.

Keep `component_data/` and `extensions/` beside the executable: the install tree and release packages place them under `bin/`. On Windows, app-level tests share `app.ini`; layout and tutorial tests share executable-relative files.

## Tests and isolation

Run the complete CTest registration with failure output:

```bash
ctest --test-dir build --output-on-failure
```

Focused commands:

```bash
build/bin/tests "[sparam]"
ctest --test-dir build -R 'test_test_flow_widget|test_issue87_flow' --output-on-failure
```

CTest discovers the main Catch2 cases and also registers standalone executables. Windows release builds check both the main executable's registration floor and the combined Catch2 floor, defined in `.github/workflows/release.yml`, to detect dropped cases. UI tests (`test_ui` and `test_ui_font`) are local-only on all platforms.

CTest can run discovered cases in parallel, but do not run two CTest invocations against the same build tree concurrently. Some app-level tests share Windows `app.ini`, layout and tutorial tests share `<exe_dir>/layouts` and `.tutorial_completed`, and extension tests mutate the source `extensions/` root. Relevant targets use `RUN_SERIAL` within one CTest invocation, but that does not serialize separate CTest invocations. Benchmarks are excluded from release CI with `-E "Benchmark"`.

## Format and local gates

The checked file set is shared by CI and the pre-commit hook through `scripts/format-dirs.sh`:

```bash
bash scripts/format.sh --check       # required before submitting
bash scripts/format.sh --check --all # optional full CI-scanned set
bash scripts/format.sh               # reformat changed files
```

Run the local release-equivalent gates before a PR or release preparation:

```bash
bash scripts/format.sh --check
cmake --build build
ctest --test-dir build --output-on-failure
```

### Git hook gates

Enable the repository's local hooks once per clone:

```bash
git config core.hooksPath .githooks
```

The pre-commit hook first checks the staged change size: above 100 changed lines it warns, and above 200 it blocks the commit. It then checks staged C++ with clang-format 18 using the shared directory list in `scripts/format-dirs.sh`. The commit-msg hook enforces the `<type>[(scope)][!]: <summary>` subject format. The pre-push hook blocks non-fast-forward updates to existing remote refs. For an intentional one-off rewrite, use `RFSIM_ALLOW_FORCE_PUSH=1 git push <same arguments>`; `git push --no-verify` skips all hooks. Run `bash scripts/test-githooks.sh` after editing anything under `.githooks/`.

## Install and package

The install tree places the executables and runtime payloads together:

```bash
cmake --install build --prefix /path/to/install
```

The root and `agent/mcp` CMake files install `tiny-rf-simulator` and `rf-sim-mcp` into `bin/`, so they sit side by side in the install tree. `component_data/` and `extensions/` are installed under `bin/`, and documentation is installed under `share/doc/rf-simulator`. CPack generates `TGZ` packages off Windows and `ZIP` packages on Windows:

```bash
cpack --config build/CPackConfig.cmake
```

A package must retain `component_data/` and `extensions/` beside the executable (under `<prefix>/bin/` in the install tree). The release-workflow archives are described under [Release artifacts](#release-artifacts).

## CI and release operations

Pull requests run no automated CI. Release tags and manual release dispatch run the format check, the Linux Debug AddressSanitizer job, and the package matrix; only tag runs create a draft release, so dispatch validates without publication. The docs workflow (`.github/workflows/docs.yml`) runs its link gate on pushes to master that touch documentation. The former `master-push.yml` workflow was removed in `33f05f90`.

Each release tag runs version/changelog validation and the clang-format check, then builds and tests the Linux GCC 14 and Windows CLANG64 Release packages. Minor/major tags additionally run Linux Clang 18 Debug and Windows CLANG64 Debug legs. Every leg excludes benchmarks and UI tests. Windows legs verify registration floors. Once required jobs succeed, the release job creates a draft; publishing the draft is a separate step. See [CONTRIBUTING.md](../../CONTRIBUTING.md) for the complete release procedure.

### Release preparation

Prepare releases only after adding a changelog section for the version to `CHANGELOG.md`. The usual path prepares a `release/vX.Y.Z` branch for review, then tags the merged version on `master`:

```bash
# POSIX shells
bash scripts/release.sh X.Y.Z
bash scripts/release.sh X.Y.Z --dry-run
bash scripts/release.sh X.Y.Z --on-master
bash scripts/release.sh X.Y.Z --tag

# Windows (Git for Windows MSYS)
sh scripts/release.sh X.Y.Z
sh scripts/release.sh X.Y.Z --dry-run
sh scripts/release.sh X.Y.Z --on-master
sh scripts/release.sh X.Y.Z --tag
```

Prepare mode refuses a working tree with changes other than `CHANGELOG.md` and refuses a version not greater than the current one. It creates the release branch (unless `--on-master`, which commits the bump directly on master), bumps the `project (RfSimulator VERSION ...)` line in `CMakeLists.txt`, runs the format, build, and test gates unless `--skip-gates` is given, and commits `CMakeLists.txt` and `CHANGELOG.md`. Tag mode refuses unless the working tree is clean and HEAD is on `master`. It then finds the commit on `master` that adds the version line to `CMakeLists.txt` (the release commit, which need not be HEAD), checks its `CHANGELOG.md` section, creates an annotated tag on that commit, and pushes the tag.

On Windows, run the release script as `sh scripts/release.sh …` from Git for Windows MSYS. Because its `sed -i` can normalize mixed line endings in `CMakeLists.txt`, verify `git diff HEAD~1 --stat -- CMakeLists.txt` shows only the expected two-line version change before pushing. If it does not, restore `CMakeLists.txt` from `HEAD~1`, reapply the version bump byte-preservingly, and amend the preparation commit.

### Release artifacts

- `rf-simulator-linux-x86_64.tar.gz` has the two executables, `component_data/`, and `.agents/skills/` at archive root.
- `rf-simulator-windows-x86_64.zip` contains one `rf-simulator-windows/` folder with both executables, CLANG64 runtime DLLs, `component_data/`, and `.agents/skills/`.

## Troubleshooting

| Symptom | Action |
|---|---|
| Windows configure/build fails with MSVC | Use MSYS2 CLANG64 and `clang++`; clear the build directory before switching compilers. |
| FetchContent is slow or headers are missing | Let the first configure finish; inspect `build/_deps`; reconfigure or clean only if the dependency cache is incomplete. |
| Link errors after adding files | Add the source to its module `CMakeLists.txt`, then reconfigure. |
| Linux GLFW/Wayland configuration trouble | Reconfigure with `-DGLFW_BUILD_WAYLAND=OFF` and install the X11/OpenGL development packages. |
| UI test hangs or fails headlessly | Run UI tests locally with a display; CI excludes them on all platforms. |
| Tests disappear on Windows | Compare `build/bin/tests.exe --list-tests` and the aggregate Catch2 count to the floors in `release.yml`. |
| Parallel tests fail around shared app state or extensions | On Windows, app-level tests share `app.ini`; layouts and tutorial tests share executable-relative state and extension tests mutate the source `extensions/` root. Clean leftovers, run one CTest invocation, honor `RUN_SERIAL`, and never overlap separate CTest runs on one build tree. |
| Installed app cannot find examples or extensions | Verify the executable directory contains `component_data/` and `extensions/` (`<prefix>/bin/component_data/` and `<prefix>/bin/extensions/` for an install tree), rather than relying on the source-tree fallback. |
