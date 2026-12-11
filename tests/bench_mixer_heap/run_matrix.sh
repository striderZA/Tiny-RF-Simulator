#!/usr/bin/env bash
# Exact steady-state heap-event matrix for MixerEngine: 32 configs x {base, cur}. No timing.
# Each row reports the wrap-layer counts (heap_counter.cpp) and the process-wide NT-layer counts
# (ntprobe.cpp) for the warmup and steady windows.
#
# Usage: run_matrix.sh <base-tree> <cur-tree> <nlohmann-include-dir> <out-dir>
#   env: WARMUP=200 ITERS=2000 (steps before / inside the counted window)
# Output: <out-dir>/heap_controls.txt, <out-dir>/ntprobe_controls.txt (must PASS), <out-dir>/matrix_alloc.csv.
set -euo pipefail
if [ $# -ne 4 ]; then sed -n '2,8p' "$0" >&2; exit 2; fi
H="$(cd "$(dirname "$0")" && pwd)"
BASE="$1"; CUR="$2"; NLOH="$3"; OUT="$4"
WARMUP=${WARMUP:-200}; ITERS=${ITERS:-2000}
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"

"$H/build.sh" "$BASE" "$NLOH" "$OUT/base"
"$H/build.sh" "$CUR" "$NLOH" "$OUT/cur"

# A freshly built executable's first run makes one extra NT-heap allocation from ntdll.dll
# (observed at ntdll+0x33599 during its first HeapAlloc; reproduced for each new copy of a file and
# absent from later runs). Run every binary once and discard the output, so recorded runs are steady.
for b in base cur; do
  "$OUT/$b/heap_controls.exe" > /dev/null
  "$OUT/$b/ntprobe_controls.exe" > /dev/null || true
  "$OUT/$b/mixer_alloc.exe" real 1 aligned clean 1 10 10 > /dev/null
done

"$OUT/cur/heap_controls.exe" | tee "$OUT/heap_controls.txt"
"$OUT/cur/ntprobe_controls.exe" | tee "$OUT/ntprobe_controls.txt"
"$OUT/base/ntprobe_controls.exe" > "$OUT/ntprobe_controls_base.txt"

CSV="$OUT/matrix_alloc.csv"
echo "config,variant,domain,tones,lo,mode,stages,warmup_allocs,steady_allocs,steady_bytes,steady_frees,iters,new,new_array,new_aligned,new_aligned_array,malloc,calloc,realloc,aligned_malloc,aligned_realloc,nt_warmup_alloc,nt_warmup_realloc,nt_warmup_free,nt_steady_alloc,nt_steady_realloc,nt_steady_free,in_tones,out_tones,out_bins" > "$CSV"
for domain in real complex; do for tones in 1 16; do for lo in aligned half; do
  for mode in clean dirty; do for stages in 1 2; do
    for v in base cur; do
      line=$("$OUT/$v/mixer_alloc.exe" $domain $tones $lo $mode $stages "$WARMUP" "$ITERS")
      vals=$(echo "$line" | sed -E 's/[^ =]+=//g; s/ /,/g')
      echo "$domain-t$tones-$lo-$mode-s$stages,$v,$domain,$tones,$lo,$mode,$stages,$vals" >> "$CSV"
    done
  done; done
done; done; done
echo "wrote $CSV ($(($(wc -l < "$CSV") - 1)) rows)"
