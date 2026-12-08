#!/usr/bin/env bash
# Two steps. Prepare (no flag) bumps the version and changelog through a pull
# request. Publish (--tag) runs after that PR merges: it tags the release commit
# and pushes the tag. CONTRIBUTING.md ("Release Process") describes both.
#
# Prepare order: read-only checks; configure build/ if it is missing; bump the
# version token in CMakeLists.txt; run the gates on the bumped tree; create the
# release branch; commit. A failure before the commit restores the state from
# before the bump (see on_exit).
set -euo pipefail

# Sibling scripts run with the interpreter that runs this one. The next-step
# commands name the command to type: on Windows that is `sh`, because a bare
# `bash` can resolve to WSL's launcher, which cannot run this script.
SHELL_BIN="${BASH:-bash}"
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) RUNNER="sh" ;;
  *) RUNNER="bash" ;;
esac

usage() {
  cat <<'EOF'
Release in two steps: prepare, then publish.

Step 1, prepare: write the CHANGELOG.md section, then run this with no flag. It
bumps CMakeLists.txt, runs the gates, and commits the version bump and changelog
section. Land that commit through a pull request. Nothing else belongs to prepare.
Step 2, publish: after the pull request merges, run --tag. It tags the release
commit (the version-bump commit, not master HEAD) and pushes the tag, which starts
the Release workflow. The release is not done until its GitHub draft is verified
and published (CONTRIBUTING.md, Release Process, step 2). An agent may run --tag
and publish the release here; that is part of the job, not an unwanted push.

Usage:
  bash scripts/release.sh <X.Y.Z>              Prepare: bump, gate, branch, commit (step 1)
  bash scripts/release.sh <X.Y.Z> --on-master  Prepare directly on master (step 1, no PR)
  bash scripts/release.sh <X.Y.Z> --tag        Publish: tag the release commit, push it (step 2)

--tag runs only after the release PR has merged and master holds the version bump.
Pull master first (git switch master && git pull --ff-only). It finds the commit on
master that adds the version line to CMakeLists.txt and checks that its CHANGELOG.md
section has a bullet (the check release.yml runs). It creates an annotated vX.Y.Z
tag on that commit and pushes it. Commits on master after the release commit are not
released. Merge the release PR first; the commit must be on master.
Afterwards, watch the Release workflow and verify the draft with gh release view
vX.Y.Z (both in CONTRIBUTING.md, Release Process).

--at <commit> tags that commit instead of the release commit. It must be on master. Use it only to retag a fix after a failed run (CONTRIBUTING.md, Failed release tag).

On Windows, run the script with sh instead of bash: sh scripts/release.sh <X.Y.Z>
(WSL's bash on PATH cannot run it).

Options:
  --on-master    Commit the version bump on master instead of a release branch.
  --tag          Publish (step 2): tag the version-bump commit and push the tag.
  --at <commit>  With --tag: tag <commit> instead, to retag after a failed run.
  --skip-gates   Skip the format/build/test gates during prepare.
  --dry-run      Print planned actions without changing or committing anything.
  -h, --help     Show this help.

The CHANGELOG.md section for <X.Y.Z> must already exist with at least one
bullet; prepare prints the exact template if it does not.
EOF
}

die() { echo "release.sh: ERROR: $*" >&2; exit 1; }
note() { printf 'release.sh: %s\n' "$*"; }
run() {
  if [ "$DRY_RUN" -eq 1 ]; then
    printf 'release.sh: [dry-run] %s\n' "$*"
  else
    "$@"
  fi
}

VERSION=""
MODE="prepare"
ON_MASTER=0
SKIP_GATES=0
DRY_RUN=0
AT=""
AT_SET=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --on-master) ON_MASTER=1 ;;
    --tag) MODE="tag" ;;
    --at)
      [ "$#" -ge 2 ] || die "--at needs a commit (--at <commit>)"
      AT="$2"; AT_SET=1; shift ;;
    --at=*) AT="${1#--at=}"; AT_SET=1 ;;
    --skip-gates) SKIP_GATES=1 ;;
    --dry-run) DRY_RUN=1 ;;
    -h|--help) usage; exit 0 ;;
    -*) die "unknown option: $1 (try --help)" ;;
    *)
      [ -z "$VERSION" ] || die "unexpected extra argument: $1"
      VERSION="$1"
      ;;
  esac
  shift
