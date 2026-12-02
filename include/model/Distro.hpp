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
};

// Parse the text of an os-release file. Tolerates quotes ('...' and "..."),
// comments and blank lines; unknown keys are ignored.
Distro parse_os_release(const std::string& text);

}  // namespace mage::model
