#include "model/Recipe.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <set>

namespace mage::model {

const Recipe* Grimoire::find(const std::string& id) const {
    for (const auto& r : recipes)
        if (r.id == id) return &r;
    return nullptr;
}

namespace {

std::optional<ParamKind> kind_of(const std::string& k) {
    if (k == "file")   return ParamKind::File;
    if (k == "folder") return ParamKind::Folder;
    if (k == "save")   return ParamKind::Save;
    if (k == "text")   return ParamKind::Text;
    if (k == "number") return ParamKind::Number;
    if (k == "bool")   return ParamKind::Bool;
    return std::nullopt;
}

std::string str(const nlohmann::json& j, const char* key) {
    return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string{};
}

// One {{...}} placeholder, split.
struct Place {
    std::string id;
    std::vector<std::string> filters;
    bool        cond = false;
    std::string text;   // after '?'
};

Place split(const std::string& inner) {
    Place p;
    const auto q = inner.find('?');
    std::string head = inner;
    if (q != std::string::npos) {
        p.cond = true;
        p.text = inner.substr(q + 1);
        head = inner.substr(0, q);
    }
    std::size_t at = 0;
    while (true) {
        const auto bar = head.find('|', at);
        const std::string part = head.substr(at, bar == std::string::npos ? std::string::npos : bar - at);
        if (at == 0) p.id = part; else p.filters.push_back(part);
        if (bar == std::string::npos) break;
        at = bar + 1;
    }
    return p;
}

// Every placeholder in a template: (begin, end, Place).
struct Found { std::size_t b, e; Place p; };
std::vector<Found> placeholders(const std::string& t, std::string* error) {
    std::vector<Found> out;
    std::size_t at = 0;
    while ((at = t.find("{{", at)) != std::string::npos) {
        const auto close = t.find("}}", at + 2);
        if (close == std::string::npos) {
            if (error) *error = "a {{ with no }}";
            return out;
        }
        out.push_back({at, close + 2, split(t.substr(at + 2, close - at - 2))});
        at = close + 2;
    }
    return out;
}

bool truthy(const std::string& v) { return !v.empty() && v != "false" && v != "0"; }

}  // namespace

std::optional<Grimoire> parse_grimoire(const std::string& text, std::string& error) {
    error.clear();
    nlohmann::json j;
    try { j = nlohmann::json::parse(text); }
    catch (const std::exception& e) { error = std::string("not valid JSON: ") + e.what(); return std::nullopt; }
    if (!j.is_object() || j.value("version", 0) != 1) { error = "not a version 1 recipe file"; return std::nullopt; }
    if (!j.contains("recipes") || !j["recipes"].is_array()) { error = "no \"recipes\" list"; return std::nullopt; }

    Grimoire g;
    g.version = 1;
    std::set<std::string> ids;
    for (const auto& rj : j["recipes"]) {
        Recipe r;
        r.id = str(rj, "id");
        r.title = str(rj, "title");
        r.intent = str(rj, "intent");
        r.category = str(rj, "category");
        r.tmpl = str(rj, "template");
        const std::string who = "recipe \"" + r.id + "\"";
        if (r.id.empty()) { error = "a recipe has no id"; return std::nullopt; }
        if (!ids.insert(r.id).second) { error = who + " is listed twice"; return std::nullopt; }
        if (r.title.empty() || r.tmpl.empty()) { error = who + " needs a title and a template"; return std::nullopt; }
        if (rj.contains("tools") && rj["tools"].is_array())
            for (const auto& t : rj["tools"]) if (t.is_string()) r.tools.push_back(t.get<std::string>());
        std::set<std::string> pids;
        if (rj.contains("params") && rj["params"].is_array()) {
            for (const auto& pj : rj["params"]) {
                Param p;
                p.id = str(pj, "id");
                p.label = str(pj, "label");
                p.def = str(pj, "default");
                p.help = str(pj, "help");
                p.optional = pj.value("optional", false);
                const auto k = kind_of(str(pj, "kind"));
                if (p.id.empty() || !k) { error = who + ": a parameter needs an id and a known kind"; return std::nullopt; }
                p.kind = *k;
                if (p.kind == ParamKind::Bool) p.optional = true;
                if (!pids.insert(p.id).second) { error = who + ": parameter \"" + p.id + "\" twice"; return std::nullopt; }
                if (p.label.empty()) p.label = p.id;
                r.params.push_back(std::move(p));
            }
        }
        std::string perr;
        for (const auto& f : placeholders(r.tmpl, &perr)) {
            if (!pids.contains(f.p.id)) { error = who + ": template uses unknown input \"" + f.p.id + "\""; return std::nullopt; }
            for (const auto& fl : f.p.filters)
                if (fl != "int" && fl != "sedre" && fl != "sedrep" && fl != "exts" && fl != "raw") {
                    error = who + ": unknown filter \"" + fl + "\"";
                    return std::nullopt;
                }
        }
        if (!perr.empty()) { error = who + ": " + perr; return std::nullopt; }
        g.recipes.push_back(std::move(r));
    }
    return g;
}

Values defaults(const Recipe& r) {
    Values v;
    for (const auto& p : r.params) v[p.id] = p.def;
    return v;
}

namespace {
struct Cat { const char* id; const char* title; };
constexpr Cat kCats[] = {
    {"planned", "Planned by Claude"}, {"mine", "My recipes"},
    {"text", "Text"}, {"files", "Files"}, {"archives", "Archives"},
    {"network", "Network"}, {"processes", "Processes"}, {"media", "Media"},
};
}  // namespace

int category_rank(const std::string& category) {
    for (std::size_t i = 0; i < std::size(kCats); ++i)
        if (category == kCats[i].id) return static_cast<int>(i);
    return static_cast<int>(std::size(kCats));
}

std::string category_title(const std::string& category) {
    for (const auto& c : kCats)
        if (category == c.id) return c.title;
    if (category.empty()) return "Other";
    std::string t = category;
    t[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
    return t;
}

std::vector<std::size_t> list_order(const Grimoire& g) {
    std::vector<std::size_t> order(g.recipes.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return category_rank(g.recipes[a].category) < category_rank(g.recipes[b].category);
    });
    return order;
}

std::string shell_quote(const std::string& s) {
    if (s.empty()) return "''";
    bool safe = true;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || std::string_view("_./-+:,@%").find(c) != std::string_view::npos))
            safe = false;
    return safe ? s : "'" + in_single_quotes(s) + "'";
}

