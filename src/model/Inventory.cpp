#include <cstdio>
#include "model/Inventory.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <sys/stat.h>

namespace fs = std::filesystem;

namespace mage::model {

const char* state_label(State s) {
    switch (s) {
        case State::Ready:        return "Installed";
        case State::Missing:      return "Not installed";
        case State::Uncatalogued: return "Not in the catalog";
        case State::Unavailable:  return "Not offered here";
    }
    return "?";
}

const Entry* Inventory::find(const std::string& name) const {
    for (const auto& e : entries)
        if (e.name == name) return &e;
    return nullptr;
}

std::string Inventory::category_label(const std::string& id) const {
    for (const auto& c : categories)
        if (c.id == id) return c.label;
    return id;
}

namespace {
void tally(Counts& c, State s) {
    switch (s) {
        case State::Ready:        ++c.ready; break;
        case State::Missing:      ++c.missing; break;
        case State::Uncatalogued: ++c.uncatalogued; break;
        case State::Unavailable:  ++c.unavailable; break;
    }
}
}  // namespace

Counts Inventory::counts() const {
    Counts c;
    for (const auto& e : entries) tally(c, e.state);
    return c;
}

Counts Inventory::counts(const std::string& category) const {
    Counts c;
    for (const auto& e : entries)
        if (e.category == category) tally(c, e.state);
    return c;
}

Inventory build_inventory(const Catalog& catalog,
                          const std::map<std::string, std::string>& exes,
                          const Distro& distro) {
    Inventory inv;
    inv.distro = distro;
    inv.categories = catalog.categories;
    std::set<std::string> claimed;   // every command some catalog tool owns

    for (const auto& tool : catalog.tools) {
        Entry e;
        e.name     = tool.name;
        e.category = tool.category;
        e.tool     = &tool;
        for (const auto& cmd : tool.commands) {
            claimed.insert(cmd);
            if (!e.command.empty()) continue;
            if (auto it = exes.find(cmd); it != exes.end()) {
                e.command = cmd;
                e.path    = it->second;
            }
        }
        e.package = package_for(tool, distro);
        // Installed beats "not offered": if it is here, it is usable however
        // it got here (built from source, a PPA, a copied binary).
        if (!e.command.empty()) e.state = State::Ready;
        else if (e.package)     e.state = State::Missing;
        else                    e.state = State::Unavailable;
        inv.entries.push_back(std::move(e));
    }

    // std::map iterates A-Z, which is the order the page lists them in.
    for (const auto& [cmd, path] : exes) {
        if (claimed.contains(cmd) || cmd.starts_with("pc:")) continue;   // a library module is not a command
        Entry e;
        e.name    = cmd;
        e.state   = State::Uncatalogued;
        e.command = cmd;
        e.path    = path;
        inv.entries.push_back(std::move(e));
    }
    return inv;
}

std::map<std::string, std::string> scan_path(const std::string& path_env) {
    std::map<std::string, std::string> out;
    std::istringstream dirs(path_env);
    std::string dir;
    std::set<std::string> seen_dirs;
    while (std::getline(dirs, dir, ':')) {
        if (dir.empty() || !seen_dirs.insert(dir).second) continue;
        std::error_code ec;
        fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
        if (ec) continue;   // a PATH entry that does not exist is normal
        for (const auto& de : it) {
            const std::string name = de.path().filename().string();
            if (name.empty() || name.front() == '.' || out.contains(name)) continue;
            std::error_code e2;
            if (!fs::is_regular_file(de.path(), e2)) continue;   // follows symlinks
            struct stat st{};
            if (::stat(de.path().c_str(), &st) != 0) continue;
            if (!(st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH))) continue;
            out.emplace(name, de.path().string());
        }
    }
    return out;
}

std::map<std::string, std::string> HostProbe::executables() const {
    const char* p = std::getenv("PATH");
    auto out = scan_path(p ? p : "/usr/local/bin:/usr/bin:/bin");
    // s020: the libraries pkg-config knows, as "pc:<module>" (the catalog's
    // library entries look for those). No pkg-config: no libraries found.
    if (out.contains("pkg-config"))
        if (FILE* pc = ::popen("pkg-config --list-all 2>/dev/null", "r")) {
            char line[512];
            while (std::fgets(line, sizeof line, pc)) {
                std::string l = line;
                const auto sp = l.find_first_of(" \t\n");
                if (sp != 0 && sp != std::string::npos) out["pc:" + l.substr(0, sp)] = "pkg-config";
            }
            ::pclose(pc);
        }
    return out;
}

Distro HostProbe::distro() const {
    for (const char* f : {"/etc/os-release", "/usr/lib/os-release"}) {
        std::ifstream in(f);
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        return parse_os_release(ss.str());
    }
    return {};
}

}  // namespace mage::model
