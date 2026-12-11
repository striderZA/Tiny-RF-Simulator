#!/usr/bin/env bash
# Reproduce the paired mixer A/B study end to end (TRS-116).
# Usage: reproduce.sh <base-ref> <candidate-ref> <out-dir> [json-include-dir]
#   e.g. reproduce.sh 4ff012eb^ 5e48a408 "$TMPDIR/ab-run" "$REPO/build/_deps/nlohmann_json-src/include"
# Builds each ref from `git archive` (the working tree is never touched), builds an
# identical copy of the base binary for the A/A control, runs the paired schedule
# (full clean matrix by default) and writes <out-dir>/{ab,aa}/raw.csv and summary.md.
# Timing is only meaningful on an otherwise idle machine: nothing else should run.
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; REPO="$(cd "$H/../.." && pwd)"
BASE="$1"; CAND="$2"; OUT="$3"; JSON="${4:-$REPO/build/_deps/nlohmann_json-src/include}"
MODES="${MODES:-clean}"; ROUNDS="${ROUNDS:-15}"; WARMUP_ROUNDS="${WARMUP_ROUNDS:-2}"
REPS="${REPS:-7}"; WARM_REPS="${WARM_REPS:-2}"; CLEAN_ITERS="${CLEAN_ITERS:-20000000}"
DIRTY_ITERS="${DIRTY_ITERS:-200}"; SEED="${SEED:-116}"; CPU="${MIXER_BENCH_CPU:-2}"

BIN="$OUT/bin"; SRC="$OUT/src"; mkdir -p "$BIN" "$SRC/base" "$SRC/cur"
(cd "$REPO" && git archive "$BASE" | tar -x -C "$SRC/base")
(cd "$REPO" && git archive "$CAND" | tar -x -C "$SRC/cur")
bash "$H/build.sh" "$SRC/base" "$BIN/mixer_bench_base.exe" "$JSON"
bash "$H/build.sh" "$SRC/cur" "$BIN/mixer_bench_cur.exe" "$JSON"
cp "$BIN/mixer_bench_base.exe" "$BIN/mixer_bench_base_copy.exe"
sha256sum "$BIN"/*.exe > "$OUT/binaries.sha256"

[[ "${PREPARE_ONLY:-0}" = 1 ]] && { echo "prepared binaries in $BIN"; exit 0; }
COMMON=(--modes "$MODES" --rounds "$ROUNDS" --warmup-rounds "$WARMUP_ROUNDS" --reps "$REPS"
        --warm-reps "$WARM_REPS" --clean-iters "$CLEAN_ITERS" --dirty-iters "$DIRTY_ITERS"
        --seed "$SEED" --cpu "$CPU")
python "$H/run_ab.py" run --a "base=$BIN/mixer_bench_base.exe" --b "cur=$BIN/mixer_bench_cur.exe" \
  --out "$OUT/ab" "${COMMON[@]}"
python "$H/run_ab.py" run --a "base=$BIN/mixer_bench_base.exe" --b "base_copy=$BIN/mixer_bench_base_copy.exe" \
  --out "$OUT/aa" "${COMMON[@]}"
python "$H/run_ab.py" analyze --raw "$OUT/ab/raw.csv" --aa "$OUT/aa/raw.csv" --labels base,cur --out "$OUT/ab"
