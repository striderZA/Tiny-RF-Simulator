#!/usr/bin/env bash
# Tests for scripts/verify-release-archive.py. Each case builds a throwaway
# archive fixture and checks the verifier's exit status and message.
# Run:  bash scripts/test-verify-release-archive.sh
set -u

ROOT="$(git rev-parse --show-toplevel)"
VERIFY="$ROOT/scripts/verify-release-archive.py"
PYTHON="${PYTHON:-$(command -v python3)}"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

expect() {
  local desc="$1" want_rc="$2" want_text="$3"
  shift 3
  local out rc
  out="$("$@" 2>&1)"
  rc=$?
  if [ "$rc" -eq "$want_rc" ] && [[ "$out" == *"$want_text"* ]]; then
    PASS=$((PASS + 1))
  else
    FAIL=$((FAIL + 1))
    echo "FAIL: $desc (expected rc=$want_rc text='$want_text'; got rc=$rc out='$out')"
  fi
}

# make_library <root> <part-number>: write one valid definition plus its data file.
make_library() {
  local root="$1" part="$2"
  mkdir -p "$root/amplifiers/test"
  cat >"$root/amplifiers/test/$part.json" <<JSON
{"schema_version":2,"type":"amplifier","part_number":"$part",
 "manufacturer":"Test","parameters":{"gain_dB":10.0},
 "data_files":[{"type":"s_parameters","path":"$part.s2p"}]}
JSON
  : >"$root/amplifiers/test/$part.s2p"
}

make_tar() { # make_tar <source-dir> <archive>
  tar -czf "$2" -C "$1" .
}

make_zip() { # make_zip <source-dir> <archive>
  "$PYTHON" - "$1" "$2" <<'PY'
import os
import sys
import zipfile

source, archive = sys.argv[1:3]
with zipfile.ZipFile(archive, "w") as zf:
    for directory, _, files in os.walk(source):
        for name in files:
            full = os.path.join(directory, name)
            zf.write(full, os.path.relpath(full, source))
PY
}

verify() { # verify <archive> <library-root> [extra...]
  "$PYTHON" "$VERIFY" "$@"
}

# A valid Linux-layout tarball lists its part.
make_library "$TMP/good/component_data/library" TEST-AMP
make_tar "$TMP/good" "$TMP/good.tar.gz"
expect "accepts a tar archive with the library" 0 "TEST-AMP" \
  verify "$TMP/good.tar.gz" --library-root component_data/library --min-parts 1

# The same layout in a zip (the Windows archive nests it under its folder).
make_library "$TMP/win/rf-simulator-windows/component_data/library" WIN-AMP
make_zip "$TMP/win" "$TMP/win.zip"
expect "accepts the Windows archive layout" 0 "WIN-AMP" \
  verify "$TMP/win.zip" --library-root rf-simulator-windows/component_data/library \
  --min-parts 1

# A tar archive without component_data/library is refused.
mkdir -p "$TMP/missing"
echo "no library here" >"$TMP/missing/README.md"
make_tar "$TMP/missing" "$TMP/missing.tar.gz"
expect "rejects an archive without the library" 1 "component_data/library" \
  verify "$TMP/missing.tar.gz" --library-root component_data/library

# A malformed definition is refused instead of being listed.
make_library "$TMP/bad-json/component_data/library" BAD-AMP
printf '{not json\n' >"$TMP/bad-json/component_data/library/amplifiers/test/BAD-AMP.json"
make_tar "$TMP/bad-json" "$TMP/bad-json.tar.gz"
expect "rejects malformed definition JSON" 1 "not valid JSON" \
  verify "$TMP/bad-json.tar.gz" --library-root component_data/library

# A definition that names a missing S-parameter file is refused.
make_library "$TMP/missing-data/component_data/library" DATA-AMP
rm "$TMP/missing-data/component_data/library/amplifiers/test/DATA-AMP.s2p"
make_tar "$TMP/missing-data" "$TMP/missing-data.tar.gz"
expect "rejects a missing declared data file" 1 "missing data file" \
  verify "$TMP/missing-data.tar.gz" --library-root component_data/library

