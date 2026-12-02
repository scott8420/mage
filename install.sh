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
# ./install.sh --uninstall  takes all of it out. Recents stay
# (~/.local/share/mage).
# ─────────────────────────────────────────────────────────────────────────────
set -e
cd "$(dirname "${BASH_SOURCE[0]}")"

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

./build.sh
[ -f build/mage ] || { echo "Missing build/mage after the build." >&2; exit 1; }

mkdir -p "$LIB" "$BIN"
# Copy beside, then rename: a running Mage keeps its old file, nothing is
# half-written ("Text file busy" never happens).
install -m 755 build/mage "$LIB/.mage.new" && mv -f "$LIB/.mage.new" "$LIB/mage"
ln -sfn "$LIB/mage" "$BIN/mage"
echo "Installed: $LIB/mage, linked from $BIN/mage"
case ":$PATH:" in *":$BIN:"*) ;; *) echo "Note: $BIN is not on your PATH -- the tile and app grid don't need it." ;; esac
echo ""

APP_EXEC="$LIB/mage" ./install-desktop.sh
# The quick-settings tile is a Cairn stone Mage does not use (yet).
# To install it anyway: ./install-extension.sh