done
if [ "$AT_SET" -eq 1 ]; then
  [ "$MODE" = "tag" ] || die "--at applies only with --tag"
  [ -n "$AT" ] || die "--at needs a commit (--at <commit>)"
fi

[ -n "$VERSION" ] || { usage >&2; exit 2; }
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "version must be semantic X.Y.Z (got '$VERSION')"

cd "$(git rev-parse --show-toplevel)"

TAG="v$VERSION"
# Anchored to the project line, so no other VERSION text can be read as the version.
CURRENT=$(sed -n 's/^project (RfSimulator VERSION \([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\).*/\1/p' CMakeLists.txt | head -n1)
[ -n "$CURRENT" ] || die "could not read the current version from the project line in CMakeLists.txt"

# Prepare changes the repository only after its checks pass: first the version
# bump, then the release branch and the commit. If the script stops before the
# commit (a failed gate, a failed commit, or an interrupt), on_exit restores
# CMakeLists.txt and removes the release branch if this run created it.
# CHANGELOG.md is never reset or restored: it holds the user's release notes.
MUTATED=0
CREATED_BRANCH=0
PRE_COMMIT_HEAD=""
on_exit() {
  local rc=$?
  if [ "$rc" -eq 0 ] || [ "$MUTATED" -eq 0 ]; then
    return 0
  fi
  # A prepare commit that already landed (HEAD moved) is kept: rolling back
  # would delete its branch and orphan the commit.
  CUR_HEAD=$(git rev-parse HEAD 2>/dev/null || true)
  if [ -n "$PRE_COMMIT_HEAD" ] && [ "$CUR_HEAD" != "$PRE_COMMIT_HEAD" ]; then
    echo "release.sh: stopped after the prepare commit $(git rev-parse --short HEAD) landed; nothing was rolled back" >&2
    return 0
  fi
  echo "release.sh: prepare stopped before the commit; restoring the pre-prepare state" >&2
  git checkout -q -- CMakeLists.txt >/dev/null 2>&1 || true
  if [ "$CREATED_BRANCH" -eq 1 ]; then
    git switch -q master >/dev/null 2>&1 || true
    git branch -q -D "release/$TAG" >/dev/null 2>&1 || true
  fi
  if git diff --quiet -- CMakeLists.txt && [ -z "$(git branch --list "release/$TAG")" ]; then
    echo "release.sh: restored: on $(git rev-parse --abbrev-ref HEAD) at $(git rev-parse --short HEAD), CMakeLists.txt unchanged, nothing committed" >&2
  else
    echo "release.sh: ERROR: restore incomplete; run: git restore CMakeLists.txt && git switch master && git branch -D release/$TAG" >&2
  fi
}
trap on_exit EXIT

