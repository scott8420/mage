#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────────────────────
# install.sh -- install Mage for this user: the app, its desktop entry and
# D-Bus service. (The quick-settings tile is not installed.) No root; all under ~/.local.
# (Fowler's shape.)
#
#   ~/.local/lib/mage/mage   the binary
#   ~/.local/bin/mage         a link to it, for the command line
#   ~/.local/share/...         desktop entry, D-Bus service, icons (install-desktop.sh)
#   ~/.local/share/gnome-shell/extensions/mage-tile@...   the tile (install-extension.sh)
#
# Builds first (./build.sh is incremental). Re-run after pulling changes.
# Safe while Mage runs: the binary is replaced, not overwritten; quit and
# reopen Mage to use the new one. A new tile needs a log out / in.
#
# ./install.sh --release  build an optimised copy in build-release/, install that
# ./install.sh --uninstall  takes all of it out. Recents stay
# (~/.local/share/mage).
# ─────────────────────────────────────────────────────────────────────────────
set -e
cd "$(dirname "${BASH_SOURCE[0]}")"

# --release (see above) may go anywhere on the line: note it, drop it from the
# options the rest of this script reads.
RELEASE=0
BUILD_TREE=build
rel_args=()
for a in "$@"; do
    if [ "$a" = --release ]; then RELEASE=1; BUILD_TREE=build-release; else rel_args+=("$a"); fi
done
set -- ${rel_args[@]+"${rel_args[@]}"}

# A build-release/ made in another folder (the project moved) makes CMake refuse.
# It is only a build folder: start it fresh.
if [ "$RELEASE" = 1 ] && [ -f build-release/CMakeCache.txt ]; then
    was="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' build-release/CMakeCache.txt)"
    if [ "$(realpath -m "$was")" != "$(realpath .)" ]; then
        echo "build-release/ was made for $was -- starting it fresh"
        rm -rf build-release
    fi
fi

LIB="$HOME/.local/lib/mage"
BIN="$HOME/.local/bin"

if [ "${1:-}" = "--uninstall" ]; then
    ./install-extension.sh --uninstall
    ./install-desktop.sh --uninstall
    rm -f "$BIN/mage"
    rm -rf "$LIB"
    echo ""
    echo "Mage uninstalled. Kept: ~/.local/share/mage (recents)."
    exit 0
fi

if [ "$RELEASE" = 1 ]; then
    [ "${SKIP_DEPS:-0}" = 1 ] || ./build.sh --deps
    cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
    cmake --build build-release --target mage -j"$(nproc)"
else
    ./build.sh
fi
[ -f $BUILD_TREE/mage ] || { echo "Missing $BUILD_TREE/mage after the build." >&2; exit 1; }

mkdir -p "$LIB" "$BIN"
# Copy beside, then rename: a running Mage keeps its old file, nothing is
# half-written ("Text file busy" never happens).
install -m 755 $BUILD_TREE/mage "$LIB/.mage.new" && mv -f "$LIB/.mage.new" "$LIB/mage"
ln -sfn "$LIB/mage" "$BIN/mage"
echo "Installed: $LIB/mage, linked from $BIN/mage"
case ":$PATH:" in *":$BIN:"*) ;; *) echo "Note: $BIN is not on your PATH -- the tile and app grid don't need it." ;; esac
echo ""

APP_EXEC="$LIB/mage" ./install-desktop.sh
# The quick-settings tile is a Cairn stone Mage does not use (yet).
# To install it anyway: ./install-extension.sh
