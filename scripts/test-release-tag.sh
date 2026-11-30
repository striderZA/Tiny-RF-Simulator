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

# --- Case 2: an older version can be tagged after a newer bump is on master.
new_repo older
B2=$(prepare 0.2.0)
B3=$(prepare 0.3.0)
git push -q origin master
release_sh 0.2.0 --tag >"$ROOT/c2.log" 2>&1 \
    || { cat "$ROOT/c2.log" >&2; fail "--tag 0.2.0 refused after 0.3.0 was bumped on master"; }
[ "$(tag_sha v0.2.0)" = "$B2" ] || fail "v0.2.0 is on $(tag_sha v0.2.0), expected its bump $B2 (not the 0.3.0 bump $B3)"
release_sh 0.3.0 --tag >"$ROOT/c2b.log" 2>&1 || { cat "$ROOT/c2b.log" >&2; fail "--tag 0.3.0 failed"; }
[ "$(tag_sha v0.3.0)" = "$B3" ] || fail "v0.3.0 is not on its bump $B3"

# --- Case 3: the changelog section needs a bullet, as release.yml requires.
new_repo nobullet
prepare 0.2.0 nobullet >/dev/null
git push -q origin master
if release_sh 0.2.0 --tag >"$ROOT/c3.log" 2>&1; then
    fail "--tag accepted 0.2.0 whose changelog section has no bullet"
fi
grep -q 'bullet' "$ROOT/c3.log" || { cat "$ROOT/c3.log" >&2; fail "refusal does not name the missing bullet"; }
git rev-parse -q --verify refs/tags/v0.2.0 >/dev/null && fail "a v0.2.0 tag was created despite the refusal"

# --- Case 4: --dry-run tags nothing, pushes nothing, and does not claim a push.
new_repo dry
prepare 0.2.0 >/dev/null
git push -q origin master
release_sh 0.2.0 --tag --dry-run >"$ROOT/c4.log" 2>&1 || { cat "$ROOT/c4.log" >&2; fail "--tag --dry-run failed"; }
git rev-parse -q --verify refs/tags/v0.2.0 >/dev/null && fail "--dry-run created a tag"
[ -z "$(remote_tag_sha v0.2.0)" ] || fail "--dry-run pushed a tag"
grep -q 'release.sh: pushed v0.2.0' "$ROOT/c4.log" && fail "--dry-run claims 'pushed v0.2.0' although nothing was pushed"
grep -q 'dry-run: nothing was tagged or pushed' "$ROOT/c4.log" || fail "--dry-run does not say that nothing was tagged or pushed"

# --- Case 5: the --at retag after a failed run, and its refusals.
new_repo retag
BUMP=$(prepare 0.2.0)
git push -q origin master
release_sh 0.2.0 --tag >/dev/null 2>&1 || fail "first --tag 0.2.0 failed"
git tag -d v0.2.0 >/dev/null
git push -q origin :refs/tags/v0.2.0
FIX=$(later fix)
git push -q origin master
INITIAL=$(git rev-list --max-parents=0 master)
if release_sh 0.2.0 --tag --at "$INITIAL" >"$ROOT/c5a.log" 2>&1; then fail "--tag --at accepted a commit that does not set 0.2.0"; fi
git rev-parse -q --verify refs/tags/v0.2.0 >/dev/null && fail "a v0.2.0 tag was created despite the --at refusal"
release_sh 0.2.0 --tag --at "$FIX" >"$ROOT/c5.log" 2>&1 || { cat "$ROOT/c5.log" >&2; fail "--tag --at on the fix commit failed"; }
[ "$(tag_sha v0.2.0)" = "$FIX" ] || fail "retagged v0.2.0 is not on the fix commit"
[ "$(remote_tag_sha v0.2.0)" = "$FIX" ] || fail "origin retagged v0.2.0 is not on the fix commit"

# --- Case 6: refusals: a bump only on a release branch; an existing tag; an unpushed bump.
new_repo refuse
prepare 0.2.0 >/dev/null
git push -q origin master
git switch -q -c release/v0.3.0
sed -i 's/VERSION 0.2.0)/VERSION 0.3.0)/' CMakeLists.txt
git commit -q -a -m "chore: prepare release v0.3.0"
git switch -q master
if release_sh 0.3.0 --tag >"$ROOT/c6a.log" 2>&1; then fail "--tag accepted 0.3.0, whose bump is only on a release branch"; fi
grep -q 'no commit on master adds' "$ROOT/c6a.log" || { cat "$ROOT/c6a.log" >&2; fail "release-branch refusal does not come from the master search"; }
git rev-parse -q --verify refs/tags/v0.3.0 >/dev/null && fail "a v0.3.0 tag was created despite the refusal"

release_sh 0.2.0 --tag >/dev/null 2>&1 || fail "fixture: tagging 0.2.0 failed"
TAG_BEFORE=$(tag_sha v0.2.0)
if release_sh 0.2.0 --tag >"$ROOT/c6b.log" 2>&1; then fail "--tag accepted 0.2.0 although v0.2.0 already exists"; fi
grep -q 'already exists' "$ROOT/c6b.log" || fail "refusal for an existing tag does not say so"
[ "$(tag_sha v0.2.0)" = "$TAG_BEFORE" ] || fail "existing v0.2.0 was moved by a refused --tag"

prepare 0.4.0 >/dev/null
if release_sh 0.4.0 --tag >"$ROOT/c6c.log" 2>&1; then fail "--tag accepted 0.4.0, whose release commit is not on origin/master"; fi
grep -q 'origin/master' "$ROOT/c6c.log" || fail "refusal for an unpushed release commit does not name origin/master"
git rev-parse -q --verify refs/tags/v0.4.0 >/dev/null && fail "a v0.4.0 tag was created despite the refusal"

# --- Case 7: the help text says what --tag does and when to run it.
release_sh --help >"$ROOT/help.log"
grep -q -- '--tag' "$ROOT/help.log" || fail "--help does not mention --tag"
grep -q 'merges' "$ROOT/help.log" || fail "--help does not say --tag runs after the PR merges"
grep -q 'release commit' "$ROOT/help.log" || fail "--help does not say --tag tags the release commit"

echo "release tag tests passed"
