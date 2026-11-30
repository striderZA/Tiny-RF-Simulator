#!/usr/bin/env bash
# Offline tests for `scripts/release.sh X.Y.Z --tag`. Builds a fixture repository
# with a bare origin in a temporary folder, so no network is used. Covers the
# rule that the tag lands on the commit that carries the version bump, never on
# a later master HEAD; the --at retag path; and refusals for a version whose
# bump is not on origin/master.
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ROOT=$(mktemp -d "${TMPDIR:-/tmp}/rf-sim-release-tag-test.XXXXXX")
cleanup() { rm -rf "$ROOT"; }
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

WORK="$ROOT/work"
ORIGIN="$ROOT/origin.git"
git init -q --bare -b master "$ORIGIN"
git init -q -b master "$WORK"
cd "$WORK"
git config user.name "release-test"
git config user.email "release-test@example.invalid"
git remote add origin "$ORIGIN"
mkdir scripts
cp "$SCRIPT_DIR/release.sh" "$SCRIPT_DIR/release-notes.sh" scripts/

cat > CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.20)
project (RfSimulator VERSION 0.1.0)
EOF
cat > CHANGELOG.md <<'EOF'
## [Unreleased]

## [0.1.0] - 2026-01-01

### Added

- Initial release.
EOF
git add -A
git commit -q -m "chore: initial"
INITIAL_SHA=$(git rev-parse HEAD)
git push -q origin master

# The version bump and its changelog section land together, as the prepare PR does.
sed -i 's/VERSION 0.1.0)/VERSION 0.2.0)/' CMakeLists.txt
cat > CHANGELOG.md <<'EOF'
## [Unreleased]

## [0.2.0] - 2026-02-01

### Added

- Release two.

## [0.1.0] - 2026-01-01

### Added

- Initial release.
EOF
git commit -q -a -m "chore: prepare release v0.2.0"
BUMP_SHA=$(git rev-parse HEAD)

# Later work lands on master after the bump, as Unreleased changes do.
echo later > later.txt
git add later.txt
git commit -q -m "feat: later unreleased work"
HEAD_SHA=$(git rev-parse HEAD)
[ "$BUMP_SHA" != "$HEAD_SHA" ] || fail "fixture: HEAD must be past the bump"
git push -q origin master

# 1. The tag lands on the bump commit, not on master HEAD.
"$BASH" scripts/release.sh 0.2.0 --tag >"$ROOT/tag.log" 2>&1 \
    || { cat "$ROOT/tag.log" >&2; fail "--tag on master after the bump failed"; }
[ "$(git rev-parse 'v0.2.0^{commit}')" = "$BUMP_SHA" ] \
    || fail "v0.2.0 points at $(git rev-parse 'v0.2.0^{commit}'), expected bump commit $BUMP_SHA (not HEAD $HEAD_SHA)"
[ "$(git cat-file -t v0.2.0)" = "tag" ] || fail "v0.2.0 is not an annotated tag"

# 2. The tag is pushed to origin, on the same commit.
REMOTE_SHA=$(git ls-remote --tags origin 'refs/tags/v0.2.0^{}' | cut -f1)
[ "$REMOTE_SHA" = "$BUMP_SHA" ] || fail "origin v0.2.0 is '$REMOTE_SHA', expected $BUMP_SHA"

# 3. Retag after a failed run: remove the tag, then --at moves it to the fix commit.
#    A commit that does not set the version is refused.
git tag -d v0.2.0 >/dev/null
git push -q origin :refs/tags/v0.2.0
echo fix > fix.txt
git add fix.txt
git commit -q -m "fix: release blocker"
FIX_SHA=$(git rev-parse HEAD)
git push -q origin master
if "$BASH" scripts/release.sh 0.2.0 --tag --at "$INITIAL_SHA" >"$ROOT/at-refuse.log" 2>&1; then
    fail "--tag --at accepted a commit that does not set 0.2.0"
fi
git rev-parse -q --verify refs/tags/v0.2.0 >/dev/null && fail "a v0.2.0 tag was created despite the --at refusal"
"$BASH" scripts/release.sh 0.2.0 --tag --at "$FIX_SHA" >"$ROOT/retag.log" 2>&1 \
    || { cat "$ROOT/retag.log" >&2; fail "--tag --at on the fix commit failed"; }
[ "$(git rev-parse 'v0.2.0^{commit}')" = "$FIX_SHA" ] || fail "retagged v0.2.0 is not on the fix commit $FIX_SHA"
REMOTE_SHA=$(git ls-remote --tags origin 'refs/tags/v0.2.0^{}' | cut -f1)
[ "$REMOTE_SHA" = "$FIX_SHA" ] || fail "origin retagged v0.2.0 is '$REMOTE_SHA', expected $FIX_SHA"

# 4. A version whose bump is only on a release branch is refused, and no tag is made.
git switch -q -c release/v0.3.0
sed -i 's/VERSION 0.2.0)/VERSION 0.3.0)/' CMakeLists.txt
git commit -q -a -m "chore: prepare release v0.3.0"
git switch -q master
if "$BASH" scripts/release.sh 0.3.0 --tag >"$ROOT/refuse.log" 2>&1; then
    fail "--tag accepted 0.3.0, whose bump is only on a release branch"
fi
git rev-parse -q --verify refs/tags/v0.3.0 >/dev/null && fail "a v0.3.0 tag was created despite the refusal"
grep -q 'no commit on master sets' "$ROOT/refuse.log" || fail "refusal for an unmerged release does not come from the master commit search"

# 4b. A version whose tag already exists is refused, and the tag is left where it was.
TAG_BEFORE=$(git rev-parse 'v0.2.0^{commit}')
if "$BASH" scripts/release.sh 0.2.0 --tag >"$ROOT/exists.log" 2>&1; then
    fail "--tag accepted 0.2.0 although v0.2.0 already exists"
fi
grep -q 'already exists' "$ROOT/exists.log" || fail "refusal for an existing tag does not say so"
[ "$(git rev-parse 'v0.2.0^{commit}')" = "$TAG_BEFORE" ] || fail "existing v0.2.0 was moved by a refused --tag"

# 5. A bump committed on local master but never pushed is refused: the tag would
#    name a commit that origin does not have.
printf '\n## [0.4.0] - 2026-04-01\n\n- Unpushed bump.\n' >> CHANGELOG.md
sed -i 's/VERSION 0.2.0)/VERSION 0.4.0)/' CMakeLists.txt
git commit -q -a -m "chore: prepare release v0.4.0"
if "$BASH" scripts/release.sh 0.4.0 --tag >"$ROOT/unpushed.log" 2>&1; then
    fail "--tag accepted 0.4.0, whose release commit is not on origin/master"
fi
grep -q 'origin/master' "$ROOT/unpushed.log" || fail "refusal for an unpushed release commit does not name origin/master"
git rev-parse -q --verify refs/tags/v0.4.0 >/dev/null && fail "a v0.4.0 tag was created despite the refusal"

# 6. The help text says what --tag does and when to run it.
"$BASH" scripts/release.sh --help >"$ROOT/help.log"
grep -q -- '--tag' "$ROOT/help.log" || fail "--help does not mention --tag"
grep -q 'merges' "$ROOT/help.log" || fail "--help does not say --tag runs after the PR merges"
grep -q 'release commit' "$ROOT/help.log" || fail "--help does not say --tag tags the release commit"

echo "release tag tests passed"
