#!/usr/bin/env bash
# Build the mixer steady-state heap probe, its positive controls, and the NT-layer controls.
#
# Usage: build.sh <tree-root> <nlohmann-include-dir> <out-dir>
#   <tree-root>            source tree containing mixer/, node_graph/, logging/ (the repo root, or an
#                          archived copy of an earlier revision)
#   <nlohmann-include-dir> directory that contains nlohmann/json.hpp
#   <out-dir>              receives mixer_alloc.exe, heap_controls.exe and ntprobe_controls.exe
#
# Layers: (1) GNU ld --wrap of the C heap entry points and operator new (heap_counter.cpp), and
# (2) a process-wide patch of ntdll RtlAllocateHeap/RtlReAllocateHeap/RtlFreeHeap (ntprobe.cpp).
# Both are static-linked into the executable. See ntprobe.cpp for the NT-layer mechanism.
set -euo pipefail
if [ $# -ne 3 ]; then sed -n '2,11p' "$0" >&2; exit 2; fi
T="$(cd "$1" && pwd)"; NLOH="$(cd "$2" && pwd)"; OUT="$3"
H="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"

WRAP=-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=_aligned_malloc,--wrap=_aligned_realloc,--wrap=_aligned_free
# -fno-allocation-dce / -fno-builtin-*: keep GCC from deleting heap pairs it can prove unused.
CXXFLAGS=(-std=c++20 -O3 -DNDEBUG -static -fno-allocation-dce -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free)

INC=()
while IFS= read -r d; do INC+=("-I$T/$d"); done < <(cd "$T" && find . -name '*.h' -not -path './build/*' -printf '%h\n' | sort -u)

g++ "${CXXFLAGS[@]}" "${INC[@]}" -I"$NLOH" "$H/heap_counter.cpp" "$H/ntprobe.cpp" "$H/mixer_alloc.cpp" \
  "$T/mixer/src/mixer_engine.cpp" "$T/node_graph/src/node_graph_engine.cpp" "$T/logging/src/logging_core.cpp" \
  "$WRAP" -o "$OUT/mixer_alloc.exe"

CTRL=(-std=c++20 -O1 -static -fno-allocation-dce -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free -I"$H")
g++ "${CTRL[@]}" "$H/heap_counter.cpp" "$H/heap_controls.cpp" "$WRAP" -o "$OUT/heap_controls.exe"

# Import library for direct IAT imports of two ntdll exports (ntprobe_controls.cpp section 1 and 12).
printf 'LIBRARY ntdll.dll\nEXPORTS\n    RtlAllocateHeap\n    RtlFreeHeap\n' > "$OUT/ntdll_iat.def"
DLLTOOL="${DLLTOOL:-$(dirname "$(g++ -print-prog-name=ld)")/dlltool}"
"$DLLTOOL" -d "$OUT/ntdll_iat.def" -l "$OUT/libntdll_iat.a" -D ntdll.dll
g++ "${CTRL[@]}" "$H/heap_counter.cpp" "$H/ntprobe.cpp" "$H/ntprobe_controls.cpp" "$OUT/libntdll_iat.a" "$WRAP" \
  -o "$OUT/ntprobe_controls.exe"

echo "built $OUT/mixer_alloc.exe, $OUT/heap_controls.exe, $OUT/ntprobe_controls.exe"
