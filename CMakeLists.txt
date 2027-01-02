# CMakeList.txt : Top-level CMake project file, do global configuration
# and include sub-projects here.
#
cmake_minimum_required (VERSION 3.20)

project (RfSimulator VERSION 0.37.0)

# FetchContent'd dependencies below call their own project() commands, which
# resets PROJECT_VERSION (and _MAJOR/_MINOR/_PATCH) for the remainder of this
# configure run. Capture it now so downstream targets (e.g. app's APP_VERSION
# compile definition, CPack packaging metadata) get the real project version
# instead of an empty string.
set(RFSIM_APP_VERSION "${PROJECT_VERSION}")
set(RFSIM_APP_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(RFSIM_APP_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(RFSIM_APP_VERSION_PATCH "${PROJECT_VERSION_PATCH}")

# FTLC Windows UI-free build path (developer/porting builds, see CONTRIBUTING.md).
# Select it with cmake/ftlc/toolchain.cmake; it builds only the UI-free engine
# and test targets and is not used by CI or the shipping toolchain.
option(RFSIM_FTLC "Build only the UI-free engine and test targets with FTLC" OFF)
if(RFSIM_FTLC)
    if(NOT WIN32)
        message(FATAL_ERROR "RFSIM_FTLC is only supported for the Windows x64 FTLC target")
    endif()
    # FTLC has no archive writer in the plain driver. Build the small ar/ranlib
    # helper with FTLC itself and point CMake's static-library rules at it.
    set(RFSIM_FTLC_AR "${CMAKE_BINARY_DIR}/ftlc-ar.exe")
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" -std=c23 -O2 -march=x86-64
                "${CMAKE_SOURCE_DIR}/cmake/ftlc/ftlc_ar.c"
                -o "${RFSIM_FTLC_AR}"
        RESULT_VARIABLE RFSIM_FTLC_AR_RESULT
    )
    if(NOT RFSIM_FTLC_AR_RESULT EQUAL 0 OR NOT EXISTS "${RFSIM_FTLC_AR}")
        message(FATAL_ERROR "Failed to build the FTLC archive helper ${RFSIM_FTLC_AR}")
    endif()
    set(CMAKE_AR "${RFSIM_FTLC_AR}" CACHE FILEPATH "FTLC archive tool" FORCE)
    set(CMAKE_RANLIB "${RFSIM_FTLC_AR}" CACHE FILEPATH "FTLC ranlib tool" FORCE)
    set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> qc <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> qc <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_C_ARCHIVE_FINISH "<CMAKE_RANLIB> <TARGET>")
    set(CMAKE_CXX_ARCHIVE_FINISH "<CMAKE_RANLIB> <TARGET>")
endif()

# Developer option: wrap C++ compiles in ccache (opt-in, see CONTRIBUTING.md).
option(CCACHE_PRESET "Use ccache as the C++ compiler launcher (developer builds)" OFF)
if(CCACHE_PRESET)
    find_program(CCACHE_PROGRAM ccache)
    if(NOT CCACHE_PROGRAM)
        message(FATAL_ERROR "CCACHE_PRESET is ON but ccache was not found on PATH")
    endif()
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    message(STATUS "ccache launcher: ${CCACHE_PROGRAM}")
endif()

