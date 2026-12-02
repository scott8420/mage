#!/usr/bin/env bash
# uninstall.sh -- take Mage out of ~/.local. Same as ./install.sh --uninstall.
# Keeps ~/.local/share/mage (recents, and later the Grimoire).
set -e
cd "$(dirname "${BASH_SOURCE[0]}")"
exec ./install.sh --uninstall