# --- tag mode (step 2, publish): run after the release PR is merged --------
if [ "$MODE" = "tag" ]; then
  [ -z "$(git status --porcelain)" ] || die "working tree is not clean; commit or stash first"
  TAG_BRANCH=$(git rev-parse --abbrev-ref HEAD)
  [ "$TAG_BRANCH" = "master" ] || die "tags are cut on master only (currently on '$TAG_BRANCH'); after the release PR merges, run: git switch master && git pull --ff-only"
  if git rev-parse -q --verify "refs/tags/$TAG" >/dev/null; then
    die "tag $TAG already exists; read 'Failed release tag' in CONTRIBUTING.md before deleting it"
  fi
  # The release commit is the commit on master that adds this version line: the
  # prepare commit, or its squash or rebase copy. Commits after it are not
  # released. -S also matches a later bump of another version (that bump removes
  # this line), so each candidate must add the line itself.
  LINE="project (RfSimulator VERSION $VERSION)"
  if [ "$AT_SET" -eq 1 ]; then
    RELEASE_SHA=$(git rev-parse -q --verify "$AT^{commit}") || die "--at '$AT' is not a commit"
  else
    RELEASE_SHA=""
    for cand in $(git log --format=%H -S "$LINE" -- CMakeLists.txt); do
      CAND_CMAKE=$(git show "$cand:CMakeLists.txt" 2>/dev/null || true)
      PARENT_CMAKE=$(git show "$cand^:CMakeLists.txt" 2>/dev/null || true)
      if [[ "$CAND_CMAKE" == *"$LINE"* ]] && [[ "$PARENT_CMAKE" != *"$LINE"* ]]; then
        RELEASE_SHA=$cand
        break
      fi
    done
    [ -n "$RELEASE_SHA" ] || die "no commit on master adds '$LINE' to CMakeLists.txt; merge the release PR, then git pull --ff-only on master and re-run"
  fi
  git merge-base --is-ancestor "$RELEASE_SHA" HEAD \
    || die "commit $(git rev-parse --short "$RELEASE_SHA") is not on master; check out master and re-run"
  RELEASE_CMAKE=$(git show "$RELEASE_SHA:CMakeLists.txt" 2>/dev/null || true)
  [[ "$RELEASE_CMAKE" == *"$LINE"* ]] \
    || die "commit $(git rev-parse --short "$RELEASE_SHA") does not set $VERSION in CMakeLists.txt; check the history before tagging"
  RELEASE_NOTES=$(git show "$RELEASE_SHA:CHANGELOG.md" 2>/dev/null || true)
  [[ "$RELEASE_NOTES" == *"## [$VERSION] - "* ]] \
    || die "commit $(git rev-parse --short "$RELEASE_SHA") has no CHANGELOG.md section for [$VERSION]"
  # release.yml reads this section from the tag's tree and rejects one without a
  # bullet. Run the same check on the release commit's copy before tagging.
  NOTES_FILE=$(mktemp)
  printf '%s\n' "$RELEASE_NOTES" > "$NOTES_FILE"
  if ! NOTES_ERR=$("$SHELL_BIN" scripts/release-notes.sh "$VERSION" "$NOTES_FILE" 2>&1 >/dev/null); then
    rm -f "$NOTES_FILE"
    die "commit $(git rev-parse --short "$RELEASE_SHA") has no usable changelog section for [$VERSION] (release-notes.sh: $NOTES_ERR); release.yml would reject the tag"
  fi
  rm -f "$NOTES_FILE"
  if git rev-parse -q --verify refs/remotes/origin/master >/dev/null \
     && ! git merge-base --is-ancestor "$RELEASE_SHA" refs/remotes/origin/master; then
    die "the release commit $(git rev-parse --short "$RELEASE_SHA") is not on origin/master; push master, or if the PR merged on GitHub run: git fetch origin && git pull --ff-only"
  fi
  AHEAD=$(git rev-list --count "$RELEASE_SHA..HEAD")
  note "tagging $(git rev-parse --short "$RELEASE_SHA"), the commit that sets $VERSION; $AHEAD later master commit(s) are not part of $TAG"
  run git tag -a "$TAG" -m "Release $VERSION" "$RELEASE_SHA"
  run git push origin "$TAG"
  if [ "$DRY_RUN" -eq 1 ]; then
    note "dry-run: nothing was tagged or pushed"
  else
    note "pushed $TAG. Publish is not done yet: the Release workflow now builds the archives and creates a DRAFT release."
    note "next: gh run list --workflow=release.yml --branch $TAG --limit 1, then gh run watch <run-id> --exit-status"
    note "then: gh release view $TAG --json tagName,isDraft,assets, and publish the draft (CONTRIBUTING.md, Release Process, step 2)"
  fi
  exit 0
fi

# --- prepare mode ----------------------------------------------------------

# CMakeLists.txt already has the requested version: report which state the
# repository is in and the next step, then stop.
explain_existing() {
  local branch sha discard
  branch=$(git rev-parse --abbrev-ref HEAD)
  sha=$(git rev-parse --short HEAD)
  if ! git diff --quiet -- CMakeLists.txt; then
    discard="git restore CMakeLists.txt"
    if [ "$branch" != "master" ]; then
      discard="$discard && git switch master && git branch -D release/$TAG"
    fi
    die "an earlier prepare stopped after the version bump: CMakeLists.txt is at $VERSION with an uncommitted edit on '$branch'. Nothing was committed. To discard it: $discard. Then re-run."
  fi
  case "$branch" in
    master)
      die "$VERSION is already committed on master ($sha); nothing to prepare. Next (step 2, publish): push master if it is not pushed, then: $RUNNER scripts/release.sh $VERSION --tag" ;;
    "release/$TAG")
      die "$VERSION is already committed on $branch ($sha); nothing to prepare. Next (step 1): git push -u origin $branch && gh pr create --fill; merge the PR; then publish (step 2) on master: $RUNNER scripts/release.sh $VERSION --tag" ;;
    *)
      die "CMakeLists.txt is already at $VERSION on '$branch' ($sha); prepare runs from master. Next: git switch master, then re-run." ;;
  esac
}