# Developer option: link with LLVM lld instead of GNU ld.bfd on Windows/MinGW
# (opt-in, see CONTRIBUTING.md). GCC rejects -fuse-ld=<path>, so ld.lld.exe is
# copied into a shim directory in the build tree and -B <shim> is passed on
# link lines. When ld.lld is absent the build falls back to GNU ld.bfd with a
# status message. Outside Windows the option is ignored.
option(RFSIM_USE_LLD "Link with LLVM lld (Windows/MinGW developer builds; falls back to GNU ld)" OFF)
if(RFSIM_USE_LLD AND WIN32 AND NOT RFSIM_FTLC)
    # ld.lld is rarely on PATH; search the standard LLVM install location too.
    find_program(LLD_LINKER ld.lld PATHS "C:/Program Files/LLVM/bin")
    if(NOT LLD_LINKER)
        message(STATUS "RFSIM_USE_LLD is ON but ld.lld was not found on PATH; using GNU ld.bfd")
    else()
        # GCC 16 rejects -fuse-ld=<quoted path>, so route the driver through
        # -B <shim>: the shim dir holds a copy of ld.lld.exe named ld.exe,
        # which GCC's collect2 finds by searching -B directories for `ld`.
        # The -B path must be native (backslashes): with forward slashes GCC
        # silently ignores the shim and links with GNU ld.bfd.
        set(RFSIM_LLD_SHIM "${CMAKE_BINARY_DIR}/lld-shim")
        file(MAKE_DIRECTORY "${RFSIM_LLD_SHIM}")
        file(COPY "${LLD_LINKER}" DESTINATION "${RFSIM_LLD_SHIM}")
        file(RENAME "${RFSIM_LLD_SHIM}/ld.lld.exe" "${RFSIM_LLD_SHIM}/ld.exe")
        cmake_path(NATIVE_PATH RFSIM_LLD_SHIM RFSIM_LLD_SHIM_NATIVE)
        add_link_options("-B${RFSIM_LLD_SHIM_NATIVE}")
        message(STATUS "lld linker: ${LLD_LINKER} (via -B shim ${RFSIM_LLD_SHIM_NATIVE})")
    endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Export compile_commands.json for clangd (used by .clangd config)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Include FetchContent module
include(FetchContent)

# Fetch imgui (docking branch), pinned to an immutable commit (docking branch
# HEAD on 2026-09-06) so dependency fetches are reproducible. imgui tags
# docking-branch releases as vX.Y.Z-docking (e.g. v1.92.9b-docking); prefer the
# next such tag on upgrade.
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG 7e1b65d26d52e9dd199d889c148c72184de647b4
)
if(NOT RFSIM_FTLC)
    FetchContent_MakeAvailable(imgui)

    # Fetch implot, pinned to an immutable commit (master HEAD on 2026-06-08).
    # implot tags its releases (v0.17, v1.0); prefer the latest tag on upgrade.
    FetchContent_Declare(
        implot
        GIT_REPOSITORY https://github.com/epezent/implot.git
        GIT_TAG 7eeb9168d2e5e6b14e266d8782ecf7e649dfc3a4
    )
    FetchContent_MakeAvailable(implot)

    # Fetch GLFW, pinned to an immutable commit (master HEAD on 2026-08-03).
    # The 3.5.1 release tag (2026-07-30) is the closest official tag; prefer it on
    # upgrade.
    FetchContent_Declare(
        glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG 92dcf4ce74f2e2554a98fea09be7c705c17daa5a
    )
    # GLFW_INSTALL OFF drops GLFW's install rules, which add only development files
    # (include/GLFW headers, static libglfw3.a, CMake config, pkgconfig). GLFW is
    # built static and linked into the executables, so no runtime file is lost.
    # This gates GLFW's install() calls only; the GLFW build is unchanged.
    set(GLFW_INSTALL OFF)
    FetchContent_MakeAvailable(glfw)
endif()

# Fetch Catch2 for unit testing
FetchContent_Declare(
    catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.4.0
)
if(RFSIM_FTLC)
    # Catch2's own CMake build asks for compiler features that CMake does not
    # know for FTLC's spoofed GNU 16 version. Build the pinned amalgamated
    # source as Catch2WithMain and generate the default user config instead.
    FetchContent_Populate(catch2)
    set(CATCH_CONFIG_DEFAULT_REPORTER "console")
    set(CATCH_CONFIG_CONSOLE_WIDTH "80")
    configure_file(
        "${catch2_SOURCE_DIR}/src/catch2/catch_user_config.hpp.in"
        "${CMAKE_BINARY_DIR}/catch2/generated-includes/catch2/catch_user_config.hpp"
        @ONLY
    )
    add_library(Catch2WithMain STATIC
        "${catch2_SOURCE_DIR}/extras/catch_amalgamated.cpp"
    )
    add_library(Catch2::Catch2WithMain ALIAS Catch2WithMain)
    target_include_directories(Catch2WithMain PUBLIC
        "${catch2_SOURCE_DIR}/extras"
        "${catch2_SOURCE_DIR}/src"
        "${CMAKE_BINARY_DIR}/catch2/generated-includes"
    )
