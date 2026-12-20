#include "model/Catalog.hpp"
#include "model/Distro.hpp"

#include "json.hpp"

#include <set>

namespace mage::model {

const Category* Catalog::category(const std::string& id) const {
    for (const auto& c : categories)
        if (c.id == id) return &c;
    return nullptr;
}

const Tool* Catalog::tool(const std::string& name) const {
    for (const auto& t : tools)
        if (t.name == name) return &t;
    return nullptr;
}

namespace {
std::string str(const nlohmann::json& j, const char* key) {
    if (!j.contains(key) || !j[key].is_string()) return {};
    return j[key].get<std::string>();
}
}  // namespace

std::optional<Catalog> parse_catalog(const std::string& text, std::string& error) {
    error.clear();
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(text);
    } catch (const std::exception& e) {
        error = std::string("not valid JSON: ") + e.what();
        return std::nullopt;
    }
    if (!j.is_object()) { error = "the top level is not an object"; return std::nullopt; }

    Catalog cat;
    cat.version = j.value("version", 0);
    if (cat.version != 1) {
        error = "unknown catalog version " + std::to_string(cat.version) + " (this Mage reads 1)";
        return std::nullopt;
    }

    if (!j.contains("categories") || !j["categories"].is_array()) {
        error = "no \"categories\" list";
        return std::nullopt;
    }
    std::set<std::string> cat_ids;
    for (const auto& c : j["categories"]) {
        Category k{str(c, "id"), str(c, "label"), str(c, "blurb")};
        if (k.id.empty()) { error = "a category has no id"; return std::nullopt; }
        if (!cat_ids.insert(k.id).second) {
            error = "category \"" + k.id + "\" is listed twice";
            return std::nullopt;
        }
        if (k.label.empty()) k.label = k.id;
        cat.categories.push_back(std::move(k));
    }

    if (!j.contains("tools") || !j["tools"].is_array()) {
        error = "no \"tools\" list";
        return std::nullopt;
    }
    std::set<std::string> names;
    for (const auto& t : j["tools"]) {
        Tool tool;
        tool.name     = str(t, "name");
        tool.category = str(t, "category");
        tool.summary  = str(t, "summary");
        // No "package" key: the package is called what the tool is called.
        // An explicit "" means no default (only `packages` decides).
        tool.package  = t.contains("package") ? str(t, "package") : tool.name;
        const std::string who = "tool \"" + tool.name + "\"";
        if (tool.name.empty()) { error = "a tool has no name"; return std::nullopt; }
        if (!names.insert(tool.name).second) { error = who + " is listed twice"; return std::nullopt; }
        if (!cat_ids.contains(tool.category)) {
            error = who + " has unknown category \"" + tool.category + "\"";
            return std::nullopt;
        }
        if (tool.summary.empty()) { error = who + " has no summary"; return std::nullopt; }

        if (t.contains("commands") && t["commands"].is_array())
            for (const auto& c : t["commands"])
                if (c.is_string() && !c.get<std::string>().empty())
                    tool.commands.push_back(c.get<std::string>());
        if (t.contains("pkgconfig") && t["pkgconfig"].is_array())
            for (const auto& c : t["pkgconfig"])
                if (c.is_string() && !c.get<std::string>().empty())
                    tool.pkgconfig.push_back(c.get<std::string>());
        if (!tool.pkgconfig.empty() && tool.commands.empty())   // s020: a library is found through pkg-config
            tool.commands.push_back("pc:" + tool.pkgconfig.front());
        if (tool.commands.empty()) tool.commands.push_back(tool.name);

        if (t.contains("packages") && t["packages"].is_object()) {
            for (const auto& [distro, pkg] : t["packages"].items()) {
                if (pkg.is_null())        tool.packages[distro] = std::nullopt;
                else if (pkg.is_string()) tool.packages[distro] = pkg.get<std::string>();
                else { error = who + ": package for \"" + distro + "\" is not a name or null"; return std::nullopt; }
            }
        }

        if (t.contains("flags") && t["flags"].is_array())
            for (const auto& f : t["flags"])
                tool.flags.push_back(Flag{str(f, "flag"), str(f, "what")});

        cat.tools.push_back(std::move(tool));
    }
    return cat;
}

std::optional<std::string> package_for(const Tool& tool, const Distro& distro) {
    for (const auto& key : distro.keys()) {
        auto it = tool.packages.find(key);
        if (it != tool.packages.end()) return it->second;   // a name, or "not offered"
    }
    if (tool.package.empty()) return std::nullopt;
    return tool.package;
}

}  // namespace mage::model
