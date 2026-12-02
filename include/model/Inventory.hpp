#pragma once
#include "model/Catalog.hpp"
#include "model/Distro.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Inventory -- the catalog crossed with this machine (s002, milestone 1).
//
// Pure logic over injected inputs: what is on $PATH and which distro this is
// both arrive through the Probe seam, so the selftest drives every state with
// a fake and the app plugs in HostProbe. The Inventory page renders an
// Inventory and nothing else; it never looks at $PATH itself.
//
// The four states (docs/REQUIREMENTS.md):
//   Ready        installed + catalogued    -- usable, full metadata
//   Missing      catalogued, not installed -- greyed, Install offered
//   Uncatalogued installed, not catalogued -- found on $PATH, whatis only
//   Unavailable  catalogued, this distro does not offer it -- flagged
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

enum class State { Ready, Missing, Uncatalogued, Unavailable };

const char* state_label(State s);   // "Installed", "Not installed", ...

// The machine, as the inventory sees it. Executables maps a command name to
// the full path of the first match on $PATH (PATH order wins, like bash).
class Probe {
public:
    virtual ~Probe() = default;
    virtual std::map<std::string, std::string> executables() const = 0;
    virtual Distro distro() const = 0;
};

struct Entry {
    std::string name;          // the tool's name, or the command for Uncatalogued
    State       state = State::Missing;
    std::string category;      // catalog category id; "" for Uncatalogued
    const Tool* tool = nullptr;   // into the Catalog; null for Uncatalogued
    std::string command;       // which command was found (Ready / Uncatalogued)
    std::string path;          // where it was found
    std::optional<std::string> package;   // what to install (Missing)
};

struct Counts {
    int ready = 0, missing = 0, uncatalogued = 0, unavailable = 0;
    int catalogued() const { return ready + missing + unavailable; }
};

struct Inventory {
    Distro                distro;
    std::vector<Category> categories;   // the catalog's, in its order
    std::vector<Entry> entries;   // catalog order first, then Uncatalogued A-Z

    const Entry* find(const std::string& name) const;
    std::string  category_label(const std::string& id) const;   // id if unknown
    Counts counts() const;
    Counts counts(const std::string& category) const;   // one catalog category
};

// The scan. `catalog` must outlive the result (entries point into it).
Inventory build_inventory(const Catalog& catalog,
                          const std::map<std::string, std::string>& executables,
                          const Distro& distro);
inline Inventory build_inventory(const Catalog& catalog, const Probe& probe) {
    return build_inventory(catalog, probe.executables(), probe.distro());
}

// ── The real probe ───────────────────────────────────────────────────────────
// Scans each directory of a PATH string for executable regular files
// (symlinks followed); the first directory that has a name wins. Reads the
// distro from /etc/os-release, falling back to /usr/lib/os-release. GTK-free.
std::map<std::string, std::string> scan_path(const std::string& path_env);

class HostProbe : public Probe {
public:
    std::map<std::string, std::string> executables() const override;
    Distro distro() const override;
};

}  // namespace mage::model