else()
    FetchContent_MakeAvailable(catch2)
endif()

if(NOT RFSIM_FTLC)
    # Fetch imgui_test_engine, pinned to an immutable commit (main HEAD on
    # 2026-08-07). Kept in lockstep with the pinned imgui commit above; imgui_test_engine
    # tags releases as v1.92.x (e.g. v1.92.9b) — prefer the next such tag on upgrade,
    # moving imgui and imgui_test_engine together.
    FetchContent_Declare(
        imgui_test_engine
        GIT_REPOSITORY https://github.com/ocornut/imgui_test_engine.git
        GIT_TAG fdc1cb0930fa9bc2bef1d884bf2c10b570d29170
    )
    FetchContent_MakeAvailable(imgui_test_engine)

    # Fetch imnodes, pinned to an immutable commit (master HEAD on 2026-10-18).
    # imnodes has no recent release tag (v0.5 is from 2022), so the master HEAD
    # commit is the usable immutable ref.
    FetchContent_Declare(
        imnodes
        GIT_REPOSITORY https://github.com/Nelarius/imnodes.git
        GIT_TAG 2d0c280b07b2f62b120034811cc6e41251673961
    )
    # Using Populate (not MakeAvailable) because imnodes ships its own CMakeLists.txt
    # that defines an 'imnodes' target; we define the target manually below to ensure
    # correct imgui linkage in this FetchContent-based build.
    FetchContent_Populate(imnodes)

    # Fetch portable-file-dialogs (single-header, for native file browser).
    # Use Populate (not MakeAvailable) because PFD ships its own CMakeLists.txt
    # with an older cmake_minimum_required that is incompatible with CMake 4.x.
    # Since PFD is header-only, we only need the source directory for includes.
    # Pinned to an immutable commit (main HEAD on 2025-03-21); the only release tag
    # (0.1.0, 2020) predates required fixes.
    FetchContent_Declare(
        pfd
        GIT_REPOSITORY https://github.com/samhocevar/portable-file-dialogs.git
        GIT_TAG c12ea8c9a727f5320a2b4570aee863bbede2a204
    )
    FetchContent_Populate(pfd)
endif()

# Fetch kissFFT (simple C library, no fancy build deps)
FetchContent_Declare(
    kissfft
    GIT_REPOSITORY https://github.com/mborgerding/kissfft.git
    GIT_TAG 131.1.0
)
FetchContent_Populate(kissfft)

# Fetch nlohmann/json for serialization (header-only)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
if(RFSIM_FTLC)
    FetchContent_Populate(nlohmann_json)
    add_library(nlohmann_json INTERFACE)
    add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
    target_include_directories(nlohmann_json INTERFACE
        "${nlohmann_json_SOURCE_DIR}/include"
    )
else()
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# kissFFT builds use pkg-config in tools/; make minimal library target
add_library(kissfft STATIC
    ${kissfft_SOURCE_DIR}/kiss_fft.c
)
target_include_directories(kissfft PUBLIC ${kissfft_SOURCE_DIR})

enable_testing()

if(NOT RFSIM_FTLC)
    # Find OpenGL
    find_package(OpenGL REQUIRED)

    # Define imgui library
    add_library(imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl2.cpp
    )

    target_include_directories(imgui PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
        ${glfw_SOURCE_DIR}/include
    )

    target_link_libraries(imgui PUBLIC glfw OpenGL::GL)
    target_compile_definitions(imgui PUBLIC IMGUI_ENABLE_TEST_ENGINE)

    # Define implot library
    add_library(implot STATIC
        ${implot_SOURCE_DIR}/implot.cpp
        ${implot_SOURCE_DIR}/implot_items.cpp
    )

    target_include_directories(implot PUBLIC
        ${implot_SOURCE_DIR}
        ${imgui_SOURCE_DIR}
    )

    target_link_libraries(implot PUBLIC imgui)

    # Define imgui_test_engine library
    add_library(imgui_test_engine STATIC
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_context.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_engine.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_coroutine.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_exporters.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_ui.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_utils.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_capture_tool.cpp
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_perftool.cpp
    )

    target_include_directories(imgui_test_engine PUBLIC
        ${imgui_test_engine_SOURCE_DIR}
        ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/thirdparty
    )

    target_compile_definitions(imgui_test_engine PRIVATE
        IMGUI_TEST_ENGINE_ENABLE_COROUTINE_STDTHREAD_IMPL=1
    )

    target_link_libraries(imgui_test_engine PUBLIC imgui PRIVATE glfw OpenGL::GL)

    # Imgui was built with IMGUI_ENABLE_TEST_ENGINE, so link the test engine
    # to satisfy the hook symbol references.
    target_link_libraries(imgui PRIVATE imgui_test_engine)

    include(node_graph/imnodes_adapter.cmake)

    # Define imnodes library
    add_library(imnodes STATIC
        ${RFSIM_IMNODES_ADAPT_DIR}/imnodes.cpp
    )

    target_include_directories(imnodes PUBLIC ${RFSIM_IMNODES_ADAPT_DIR})
    target_link_libraries(imnodes PUBLIC imgui)
