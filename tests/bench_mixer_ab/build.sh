#!/usr/bin/env bash
# Build mixer_bench against one source tree (repo root or a `git archive` extract).
# Usage: build.sh <tree-root> <out.exe> [nlohmann-json-include-dir]
# The linker wraps selected C heap calls; dllimport calls can bypass wrapping.
set -euo pipefail
T="$(cd "$1" && pwd)"; OUT="$2"; H="$(cd "$(dirname "$0")" && pwd)"
JSON="${3:-$T/build/_deps/nlohmann_json-src/include}"
INC=()
while IFS= read -r d; do INC+=("-I$T/$d"); done < <(cd "$T" && find . -name '*.h' -not -path './build/*' -printf '%h\n' | sort -u)
WRAP="-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=_aligned_malloc,--wrap=_aligned_realloc,--wrap=_aligned_free"
g++ -std=c++20 -O3 -DNDEBUG -fno-omit-frame-pointer "${INC[@]}" -I"$JSON" "$H/mixer_bench.cpp" \
  "$T/mixer/src/mixer_engine.cpp" "$T/node_graph/src/node_graph_engine.cpp" "$T/logging/src/logging_core.cpp" \
  -o "$OUT" $WRAP -lpsapi
