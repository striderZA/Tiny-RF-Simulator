#!/bin/sh
# Install Tiny RF Simulator on Linux from a published release.
#
# Downloads the release tarball and SHA256SUMS, verifies the checksum, and
# installs into ~/.local/share/rf-simulator with symlinks in ~/.local/bin.
# Files the app writes beside the executable (layouts, tutorial marker,
# extension trust, app settings) are kept on upgrade.
#
# Needs curl or wget, tar, and sha256sum or shasum.
set -eu

REPO="striderZA/Tiny-RF-Simulator"
DOWNLOAD_ROOT="https://github.com/$REPO/releases"
ASSET="rf-simulator-linux-x86_64.tar.gz"

APP_FILES="rf-simulator-linux rf-sim-mcp component_data"
# Files the app keeps beside the executable (docs/install.md "Files the app
# writes", plus app.ini). They survive an upgrade.
USER_FILES="rf_simulator_layout.ini layouts .tutorial_completed extension_trust.json app.ini"

PREFIX=""
VERSION=""
SKILLS_DIR=""
DRY_RUN=0

usage() {
    cat <<'EOF'
Usage: install.sh [options]

Installs the newest Tiny RF Simulator release for Linux into
~/.local/share/rf-simulator and symlinks the executables into ~/.local/bin.
The release's agent skills are installed into ~/.agents/skills; a skill the
release ships is updated, skills you added yourself are left alone.

Options:
  --version X.Y.Z   Install a specific release version instead of the newest one.
  --prefix DIR      Install under DIR instead of ~/.local (bin and share subfolders).
  --skills-dir DIR  Install agent skills into DIR instead of ~/.agents/skills
                    (or the RF_SIM_SKILLS_DIR environment variable).
  --dry-run         Download and verify, then print what would happen.
  -h, --help        Show this help.

Set http_proxy/https_proxy like curl or wget expects if your network needs them.
EOF
}

die() {
    echo "install.sh: $*" >&2
    exit 1
}

note() {
    echo "$*"
}

while [ $# -gt 0 ]; do
    case "$1" in
    --version)
        [ $# -ge 2 ] || die "--version needs a value"
        VERSION=$2
        shift 2
        ;;
    --prefix)
        [ $# -ge 2 ] || die "--prefix needs a value"
        PREFIX=$2
        shift 2
        ;;
    --skills-dir)
        [ $# -ge 2 ] || die "--skills-dir needs a value"
        SKILLS_DIR=$2
        shift 2
        ;;
    --dry-run)
        DRY_RUN=1
        shift
        ;;
    -h | --help)
        usage
        exit 0
        ;;
    *)
        echo "install.sh: unknown option '$1'" >&2
        usage >&2
        exit 2
        ;;
    esac
done

# macOS is not covered by the releases; refuse it explicitly instead of
# letting the Linux tarball fail somewhere obscure.
case "$(uname -s 2>/dev/null || echo unknown)" in
Linux*) ;;
Darwin*) die "macOS is not supported. Releases are built for Linux and Windows x86_64 only." ;;
*) die "This script supports Linux only (uname reported '$(uname -s 2>/dev/null || echo unknown)')." ;;
esac

case "$(uname -m 2>/dev/null || echo unknown)" in
x86_64 | amd64) ;;
*) die "Unsupported architecture '$(uname -m)'; releases are x86_64 only." ;;
esac

if command -v curl >/dev/null 2>&1; then
    DOWNLOADER=curl
elif command -v wget >/dev/null 2>&1; then
    DOWNLOADER=wget
else
    die "Neither curl nor wget is installed. Install one and run this install again."
fi
command -v tar >/dev/null 2>&1 || die "tar is required to install."

fetch() {
    url=$1
    output=$2
    if [ "$DOWNLOADER" = curl ]; then
        curl -fsSL --max-time 120 --connect-timeout 20 -o "$output" "$url"
    else
        wget -q -O "$output" --timeout=60 --tries=1 "$url"
    fi
}

if [ -n "$VERSION" ]; then
    printf '%s\n' "$VERSION" | grep -Eq '^[vV]?[0-9]+\.[0-9]+\.[0-9]+([-+][0-9A-Za-z.+-]+)?$' ||
        die "'$VERSION' is not a release version like 1.2.3."
    case "$VERSION" in
    v* | V*) ;;
    *) VERSION="v$VERSION" ;;
    esac
    ASSET_URL="$DOWNLOAD_ROOT/download/$VERSION/$ASSET"
    SUMS_URL="$DOWNLOAD_ROOT/download/$VERSION/SHA256SUMS"
