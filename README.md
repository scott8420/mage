# Mage

A GUI bash script builder that teaches how Linux works while it builds.

Linux is made of small console programs that do real work when you combine
them -- but learning them means years of immersion. Mage closes that gap:

- **An inventory of console apps**, categorized, scanned against what is
  installed. Missing a tool (say `ffmpeg`)? Mage offers to install it.
- **Describe a task in plain words.** Mage asks Claude for a plan, shows the
  tools it needs, then walks you through the inputs and assembles the script.
- **The Grimoire** -- Mage's book of spells: curated recipes, your saved
  scripts, and every plan that worked.
- **Scripts colored by owner** -- bash keywords, bash builtins, external apps,
  their flags, the plumbing (`|`, `>`), variables, and the mini-languages
  inside (regex, sed, awk) -- so you always see *who* reads each piece.
- **Teach mode by default**, with a "just do it" switch for when you only want
  the script.
- **Triggers** -- run a script on a timer, a file change, a device plugged in,
  login.

Status: **milestone 5** (s006): the Inventory page -- the catalog of console
apps scanned against this machine, with Install through PackageKit; the
Recipes page -- pick a task, fill in its inputs, and Mage writes the bash,
explained piece by piece, or describe a task in plain words and Claude
plans it (your Anthropic API key, kept in the keyring) while Mage writes
the bash; and the Script page, where a script is coloured
by who reads each piece, with hover explanations, and a run panel under
it: Check (`bash -n`), Run in a sandbox folder of sample files or in a
folder you pick, Stop, the output with errors in red, the exit status in
words, a history, and red guardrails (rm, dd, sudo, ...) that ask before a
run. In Rouster's dark, colourful look (`MAGE_LOOK=0` for the plain GTK shell). The
rest of Mage arrives milestone by milestone (see `docs/` in the workspace).

## Build & run

```
./build.sh
./build/mage_selftest     # the GTK-free model
./build/mage
./install.sh              # ~/.local, no sudo
./uninstall.sh
```

Deps (Fedora): `gtkmm4.0-devel spdlog-devel libsoup3-devel libsecret-devel cmake gcc-c++`. Installing tools
from the Inventory page needs PackageKit (`PackageKit`, on by default in
Fedora Workstation).
Deps (Ubuntu/Debian): `libgtkmm-4.0-dev libspdlog-dev libsoup-3.0-dev libsecret-1-dev cmake g++`.

## License

MIT -- see `LICENSE`.