if [ "$VERSION" = "$CURRENT" ]; then
  explain_existing
fi
if [ "$(printf '%s\n%s\n' "$CURRENT" "$VERSION" | sort -V | tail -n1)" != "$VERSION" ]; then
  die "requested $VERSION is not greater than current $CURRENT"
fi
if git rev-parse -q --verify "refs/tags/$TAG" >/dev/null; then
  die "tag $TAG already exists"
fi

# Only an uncommitted CHANGELOG.md edit is tolerated; everything else must be clean.
DIRTY=$(git status --porcelain)
if [ -n "$DIRTY" ]; then
  UNEXPECTED=$(printf '%s\n' "$DIRTY" | grep -vE '^.{2} CHANGELOG\.md$' || true)
  if [ -n "$UNEXPECTED" ]; then
    printf '%s\n' "$UNEXPECTED" >&2
    die "working tree has changes other than CHANGELOG.md (listed above); commit, stash, or remove them first"
  fi
fi

BRANCH=$(git rev-parse --abbrev-ref HEAD)
[ "$BRANCH" = "master" ] || die "prepare from master (currently on '$BRANCH')"

if [ "$ON_MASTER" -eq 0 ] && git rev-parse -q --verify "refs/heads/release/$TAG" >/dev/null; then
  BRANCH_SHA=$(git rev-parse --short "refs/heads/release/$TAG")
  BRANCH_CMAKE=$(git show "refs/heads/release/$TAG:CMakeLists.txt" 2>/dev/null || true)
  if [[ "$BRANCH_CMAKE" == *"project (RfSimulator VERSION $VERSION)"* ]]; then
    die "branch release/$TAG already holds the prepared release ($BRANCH_SHA); nothing to prepare. Next (step 1): git switch release/$TAG, push it, open the PR, merge it; then publish (step 2) on master: $RUNNER scripts/release.sh $VERSION --tag"
  fi
  die "branch release/$TAG already exists at $BRANCH_SHA and does not hold the $VERSION bump. If it is a leftover, delete it with: git branch -D release/$TAG; then re-run."
fi

# The changelog section must exist before anything is modified.
if ! "$SHELL_BIN" scripts/release-notes.sh "$VERSION" >/dev/null 2>&1; then
  cat >&2 <<EOF
release.sh: CHANGELOG.md has no usable section for [$VERSION].

Add this to CHANGELOG.md (above the newest existing section), fill in at least
one bullet, then re-run:

## [$VERSION] - $(date -u +%F)

### Added

- ...

### Changed

### Fixed

### Testing
EOF
  exit 1
fi

HEADING=$(grep -m1 -F "## [$VERSION]" CHANGELOG.md || true)
case "$HEADING" in
  "## [$VERSION] - "*) ;;
  *) die "CHANGELOG.md heading must read '## [$VERSION] - YYYY-MM-DD' (found: '$HEADING')" ;;
esac
TODAY=$(date -u +%F)
CHANGELOG_DATE="${HEADING##*] - }"
[ "$CHANGELOG_DATE" = "$TODAY" ] || note "warning: changelog date is $CHANGELOG_DATE but today is $TODAY"

# Configure build/ before anything is modified, so a fresh worktree fails here
# rather than after the bump. CC/CXX choose the compiler (e.g. clang/clang++
# in an MSYS2 CLANG64 shell); the defaults are the MinGW-w64 GCC pair.
CONFIGURE_CMD=(cmake -B build -G Ninja -DCMAKE_CXX_COMPILER="${CXX:-g++}"
  -DCMAKE_C_COMPILER="${CC:-gcc}")
if [ "$SKIP_GATES" -eq 0 ] && [ ! -f build/CMakeCache.txt ]; then
  note "build/ is not configured in this worktree; configuring it (about 90 s the first time)"
  if [ "$DRY_RUN" -eq 1 ]; then
    printf 'release.sh: [dry-run] %s\n' "${CONFIGURE_CMD[*]}"
  elif ! "${CONFIGURE_CMD[@]}"; then
    die "configuring build/ failed; nothing was changed. Fix the CMake error, or run '${CONFIGURE_CMD[*]}' by hand, then re-run."
  fi