# The minimum count catches a truncated copy.
expect "rejects fewer parts than required" 1 "at least 2" \
  verify "$TMP/good.tar.gz" --library-root component_data/library --min-parts 2

# ---------------------------------------------------------------- skills
# make_skills <root> <skill>: write one skill folder with SKILL.md and reference.md.
make_skills() {
  local root="$1" skill="$2"
  mkdir -p "$root/$skill"
  printf -- '---\nname: %s\n---\n' "$skill" >"$root/$skill/SKILL.md"
  printf 'reference\n' >"$root/$skill/reference.md"
}

# A valid archive with the skills tree passes the skills check.
make_library "$TMP/skilltree/component_data/library" SKILL-AMP
make_skills "$TMP/skilltree/.agents/skills" using-rf-sim-mcp
make_tar "$TMP/skilltree" "$TMP/skilltree.tar.gz"
expect "accepts an archive with a valid skills tree" 0 "SKILL-AMP" \
  verify "$TMP/skilltree.tar.gz" --library-root component_data/library \
  --skills-root .agents/skills

# An archive without .agents/skills is refused when the check is requested.
make_tar "$TMP/good" "$TMP/no-skills.tar.gz"
expect "rejects an archive without the skills tree" 1 "has no skills" \
  verify "$TMP/no-skills.tar.gz" --library-root component_data/library \
  --skills-root .agents/skills

# An empty skills root is refused: no skill folder at all.
mkdir -p "$TMP/empty-skills/.agents/skills"
make_library "$TMP/empty-skills/component_data/library" EMPTY-AMP
make_tar "$TMP/empty-skills" "$TMP/empty-skills.tar.gz"
expect "rejects an empty skills tree" 1 "has no skills" \
  verify "$TMP/empty-skills.tar.gz" --library-root component_data/library \
  --skills-root .agents/skills

# A member escaping the skills root is refused: a crafted tar member whose
# path holds ".." inside the prefix (tarfile lets us name it; real tooling
# usually refuses, so the verifier is the last guard). Written in one python
# run: appending to a gzip stream is not possible with tarfile's "a" mode.
make_library "$TMP/escape/component_data/library" ESC-AMP
make_skills "$TMP/escape/.agents/skills" using-rf-sim-mcp
"$PYTHON" - "$TMP/escape" "$TMP/escape.tar.gz" <<'PY'
import io
import os
import sys
import tarfile

source, archive = sys.argv[1:3]
with tarfile.open(archive, "w:gz") as tf:
    for directory, _, files in os.walk(source):
        for name in files:
            full = os.path.join(directory, name)
            tf.add(full, os.path.relpath(full, source))
    data = b"evil\n"
    info = tarfile.TarInfo(".agents/skills/../evil.txt")
    info.size = len(data)
    tf.addfile(info, io.BytesIO(data))
PY
expect "rejects a member outside the skills root" 1 "outside the skills root" \
  verify "$TMP/escape.tar.gz" --library-root component_data/library \
  --skills-root .agents/skills

# A skill folder without its SKILL.md is refused.
make_library "$TMP/no-skillmd/component_data/library" NOMD-AMP
mkdir -p "$TMP/no-skillmd/.agents/skills/broken"
printf 'x\n' >"$TMP/no-skillmd/.agents/skills/broken/reference.md"
make_tar "$TMP/no-skillmd" "$TMP/no-skillmd.tar.gz"
expect "rejects a skill without SKILL.md" 1 "has no SKILL.md" \
  verify "$TMP/no-skillmd.tar.gz" --library-root component_data/library \
  --skills-root .agents/skills

# The same checks work on the nested Windows zip layout.
make_skills "$TMP/skillwin/rf-simulator-windows/.agents/skills" using-rf-sim-mcp
make_library "$TMP/skillwin/rf-simulator-windows/component_data/library" SKILLWIN-AMP
make_zip "$TMP/skillwin" "$TMP/skillwin.zip"
expect "accepts the Windows skills layout" 0 "SKILLWIN-AMP" \
  verify "$TMP/skillwin.zip" --library-root rf-simulator-windows/component_data/library \
  --skills-root rf-simulator-windows/.agents/skills

echo "test-verify-release-archive: ${PASS} passed, ${FAIL} failed"
[ "$FAIL" -eq 0 ]
