# Scripts

## Purpose
- Own release packaging, changelog, format, docs-link, and release-archive verification scripts and their operational contracts.

## Ownership
- `scripts/release.sh`
- `scripts/release-notes.sh`
- `scripts/format.sh`
- `scripts/format-dirs.sh`
- `scripts/clang-format-resolve.sh`
- `scripts/test-format-version.sh`
- `scripts/check-docs-links.py`
- `scripts/test-check-docs-links.py`
- `scripts/verify-release-archive.py`
- `scripts/test-verify-release-archive.sh`
- `scripts/update.sh`
- `scripts/test-update.sh`
- `scripts/test-release-tag.sh`

## Local Contracts
- `scripts/clang-format-resolve.sh` is the single clang-format discovery and version check, sourced by `scripts/format.sh` and `.githooks/pre-commit`. It accepts only major >= 18 (`CLANG_FORMAT_MIN_MAJOR`), prefers the lowest accepted installed major, and falls back to the pinned `scripts/install-clang-format.sh` 18.1.8 copy only when no PATH binary qualifies.
- `scripts/format.sh --all` checks the tracked C++ files under `scripts/format-dirs.sh` (`git ls-files`, not `find`), the same view a clean checkout gets in the release format job. Untracked files are not checked. An empty `--all` scan exits 1.
- `scripts/release-notes.sh <X.Y.Z> [copy]` is the single changelog-section extractor used by `release.yml` and `scripts/release.sh`; it rejects a missing section or one without a bullet. The optional second argument reads another CHANGELOG copy (an absolute path), which `--tag` uses for the release commit's copy.
- `scripts/release.sh` has two steps. Prepare (no flag) makes the branch, the version bump, the gates, and the commit. Publish (`--tag`) tags the release commit: the commit on `master` that adds the version line to `CMakeLists.txt` (found per version, so a later bump of another version does not affect it), or the commit `--at <commit>` names (on master). It never tags `master` HEAD. It refuses unless that commit is on `origin/master` and its `CHANGELOG.md` section has a bullet, checked with `scripts/release-notes.sh <X.Y.Z> <copy>` on the release commit's copy. Then it creates the annotated tag and pushes it. `--dry-run` changes nothing and does not claim a push.
- Releases default to a `release/vX.Y.Z` branch merged through a pull request. `scripts/release.sh --on-master` is the sanctioned direct-to-master alternative; publish then tags the same way.
- `CHANGELOG.md` must contain a version section with at least one bullet, or `scripts/release.sh` refuses to prepare.
- `release.yml`'s `validate-version` job requires the tag version to match `CMakeLists.txt` and a matching usable changelog section.
- `scripts/release.sh` replaces only the version token on the `project (RfSimulator VERSION …)` line of `CMakeLists.txt` and keeps its line ending. It fails unless exactly one line changed and the CR count is unchanged. After prepare, `git diff HEAD~1 --stat -- CMakeLists.txt` shows one insertion and one deletion; anything else means stop and fix the edit before pushing.
- `CHANGELOG.md` is the source of truth for release descriptions.
- The Linux tarball `rf-simulator-linux-x86_64.tar.gz` has exactly two root-level regular-file members, `rf-simulator-linux` (copied from `tiny-rf-simulator`) and `rf-sim-mcp`, plus the root-level `component_data/` directory. Do not place the executables inside an `rf-simulator-linux/` directory. The Windows zip keeps everything, including `component_data/`, inside `rf-simulator-windows/` beside `tiny-rf-simulator.exe`.
- On Windows, run scripts with Git for Windows `sh`; WSL's `bash` on `PATH` cannot run them. Use `bash` on Linux and macOS.
- A failed tag is retagged as described in `CONTRIBUTING.md` ("Failed release tag"), with `scripts/release.sh X.Y.Z --tag --at <fix-sha>` for the fixed commit. A published release's tag is never moved.
- `release.yml` declares top-level `permissions: contents: read`; only the `release` job has `contents: write`.
- `strict-build` and `package` both run `.github/actions/build-and-test`, which holds each configuration's toolchain install, configure, build, test, and the Windows MinGW TEST_CASE floor checks: the `tests` floor (`MINGW_TEST_CASE_FLOOR`, 301) and a total over every `test_*` Catch2 binary (`MINGW_TEST_CASE_TOTAL_FLOOR`, 1839). Both values are set in `release.yml`.
- The `package` job also runs `cpack -C Release` on its build tree and uploads the archive as the `cpack-linux` / `cpack-windows` artifact. CPack output is CI-only: the release assets are still built by hand in the release job, and the job checks that the archive holds `bin/tiny-rf-simulator`, `bin/component_data/library` (definitions and the `AM1143` S-parameter file), `bin/extensions/` and `share/doc/rf-simulator/README.md`.
- The hand-built release archives are checked after packaging by `scripts/verify-release-archive.py`, which opens the finished archive (never the source tree), requires `component_data/library` with at least 62 definitions, parses every definition, and resolves each declared data file inside the archive. `scripts/test-verify-release-archive.sh` covers the verifier itself; the release job runs both before publishing.
- CPack output is not a replacement for the release assets yet. Known gap: the CPack paths differ from the hand-built assets (`bin/` prefix, `rf-simulator-<ver>-<System>-<arch>/` root). GLFW development files are excluded because the root `CMakeLists.txt` sets `GLFW_INSTALL OFF`.
- The Windows CPack ZIP carries the MinGW runtime DLLs from the root `CMakeLists.txt` `install(FILES …)` block. The DLL names there must equal the `Collect MinGW runtime DLLs` loop in `release.yml` (the source of truth, same three as `mingw-dlls/`); change both together, and compare the Windows package job's copy step and the CPack archive when either changes.
- The verify step strips CR from `cmake -E tar tf` output (Windows text mode) before matching; keep that `tr -d '\r'` when editing the check.
- `CMakeLists.txt` installs `extensions/` (`install(DIRECTORY extensions …)`), so that directory must exist in the repo, even empty. `extensions/.gitkeep` holds it; `cpack` fails on a missing install source.
- The release job generates `SHA256SUMS` in the `Generate SHA256SUMS` step, after the archive-verification step and before the draft release: `sha256sum` over both archive assets, exactly those two lines (SHA256SUMS itself is exempt; a file cannot contain its own digest). It is listed in the release step's `files:`. Add a new published asset to both the step and the `files:` list together, and keep the step after `Verify release archives` so unverified archives are never checksummed for publication. `scripts/update.sh` still prefers `<asset>.sha256` and falls back to content verification when it is absent; teaching it the `SHA256SUMS` file is separate work.
- `scripts/check-docs-links.py` is the single gate for the `docs/` user pages and for absolute machine paths in tracked Markdown (`git ls-files`, generated `openwiki/` excluded). It checks relative link targets, GitHub-slug anchors, that every top-level page is linked from `docs/README.md`, and that no Markdown line names a drive-letter, POSIX root (at line start or after whitespace), or UNC path outside its `ALLOWED_ABSOLUTE_PREFIXES`. `scripts/test-check-docs-links.py` is its offline self-test. Both are stdlib-only Python; run them as `python scripts/check-docs-links.py docs` and `python scripts/test-check-docs-links.py`.
- `scripts/update.sh` is user-run and POSIX `sh` (runs under Git for Windows `sh` on Windows; `uname -s` values `Windows_NT`, `MINGW*`, `MSYS*`, and `CYGWIN*` select the Windows zip). It installs only release assets: `rf-simulator-linux-x86_64.tar.gz` or `rf-simulator-windows-x86_64.zip`, resolved from the `releases/latest` API unless `--tag`/`--asset-url` is given. It uses curl or wget only, verifies the archive's required members, verifies a published `<asset>.sha256` when one downloads, refuses a running `tiny-rf-simulator.exe` on Windows (skippable with `--no-running-check`), stages inside the install directory, moves previous files into `.rf-sim-backup-<date>-<time>`, then moves the new files in. A failed backup or install move removes any already-installed new files and restores the previous ones. `--dry-run` downloads and verifies without changing the install. The app never downloads or installs anything itself.
- `scripts/test-update.sh` is the offline gate for `update.sh`: it builds fixture archives in a temp folder, points the script at them with `file://` URLs, and covers the happy path with checksum and backup, a malformed archive, a checksum mismatch, and `--dry-run`. It never uses the network. Keep both scripts LF-only (`.gitattributes` enforces `scripts/*.sh eol=lf`).

