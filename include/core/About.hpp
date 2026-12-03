#pragma once
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// core/About -- what the About window says, as data (s006b). GTK-free, so the
// selftest can hold it to account: every library Mage links is credited,
// with its licence and where it lives.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::core {

struct Credit {
    std::string name;      // "GTK 4"
    std::string what;      // what Mage uses it for, in a few words
    std::string license;   // SPDX id: "LGPL-2.1-or-later"
    std::string url;
    std::string version;   // compile-time version when the core knows it ("" = the UI fills it in)
};

// The libraries Mage is built on, in the order the window lists them.
const std::vector<Credit>& dependencies();
// Services and programs Mage talks to at run time (not linked).
const std::vector<Credit>& services();
// The people and projects Mage comes from.
const std::vector<Credit>& people();

std::string app_version();     // CMake's project version ("0.1.0")
std::string app_tagline();
std::string app_summary();     // a paragraph for the About tab

}  // namespace mage::core