endif()

# Include sub-projects.
add_subdirectory("core")
add_subdirectory("signal_generator")
add_subdirectory("amplifier")
add_subdirectory("spectrum_analyzer")
add_subdirectory("common")
add_subdirectory("logging")
add_subdirectory("equalizer")
add_subdirectory("s21_profile")
add_subdirectory("node_graph")
add_subdirectory("power_meter")
add_subdirectory("splitter")
add_subdirectory("touchstone")
add_subdirectory("mismatch_analysis")
add_subdirectory("s_parameter_viewer")
add_subdirectory("phase_noise")
add_subdirectory("frequency_plan")
add_subdirectory("mixer")
add_subdirectory("adc")
add_subdirectory("coax")
add_subdirectory("pfb_channelizer")
add_subdirectory("ideal_filter")
add_subdirectory("attenuator")
add_subdirectory("antenna")
add_subdirectory("digital_step_attenuator")
add_subdirectory("combiner")
add_subdirectory("circulator")
add_subdirectory("coupler")
add_subdirectory("phase_shifter")
add_subdirectory("rf_switch")
add_subdirectory("rf_switch_2to1")
add_subdirectory("rf_switch_1to3")
add_subdirectory("rf_switch_3to1")
add_subdirectory("rf_switch_1to4")
add_subdirectory("rf_switch_4to1")
add_subdirectory("network_analyzer")
if(NOT RFSIM_FTLC)
    add_subdirectory("help")
    add_subdirectory("layout")
    add_subdirectory("tutorial")
endif()
add_subdirectory("test_flow")
add_subdirectory("filter_synthesis")
add_subdirectory("agent")
add_subdirectory("app")
if(NOT RFSIM_FTLC)
    add_subdirectory ("src")
endif()
add_subdirectory("tests")
if(NOT RFSIM_FTLC)
    add_subdirectory("test_engine")
endif()
if(NOT RFSIM_FTLC)
# =============================================================================
# Install targets
# =============================================================================
install(TARGETS tiny-rf-simulator rf-sim-mcp RUNTIME DESTINATION bin)

if(UNIX AND NOT APPLE)
    install(FILES assets/icons/tiny-rf-simulator.desktop DESTINATION share/applications)
    foreach(size 16 32 48 256)
        install(FILES assets/icons/spectrum-bars-${size}.png
            DESTINATION share/icons/hicolor/${size}x${size}/apps
            RENAME tiny-rf-simulator.png)
    endforeach()
endif()