fi

# --- mutation: from here on, a failure before the commit is rolled back -----
if [ "$DRY_RUN" -eq 0 ]; then MUTATED=1; fi
note "bumping CMakeLists.txt: $CURRENT -> $VERSION (only the version token changes)"
# GNU sed on Windows (Git for Windows, MSYS, Cygwin) rewrites CRLF as LF unless
# --binary is set, which would change every line of CMakeLists.txt.
SED_INPLACE=(-i)
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) SED_INPLACE=(-i -b) ;; esac
if [ "$DRY_RUN" -eq 0 ]; then
  CR_BEFORE=$(tr -cd '\r' < CMakeLists.txt | wc -c | tr -d ' ')
  sed "${SED_INPLACE[@]}" -E "s/^(project \(RfSimulator VERSION )[0-9]+\.[0-9]+\.[0-9]+/\1$VERSION/" CMakeLists.txt
  grep -qE "^project \(RfSimulator VERSION $VERSION\)" CMakeLists.txt \
    || die "failed to bump the version in CMakeLists.txt"
  [ "$(tr -cd '\r' < CMakeLists.txt | wc -c | tr -d ' ')" = "$CR_BEFORE" ] \
    || die "the version bump changed CMakeLists.txt line endings"
  ADDED=""
  REMOVED=""
  NUMSTAT=$(git diff --numstat -- CMakeLists.txt)
  read -r ADDED REMOVED _ <<<"$NUMSTAT" || true
  [ "$ADDED $REMOVED" = "1 1" ] \
    || die "expected exactly one replaced line in CMakeLists.txt (git numstat: ${NUMSTAT:-none})"
else
  note "[dry-run] replace the version token on the project line of CMakeLists.txt"
fi

# Run one gate. A failure exits, and on_exit restores the bump.
gate() {
  local label="$1"
  shift
  note "gate: $label"
  if [ "$DRY_RUN" -eq 1 ]; then
    printf 'release.sh: [dry-run] %s\n' "$*"
  elif ! "$@"; then
    die "the $label gate failed; fix it and re-run"
  fi
}

if [ "$SKIP_GATES" -eq 0 ]; then
  PRE_GATE_DIFF=$(git diff --name-only)
  note "running local gates on the bumped tree (format check, build, tests)"
  gate "format check" "$SHELL_BIN" scripts/format.sh --check --all
  gate "build" cmake --build build
  gate "tests" ctest --test-dir build --output-on-failure
  if [ "$DRY_RUN" -eq 0 ] && [ "$(git diff --name-only)" != "$PRE_GATE_DIFF" ]; then
    die "the gates changed tracked files; review them with git status"
  fi
else
  note "skipping local gates (--skip-gates)"
fi

if [ "$ON_MASTER" -eq 0 ]; then
  note "creating branch release/$TAG from master"
  run git switch -c "release/$TAG"
  if [ "$DRY_RUN" -eq 0 ]; then CREATED_BRANCH=1; fi
fi

note "committing release preparation"
if [ "$DRY_RUN" -eq 0 ]; then PRE_COMMIT_HEAD=$(git rev-parse HEAD); fi
run git commit -m "chore: prepare release $TAG" -- CMakeLists.txt CHANGELOG.md

echo
if [ "$DRY_RUN" -eq 0 ]; then
  note "prepared $TAG on $(git rev-parse --abbrev-ref HEAD) at $(git rev-parse --short HEAD)"
fi
note "next steps:"
if [ "$ON_MASTER" -eq 1 ]; then
  note "  1. push master:  git push origin master"
  note "  2. publish (step 2) once master is pushed: $RUNNER scripts/release.sh $VERSION --tag"
  note "  3. watch the Release workflow, verify the GitHub release, then publish the draft (CONTRIBUTING.md, Release Process, step 2)"
else
  note "  1. push and open a PR:  git push -u origin release/$TAG && gh pr create --fill"
  note "  2. merge the PR; prepare is not done until the release is published"
  note "  3. publish (step 2), on master after the merge: git switch master && git pull --ff-only && $RUNNER scripts/release.sh $VERSION --tag"
  note "  4. watch the Release workflow, verify the GitHub release, then publish the draft (CONTRIBUTING.md, Release Process, step 2)"
fi
