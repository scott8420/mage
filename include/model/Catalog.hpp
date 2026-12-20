#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Catalog -- the curated list of console apps Mage knows about (s002,
// milestone 1). GTK-free; the selftest loads the real catalog through the same
// parse_catalog the app uses.
//
// The catalog is DATA, not code: resources/catalog/catalog.json, compiled into
// the gresource. The app reads the bytes out of the bundle and hands them here
// as a string (the seam: the model never touches Gio). Where a later catalog
// comes from (a repo, an update) is open -- ARC.md backlog -- and changes only
// who produces the string.
//
// On disk (version 1):
//   { "version": 1,
//     "categories": [ { "id": "text", "label": "Text", "blurb": "..." }, ... ],
//     "tools": [ {
//         "name": "fd",                       unique; what the user calls it
//         "category": "files",                one of categories[].id
//         "summary": "Find files by name...", one line
//         "commands": ["fd", "fdfind"],       what to look for on $PATH
//                                             (default: [name])
//         "package": "fd",                    the usual package name
//                                             (default: name; "" = none)
//         "packages": { "fedora": "fd-find",  per-distro names, keyed by
//                       "debian": "fd-find" },  os-release ID / ID_LIKE;
//                                             null = this distro does not offer it
//         "flags": [ { "flag": "-e EXT", "what": "only this extension" } ]
//     } ] }
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Distro;

struct Flag {
    std::string flag;   // "-i", "-e EXT"
    std::string what;   // "ignore case"
};

struct Category {
    std::string id;      // "text"
    std::string label;   // "Text"
    std::string blurb;   // one line on what lives here
};

struct Tool {
    std::string              name;
    std::string              category;
    std::string              summary;
    std::vector<std::string> commands;   // never empty after parse
    std::string              package;    // "" = no default: only `packages` decides
    // distro key -> package name; nullopt = "not offered on this distro".
    std::map<std::string, std::optional<std::string>> packages;
    std::vector<Flag>        flags;
    // s020: a library, not a program: its pkg-config modules ("libavformat").
    // Found when pkg-config knows the first one (commands = {"pc:<module>"}).
    std::vector<std::string> pkgconfig;
};

struct Catalog {
    int                   version = 0;
    std::vector<Category> categories;
    std::vector<Tool>     tools;

    const Category* category(const std::string& id) const;
    const Tool*     tool(const std::string& name) const;
};

// Parse + validate. On failure returns nullopt and says why in `error`
// (the first problem found, with the tool's name). Checks: JSON parses,
// version 1, every tool has a unique name, a summary and a known category,
// category ids are unique.
std::optional<Catalog> parse_catalog(const std::string& json, std::string& error);

// The package that provides `tool` on `distro`: the distro's own ID first,
// then each ID_LIKE in order, then the tool's default `package`.
//   found + name   -> that name
//   found + null   -> nullopt (not offered here)
//   not found      -> the default package, or nullopt if there is none
std::optional<std::string> package_for(const Tool& tool, const Distro& distro);

}  // namespace mage::model