else
    # Always resolves to the newest published release.
    ASSET_URL="$DOWNLOAD_ROOT/latest/download/$ASSET"
    SUMS_URL="$DOWNLOAD_ROOT/latest/download/SHA256SUMS"
fi

WORK=$(mktemp -d "${TMPDIR:-/tmp}/rf-sim-install.XXXXXX") ||
    die "Could not create a temporary folder."
cleanup() {
    rm -rf "$WORK"
}
trap cleanup EXIT HUP INT TERM

note "Downloading $ASSET_URL..."
fetch "$ASSET_URL" "$WORK/$ASSET" ||
    die "Could not download $ASSET_URL. Check the release exists${VERSION:+ and that version $VERSION was published}."

note "Downloading SHA256SUMS..."
fetch "$SUMS_URL" "$WORK/SHA256SUMS" ||
    die "Could not download SHA256SUMS."
expected=$(awk -v a="$ASSET" '$2 == a { print $1; exit }' "$WORK/SHA256SUMS")
[ -n "$expected" ] || die "SHA256SUMS has no entry for $ASSET."
printf '%s\n' "$expected" | grep -Eq '^[0-9a-fA-F]{64}$' ||
    die "The SHA256SUMS entry for $ASSET is not a SHA-256 digest."
if command -v sha256sum >/dev/null 2>&1; then
    actual=$(sha256sum "$WORK/$ASSET" | awk '{ print $1 }')
elif command -v shasum >/dev/null 2>&1; then
    actual=$(shasum -a 256 "$WORK/$ASSET" | awk '{ print $1 }')
else
    die "Neither sha256sum nor shasum is installed; cannot verify the download."
fi
[ "$actual" = "$expected" ] ||
    die "Checksum mismatch for $ASSET: the download is corrupt. Nothing was changed."
note "Checksum verified."

listing=$(tar -tzf "$WORK/$ASSET" 2>/dev/null | tr -d '\r') ||
    die "The download is not a valid .tar.gz archive."
printf '%s\n' "$listing" | grep -Eq '(^/|(^|/)\.\.(/|$))' &&
    die "The archive contains an unsafe path."
for item in $APP_FILES; do
    # A directory member is listed with a trailing slash ("component_data/").
    if ! printf '%s\n' "$listing" | grep -Fxq "$item" &&
        ! printf '%s\n' "$listing" | grep -Fxq "$item/"; then
        die "The archive is missing $item."
    fi
done

mkdir -p "$WORK/extract"
tar -xzf "$WORK/$ASSET" -C "$WORK/extract" || die "Could not extract the archive."

if [ -z "$PREFIX" ]; then
    PREFIX="${HOME:-$PWD}/.local"
fi
SHARE="$PREFIX/share/rf-simulator"
BIN="$PREFIX/bin"

if [ -z "$SKILLS_DIR" ]; then
    SKILLS_DIR="${RF_SIM_SKILLS_DIR:-${HOME:-$PWD}/.agents/skills}"
fi

if [ "$DRY_RUN" -eq 1 ]; then
    note "Dry run: verified ${VERSION:-the newest release}, would install it into $SHARE."
    note "Files that would be installed: $APP_FILES"
    note "Executables that would be linked into $BIN: rf-simulator, rf-sim-mcp"
    if [ -f "$WORK/extract/share/applications/tiny-rf-simulator.desktop" ]; then
        note "Desktop entry and icons would be installed under $PREFIX/share."
    fi
    if [ -d "$WORK/extract/.agents/skills" ] && [ -n "$(ls "$WORK/extract/.agents/skills" 2>/dev/null)" ]; then
        note "Agent skills that would be installed into $SKILLS_DIR"
    else
        note "This release ships no agent skills."
    fi
    exit 0
fi

mkdir -p "$SHARE" "$BIN" || die "Could not create $SHARE or $BIN."

for item in $APP_FILES; do
    [ -e "$WORK/extract/$item" ] || die "The archive is missing $item."
done

# Keep files the app wrote beside the executable across the upgrade: move each
# one out, install the new tree, move it back. A folder (layouts/) is moved
# whole; nothing is merged file by file.
KEPT="$WORK/kept"
mkdir -p "$KEPT"
KEPT_LIST=""
for item in $USER_FILES; do
    if [ -e "$SHARE/$item" ]; then
        mv "$SHARE/$item" "$KEPT/$item" || die "Could not set aside $item."
        KEPT_LIST="$KEPT_LIST $item"
    fi