# Windows runtime DLLs that the release zip ships. The release workflow copies
# the same set from /clang64/bin, the CLANG64 prefix of its MSYS2 shell.
# Resolve that same bin directory here from MSYSTEM_PREFIX. An MSYS2 shell
# exports an MSYS path (/clang64, /mingw64) that only cygpath turns into the
# Windows path find_file needs; a standalone toolchain exports a Windows path
# (C:/mingw64) that needs no conversion. A missing DLL fails configure.
if(WIN32 AND NOT RFSIM_FTLC)
    if(NOT DEFINED ENV{MSYSTEM_PREFIX} OR "$ENV{MSYSTEM_PREFIX}" STREQUAL "")
        message(FATAL_ERROR "MSYSTEM_PREFIX is not set: configure Windows builds from an MSYS2 CLANG64 shell, or point MSYSTEM_PREFIX at the toolchain prefix")
    endif()
    if("$ENV{MSYSTEM_PREFIX}" MATCHES "^/")
        find_program(RFSIM_CYGPATH cygpath)
        if(NOT RFSIM_CYGPATH)
            message(FATAL_ERROR "MSYSTEM_PREFIX is $ENV{MSYSTEM_PREFIX}, an MSYS path, but cygpath was not found: configure from an MSYS2 shell, or set MSYSTEM_PREFIX to the Windows path of the toolchain prefix")
        endif()
        execute_process(COMMAND "${RFSIM_CYGPATH}" -m "$ENV{MSYSTEM_PREFIX}/bin"
            OUTPUT_VARIABLE RFSIM_MINGW_BIN_DIR
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE RFSIM_CYGPATH_RESULT)
        if(NOT RFSIM_CYGPATH_RESULT EQUAL 0)
            message(FATAL_ERROR "cygpath could not convert $ENV{MSYSTEM_PREFIX}/bin")
        endif()
    else()
        set(RFSIM_MINGW_BIN_DIR "$ENV{MSYSTEM_PREFIX}/bin")
    endif()
    # Clang (libc++) links its C++ runtime and unwind support statically into
    # the C++ runtime DLL; GCC (libstdc++) links its runtimes dynamically. The
    # DLL set follows the compiler.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL "")
        set(RFSIM_MINGW_RUNTIME_DLLS libc++.dll libwinpthread-1.dll)
    else()
        set(RFSIM_MINGW_RUNTIME_DLLS libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll)
    endif()
    set(RFSIM_MINGW_RUNTIME_DLL_PATHS "")
    foreach(dll IN LISTS RFSIM_MINGW_RUNTIME_DLLS)
        string(MAKE_C_IDENTIFIER "${dll}" dll_id)
        find_file(RFSIM_DLL_${dll_id} NAMES ${dll} PATHS "${RFSIM_MINGW_BIN_DIR}" NO_DEFAULT_PATH)
        if(NOT RFSIM_DLL_${dll_id})
            message(FATAL_ERROR "MinGW runtime DLL ${dll} not found in ${RFSIM_MINGW_BIN_DIR}")
        endif()
        list(APPEND RFSIM_MINGW_RUNTIME_DLL_PATHS "${RFSIM_DLL_${dll_id}}")
    endforeach()
    install(FILES ${RFSIM_MINGW_RUNTIME_DLL_PATHS} DESTINATION bin)
endif()

# Install component data (JSON library definitions + S-parameter files) and
# built-in extension payloads next to the executable. The app resolves both
# scan roots exe-relative (refreshExtensions in app.cpp, scanRoots in
# extension_manager.cpp), matching the layout/ + SessionState exe-relative
# convention.
install(DIRECTORY component_data DESTINATION bin)
install(DIRECTORY extensions DESTINATION bin)


# Install documentation
install(FILES README.md LICENSE DESTINATION share/doc/rf-simulator)
install(DIRECTORY openwiki/ DESTINATION share/doc/rf-simulator/openwiki
  PATTERN ".git" EXCLUDE
  PATTERN ".last-update.json" EXCLUDE
  PATTERN ".claims" EXCLUDE)

# =============================================================================
# CPack configuration
# =============================================================================
set(CPACK_PACKAGE_NAME "rf-simulator")
set(CPACK_PACKAGE_VENDOR "RF Simulator Project")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Tiny RF Simulator")
set(CPACK_PACKAGE_VERSION ${RFSIM_APP_VERSION})
set(CPACK_PACKAGE_VERSION_MAJOR ${RFSIM_APP_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${RFSIM_APP_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${RFSIM_APP_VERSION_PATCH})
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")

# Platform-specific generators
if(WIN32)
  set(CPACK_GENERATOR "ZIP")
else()
  set(CPACK_GENERATOR "TGZ")
endif()

# GUI executable for CPack. TGZ and ZIP do not use it; no shortcut generator is enabled.
set(CPACK_PACKAGE_EXECUTABLES "tiny-rf-simulator" "Tiny RF Simulator")

include(CPack)
endif()
