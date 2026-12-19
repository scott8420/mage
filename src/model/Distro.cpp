#include "model/Distro.hpp"

#include <sstream>

namespace mage::model {

std::vector<std::string> Distro::keys() const {
    std::vector<std::string> out;
    if (!id.empty()) out.push_back(id);
    for (const auto& k : id_like)
        if (k != id) out.push_back(k);
    return out;
}

std::string Distro::name() const {
    if (!pretty.empty()) return pretty;
    if (!id.empty()) return id;
    return "this system";
}

std::string Distro::install_command(const std::vector<std::string>& packages) const {
    if (packages.empty()) return {};
    std::string manager;
    for (const auto& k : keys()) {
        if (k == "fedora" || k == "rhel" || k == "centos") manager = "sudo dnf install";
        else if (k == "debian" || k == "ubuntu") manager = "sudo apt install";
        else if (k == "arch") manager = "sudo pacman -S";
        else if (k == "opensuse" || k == "suse" || k.starts_with("opensuse")) manager = "sudo zypper install";
        else if (k == "alpine") manager = "sudo apk add";
        if (!manager.empty()) break;
    }
    if (manager.empty()) return {};
    for (const auto& p : packages) manager += " " + p;
    return manager;
}

std::string install_place(bool (*exists)(const char* path)) {
    if (exists("/run/.toolboxenv")) return "toolbox";
    if (exists("/.flatpak-info")) return "flatpak";
    if (exists("/run/.containerenv") || exists("/.dockerenv")) return "container";
    return {};
}

namespace {
std::string trim(std::string s) {
    const auto b = s.find_first_not_of(" \t\r");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r");
    return s.substr(b, e - b + 1);
}

// os-release values are shell-style: optionally quoted, backslash escapes
// inside double quotes. Enough of that to read real files.
std::string unquote(std::string v) {
    v = trim(v);
    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front()) {
        const char q = v.front();
        v = v.substr(1, v.size() - 2);
        if (q == '"') {
            std::string out;
            for (std::size_t i = 0; i < v.size(); ++i) {
                if (v[i] == '\\' && i + 1 < v.size()) ++i;
                out += v[i];
            }
            return out;
        }
    }
    return v;
}
}  // namespace

Distro parse_os_release(const std::string& text) {
    Distro d;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string val = unquote(line.substr(eq + 1));
        if (key == "ID") d.id = val;
        else if (key == "PRETTY_NAME") d.pretty = val;
        else if (key == "ID_LIKE") {
            std::istringstream words(val);
            std::string w;
            while (words >> w) d.id_like.push_back(w);
        }
    }
    return d;
}

}  // namespace mage::model