std::string in_single_quotes(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out;
}

std::optional<std::string> assemble(const Recipe& r, const Values& in, std::string& error) {
    error.clear();
    Values v = defaults(r);
    for (const auto& [k, val] : in) v[k] = val;

    // Every required input present; numbers are numbers.
    for (const auto& p : r.params) {
        const auto& val = v[p.id];
        if (!p.optional && val.empty()) { error = "\"" + p.label + "\" is empty."; return std::nullopt; }
        if (p.kind == ParamKind::Number && !val.empty())
            for (const char c : val)
                if (!std::isdigit(static_cast<unsigned char>(c))) { error = "\"" + p.label + "\" must be a whole number."; return std::nullopt; }
    }
    const auto kind_of_id = [&](const std::string& id) {
        for (const auto& p : r.params) if (p.id == id) return p.kind;
        return ParamKind::Text;
    };

    std::string out;
    std::size_t last = 0;
    bool in_sq = false, in_dq = false;
    // Track the template's own quoting up to `upto`, from `from`.
    const auto walk = [&](std::size_t from, std::size_t upto) {
        for (std::size_t i = from; i < upto; ++i) {
            const char c = r.tmpl[i];
            if (in_sq) { if (c == '\'') in_sq = false; continue; }
            if (c == '\\') { ++i; continue; }
            if (c == '"') in_dq = !in_dq;
            else if (c == '\'' && !in_dq) in_sq = true;
        }
    };

    for (const auto& f : placeholders(r.tmpl, nullptr)) {
        walk(last, f.b);
        out += r.tmpl.substr(last, f.b - last);
        last = f.e;

        std::string val = v[f.p.id];
        const auto kind = kind_of_id(f.p.id);
        // A path that starts with '-' would read as a flag: make it ./-name.
        if ((kind == ParamKind::File || kind == ParamKind::Folder || kind == ParamKind::Save) &&
            !val.empty() && val.front() == '-')
            val = "./" + val;
        bool raw = false;   // a filter that writes finished bash (exts)
        for (const auto& fl : f.p.filters) {
            if (fl == "raw") {   // F6: a box holding a command as the person wrote it
                raw = true;
            } else if (fl == "exts") {
                // "mp4 mkv" -> \( -iname '*.mp4' -o -iname '*.mkv' \); empty -> nothing.
                std::vector<std::string> words;
                std::string w;
                for (const char c : val + " ") {
                    if (c == ' ' || c == ',' || c == '\t') { if (!w.empty()) words.push_back(w); w.clear(); }
                    else w += c;
                }
                std::string expr;
                for (auto e : words) {
                    while (!e.empty() && (e.front() == '*' || e.front() == '.')) e.erase(0, 1);
                    if (e.empty()) continue;
                    for (const char c : e)
                        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '+') {
                            error = "\"" + f.p.id + "\": a type is letters and digits, like mp4.";
                            return std::nullopt;
                        }
                    expr += (expr.empty() ? "" : " -o ") + std::string("-iname '*.") + e + "'";
                }
                val = expr.empty() ? std::string() : "\\( " + expr + " \\)";
                raw = true;
            } else if (fl == "int") {
                if (val.empty() || val.find_first_not_of("0123456789") != std::string::npos) {
                    error = "\"" + f.p.id + "\" must be a whole number.";
                    return std::nullopt;
                }
            } else if (fl == "sedre" || fl == "sedrep") {
                if (val.find('\n') != std::string::npos) { error = "\"" + f.p.id + "\" must be one line."; return std::nullopt; }
                const std::string_view special = fl == "sedre" ? "\\/.[]*^$" : "\\/&";
                std::string esc;
                for (const char c : val) {
                    if (special.find(c) != std::string_view::npos) esc += '\\';
                    esc += c;
                }
                val = esc;
            }
        }
        const auto safe = [&](const std::string& s) {
            if (in_sq) return in_single_quotes(s);
            if (in_dq) {
                std::string o;
                for (const char c : s) { if (c == '\\' || c == '"' || c == '$' || c == '`') o += '\\'; o += c; }
                return o;
            }
            return shell_quote(s);
        };
        if (f.p.cond) {
            if (truthy(val)) {
                std::string t;
                for (const char c : f.p.text) t += (c == '$') ? safe(val) : std::string(1, c);
                out += t;
            } else if (!out.empty() && out.back() == ' ' && last < r.tmpl.size() && r.tmpl[last] == ' ') {
                ++last;   // "grep {{i?-i}} x" without -i: one space, not two
            }
        } else if (raw) {
            if (!val.empty()) out += val;
            else if (!out.empty() && out.back() == ' ' && (last >= r.tmpl.size() || r.tmpl[last] == ' ' || r.tmpl[last] == '\n'))
                out.pop_back();   // nothing to add: no stray space either
        } else {
            out += safe(val);
        }
    }
    out += r.tmpl.substr(last);

    while (!out.empty() && out.back() == ' ') out.pop_back();
    return "#!/usr/bin/env bash\n# " + r.title + "\n" + out + "\n";
}

}  // namespace mage::model
