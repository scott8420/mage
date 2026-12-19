#pragma once
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Distro -- which Linux this is, from /etc/os-release (s002). GTK-free.
// The catalog keys per-distro package names by ID, falling back through
// ID_LIKE (Ubuntu -> debian, Rocky -> rhel centos fedora, Manjaro -> arch).
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Distro {
    std::string              id;        // "fedora", "ubuntu"; "" if unknown
    std::vector<std::string> id_like;   // "debian"; may be empty
    std::string              pretty;    // "Fedora Linux 41 (Workstation Edition)"

    // The keys package_for tries, in order: id, then id_like.
    std::vector<std::string> keys() const;
    // What to call it in the UI: pretty, else id, else "this system".
    std::string name() const;
    // s019: the terminal command that installs `packages` here, by the
    // package manager this family uses: "sudo dnf install gcc-c++ cmake",
    // apt, pacman, zypper, apk. "" when Mage does not know this family.
    std::string install_command(const std::vector<std::string>& packages) const;
};

// s019: where Mage runs, when that changes how things get installed: "toolbox"
// (/run/.toolboxenv), "container" (/run/.containerenv, /.dockerenv), "flatpak"
// (/.flatpak-info) or "" (the machine itself). `exists` is injected for tests.
std::string install_place(bool (*exists)(const char* path));

// Parse the text of an os-release file. Tolerates quotes ('...' and "..."),
// comments and blank lines; unknown keys are ignored.
Distro parse_os_release(const std::string& text);

}  // namespace mage::model
