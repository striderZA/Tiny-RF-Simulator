# Contributing to RF Simulator

Thanks for your interest in contributing! This guide covers everything you need to develop, test, and submit changes.

## Development Setup

### Prerequisites

| Dependency | Minimum | Notes |
|------------|---------|-------|
| **Compiler** | C++20 | GCC 14, Clang 18 (CI Linux); Clang (Windows, MSYS2 CLANG64) |
| **CMake** | ≥ 3.20 | [cmake.org/download](https://cmake.org/download) |
| **Ninja** | ≥ 1.10 | [github.com/ninja-build/ninja](https://github.com/ninja-build/ninja) |
| **OpenGL** | 2.1+ | System-provided on all platforms |
| **Git** | — | Required for CMake FetchContent |

The Windows CI environment is MSYS2 CLANG64 (clang/lld/libc++).
> **Windows:** MSVC (cl.exe) is not supported. Use MinGW-w64 GCC or the MSYS2 CLANG64 clang.
> If switching compilers on Windows, delete `build/` first to clear cached compiler detection.
> Configure also needs `MSYSTEM_PREFIX` set to the toolchain prefix, because the install step copies the C++ runtime DLLs from its `bin` (libc++/libwinpthread under Clang, libgcc/libstdc++/libwinpthread under GCC). An MSYS2 shell sets it to an MSYS path (`/clang64` in CLANG64, `/mingw64` in MINGW64); a standalone toolchain sets a Windows path such as `C:/mingw64`.

### Clone & Build

```bash
git clone https://github.com/striderZA/Tiny-RF-Simulator.git
cd Tiny-RF-Simulator
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
cmake --build build
```

> The commands on this page pass the GCC pair (`g++`/`gcc`). On Windows, run them from an MSYS2 **CLANG64** shell with `-DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang` instead — that is the environment CI and the release builds use; a MinGW-w64 GCC build also works (see above).

The first build takes 60-90s while FetchContent clones dependencies. Subsequent builds are fast.

**Speeding up rebuilds with ccache:** configure with `-DCCACHE_PRESET=ON` to wrap every C++ compile in
ccache via `CMAKE_CXX_COMPILER_LAUNCHER`. On the reference Windows/MinGW-w64 machine this cut a
clean rebuild with a warm cache from ~180 s to ~91 s (the misses are the C/GLFW edges the C++-only
launcher does not cover). ccache must already be on `PATH` at configure time; a missing ccache is a
configure error, not a silent fallback.

```bash
ccache -M 5G                              # size the cache once, per machine
cmake --preset ccache                     # equivalent to the manual command below
cmake -B build -G Ninja -DCCACHE_PRESET=ON -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
cmake --build build
```

To share one cache across git worktrees, set a stable base directory once per machine
(`ccache -o base_dir=<base-dir>`), so cache keys use paths relative to it instead of the absolute worktree
path. Switching this setting invalidates existing cache entries.

**Linking with lld:** configure with `-DRFSIM_USE_LLD=ON` to link with LLVM lld instead of the default
GNU ld.bfd. On the reference Windows/MinGW-w64 machine this cut a clean build from ~180 s to ~122 s and
an incremental `app.cpp` touch rebuild from ~92 s to ~5 s — link time dominates this project's build.
GCC rejects `-fuse-ld=<path>`, so the build copies `ld.lld.exe` into a shim directory inside the build
tree and passes `-B <shim>` on link lines; CMake searches `PATH` and `C:/Program Files/LLVM/bin` for
`ld.lld.exe`, and falls back to GNU ld.bfd with a status message when it is absent. The full test suite
passes on an lld-linked build (415/415). Combine with `-DCCACHE_PRESET=ON` for the fastest iteration.

```bash
cmake -B build -G Ninja -DRFSIM_USE_LLD=ON -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
```

### FTLC Windows build (UI-free targets, experimental)

An experimental Windows x64 build path compiles only the UI-free engine libraries and their
standalone test executables with [FTLC](https://rysana.com/ftlc) (FTLC 0.6.0, experimental
Windows target). It does not build the GUI, does not touch CI, and is not the shipping toolchain.
The GCC/Clang instructions above are unchanged and remain the supported path.

Prerequisites: Windows x64, CMake ≥ 3.20, Ninja, Git (for FetchContent), and the FTLC Windows
binary. No external archiver is needed: the FTLC configure step builds `cmake/ftlc/ftlc_ar.c` with
FTLC into the build tree and points CMake's `ar`/`ranlib` rules at it. Configure with the toolchain
file and point `FTLC` at the compiler (or put it on `PATH` / set the `FTLC` environment variable;
the toolchain also checks `~/.local/bin`):

```bash
cmake -B build-ftlc -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/ftlc/toolchain.cmake \
  -DFTLC=<path-to-ftlc.exe>
cmake --build build-ftlc
ctest --test-dir build-ftlc --output-on-failure
```

The toolchain sets `RFSIM_FTLC=ON`, targets Windows x64 with `-march=x86-64` (overriding FTLC's
`-march=haswell` default), skips the ImGui/ImPlot/GLFW/OpenGL/Catch2-CMake dependency builds, and
selects only the UI-free targets: the engine libraries (`core`'s `ui_tokens`, `logging_core`,
`node_graph_engine`, `touchstone_parser`, `spectrum_analyzer_*`, `signal_generator_engine`,
`amplifier_engine`, `mixer_engine`, `adc_engine`, `pfb_channelizer_engine`, `network_analyzer_engine`,
`test_flow`, `phase_noise`, `frequency_plan`, `filter_synthesis`, `editor_services`,
`circuit_runtime`, `agent_protocol`, `agent_api`, `mcp_adapter`, and `rf-sim-mcp`) and the UI-free
test executables registered in `tests/CMakeLists.txt` (`test_component_guid`, `test_amplifier`,
`test_passive_components`, `test_node_graph`, `test_pfb_channelizer`, `test_signal_domain`,
`test_spectrum_analyzer`, `test_spectrum_analyzer_models`, `test_editor_services`, `test_rf_budget`,
`test_flow_harness`, `test_frequency_plan`, `test_phase_noise`, `test_filter_synthesis`,
`test_agent_protocol`, `test_agent_api`, `test_sparam_legacy_key`, `test_group_delay`,
`test_schematic_export`, `test_temp_isolation`, `test_settings_store`). `bench_pfb_large` is also
available as an opt-in target.

Known gaps and FTLC Windows limitations:

- **GUI and app targets are out of scope.** The ImGui/ImPlot/imnodes/GLFW/OpenGL/Win32/DirectWrite
  stack, the font model, the `.rc` icon, `tiny-rf-simulator`, the monolithic `tests` binary,
  app/widget/UI tests, `test_tutorial_state`, and `test_agent_packaged_acceptance` are not built.
- **FTLC's Windows target is POSIX-shaped.** `_WIN32` is not defined and `_WIN32`/Win32 branches are
  not compiled; programs see FTLC's POSIX surface over Windows. `fork()` returns ENOSYS, so
  `fork`-based process capture, the external tool runner, and git-status helpers fail at runtime.
  `std::filesystem::temp_directory_path()` returns a drive path that FTLC's POSIX-shaped
  `is_absolute()` rejects, and `std::filesystem::path` does not treat drive/UNC paths as absolute.
- **Runtime permission/locking gaps.** FTLC's Windows runtime reports fixed `0755`/`0644` modes and
  ignores `chmod()`/`fchmod()`, and `flock()` on a directory descriptor returns `EINVAL` (file
  descriptors lock normally). The agent endpoint code therefore relaxes POSIX mode checks to
  type/ownership and skips the directory lock under `__ftl_windows__`; the corresponding
  mode/locking assertions are skipped in the FTLC build. Local time is UTC, locales are limited,
  and ASan/coverage are unavailable (UBSan only).
- **Link-model limits.** FTLC writes executables only: no shared libraries, no prebuilt/system
  library linking, no `.rc` resources, and object/archive files are compiler-version/target-locked
  and embed source text. CMake's static-library step uses the small `cmake/ftlc/ftlc_ar.c` archive
  helper; CMake's Catch2 build is replaced by a minimal `Catch2WithMain` target from the pinned
  amalgamated source because Catch2's CMake asks for compiler features CMake does not know for
  FTLC's spoofed GNU 16 version.
- **Compiler differences.** FTLC predefines `__GNUC__ 16.2` (cosmetic GCC-version branches),
  compiles C++20 as C++23, and differs on `std::vector<bool>` storage, sort tie ordering, seeded
  random distributions, and locale/time-zone behavior; `-ffast-math`, `-fno-rtti`, and `-fno-exceptions`
  are accepted without effect. `RFSIM_USE_LLD` and `CCACHE_PRESET` are not applicable to this path.
- **CI and releases are unchanged.** This path is a local compatibility build only; it is not an
  official toolchain and does not produce release artifacts.

**Fast iteration — build only what you are testing:** a full `cmake --build build` links 36
executables; after an edit to one source, most of the wall time is relinking binaries you are not
using. With lld (above) each target rebuild after an edit is about a second:

```bash
cmake --build build --target tiny-rf-simulator   # app only (~1 s after an edit, with lld)
ninja -C build -t targets all | grep '^test'     # list the test executables
cmake --build build --target test_signal_domain   # one test group (one executable)
```

**Standalone test debug info:** the debug-info tax concentrates in the app-linked test executables:
under GNU ld.bfd, `.debug_info` was ~177 MB of a ~250 MB app-linked test exe and the dominant link
cost. With lld (above) the same link is sub-second, but the exes still hold full debug info (a
Debug `-g` app-linked test exe is ~226 MB). To trade debugger breakpoints in test code for disk
footprint, configure a **separate build tree** at a lower debug level — debug info lives in the
static libraries too (`libapp.a` etc.), so flags must apply tree-wide; overriding them on the test
targets alone does not shrink the exes:

```bash
cmake -B build-g1 -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG="-g1" \
      -DRFSIM_USE_LLD=ON -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc
```

`-g1` measured (reference machine, lld): app-linked test exe 225.8 → 84.7 MB, `.debug_info` 187 →
47 MB, with little compile-time change; `-g0` reaches ~21 MB exes and roughly halves a clean
rebuild (~106 s → ~38 s for one app-linked test target). Catch2 failure output (file:line,
expression expansion) comes from `__FILE__`/`__LINE__`, not DWARF, and is unchanged at any level;
you lose debugger fidelity in test code only.

**Precompiled headers — trial result: not adopted.** TRS-9 item 5 prototyped
`target_precompile_headers` (imgui.h, implot.h, nlohmann/json.hpp — stable vendor
headers only) on the heaviest UI targets (`app`, `spectrum_analyzer_widget`,
`node_graph_widget`, `test_ui`), with `IMGUI_DEFINE_MATH_OPERATORS` moved to PRIVATE
compile definitions on the targets whose TUs needed it. It builds and tests clean, but
no build-speed benefit was reproducible: one matched A/B (fresh trees, warm
single-object builds) measured ~3-4% savings; an independent matched A/B of the same
commit measured the PCH build ~20% *slower* per object (`app.cpp.obj` 10.9 s baseline
vs 13.1 s with PCH; `ui_tests.cpp.obj` 6.7 s vs 8.7 s). Absolute compile times vary
roughly 2x across machines, and the sign flips with them, so the conclusion is "no
reliable benefit" — the trial was reverted (tree identical to the `build/…-g1…`
baseline for all build files and sources). The mechanism-level findings that do
transfer: keep any PCH list to headers every TU of the target already includes and to
PRIVATE scope only (no new PUBLIC definitions — downstream targets must not inherit
build settings from a PCH); MinGW libstdc++ predefines `NOMINMAX`
(`bits/os_defines.h`), so a TU that defines it after a PCH that pulled the libstdc++
config needs an `#ifndef` guard to stay warning-free. If a future trial revisits PCH,
measure it as a fresh-tree matched A/B on the target machine before adopting.

**Where dependency sources live:** all FetchContent dependencies (imgui, implot, catch2, imgui_test_engine, …) are fetched into `build/_deps/<name>-src/` inside the active build directory. A fresh git worktree has **no** `build/` yet — run `cmake -B build -G Ninja` once (~90 s) to fetch them there, or browse the canonical checkout's copy. Never search the filesystem for headers like `imgui_internal.h` — a `find /`-style scan hangs far past any agent timeout on Windows. Read `CMakeLists.txt`'s `FetchContent_Declare` block for pinned versions.

**One-time setup — enable the local git hooks** (`.githooks/pre-commit` blocks commits that would fail the release workflow's `format` job or exceed the commit size cap; `.githooks/commit-msg` enforces the commit message format below):

```bash
git config core.hooksPath .githooks
```

CI checks formatting with clang-format 18, and that is the version to use for a clean `scripts/format.sh --check --all`. The resolver accepts any major >= 18, but newer majors reformat some existing files differently (clang-format 21 flags 11 tracked files that 18 accepts), so a newer binary can fail the check on code CI accepts. If no clang-format 18 is available via your system package manager (e.g. Windows, older macOS), install a pinned 18.1.8 copy: `scripts/install-clang-format.sh` (requires Python/pip; installs to `~/.cache/clang-format-18`, used by the hook and `scripts/format.sh` only when no clang-format >= 18 is on `PATH`). Majors below 18 are rejected. The discovery logic lives in `scripts/clang-format-resolve.sh`; check it with `bash scripts/test-format-version.sh`.

> **See also:** [Build & Operations guide](openwiki/operations/build-runbook.md) for release builds, clean builds, CI/CD, and troubleshooting.

## Testing

```bash
ctest --test-dir build --output-on-failure
```

Test sources live in `tests/` (Catch2 unit + benchmark suites) and `test_engine/` (ImGui UI tests). The main `tests` binary compiles `TEST_SOURCES` from `tests/CMakeLists.txt` (plus `test_session_state.cpp` on Windows); coverage that must run on every platform — or would push past the MinGW-w64 registration ceiling — goes in standalone executables registered there via `add_standalone_test` (`tests/CMakeLists.txt` is the authoritative inventory). The Release workflow runs a Linux Debug AddressSanitizer build and test on release tags and manual validation runs.

**UI tests are local-only.** CI never runs `test_ui` or `test_ui_font`: `test_ui` drives an interactive ImGui window and needs a display, and Windows runners can never run either, so every release leg excludes `Benchmark|test_ui` and CI would only ever half-verify them. Run them locally with `ctest --test-dir build -R '^test_ui$|^test_ui_font$' --output-on-failure`. Because CI does not verify them, `test_ui_font`'s 55 Catch2 cases are not part of the `MINGW_TEST_CASE_TOTAL_FLOOR` total (all of them register on MinGW: `_WIN32` is defined there, so its Windows-gated controller and startup cases count too; the values live in `release.yml` and scripts/AGENTS.md).

For per-engine dirty/clean benchmarks:

```bash
build/bin/tests [bench]       # Linux/macOS
build/bin/tests.exe [bench]   # Windows
```

> **See also:** [Testing Guide](openwiki/testing/guidance.md) for test structure, patterns, benchmarks, and UI tests.

## User documentation

User documentation is a folder of plain Markdown pages under `docs/`. The same pages are browsed on GitHub from [`docs/README.md`](docs/README.md) and built into the hosted site at <https://striderza.github.io/Tiny-RF-Simulator/> with MkDocs Material. The site configuration is [`mkdocs.yml`](mkdocs.yml); the page contract is in [docs/AGENTS.md](docs/AGENTS.md).

- **When to update:** any user-visible change: menus, panels, parameters, behavior, file formats, or what the release archives contain. Update the matching page in the same PR. A new page needs a link from `docs/README.md`; the gate fails until it has one.
- **Style:** strictly vanilla Markdown — no YAML frontmatter and no generator syntax such as admonitions, attribute lists, or tabs. The generator is configured only in `mkdocs.yml`. Link with relative paths: `.md` pages within `docs/`, and `../` paths to repo files (the site rewrites those to GitHub URLs).
- **Navigation:** a new page needs a `nav:` entry in `mkdocs.yml` and a link from `docs/README.md`. Renaming or moving a page needs a `redirect_maps` entry in `mkdocs.yml`, so the old URL keeps working.
- **Gate:** `python scripts/check-docs-links.py docs` must exit 0. It resolves every relative link target, checks `#anchor` fragments against GitHub heading slugs, requires every top-level page to be linked from `docs/README.md`, and fails on an absolute path to a person's machine in any tracked Markdown file (drive-letter, POSIX root, or UNC path). Write a relative path or a `<placeholder>` instead; its self-test is `python scripts/test-check-docs-links.py`.
- **CI:** `.github/workflows/docs.yml` runs on pull requests and pushes that change the docs. It runs the source link gate, `mkdocs build --strict`, and the built-site check. A pull request builds and validates only; it never deploys.
- README demo videos must be GitHub `user-attachments` URLs in a raw `<video src="…" controls></video>` tag: GitHub renders no player for a repository-hosted `.mp4` (the tag is stripped from the rendered page) or for a Markdown `![](attachment-url)` reference (it renders as a broken image). Video sources such as `assets/*.mkv` stay local and are gitignored; GitHub accepts `.mp4`/`.mov`/`.webm` attachments only, capped at 10 MB for videos on a free-plan repository.
- **Commit subjects:** `docs: ...` for pages, `ci(docs): ...` for the workflow.

**Preview locally** (the server serves under the project base path `Tiny-RF-Simulator/`, as on Pages):

```bash
python -m venv .venv-docs
source .venv-docs/bin/activate          # Windows: .venv-docs\Scripts\activate
pip install -r requirements-docs.txt
mkdocs serve                            # http://127.0.0.1:8000/Tiny-RF-Simulator/
```

**Build and check the site as CI does:**

```bash
mkdocs build --strict                   # writes site/ (git-ignored)
python scripts/check-docs-site.py site  # links, anchors, and assets under the project base path
```

**Publish:** a push to `master` that changes the docs, or a manual `workflow_dispatch` run on `master`, deploys `site/` to GitHub Pages from the `github-pages` environment. A manual run on any other branch builds and validates only. The Pages source is the GitHub Actions workflow; nothing is committed to a `gh-pages` branch.

## CI Pipeline

Build/test CI runs automatically only on `v*` tag pushes (`.github/workflows/release.yml`), not on branch pushes or pull requests. Local pre-merge checks below are the normal gate.

| Tier | When | What runs |
|---|---|---|
| Base | Every valid release tag (`vX.Y.Z`) | Format (clang-format 18), version/changelog validation, Linux GCC 14 Debug AddressSanitizer, and both Release package builds (Linux GCC 14, Windows CLANG64). |
| Minor/major | `vX.Y.0`, including `vX.0.0` | Base tier plus Linux Clang 18 Debug and Windows CLANG64 Debug (strict Debug assertions and Windows TEST_CASE floor). The extra Debug legs do not package or upload artifacts. |

Manual `workflow_dispatch` selects the same base (`patch`) or expanded (`minor`) tier independently of the version's patch number. It validates and packages without creating a draft. On tag pushes, all validation, including AddressSanitizer, must pass before GitHub drafts the release.

Details of what every release tag runs:

- **Packaging builds** — optimized Release Linux GCC 14 and Windows CLANG64 binaries, the artifacts attached to the GitHub release. The `package` job tests the build it ships. Build, test, and the MinGW floor check are shared through `.github/actions/build-and-test`.
- **Cached toolchain and compiles** — the shared build-and-test action pins the Windows MSYS2 environment (`update: false`; the pinned installer release plus the versioned install list make the toolchain reproducible) and wraps every leg's C++ compiles in ccache via the same `-DCCACHE_PRESET=ON` launcher documented above, with a cache per runner, compiler, and build type. A cold cache pays one full compile and saves; a warm one hits. Cache-hit compiles emit the same objects as fresh compiles of the same source — the shipped Release binaries are unaffected. (A translation unit embedding `__DATE__`/`__TIME__` differs between any two builds regardless of ccache; the imgui test-engine dependency has one, and it never ships.)

The Windows matrix legs enforce the `MINGW_TEST_CASE_FLOOR` values set in `release.yml` and documented in [scripts/AGENTS.md](scripts/AGENTS.md).

UI tests never run in CI — every leg excludes them (see [Testing](#testing)).

Pull requests and pushes to master that change the docs run `.github/workflows/docs.yml`: the source link gate, the strict site build, and the built-site check. Only master publishes (see [User documentation](#user-documentation)).

Run the local gates on every branch before opening a PR:

```bash
bash scripts/format.sh --check   # CI-equivalent formatting (also enforced by the pre-commit hook)
cmake --build build
ctest --test-dir build --output-on-failure
python scripts/check-docs-links.py docs          # user docs broken-link gate
python scripts/test-check-docs-links.py          # gate self-test (offline)
mkdocs build --strict                            # hosted docs site (requirements-docs.txt)
python scripts/check-docs-site.py site           # built-site check, after mkdocs build
python scripts/test-check-docs-site.py           # built-site check self-test (offline)
```

### Release Process

A release has two steps. **Step 1, prepare**, lands the version bump and the changelog section through a pull request, and nothing else. **Step 2, publish**, starts after that pull request merges: it tags the release commit on `master` (the version-bump commit), the Release workflow builds the archives, and the GitHub release is verified and published. Step 2 has no code to land, so it is easy to skip. A version bump on `master` with no `vX.Y.Z` tag and no published release is an unfinished release.

`scripts/release.sh` runs both steps. Run it with `bash` on Linux and macOS. On Windows, run it with `sh` instead, from Git for Windows: WSL's `bash` on `PATH` cannot run the script.

```bash
bash scripts/release.sh X.Y.Z    # Linux and macOS
sh scripts/release.sh X.Y.Z      # Windows
```

#### Step 1: prepare (pull request)

1. Write the `## [X.Y.Z] - YYYY-MM-DD` section (with at least one bullet) at the top of `CHANGELOG.md`.
2. Prepare the release. The script runs these stages in order and changes nothing until the checks pass:
   - **Checks:** the version is newer than `CMakeLists.txt`; neither the tag nor `release/vX.Y.Z` exists; the working tree holds nothing but `CHANGELOG.md` (untracked files count, and are listed); the changelog section exists.
   - **Configure:** if `build/CMakeCache.txt` is missing, runs `cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=${CXX:-g++} -DCMAKE_C_COMPILER=${CC:-gcc}` (about 90 s the first time) — the GCC pair by default, with `CC`/`CXX` choosing the compiler (`clang`/`clang++` in an MSYS2 CLANG64 shell). `--skip-gates` skips this stage. A failure stops here.
   - **Bump:** only the version token on the `project` line of `CMakeLists.txt` changes. The script checks that exactly one line changed and that its line ending is unchanged.
   - **Gates** on the bumped tree: `scripts/format.sh --check --all`, `cmake --build build`, and `ctest --test-dir build`.
   - **Commit:** creates `release/vX.Y.Z` (skipped with `--on-master`) and commits `CHANGELOG.md` and `CMakeLists.txt` as `chore: prepare release vX.Y.Z`. This commit is the release commit that step 2 tags.

   `--dry-run` prints the plan without changing anything. `--skip-gates` skips configure and the gates, so the tag workflow becomes the first full check, after the tag is pushed.

   If prepare stops, its message names the state:
   - A refused check or a failed configure changes nothing. A failed gate restores `CMakeLists.txt`. Either way you stay on `master`; fix the cause and re-run.
   - A failed commit is rolled back: `CMakeLists.txt` is restored and the release branch is removed. `CHANGELOG.md` is left as you had it, staged or not.
   - A commit that already landed is kept, even if the script stops right after it: nothing is rolled back, and the message names the commit.
   - A bump left uncommitted by a killed process is reported with the command that discards it. Run that command, then re-run.
   - Re-running after a successful prepare reports where the release is committed (`release/vX.Y.Z` or `master`) and the next step.
3. If prepare created a release branch, push it and open a PR against `master` (the script prints the command), then merge after review. With `--on-master`, push `master` directly.
4. Check the bump: `git diff HEAD~1 --stat -- CMakeLists.txt` shows one insertion and one deletion: the replaced version line.

Prepare alone releases nothing. Continue with step 2 once the pull request has merged.

#### Step 2: publish (after the pull request merges)

Whoever prepared the release runs step 2 too, agents included. Its tag push and its publish are part of the release.

1. Pull `master`, so the release commit is local and on `origin/master`:

   ```bash
   git switch master && git fetch origin && git pull --ff-only
   ```

2. Tag and push the release commit:

   ```bash
   bash scripts/release.sh X.Y.Z --tag    # Linux and macOS
   sh scripts/release.sh X.Y.Z --tag      # Windows
   ```

   The tag goes on the commit on `master` that adds the version line to `CMakeLists.txt` (the prepare commit, or its squash or rebase copy), never on master HEAD. The lookup is per version, so a later bump of another version does not move it. Commits made after the release commit are not released. The script refuses unless that commit is on `origin/master` and its `CHANGELOG.md` section has a bullet (the check `release.yml` runs). It then creates the annotated `vX.Y.Z` tag and pushes it. `--tag --dry-run` prints the plan and changes nothing.

3. Watch the Release workflow that the tag started:

   ```bash
   gh run list --workflow=release.yml --branch vX.Y.Z --limit 1    # the run the tag started; copy its ID
   gh run watch <run-id> --exit-status             # waits; exits non-zero if the run fails
   ```

   The workflow checks the tag against `CMakeLists.txt` and the changelog section, runs the format check, the tag-class build and test matrix, packages the Linux and Windows archives, and creates a **draft** GitHub release whose notes are the `CHANGELOG.md` section. If the run fails, see [Failed release tag](#failed-release-tag).

4. Verify the draft and its assets:

   ```bash
   gh release view vX.Y.Z --json tagName,isDraft,assets \
     --jq '{tag: .tagName, draft: .isDraft, assets: [.assets[].name]}'
   ```

   The assets must include `rf-simulator-linux-x86_64.tar.gz` and `rf-simulator-windows-x86_64.zip`. To confirm the Windows zip carries the runtime DLLs, download it into a scratch folder outside the repository and list its members:

   ```bash
   gh release download vX.Y.Z --pattern rf-simulator-windows-x86_64.zip --dir <scratch-dir>
   python -m zipfile -l <scratch-dir>/rf-simulator-windows-x86_64.zip | grep -E 'libc\+\+\.dll|libwinpthread-1\.dll'
   ```

   The grep must print two lines (the libc++ toolchain's shipped set; a GCC-built zip carries libgcc/libstdc++ instead). Read the draft notes with `gh release view vX.Y.Z` before publishing.

5. Publish the draft:

   ```bash
   gh release edit vX.Y.Z --draft=false
   gh release view vX.Y.Z --json isDraft,publishedAt --jq '{draft: .isDraft, published: .publishedAt}'
   ```

   Step 2 is done when `draft` is `false`, `publishedAt` is set, and both assets are attached.

#### Failed release tag

The release workflow starts when `vX.Y.Z` is pushed. When a run fails, retag the same version, as long as that release has not been published:

1. Read the failing job's log, and cancel the run if it is still going.
2. Fix the cause on `master` through a PR. The version stays `X.Y.Z`. If the fix changes what users get, add a bullet to the `X.Y.Z` changelog section too: the draft notes come from that section.
3. Delete the draft release if the run created one: `gh release delete vX.Y.Z --yes`.
4. Delete the tag on the remote and locally: `git push origin :refs/tags/vX.Y.Z`, then `git tag -d vX.Y.Z`.
5. Once the fix is on `master` and `origin/master`, tag the fix commit from a clean `master` checkout: `sh scripts/release.sh X.Y.Z --tag --at <fix-sha>` on Windows, `bash` elsewhere. `--at` is required: the default tag goes to the version-bump commit, which does not have the fix. Then continue with publish step 3 (watch the workflow, verify, publish).

Never move the tag of a published release. Ship the fix as the next patch release (`X.Y.(Z+1)`) instead.

## Architecture (Quick Reference)

- **C++20** modular library.
- **Engine + Widget pattern:** each module has an `*_engine` (pure DSP, no UI deps) and an optional `*_widget` (ImGui UI). The engine owns a `SignalNode {input, output Spectrum, view_enabled}`.
- **Only widget files** may `#include <imgui.h>` / `<implot.h>`.
- **CMake targets** use `simulator::*` aliases (e.g. `simulator::signal_generator_engine`).
- **Circuit runtime and wiring:** `CircuitRuntime` owns live graph/component topology, validates link commands, rewires `Spectrum` inputs, and updates components in topological order. `RfSimulatorApp` composes it with the UI, `GraphEditorActions` owns probe/group editor state, and `EditorCommands` is the single entry point for user-level edits — it applies each edit's side effects and owns the revision-derived dirty state.
- For full architecture details, see the [Architecture Overview](openwiki/architecture/overview.md).

## Project File Format

A saved project is a container, not a single file:

- **Manifest** — the file at the `.rfsim` path: `format: "rf-simulator-project"`, an integer `version` (currently 5), the stable `project_id`, the name, and a `{file, sha256}` entry per part, with every path relative to the container's folder. Optional entries: `graphs[]` (`{id, name, file, sha256}` in record order) plus `active_graph` by id, the `receiver_requirements`/`rf_budget` section entries while those sections are non-empty, and `flows[]` (at most one test-flow reference).
- **Sidecar** — `<name>.rfsim.parts/` beside it: `document.json` (the rest of the document), `graphs/<id>.json` (one file per graph record), `receiver_requirements.json` / `rf_budget.json` (envelope parts while non-empty), `ownership.json` (the `project_id` echo that protects a foreign sidecar), and `journal.json` (only while a save is in flight).
- The document inside is the v1/v2 root `ProjectDocument::toJson()` produces; the store splits it on write and reassembles it on read. Legacy v1/v2 single files load unchanged and upgrade to the container on the next save, with the migration logged once.
- A version outside the readable ladder (3 to 5 today) is refused **before anything is restored**; a declared part that is missing, digest-mismatched, or corrupt fails closed with the part named. Node positions in every part are grid space, so the canvas pan never changes saved bytes.
- Do not read or write project bytes around `ProjectSerializer` / `ContainerProjectStore`. A format change moves `kContainerVersion` and the read ladder (`app/include/project_format.h`), the DOX contracts ([AGENTS.md](AGENTS.md), [app/AGENTS.md](app/AGENTS.md)), this section, the CHANGELOG, and the container tests together.

## Code Style
- **Format:** LLVM-based via [`.clang-format`](.clang-format) (4-space indent, 100 cols, `PointerAlignment: Right`); CI checks with clang-format 18, so use 18 for a clean check (see Clone & Build).
  Run `bash scripts/format.sh` to reformat changed files, or `bash scripts/format.sh --check` to dry-run (CI-equivalent). The checked directory set lives once in `scripts/format-dirs.sh` (shared with the pre-commit hook and the release workflow). CI will reject PRs with formatting violations.
  Enable `git config core.hooksPath .githooks` once per clone to catch this automatically on `git commit` — see Clone & Build above.
  The pre-commit hook runs the format check only when staged C++ files fall in the checked directories.
- **DSP engine helpers** for ImGui inputs: `utils::inputDouble(label, ref, min, max)` and `utils::inputFrequency(label, freq_Hz, ...)`. Their limits bound user edits only: a value already outside them is shown as is (flagged, logged once) and kept until the user edits the field, so pass a local copy of the engine value and write it back only when the helper returns `true`.
- **Spectrum tone struct:** `{double freq_Hz, power_dBm, phase_deg}`.
- **Test float comparisons** with `Catch::Approx` from `<catch2/catch_approx.hpp>`.
- **Portability:** `uint64_t` requires explicit `#include <cstdint>` (g++ does not provide it transitively).

> **See also:** [Build & Operations guide](openwiki/operations/build-runbook.md#code-style) for full code style conventions.

## Git Workflow

### Branching

- **Feature branches** for all new work. Never commit directly to `master`.
- Branch naming:
  - `feat/<short-description>` for new features
  - `fix/<short-description>` for bug fixes
  - `docs/<short-description>` for documentation
  - `release/vX.Y.Z` for release preparation (see Release Process)
- Branch from `master`, delete the feature branch after merging.

### Commits

- **Atomic commits:** one logical change per commit (feature, fix, refactor, or docs).
- **Size cap:** a commit over 100 lines prints a warning, and a commit over 200 lines is blocked (insertions + deletions of the staged diff; binary files and a merge in progress are not counted; a deleted file counts as one line). [`.githooks/pre-commit`](.githooks/pre-commit) lists the largest files in a blocked commit: split the work into commits of one logical change each. For a commit that must be larger, prefix the command with `RFSIM_ALLOW_LARGE_COMMIT=1`; `git commit --no-verify` skips every hook.
- **Commit early, commit often** — a commit should represent a working state.
- **Verify the build and tests pass** before committing.
- **Subject format:** `<type>[(<scope>)][!]: <imperative summary>`, under 70 characters. `type` is one of `build`, `chore`, `ci`, `docs`, `feat`, `fix`, `perf`, `refactor`, `revert`, `style`, `test`; `scope` is optional lowercase (e.g. `test(pfb): cover grid invariance`); `!` marks a breaking change. A body is optional — leave a blank line after the subject and wrap it at 72 characters.
- **Enforced locally** by [`.githooks/commit-msg`](.githooks/commit-msg) on every `git commit`. Git-generated `Merge …`, `Revert …`, `fixup! …`, and `squash! …` subjects are exempt, as is a merge in progress (`git merge`). Keep it sensible with `git commit --no-verify` only when the rule genuinely does not apply.
- **Test the hooks** with `bash scripts/test-githooks.sh` after editing anything under `.githooks/`.
- Keep hook files at mode `100755` (`git update-index --chmod=+x <path>`).
- Commits created by GitHub's squash merge never run local hooks, so **write the PR title in the same format**.

### Pushing

- **Force-pushing published history is blocked locally.** [`.githooks/pre-push`](.githooks/pre-push) rejects any push that would update an existing remote ref with a non-fast-forward commit, because that history is what open pull requests, reviews, and other clones point at. Creating a branch, deleting a branch, and fast-forward pushes pass unchanged.
- **When the rewrite is intended** — typically your own unmerged branch after a `rebase` or `commit --amend` — allow it for that one push: `RFSIM_ALLOW_FORCE_PUSH=1 git push <same arguments>`. `git push --no-verify` also skips the check, along with every other hook.
- Ancestry that cannot be decided locally (a shallow or partial clone) is allowed with a notice rather than guessed at.
- Only pushes made from this clone are affected: the GitHub UI, the API, and other machines do not run the hook.

### Pull Requests

- Use the [PR template](.github/PULL_REQUEST_TEMPLATE.md).
- No CI runs on pull requests — verify build, tests, and formatting locally before requesting review (see CI Pipeline).
- Release workflow changes: run **Release** on the branch with `workflow_dispatch` (inputs: `version` as X.Y.Z, and `matrix` as `patch` or `minor`). The run validates and packages the artifacts but never publishes.
- Squash-merge or rebase-merge to keep history clean.

## Where to Get Help

- **Bug reports:** [open a bug issue](../../issues/new?template=bug_report.md)
- **Feature requests:** [open a feature issue](../../issues/new?template=feature_request.md)
- **Build questions:** check [README.md](README.md) first, then open an issue.

## License

By contributing, you agree that your contributions will be licensed under the [Apache-2.0 License](LICENSE).