done

for item in $APP_FILES; do
    rm -rf "$SHARE/$item"
    if ! mv "$WORK/extract/$item" "$SHARE/$item"; then
        for kept in $KEPT_LIST; do
            [ -e "$KEPT/$kept" ] && mv "$KEPT/$kept" "$SHARE/$kept"
        done
        die "Could not install $item; the previous user files were restored."
    fi
done

for kept in $KEPT_LIST; do
    if [ -e "$SHARE/$kept" ]; then
        note "Note: the new release ships its own $kept; the previous copy is still in $KEPT."
    else
        mv "$KEPT/$kept" "$SHARE/$kept" || die "Could not restore $kept."
    fi
done

# Install the release's agent skills into the skills directory. A skill the
# release ships is updated file by file (extra files you keep inside a shipped
# skill folder survive), skills you added yourself are untouched, and nothing
# in the skills directory is ever deleted.
SKILLS_SRC="$WORK/extract/.agents/skills"
if [ -d "$SKILLS_SRC" ]; then
    set -- "$SKILLS_SRC"/*
    if [ "$#" -eq 0 ] || [ ! -e "$1" ]; then
        die "The release's agent-skills folder is empty."
    fi
    for source in "$SKILLS_SRC"/*; do
        [ -e "$source" ] || continue
        [ -d "$source" ] || die "Unexpected file $source in the agent-skills folder."
        name=$(basename "$source")
        if [ -e "$SKILLS_DIR/$name" ] && [ ! -d "$SKILLS_DIR/$name" ]; then
            die "$SKILLS_DIR/$name exists and is not a skill folder; move it away and run this install again."
        fi
        mkdir -p "$SKILLS_DIR/$name" || die "Could not create $SKILLS_DIR/$name."
        cp -R "$source/." "$SKILLS_DIR/$name/" ||
            die "Could not install the agent skill $name."
    done
    note "Agent skills installed into $SKILLS_DIR."
else
    note "This release ships no agent skills; nothing was installed there."
fi

link() {
    # $1 target, $2 link name. Replace a previous symlink; refuse a real file
    # or directory that is not ours to remove.
    target=$1
    name=$2
    if [ -L "$BIN/$name" ]; then
        rm -f "$BIN/$name"
    elif [ -e "$BIN/$name" ]; then
        die "$BIN/$name already exists and is not a symlink from this installer."
    fi
    ln -s "$target" "$BIN/$name" || die "Could not link $BIN/$name."
}

link "$SHARE/rf-simulator-linux" rf-simulator
link "$SHARE/rf-sim-mcp" rf-sim-mcp

# Older releases have no desktop assets; leave any existing integration alone.
DESKTOP_SRC="$WORK/extract/share/applications/tiny-rf-simulator.desktop"
if [ -f "$DESKTOP_SRC" ]; then
    for size in 16 32 48 256; do
        icon="share/icons/hicolor/${size}x${size}/apps/tiny-rf-simulator.png"
        [ -f "$WORK/extract/$icon" ] || die "The archive is missing $icon."
        mkdir -p "$PREFIX/share/icons/hicolor/${size}x${size}/apps" || die "Could not create icon directory."
        cp "$WORK/extract/$icon" "$PREFIX/share/icons/hicolor/${size}x${size}/apps/" || die "Could not install $icon."
    done
    mkdir -p "$PREFIX/share/applications" || die "Could not create applications directory."
    # A desktop launcher does not inherit the user's shell PATH. Use the actual
    # executable path and quote/escape it according to the desktop entry spec.
    EXEC_PATH=$(printf '%s' "$(cd "$SHARE" && pwd -P)/rf-simulator-linux" | sed 's/[\\"`$]/\\&/g')
    export EXEC_PATH
    awk '/^Exec=/ { print "Exec=\"" ENVIRON["EXEC_PATH"] "\""; next } { print }' "$DESKTOP_SRC" >"$PREFIX/share/applications/tiny-rf-simulator.desktop" || die "Could not install desktop entry."
fi

case ":$PATH:" in
*":$BIN:"*) ;;
*) note "Note: $BIN is not on your PATH. Add it, for example:" ; \
   note "  echo 'export PATH=\"\$HOME/.local/bin:\$PATH\"' >> ~/.profile" ;;
esac

note "Installed Tiny RF Simulator${VERSION:+ $VERSION} into $SHARE."
note "Run it with 'rf-simulator' (or $SHARE/rf-simulator-linux)."
