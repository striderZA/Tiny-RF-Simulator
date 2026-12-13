#!/bin/sh
# Offline tests for scripts/install/install.sh. Builds a fixture archive and
# serves it with a fake fetcher through PATH, so no network is used.
#
# install.sh hardcodes the GitHub URLs, so the test overrides curl on PATH with
# a stub that serves files from a fixture folder keyed by URL. The stub script
# receives the same arguments update.sh's fetch would pass curl.
set -eu

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
INSTALL="$SCRIPT_DIR/install.sh"
ROOT=$(mktemp -d "${TMPDIR:-/tmp}/rf-sim-install-test.XXXXXX") ||
    { echo "could not create a temporary folder" >&2; exit 1; }
cleanup() {
    rm -rf "$ROOT"
}
trap cleanup EXIT HUP INT TERM

fail() {
    echo "FAIL: $*" >&2
    for log in "$ROOT"/*.log; do
        [ -e "$log" ] || continue
        echo "--- $log ---" >&2
        cat "$log" >&2
    done
    exit 1
}

SYSTEM=$(uname -s 2>/dev/null || echo unknown)
case "$SYSTEM" in
MINGW* | MSYS* | CYGWIN* | Windows_NT | Windows*) PLATFORM=windows ;;
*) PLATFORM=linux ;;
esac
if [ "$PLATFORM" != linux ]; then
    echo "skip - install.sh is Linux-only; these tests run on Linux"
    exit 0
fi

# ---------------------------------------------------------------- fixtures
FIXTURE="$ROOT/fixture"
ASSET="rf-simulator-linux-x86_64.tar.gz"
ARCHIVE="$FIXTURE/$ASSET"
SUMS="$FIXTURE/SHA256SUMS"

rm -rf "$FIXTURE"
mkdir -p "$FIXTURE/src/component_data/library"
printf '#!/bin/sh\necho new-app\n' >"$FIXTURE/src/rf-simulator-linux"
chmod +x "$FIXTURE/src/rf-simulator-linux"
printf '#!/bin/sh\necho new mcp\n' >"$FIXTURE/src/rf-sim-mcp"
chmod +x "$FIXTURE/src/rf-sim-mcp"
printf '{"part": "fixture"}\n' >"$FIXTURE/src/component_data/library/part.json"
mkdir -p "$FIXTURE/src/.agents/skills/using-rf-sim-mcp"
printf -- '---\nname: using-rf-sim-mcp\n---\nnew skill\n' >"$FIXTURE/src/.agents/skills/using-rf-sim-mcp/SKILL.md"
printf 'new reference\n' >"$FIXTURE/src/.agents/skills/using-rf-sim-mcp/reference.md"
mkdir -p "$FIXTURE/src/share/applications"
cp "$SCRIPT_DIR/../../assets/icons/tiny-rf-simulator.desktop" "$FIXTURE/src/share/applications/"
for size in 16 32 48 256; do
    mkdir -p "$FIXTURE/src/share/icons/hicolor/${size}x${size}/apps"
    cp "$SCRIPT_DIR/../../assets/icons/spectrum-bars-$size.png" "$FIXTURE/src/share/icons/hicolor/${size}x${size}/apps/tiny-rf-simulator.png"
done

# Rebuild the fixture archive and its SHA256SUMS entry (the test rewrites the
# archive for the no-skills-tree case and restores it afterwards).
write_sums() {
    if command -v sha256sum >/dev/null 2>&1; then
        HASH=$(sha256sum "$ARCHIVE" | awk '{ print $1 }')
    else
        HASH=$(shasum -a 256 "$ARCHIVE" | awk '{ print $1 }')
    fi
    printf '%s  %s\n' "$HASH" "$ASSET" >"$SUMS"
    printf '%s  %s\n' "$HASH" "rf-simulator-windows-x86_64.zip" >>"$SUMS"
}
make_fixture_archive() {
    tar -czf "$ARCHIVE" -C "$FIXTURE/src" rf-simulator-linux rf-sim-mcp component_data .agents/skills share
    write_sums
}
make_fixture_archive

# --------------------------------------------------------------- curl stub
# Serves fixture files for the URLs install.sh fetches. Refuses anything else.
FAKEBIN="$ROOT/fake-bin"
mkdir -p "$FAKEBIN" "$FAKEBIN/home"
STUB="$FAKEBIN/curl"
cat >"$STUB" <<EOF
#!/bin/sh
url=""
out=""
prev=""
for arg in "\$@"; do
    case "\$prev" in
    -o) out="\$arg"; prev=""; continue ;;
    esac
    case "\$arg" in
    -o) prev="\$arg" ;;
    -fsSL|--max-time|--connect-timeout) prev="\$arg" ;;
    -*) prev="\$arg" ;;
    *) url="\$arg" ;;
    esac
done
case "\$url" in
    *"/releases/latest/download/$ASSET") src="$ARCHIVE" ;;
    *"/releases/latest/download/SHA256SUMS") src="$SUMS" ;;
    *"/releases/download/v1.2.3/$ASSET") src="$ARCHIVE" ;;
    *"/releases/download/v1.2.3/SHA256SUMS") src="$SUMS" ;;
    *) echo "stub curl: refused \$url" >&2; exit 22 ;;
esac
cp "\$src" "\$out"
EOF
chmod +x "$STUB"

# install.sh uses $HOME/.local as its default prefix; point HOME at the test
# root so the test does not touch the real one. tar, awk and friends come from
# the real PATH after the stub dir.
run_install() {
    # $1 = log name under $ROOT (default out.log); the rest go to install.sh.
    log=${1:-out.log}
    if [ "${1#*.log}" != "$1" ]; then
        shift
    fi
    HOME="$FAKEBIN/home" PATH="$FAKEBIN:$PATH" sh "$INSTALL" "$@" >"$ROOT/$log" 2>&1
}

seed_install() {
    install=$1
    rm -rf "$install"
    mkdir -p "$install/.local/share/rf-simulator" "$install/.local/bin"
    SHARE="$install/.local/share/rf-simulator"
    printf '#!/bin/sh\necho old-app\n' >"$SHARE/rf-simulator-linux"
    chmod +x "$SHARE/rf-simulator-linux"
    mkdir -p "$SHARE/component_data/library"
    printf '{"part": "old"}\n' >"$SHARE/component_data/library/part.json"
    mkdir -p "$SHARE/layouts"
    printf 'old layout\n' >"$SHARE/layouts/main.ini"
    printf 'keep me\n' >"$SHARE/extension_trust.json"
    mkdir -p "$install/.local/bin"
    ln -s "$SHARE/rf-simulator-linux" "$install/.local/bin/rf-simulator"
    ln -s "$SHARE/rf-sim-mcp" "$install/.local/bin/rf-sim-mcp"
}

# -------------------------------------------------- happy path, fresh install
HOME="$FAKEBIN/home" run_install fresh.log ||
    fail "fresh install failed: $(cat "$ROOT/fresh.log")"
[ -x "$FAKEBIN/home/.local/share/rf-simulator/rf-simulator-linux" ] ||
    fail "the app was not installed"
grep -q 'new-app' "$FAKEBIN/home/.local/share/rf-simulator/rf-simulator-linux" ||
    fail "the installed app is not the fixture app"
[ -x "$FAKEBIN/home/.local/bin/rf-simulator" ] || fail "no rf-simulator symlink"
[ -x "$FAKEBIN/home/.local/bin/rf-sim-mcp" ] || fail "no rf-sim-mcp symlink"
[ "$(readlink "$FAKEBIN/home/.local/bin/rf-simulator")" = "$FAKEBIN/home/.local/share/rf-simulator/rf-simulator-linux" ] ||
    fail "the symlink does not point at the installed app"
DESKTOP="$FAKEBIN/home/.local/share/applications/tiny-rf-simulator.desktop"
grep -Fx "Exec=\"$FAKEBIN/home/.local/share/rf-simulator/rf-simulator-linux\"" "$DESKTOP" || fail "desktop entry does not launch the installed app"
for size in 16 32 48 256; do
    cmp "$FIXTURE/src/share/icons/hicolor/${size}x${size}/apps/tiny-rf-simulator.png" "$FAKEBIN/home/.local/share/icons/hicolor/${size}x${size}/apps/tiny-rf-simulator.png" || fail "missing or changed $size px icon"
done
echo "ok - fresh install lands in ~/.local/share and links ~/.local/bin"

# --------------------------------------------- upgrade keeps user files
INSTALL_DIR="$ROOT/install-upgrade"
seed_install "$INSTALL_DIR"
mkdir -p "$INSTALL_DIR/.local"
run_install fresh.log --prefix "$INSTALL_DIR/.local" || fail "upgrade run failed: $(cat "$ROOT/fresh.log")"
SHARE="$INSTALL_DIR/.local/share/rf-simulator"
grep -q 'new-app' "$SHARE/rf-simulator-linux" || fail "the app was not replaced"
grep -q 'fixture' "$SHARE/component_data/library/part.json" ||
    fail "component_data was not replaced"
grep -q 'old layout' "$SHARE/layouts/main.ini" || fail "layouts/ was not kept on upgrade"
grep -q 'keep me' "$SHARE/extension_trust.json" || fail "extension_trust.json was not kept"
[ "$(readlink "$INSTALL_DIR/.local/bin/rf-simulator")" = "$SHARE/rf-simulator-linux" ] ||
    fail "the symlink was not retargeted"
echo "ok - upgrade replaces the app and keeps layouts and trust records"

# Desktop launches the installed executable even when the prefix has spaces.
SPACE_PREFIX="$ROOT/prefix with spaces"
run_install spaces.log --prefix "$SPACE_PREFIX" || fail "space-prefix install failed: $(cat "$ROOT/spaces.log")"
grep -Fx "Exec=\"$SPACE_PREFIX/share/rf-simulator/rf-simulator-linux\"" "$SPACE_PREFIX/share/applications/tiny-rf-simulator.desktop" || fail "desktop entry mishandles a prefix with spaces"
cmp "$FIXTURE/src/share/icons/hicolor/16x16/apps/tiny-rf-simulator.png" "$SPACE_PREFIX/share/icons/hicolor/16x16/apps/tiny-rf-simulator.png" || fail "custom prefix is missing the 16 px icon"

# --------------------------------------------------------- --dry-run
INSTALL_DRY="$ROOT/install-dry"
seed_install "$INSTALL_DRY"
run_install dry.log --dry-run --prefix "$INSTALL_DRY/.local" || fail "dry run failed: $(cat "$ROOT/dry.log")"
grep -q 'Dry run:' "$ROOT/dry.log" || fail "dry run did not report its plan"
grep -q 'old-app' "$INSTALL_DRY/.local/share/rf-simulator/rf-simulator-linux" ||
    fail "dry run replaced the app"
echo "ok - dry run verifies without changing anything"

# ---------------------------------------------------- --version path
run_install version.log --version 1.2.3 --dry-run --prefix "$INSTALL_DRY/.local" ||
    fail "the --version run failed: $(cat "$ROOT/version.log")"
grep -q "releases/download/v1.2.3" "$ROOT/version.log" ||
    fail "the version URL was not used: $(cat "$ROOT/version.log")"
echo "ok - --version 1.2.3 downloads from the versioned release URL"

# ------------------------------------------------- checksum mismatch
BAD="$ROOT/bad-$ASSET"
printf 'this is not the fixture archive\n' >"$BAD"
mv "$ARCHIVE" "$ARCHIVE.good"
cp "$BAD" "$ARCHIVE"
run_install mismatch.log --dry-run --prefix "$INSTALL_DRY/.local" &&
    fail "a corrupt download was accepted"
grep -q 'Checksum mismatch' "$ROOT/mismatch.log" || fail "the mismatch was not named"
mv "$ARCHIVE.good" "$ARCHIVE"
echo "ok - a checksum mismatch is refused"

# -------------------------------------------------- missing SHA256SUMS entry
printf '%s  some-other-file.zip\n' "$HASH" >"$SUMS"
run_install noentry.log --dry-run --prefix "$INSTALL_DRY/.local" &&
    fail "a SHA256SUMS without the asset was accepted"
grep -q 'no entry for' "$ROOT/noentry.log" || fail "the missing entry was not named"
printf '%s  %s\n' "$HASH" "$ASSET" >"$SUMS"
printf '%s  %s\n' "$HASH" "rf-simulator-windows-x86_64.zip" >>"$SUMS"
echo "ok - a SHA256SUMS without the asset is refused"

# ---------------------------------------------- SHA256SUMS not downloadable
mv "$SUMS" "$SUMS.hidden"
run_install nosums.log --dry-run --prefix "$INSTALL_DRY/.local" &&
    fail "a missing SHA256SUMS was accepted"
grep -q 'Could not download SHA256SUMS' "$ROOT/nosums.log" || fail "the refusal was not named"
mv "$SUMS.hidden" "$SUMS"
echo "ok - a failed SHA256SUMS download is refused"

# ------------------------------------------------------ skills: fresh install
HOME="$FAKEBIN/home" run_install skills-fresh.log ||
    fail "the skills fresh install failed: $(cat "$ROOT/skills-fresh.log")"
SKILLS="$FAKEBIN/home/.agents/skills"
grep -q 'new skill' "$SKILLS/using-rf-sim-mcp/SKILL.md" ||
    fail "the shipped skill was not installed: $(cat "$ROOT/skills-fresh.log")"
grep -q 'new reference' "$SKILLS/using-rf-sim-mcp/reference.md" ||
    fail "the skill's reference.md was not installed"
echo "ok - fresh install places the shipped skill in ~/.agents/skills"

# ------------------------------------------------- skills: --skills-dir override
SKILLS_DIR_CASE="$ROOT/skills-dir"
# The fresh case populated the default skills dir; the override must not touch
# it again — mark it and check the marker survives.
printf 'user marker\n' >"$FAKEBIN/home/.agents/skills/only-from-fresh.marker"
printf 'sentinel\n' >"$FAKEBIN/home/.agents/skills/using-rf-sim-mcp/SKILL.md"
run_install skills-dir.log --skills-dir "$SKILLS_DIR_CASE" --prefix "$INSTALL_DRY/.local" ||
    fail "the --skills-dir run failed: $(cat "$ROOT/skills-dir.log")"
grep -q 'new skill' "$SKILLS_DIR_CASE/using-rf-sim-mcp/SKILL.md" ||
    fail "--skills-dir was not honored"
grep -q 'user marker' "$FAKEBIN/home/.agents/skills/only-from-fresh.marker" &&
grep -q 'sentinel' "$FAKEBIN/home/.agents/skills/using-rf-sim-mcp/SKILL.md" ||
    fail "the default skills dir changed despite --skills-dir"
rm -f "$FAKEBIN/home/.agents/skills/only-from-fresh.marker"
echo "ok - --skills-dir installs the skills elsewhere"

# ------------------------------------------------ skills: env override
SKILLS_ENV="$ROOT/skills-env"
RF_SIM_SKILLS_DIR="$SKILLS_ENV" run_install skills-env.log --prefix "$INSTALL_DRY/.local" ||
    fail "the env-override run failed: $(cat "$ROOT/skills-env.log")"
grep -q 'new skill' "$SKILLS_ENV/using-rf-sim-mcp/SKILL.md" ||
    fail "RF_SIM_SKILLS_DIR was not honored"
echo "ok - RF_SIM_SKILLS_DIR installs the skills elsewhere"

# ------------------------------------------- skills: upgrade keeps foreign data
UPGRADE_SKILLS="$ROOT/upgrade-skills"
mkdir -p "$UPGRADE_SKILLS/using-rf-sim-mcp" "$UPGRADE_SKILLS/third-party"
printf 'old skill\n' >"$UPGRADE_SKILLS/using-rf-sim-mcp/SKILL.md"
printf 'my notes\n' >"$UPGRADE_SKILLS/using-rf-sim-mcp/my-notes.md"
printf 'foreign\n' >"$UPGRADE_SKILLS/third-party/SKILL.md"
run_install skills-upgrade.log --skills-dir "$UPGRADE_SKILLS" --prefix "$INSTALL_DRY/.local" ||
    fail "the skills upgrade failed: $(cat "$ROOT/skills-upgrade.log")"
grep -q 'new skill' "$UPGRADE_SKILLS/using-rf-sim-mcp/SKILL.md" ||
    fail "the shipped skill was not updated on upgrade"
grep -q 'my notes' "$UPGRADE_SKILLS/using-rf-sim-mcp/my-notes.md" ||
    fail "an extra user file inside the shipped skill was removed"
grep -q 'foreign' "$UPGRADE_SKILLS/third-party/SKILL.md" ||
    fail "a third-party skill was removed"
echo "ok - upgrade updates the shipped skill and keeps the rest"

# --------------------------------- skills: archive without a skills tree
NOSKILLS="$ROOT/no-skills-archive"
mkdir -p "$NOSKILLS"
rm -rf "$NOSKILLS/src" "$ARCHIVE"
cp -R "$FIXTURE/src" "$NOSKILLS/src"
rm -rf "$NOSKILLS/src/.agents/skills"
tar -czf "$ARCHIVE" -C "$NOSKILLS/src" rf-simulator-linux rf-sim-mcp component_data
write_sums
rm -rf "$FAKEBIN/home/.agents"
run_install skills-absent.log --prefix "$INSTALL_DRY/.local" ||
    fail "install without a skills tree failed: $(cat "$ROOT/skills-absent.log")"
grep -q 'agent skills' "$ROOT/skills-absent.log" ||
    fail "the no-skills note was not printed: $(cat "$ROOT/skills-absent.log")"
echo "ok - an archive without a skills tree is noted, not fatal"
# Restore the full fixture archive for the cases that follow.
make_fixture_archive

# ------------------------------------------------- skills: dry run changes nothing
mkdir -p "$FAKEBIN/home/.agents/skills/keepme"
printf 'keep\n' >"$FAKEBIN/home/.agents/skills/keepme/x.md"
run_install skills-dry.log --dry-run --prefix "$INSTALL_DRY/.local" ||
    fail "the skills dry run failed: $(cat "$ROOT/skills-dry.log")"
grep -q 'skills' "$ROOT/skills-dry.log" || fail "the dry run did not mention skills"
grep -q 'keep' "$FAKEBIN/home/.agents/skills/keepme/x.md" ||
    fail "the dry run changed the skills dir"
echo "ok - dry run reports the skills plan without touching anything"

# ------------------------------------------------------ macOS refusal
FAKE_DARWIN="$ROOT/fake-darwin"
mkdir -p "$FAKE_DARWIN"
printf '#!/bin/sh\necho Darwin\n' >"$FAKE_DARWIN/uname"
chmod +x "$FAKE_DARWIN/uname"
if PATH="$FAKE_DARWIN:/usr/bin:/bin" sh "$INSTALL" >"$ROOT/darwin.log" 2>&1; then
    fail "install.sh ran on a simulated macOS"
fi
grep -q 'macOS is not supported' "$ROOT/darwin.log" ||
    fail "the macOS refusal was not named: $(cat "$ROOT/darwin.log")"
echo "ok - macOS is refused explicitly"

echo "install.sh tests passed"