## Work Guidance

## Verification
- On a tag or `workflow_dispatch`, `release.yml` runs formatting, sanitizer, strict-build, package, and version/changelog validation. Linux tests run under Xvfb with `ctest -E "Benchmark"`, including `test_ui`; Windows legs (strict-build and package) and ASan exclude `Benchmark|test_ui`.
- On a tag, a zero patch component (`vX.Y.0`, `vX.0.0`) makes `classify-release` select three strict-build legs: Linux GCC 14 Debug, Linux Clang 18 Debug, and Windows MinGW-w64 Debug. Other patch tags select only Linux GCC 14 Debug. Release configurations build only in `package`.
- The package job builds with `CMAKE_BUILD_TYPE=Release` and runs CTest against that configuration. Debug builds are validation-only and are never shipped.
- The Windows package job fails when `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, or `libwinpthread-1.dll` is missing from `/mingw64/bin`.
- `release.yml` also runs on `workflow_dispatch`: `version` (X.Y.Z, must match `CMakeLists.txt` and `CHANGELOG.md`) and `matrix` (`patch`: Linux GCC 14 Debug only; `minor`: full matrix). For dispatch, `matrix` alone picks the legs, regardless of the version's patch number. A dispatch run validates and packages the same artifacts and skips only the draft release step, so workflow changes can be tested on a branch without publishing.
- There is no pull-request CI trigger. `docs.yml` runs the gate and its self-test for pushes to `master` touching any Markdown file, the gate, its self-test, or the workflow. It is a lint only; nothing is published.
- Formatting check: `bash scripts/format.sh --check --all`. Resolver tests: `bash scripts/test-format-version.sh`. Docs link gate: `python scripts/check-docs-links.py docs`. Gate self-test: `python scripts/test-check-docs-links.py`. Archive verifier: `bash scripts/test-verify-release-archive.sh`. Update script: `sh scripts/test-update.sh` (no network; fixture archives).
- Release tag selection: `bash scripts/test-release-tag.sh` (fixture repositories in a temporary folder, bare origin, no network). Covers the tag on the release commit rather than HEAD, an older version tagged after a newer bump, the changelog bullet check, `--dry-run`, `--at` retag, and the refusals (release branch only, existing tag, unpushed commit). No workflow runs it yet; run it by hand after editing `release.sh`, `release-notes.sh`, or the test.

## Child DOX Index
- None.
