#include "core/About.hpp"

#include "json.hpp"   // only for its version macros

#ifndef MAGE_VERSION
#define MAGE_VERSION "0.0.0"
#endif

namespace mage::core {

namespace {
std::string ver(int a, int b, int c) {
    return std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c);
}
}  // namespace

const std::vector<Credit>& dependencies() {
    static const std::vector<Credit> k = {
        {"GTK 4", "the window, every widget, drawing", "LGPL-2.1-or-later", "https://www.gtk.org", ""},
        {"gtkmm 4", "GTK for C++", "LGPL-2.1-or-later", "https://gtkmm.gnome.org", ""},
        {"GLib, glibmm and giomm", "the main loop, files, running scripts (GSubprocess), D-Bus",
         "LGPL-2.1-or-later", "https://docs.gtk.org/glib/", ""},
        {"libsoup 3", "talking to the Claude API over HTTPS", "LGPL-2.0-or-later",
         "https://libsoup.gnome.org", ""},
        {"libsecret", "keeping the API key in your keyring", "LGPL-2.1-or-later",
         "https://gnome.pages.gitlab.gnome.org/libsecret/", ""},
        {"spdlog", "the log, by area", "MIT", "https://github.com/gabime/spdlog", ""},
        {"nlohmann/json", "reading and writing every JSON file (built in)", "MIT",
         "https://github.com/nlohmann/json",
         ver(NLOHMANN_JSON_VERSION_MAJOR, NLOHMANN_JSON_VERSION_MINOR, NLOHMANN_JSON_VERSION_PATCH)},
    };
    return k;
}

const std::vector<Credit>& services() {
    static const std::vector<Credit> k = {
        {"bash", "runs the scripts (Check, Run)", "GPL-3.0-or-later", "https://www.gnu.org/software/bash/", ""},
        {"PackageKit", "installs missing console apps (over D-Bus; polkit asks for the password)",
         "GPL-2.0-or-later", "https://www.freedesktop.org/software/PackageKit/", ""},
        {"Claude API", "plans a task from plain words (your own API key)", "Anthropic's terms",
         "https://www.anthropic.com", ""},
    };
    return k;
}

const std::vector<Credit>& people() {
    static const std::vector<Credit> k = {
        {"Scott", "made Mage: the idea, the design, every decision", "", "https://github.com/scott8420", ""},
        {"Claude (Anthropic)", "wrote the code with Scott, session by session", "", "https://www.anthropic.com/claude", ""},
        {"Cairn", "Scott's earlier app: the shell Mage grew from", "", "", ""},
        {"Rouster", "Scott's app whose colourful look Mage wears", "", "", ""},
    };
    return k;
}

std::string app_version() { return MAGE_VERSION; }

std::string app_tagline() { return "A bash script builder that teaches Linux"; }

std::string app_summary() {
    return "Linux is built from small console programs joined together in bash scripts. Mage shows you "
           "which of those programs you have, writes scripts for you from recipes or from a task you "
           "describe, colours every piece by who reads it, and runs them safely so you can see what "
           "happens -- so you learn the shell while you use it.";
}

}  // namespace mage::core
