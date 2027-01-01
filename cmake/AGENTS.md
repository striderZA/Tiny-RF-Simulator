# CMake toolchains — AGENTS.md

## Purpose

Toolchain and helper files for the experimental Windows FTLC build of the UI-free engine and test targets (`RFSIM_FTLC`, see CONTRIBUTING.md). `ftlc/` holds the CMake toolchain and the minimal `ar`/`ranlib` replacement FTLC needs for static libraries. The normal GCC/Clang build path is owned by the root `CMakeLists.txt` and the module `CMakeLists.txt` files.

## Ownership

- `ftlc/toolchain.cmake`: CMake toolchain selecting FTLC as C/C++ compiler, Windows x64, `-march=x86-64`, and `RFSIM_FTLC=ON`.
- `ftlc/ftlc_ar.c`: minimal `ar`/`ranlib` writer for archives of FTLC objects; compiled with FTLC at configure time and wired to `CMAKE_AR`/`CMAKE_RANLIB` by `CMakeLists.txt`.

## Local Contracts

- The FTLC path must leave the normal GCC/Clang configuration untouched; gate changes with `if(RFSIM_FTLC)` / `if(NOT RFSIM_FTLC)` in CMake and `__ftl_windows__` in C++.
- Keep the helper archive format compatible with FTLC's reader (`!<arch>` with `#1/<len>` extended names; no symbol index needed).
- Do not hardcode a person's machine path or an FTLC binary path; the toolchain takes `-DFTLC=...`, the `FTLC` environment variable, or `find_program` fallbacks.
- `README`-level instructions and known gaps live in CONTRIBUTING.md; keep them in sync when the target set or workarounds change.

## Work Guidance

- Add only FTLC-accepted compiler flags to the toolchain. Override FTLC's default `-march=haswell` with `-march=x86-64` so the CPU baseline matches GCC/Clang builds.
- Prefer guarding UI targets out of the FTLC build over stubbing ImGui/OpenGL/GLFW targets.
- Keep `__ftl_windows__` source compatibility fixes narrow and documented in the owning AGENTS.md.

## Verification

- From the repository root on Windows x64: `cmake -B build-ftlc -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/ftlc/toolchain.cmake -DFTLC=<path-to-ftlc.exe>`, then `cmake --build build-ftlc` and `ctest --test-dir build-ftlc --output-on-failure`.
- The FTLC path is developer-only and is not part of the release workflow.

## Child DOX Index

None.
