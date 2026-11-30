#!/usr/bin/env bash
# Offline tests for `scripts/release.sh X.Y.Z --tag`. Each case builds a fixture
# repository with a bare origin in a temporary folder, so no network is used.
# Covers: the tag on the release commit (never master HEAD), older versions
# after a newer bump, the --at retag, the changelog bullet check, dry-run, and
# the refusals.
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ROOT=$(mktemp -d "${TMPDIR:-/tmp}/rf-sim-release-tag-test.XXXXXX")
cleanup() { rm -rf "$ROOT"; }
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

# new_repo NAME: a work repo on master with a pushed 0.1.0 and a bare origin.
new_repo() {
    local name=$1
    REPO="$ROOT/$name"
    ORIGIN="$ROOT/$name-origin.git"
    git init -q --bare -b master "$ORIGIN"
    git init -q -b master "$REPO"
    cd "$REPO"
    git config user.name "release-test"
    git config user.email "release-test@example.invalid"
    git remote add origin "$ORIGIN"
    mkdir scripts
    cp "$SCRIPT_DIR/release.sh" "$SCRIPT_DIR/release-notes.sh" scripts/
    printf 'cmake_minimum_required(VERSION 3.20)\nproject (RfSimulator VERSION 0.1.0)\n' > CMakeLists.txt
    printf '## [Unreleased]\n\n## [0.1.0] - 2026-01-01\n\n### Added\n\n- Initial release.\n' > CHANGELOG.md
    git add -A
    git commit -q -m "chore: initial"
    git push -q origin master
}

# prepare VERSION [nobullet]: a version bump plus its changelog section, committed
# on master as the prepare PR does. Prints the commit SHA. "nobullet" writes the
# heading with no bullet, which release-notes.sh and release.yml reject.
prepare() {
    local v=$1
    sed -i "s/^project (RfSimulator VERSION .*)/project (RfSimulator VERSION $v)/" CMakeLists.txt
    {
        printf '## [%s] - 2026-02-01\n\n### Added\n\n' "$v"
        if [ "${2:-}" != nobullet ]; then printf -- '- Release %s.\n\n' "$v"; fi
        cat CHANGELOG.md
    } > CHANGELOG.new
    mv CHANGELOG.new CHANGELOG.md
    git add -A
    git commit -q -m "chore: prepare release v$v"
    git rev-parse HEAD
}

# later: an Unreleased commit on master after the bump. Prints the SHA.
later() {
    echo "$1" > "$1.txt"
    git add "$1.txt"
    git commit -q -m "feat: $1"
    git rev-parse HEAD
}

tag_sha() { git rev-parse "$1^{commit}"; }
remote_tag_sha() { git ls-remote --tags origin "refs/tags/$1^{}" | cut -f1; }
release_sh() { "$BASH" scripts/release.sh "$@"; }

# --- Case 1: the tag lands on the release commit, not on later master commits.
new_repo main
BUMP=$(prepare 0.2.0)
HEAD_SHA=$(later later1)
git push -q origin master
[ "$BUMP" != "$HEAD_SHA" ] || fail "fixture: HEAD must be past the bump"
release_sh 0.2.0 --tag >"$ROOT/c1.log" 2>&1 || { cat "$ROOT/c1.log" >&2; fail "--tag after the bump failed"; }
[ "$(tag_sha v0.2.0)" = "$BUMP" ] || fail "v0.2.0 is on $(tag_sha v0.2.0), expected bump $BUMP (not HEAD $HEAD_SHA)"
[ "$(git cat-file -t v0.2.0)" = tag ] || fail "v0.2.0 is not an annotated tag"
[ "$(remote_tag_sha v0.2.0)" = "$BUMP" ] || fail "origin v0.2.0 is not on the bump commit"

echo "release tag tests passed (part 1)"
