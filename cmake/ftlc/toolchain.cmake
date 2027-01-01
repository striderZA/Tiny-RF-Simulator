# CMake toolchain for the Windows FTLC build of the UI-free engine and test targets.
#
# Usage (from a Ninja-capable shell on Windows x64):
#   cmake -B build-ftlc -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/ftlc/toolchain.cmake \
#     -DFTLC=C:/Users/<you>/.local/bin/ftlc.exe
#
# FTLC is a single compiler for C and C++ and links executables only; the
# UI-free build path supplies a small ar implementation (cmake/ftlc/ftlc_ar.c)
# built with FTLC itself at configure time. See docs/development.md for the
# full build instructions and known gaps.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT FTLC)
    if(DEFINED ENV{FTLC} AND NOT "$ENV{FTLC}" STREQUAL "")
        set(FTLC "$ENV{FTLC}")
    else()
        find_program(FTLC NAMES ftlc ftlc.exe
            HINTS "$ENV{USERPROFILE}/.local/bin" "$ENV{HOME}/.local/bin")
    endif()
endif()
if(NOT FTLC)
    message(FATAL_ERROR "FTLC not found: pass -DFTLC=/path/to/ftlc.exe or set FTLC in the environment")
endif()
get_filename_component(FTLC "${FTLC}" ABSOLUTE)
if(NOT EXISTS "${FTLC}")
    message(FATAL_ERROR "FTLC compiler not found at ${FTLC}")
endif()
set(FTLC "${FTLC}" CACHE FILEPATH "FTLC compiler executable" FORCE)

set(CMAKE_C_COMPILER "${FTLC}" CACHE FILEPATH "FTLC C compiler" FORCE)
set(CMAKE_CXX_COMPILER "${FTLC}" CACHE FILEPATH "FTLC C++ compiler" FORCE)
set(CMAKE_C_COMPILER_ID GNU)
set(CMAKE_CXX_COMPILER_ID GNU)
set(CMAKE_C_COMPILER_FORCED TRUE)
set(CMAKE_CXX_COMPILER_FORCED TRUE)

# FTLC's default -march=haswell assumes AVX2. Keep the same x86-64 baseline as
# the GCC/Clang builds.
set(CMAKE_C_FLAGS_INIT "-march=x86-64")
set(CMAKE_CXX_FLAGS_INIT "-march=x86-64")

# Select the UI-free FTLC build path in the top-level CMakeLists.txt.
set(RFSIM_FTLC ON CACHE BOOL "Build only the UI-free engine and test targets with FTLC" FORCE)

# Keep CMake from looking for an MSVC/GNU host linker or system SDK libraries.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE NEVER)
