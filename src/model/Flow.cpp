#include "model/Flow.hpp"
#include "model/Catalog.hpp"
#include "model/Concept.hpp"
#include "model/Plan.hpp"
#include "model/Run.hpp"
#include "model/Script.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <cstring>
#include <map>
#include <sstream>
#include <regex>
#include <set>

using nlohmann::json;

namespace mage::model {

const NodeDef* NodeLibrary::find(const std::string& id) const {
    for (const auto& d : defs)
        if (d.id == id) return &d;
    return nullptr;
}

const Node* Flow::find(const std::string& id) const {
    for (const auto& n : nodes)
        if (n.id == id) return &n;
    return nullptr;
}

namespace {

std::string str(const json& j, const char* key) {
    return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string{};
}

std::optional<WireKind> wire_from(const std::string& s) {
    if (s == "text")  return WireKind::Text;
    if (s == "files") return WireKind::Files;
    if (s == "file")  return WireKind::File;
    return std::nullopt;
}
const char* wire_name(WireKind k) {
    return k == WireKind::Files ? "files" : k == WireKind::File ? "file" : "text";
}
// For a person: "... gives a list of files, but ... takes text."
const char* wire_words(WireKind k) {
    return k == WireKind::Files ? "a list of files" : k == WireKind::File ? "one file at a time" : "text";
}

// "{{word|sedre}}" -> "{{n3.word|sedre}}": every placeholder's id gets the prefix.
std::string namespaced(const std::string& t, const std::string& prefix) {
    std::string out;
    std::size_t at = 0;
    while (true) {
        const auto open = t.find("{{", at);
        if (open == std::string::npos) break;
        out += t.substr(at, open + 2 - at);
        out += prefix;
        at = open + 2;
    }
    out += t.substr(at);
    return out;
}

std::string slug(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!out.empty() && out.back() != '-') out += '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "untitled" : out;
}

// A box, named for a person: "“Keep lines with a pattern”".
std::string box_name(const Node& n, const NodeLibrary& lib) {
    const auto* d = lib.find(n.def);
    return "\xe2\x80\x9c" + (d ? d->title : n.def) + "\xe2\x80\x9d";
}

std::string lower_first(std::string s) {
    if (!s.empty()) s[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[0])));
    return s;
}

std::string value_of(const Node& n, const Param& p) {
    const auto it = n.values.find(p.id);
    return it != n.values.end() ? it->second : p.def;
}

}  // namespace

// ── The node library ────────────────────────────────────────────────────────

const std::vector<std::pair<std::string, std::string>>& box_groups() {
    static const std::vector<std::pair<std::string, std::string>> g = {
        {"text", "Text"},
        {"files", "Files and folders"},
        {"media", "Sound and video"},
        {"images", "Pictures"},
        {"documents", "Documents"},
        {"archives", "Archives"},
        {"data", "Data: JSON and CSV"},
        {"network", "Network"},
        {"system", "System"},
    };
    return g;
}

namespace {
bool known_group(const std::string& id) {
    for (const auto& [g, t] : box_groups()) if (g == id) return true;
    return false;
}
std::string group_of_category(const std::string& c) {
    if (c == "processes" || c == "build") return "system";
    return known_group(c) ? c : std::string();
}
}  // namespace

void merge_node_library(NodeLibrary& lib, const NodeLibrary& more, std::vector<std::string>& skipped) {
    for (const auto& d : more.defs) {
        if (lib.find(d.id)) { skipped.push_back(d.id); continue; }
        lib.defs.push_back(d);
    }
}

std::vector<const NodeDef*> find_boxes(const NodeLibrary& lib, const std::string& query) {
    const auto fold = [](std::string s) {
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    std::vector<std::string> words;
    {
        std::istringstream in(fold(query));
        for (std::string w; in >> w;) words.push_back(w);
    }
    std::vector<const NodeDef*> out;
    for (const auto& d : lib.defs) {
        if (d.raw) continue;
        std::string gt;
        for (const auto& [g, t] : box_groups()) if (g == d.group) gt = t;
        const std::string hay = fold(d.title + "\n" + d.what + "\n" + d.tool + "\n" + gt + "\n" + d.tmpl);
        if (std::all_of(words.begin(), words.end(), [&](const std::string& w) { return hay.find(w) != std::string::npos; }))
            out.push_back(&d);
    }
    return out;
}

std::optional<NodeLibrary> parse_node_library(const std::string& text, const Catalog* cat, std::string& error) {
    error.clear();
    json j;
    try { j = json::parse(text); }
    catch (const std::exception& e) { error = std::string("not valid JSON: ") + e.what(); return std::nullopt; }
    if (!j.is_object() || j.value("version", 0) != 1) { error = "not a version 1 node file"; return std::nullopt; }
    if (!j.contains("nodes") || !j["nodes"].is_array()) { error = "no \"nodes\" list"; return std::nullopt; }

    NodeLibrary lib;
    lib.version = 1;
    std::set<std::string> ids;
    for (const auto& nj : j["nodes"]) {
        NodeDef d;
        d.id = str(nj, "id");
        d.title = str(nj, "title");
        d.what = str(nj, "what");
        d.tool = str(nj, "tool");
        d.concept_id = str(nj, "concept");
        d.tmpl = str(nj, "template");
        const std::string who = "node \"" + d.id + "\"";
        if (d.id.empty()) { error = "a node has no id"; return std::nullopt; }
        if (!ids.insert(d.id).second) { error = who + " is listed twice"; return std::nullopt; }
        if (d.title.empty() || d.tmpl.empty()) { error = who + " needs a title and a template"; return std::nullopt; }

        const std::string kind = str(nj, "kind");
        if (kind == "source") d.kind = NodeKind::Source;
        else if (kind == "filter") d.kind = NodeKind::Filter;
        else if (kind == "sink") d.kind = NodeKind::Sink;
        else if (kind == "each") d.kind = NodeKind::Each;
        else if (kind == "step") d.kind = NodeKind::Step;
        else if (kind == "test") d.kind = NodeKind::Test;
        else { error = who + ": kind must be source, filter, sink, each, step or test"; return std::nullopt; }
        const std::string in = str(nj, "in"), out = str(nj, "out");
        if (!in.empty() && !(d.in = wire_from(in))) { error = who + ": \"in\" must be text or files"; return std::nullopt; }
        if (!out.empty() && !(d.out = wire_from(out))) { error = who + ": \"out\" must be text or files"; return std::nullopt; }
        if (d.kind == NodeKind::Source && (d.in || !d.out)) { error = who + ": a source has an out and no in"; return std::nullopt; }
        if (d.kind == NodeKind::Filter && (!d.in || !d.out)) { error = who + ": a filter has an in and an out"; return std::nullopt; }
        if (d.kind == NodeKind::Sink && (!d.in || d.out)) { error = who + ": a sink has an in and no out"; return std::nullopt; }
        if (d.kind == NodeKind::Each && (d.in != WireKind::Files || d.out != WireKind::File)) {
            error = who + ": a For each takes files and gives one file"; return std::nullopt;
        }
        if ((d.kind == NodeKind::Step || d.kind == NodeKind::Test) && (d.in != WireKind::File || d.out != WireKind::File)) {
            error = who + ": a step or an If takes one file and gives one file"; return std::nullopt;
        }
        if (d.kind != NodeKind::Step && d.kind != NodeKind::Test &&
            (d.in == WireKind::File || (d.out == WireKind::File && d.kind != NodeKind::Each))) {
            error = who + ": only a For each gives one file at a time"; return std::nullopt;
        }

        const std::string join = str(nj, "join");
        if (join == "redirect") d.join = Join::Redirect;
        else if (join.empty() || join == "pipe") d.join = Join::Pipe;
        else { error = who + ": join must be pipe or redirect"; return std::nullopt; }
        if (d.join == Join::Redirect && d.kind != NodeKind::Sink) { error = who + ": only a sink joins by redirect"; return std::nullopt; }
        d.raw = nj.value("raw", false);
        if (d.raw && (d.kind == NodeKind::Sink || d.out != WireKind::Text || (d.in && d.in != WireKind::Text))) {
            error = who + ": a raw box is a text source or a text filter"; return std::nullopt;
        }
        const bool builtin_ok = d.raw || d.kind == NodeKind::Each || d.kind == NodeKind::Step || d.kind == NodeKind::Test;
        if (d.tool.empty() && d.join != Join::Redirect && !builtin_ok) { error = who + " names no tool"; return std::nullopt; }
        if (!d.tool.empty() && cat && !cat->tool(d.tool)) {
            error = who + ": tool \"" + d.tool + "\" is not in the catalog";
            return std::nullopt;
        }

        // The rest is a recipe's: params, template, filters. Let the recipe
        // parser judge it, so a node and a recipe can never disagree.
        json rj = {{"version", 1},
                   {"recipes", json::array({{{"id", d.id}, {"title", d.title}, {"template", d.tmpl},
                                             {"params", nj.contains("params") ? nj["params"] : json::array()}}})}};
        std::string rerr;
        const auto g = parse_grimoire(rj.dump(), rerr);
        if (!g) { error = who + ": " + rerr; return std::nullopt; }
        d.params = g->recipes[0].params;
        // s022: the palette group.
        d.group = str(nj, "group");
        if (!d.group.empty() && !known_group(d.group)) { error = who + ": unknown group \"" + d.group + "\""; return std::nullopt; }
        if (d.group.empty() && cat && !d.tool.empty())
            if (const auto* t = cat->tool(d.tool)) d.group = group_of_category(t->category);
        if (d.group.empty())
            d.group = (d.in == WireKind::File || d.out == WireKind::Files || d.out == WireKind::File) ? "files" : "text";
        for (auto& p : d.params)   // a box shows its check boxes as set or not, never blank
            if (p.kind == ParamKind::Bool && p.def != "true") p.def = "false";
        lib.defs.push_back(std::move(d));
    }
    return lib;
}

// ── Checking ────────────────────────────────────────────────────────────────

std::vector<std::string> chain_order(const Flow& f) {
    if (f.nodes.empty()) return {};
    std::map<std::string, std::string> next, prev;
    std::set<std::string> known;
    for (const auto& n : f.nodes) known.insert(n.id);
    for (const auto& w : f.wires) {
        if (!known.contains(w.from) || !known.contains(w.to) || w.from == w.to) return {};
        if (!next.emplace(w.from, w.to).second) return {};
        if (!prev.emplace(w.to, w.from).second) return {};
    }
    std::vector<std::string> starts;
    for (const auto& n : f.nodes)
        if (!prev.contains(n.id)) starts.push_back(n.id);
    if (starts.size() != 1) return {};
    std::vector<std::string> order{starts[0]};
    std::set<std::string> seen{starts[0]};
    for (auto it = next.find(starts[0]); it != next.end(); it = next.find(it->second)) {
        if (!seen.insert(it->second).second) return {};
        order.push_back(it->second);
    }
    if (order.size() != f.nodes.size()) return {};
    return order;
}

// ── F4: the tree ────────────────────────────────────────────────────────────

namespace {
// Where the wire out of (id, port) goes; "" when nowhere.
std::string next_of(const Flow& f, const std::string& id, const std::string& port) {
    for (const auto& w : f.wires)
        if (w.from == id && w.port == port) return w.to;
    return {};
}
const Wire* wire_in(const Flow& f, const std::string& id) {
    for (const auto& w : f.wires) if (w.to == id) return &w;
    return nullptr;
}
const char* const kPorts[] = {"", "yes", "no"};
// Every box the wire(s) out of (id, port) go to, in the order they were drawn.
std::vector<std::string> nexts_of(const Flow& f, const std::string& id, const std::string& port) {
    std::vector<std::string> out;
    for (const auto& w : f.wires)
        if (w.from == id && w.port == port) out.push_back(w.to);
    return out;
}
// F7: a text output may feed more than one box (a branch: tee).
bool can_branch(const NodeDef& d) { return d.out == WireKind::Text && d.kind != NodeKind::Test; }
}  // namespace

std::vector<std::string> out_ports(const NodeDef& d) {
    if (!d.out) return {};
    if (d.kind == NodeKind::Test) return {"yes", "no"};
    return {""};
}

std::vector<std::string> walk_order(const Flow& f) {
    if (f.nodes.empty()) return {};
    std::set<std::string> known, fed;
    for (const auto& n : f.nodes) known.insert(n.id);
    for (const auto& w : f.wires) {   // more than one wire out (a branch) is check_flow's to judge
        if (!known.contains(w.from) || !known.contains(w.to) || w.from == w.to) return {};
        if (!fed.insert(w.to).second) return {};
    }
    std::vector<std::string> starts;
    for (const auto& n : f.nodes)
        if (!fed.contains(n.id)) starts.push_back(n.id);
    if (starts.size() != 1) return {};
    std::vector<std::string> order;
    std::set<std::string> seen;
    // Depth first; one box in each, so a box seen twice means a circle.
    std::vector<std::string> todo{starts[0]};
    while (!todo.empty()) {
        const std::string id = todo.back();
        todo.pop_back();
        if (!seen.insert(id).second) return {};
        order.push_back(id);
        for (int i = 2; i >= 0; --i) {   // pushed backwards: "" (in wire order), then yes, then no come off first
            std::vector<std::string> kids;
            for (const auto& w : f.wires)
                if (w.from == id && w.port == kPorts[i]) kids.push_back(w.to);
            for (auto k = kids.rbegin(); k != kids.rend(); ++k) todo.push_back(*k);
        }
    }
    if (order.size() != f.nodes.size()) return {};
    return order;
}

std::vector<std::string> pipeline_part(const Flow& f, const NodeLibrary& lib) {
    const auto order = walk_order(f);
    if (order.empty()) return {};
    std::vector<std::string> out;
    for (std::string id = order.front(); !id.empty(); id = next_of(f, id, "")) {
        const NodeDef* d = lib.find(f.find(id)->def);
        if (!d || d->kind == NodeKind::Each) break;
        out.push_back(id);
    }
    return out;
}

namespace {
using Piece = std::function<std::string(const Node&, const NodeDef&)>;

// The loop's body: one line per box, an If as if / then / else / fi.
// `marks` (a run inside Mage): a line on stderr before each box, so the page
// can show which box is working ("\036box n4").
std::string body_of(const Flow& f, const NodeLibrary& lib, const std::string& start, int depth, const Piece& piece,
                    bool marks = false) {
    const std::string ind(static_cast<std::size_t>(depth) * 4, ' ');
    if (start.empty()) return ind + ":\n";   // nothing to do yet: bash needs a command
    std::string out;
    for (std::string id = start; !id.empty();) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (marks) out += ind + "printf '\\036box %s\\n' " + id + " >&2\n";
        if (d.kind == NodeKind::Test) {
            out += ind + "if " + piece(n, d) + "; then\n";
            out += body_of(f, lib, next_of(f, id, "yes"), depth + 1, piece, marks);
            if (const auto no = next_of(f, id, "no"); !no.empty())
                out += ind + "else\n" + body_of(f, lib, no, depth + 1, piece, marks);
            out += ind + "fi\n";
            break;
        }
        // A box may take several lines (a media box names things first): indent each.
        const std::string text = piece(n, d);
        std::size_t at = 0;
        while (at <= text.size()) {
            const auto nl = text.find('\n', at);
            const std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
            out += (line.empty() ? std::string() : ind + line) + "\n";
            if (nl == std::string::npos) break;
            at = nl + 1;
        }
        id = next_of(f, id, "");
    }
    return out;
}

// The whole flow: the pipeline, then (when there is one) the loop it feeds.
// `piece` gives each box's own text -- its template for the recipe, its
// box_line for the shape.
// A box and everything after it in the pipeline. One way on: " | next".
// Several (a branch): " | tee -p >(branch) ... | main", the first-drawn wire
// staying the main line; a Save box on a branch writes with >(cat > file).
// Whether the main line from `id` ends in a Save box (so it prints nothing).
bool ends_saved(const Flow& f, const NodeLibrary& lib, std::string id) {
    for (auto k = nexts_of(f, id, ""); !k.empty(); k = nexts_of(f, id, "")) id = k[0];
    const NodeDef* d = lib.find(f.find(id)->def);
    return d && d->join == Join::Redirect;
}

std::string pipe_from(const Flow& f, const NodeLibrary& lib, const std::string& id, const Piece& piece, bool marks,
                      std::string& loop, bool& fd3) {
    const Node& n = *f.find(id);
    const NodeDef& d = *lib.find(n.def);
    if (d.kind == NodeKind::Each) {   // the pipeline ends; the loop reads it
        loop = piece(n, d) + "\n";
        if (marks) loop += "    printf '\\036file %s\\n' \"$file\" >&2\n";
        loop += body_of(f, lib, next_of(f, id, ""), 1, piece, marks) + "done";
        return {};
    }
    std::string out = piece(n, d);
    const auto kids = nexts_of(f, id, "");
    if (kids.empty()) return out;
    const auto join = [&](const std::string& k) {
        const NodeDef& dk = *lib.find(f.find(k)->def);
        return dk.join == Join::Redirect ? std::string(" ") : std::string(" | ");
    };
    if (kids.size() > 1) {
        out += " | tee -p";   // -p: a branch that stops early (head) does not stop the others
        for (std::size_t i = 1; i < kids.size(); ++i) {
            std::string sub;
            const std::string branch = pipe_from(f, lib, kids[i], piece, marks, sub, fd3);
            const bool sink = lib.find(f.find(kids[i])->def)->join == Join::Redirect;
            // Inside >( ) stdout is tee's -- the main line. A branch that prints
            // prints to fd 3, which the script points at the screen first.
            const bool prints = !ends_saved(f, lib, kids[i]);
            if (prints) fd3 = true;
            out += " >(" + std::string(sink ? "cat " : "") + branch + (prints ? " >&3" : "") + ")";
        }
    }
    std::string rest = pipe_from(f, lib, kids[0], piece, marks, loop, fd3);
    if (!loop.empty() && rest.empty()) return out + " |\n" + loop;
    return out + join(kids[0]) + rest;
}

// The whole flow: the pipeline, then (when there is one) the loop it feeds.
std::string compile_tree(const Flow& f, const NodeLibrary& lib, const Piece& piece, bool marks = false) {
    const auto order = walk_order(f);
    if (order.empty()) return {};
    std::string loop;
    bool fd3 = false;
    const std::string out = pipe_from(f, lib, order.front(), piece, marks, loop, fd3);
    if (out.empty()) return loop;   // a flow that starts with For each (check_flow refuses it)
    if (fd3) return "exec 3>&1   # fd 3 is the screen: branches print there\n" + out;
    return out;
}
}  // namespace

std::vector<FlowProblem> check_flow(const Flow& f, const NodeLibrary& lib) {
    std::vector<FlowProblem> out;
    const auto bad = [&](const std::string& node, std::string words) { out.push_back({node, std::move(words), true}); };

    if (f.nodes.empty()) { bad("", "The flow is empty. Start with a source, like Read a file."); return out; }

    std::set<std::string> ids;
    for (const auto& n : f.nodes) {
        if (n.id.empty()) bad("", "A box has no id.");
        else if (!ids.insert(n.id).second) bad(n.id, "Two boxes share the id \"" + n.id + "\".");
        if (!lib.find(n.def)) bad(n.id, "A box uses \"" + n.def + "\", which Mage does not know.");
    }
    std::map<std::string, int> ins, outs;
    for (const auto& w : f.wires) {
        const Node* a = f.find(w.from);
        const Node* b = f.find(w.to);
        if (!a || !b) { bad(a ? w.from : w.to, "A wire goes to a box that is not there."); continue; }
        if (w.from == w.to) { bad(w.from, box_name(*a, lib) + " is wired to itself."); continue; }
        const NodeDef* da = lib.find(a->def);
        const NodeDef* db = lib.find(b->def);
        if (da && da->kind == NodeKind::Test && w.port != "yes" && w.port != "no")
            bad(w.from, "A wire out of " + box_name(*a, lib) + " must leave by its yes or its no side.");
        else if (da && da->kind != NodeKind::Test && !w.port.empty())
            bad(w.from, box_name(*a, lib) + " has only one way out.");
        if (++outs[w.from + '\x1f' + w.port] == 2 && !(da && can_branch(*da) && w.port.empty()))
            bad(w.from, box_name(*a, lib) + " has two wires going out" +
                            (w.port.empty() ? std::string("; for now a chain has one.") : " of its " + w.port + " side."));
        if (++ins[w.to] == 2) bad(w.to, box_name(*b, lib) + " has two wires coming in; a box takes one.");
        if (!da || !db) continue;
        if (!da->out) bad(w.from, box_name(*a, lib) + " is the end of a chain; nothing can come after it.");
        if (!db->in) bad(w.to, box_name(*b, lib) + " is a source; it can only come first.");
        if (da->out && db->in && *da->out != *db->in)
            bad(w.to, box_name(*a, lib) + " gives " + wire_words(*da->out) + ", but " + box_name(*b, lib) +
                          " takes " + wire_words(*db->in) + ".");
        else if (da->out && w.kind != *da->out)
            bad(w.to, "The wire into " + box_name(*b, lib) + " carries the wrong kind of data.");
    }
    if (!out.empty()) return out;

    const auto order = walk_order(f);
    if (order.empty()) {
        const bool all_fed = std::all_of(f.nodes.begin(), f.nodes.end(), [&](const Node& n) { return ins[n.id] > 0; });
        bad("", all_fed ? "The wires go round in a circle; a chain needs a start."
                        : "Not every box is wired into one chain.");
        return out;
    }
    const Node& first = *f.find(order.front());
    if (lib.find(first.def)->kind != NodeKind::Source)
        bad(first.id, "A flow starts with a source, like Read a file; " + box_name(first, lib) + " needs something to read.");
    if (!out.empty()) return out;

    // Fields: empty required ones are asked for later; bad numbers are not.
    for (const auto& id : order) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        for (const auto& [k, v] : n.values) {
            (void)v;
            if (std::none_of(d.params.begin(), d.params.end(), [&](const Param& p) { return p.id == k; }))
                bad(id, box_name(n, lib) + " has a field \"" + k + "\" it does not use.");
        }
        for (const auto& p : d.params) {
            const std::string v = value_of(n, p);
            if (p.kind == ParamKind::Number && !v.empty() && v.find_first_not_of("0123456789") != std::string::npos)
                bad(id, box_name(n, lib) + ": \"" + p.label + "\" must be a whole number.");
        }
    }
    for (const auto& id : order) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (d.kind == NodeKind::Each && next_of(f, id, "").empty())
            out.push_back({id, box_name(n, lib) + " has nothing after it yet: wire in what to do to each file.", false});
        if (d.kind == NodeKind::Test && next_of(f, id, "yes").empty() && next_of(f, id, "no").empty())
            out.push_back({id, box_name(n, lib) + " has nothing on its yes or its no side yet.", false});
        for (const auto& p : d.params)
            if (!p.optional && value_of(n, p).empty())
                out.push_back({id, box_name(n, lib) + ": \"" + p.label + "\" is empty.", false});
    }
    return out;
}

// ── Compiling ───────────────────────────────────────────────────────────────

FlowResult flow_to_recipe(const Flow& f, const NodeLibrary& lib) {
    FlowResult res;
    for (const auto& p : check_flow(f, lib))
        if (p.blocking) { res.error = p.words; return res; }

    Recipe r;
    r.title = f.title.empty() ? "Untitled flow" : f.title;
    for (auto& c : r.title)   // the title becomes a "# ..." line: one line
        if (c == '\n' || c == '\r') c = ' ';
    r.id = "flow-" + slug(r.title);
    r.category = "flows";
    std::string intent;
    int step = 0;
    for (const auto& id : walk_order(f)) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        ++step;
        const std::string prefix = n.id + ".";
        intent += intent.empty() ? d.title : ", then " + lower_first(d.title);
        if (!d.tool.empty() && std::find(r.tools.begin(), r.tools.end(), d.tool) == r.tools.end())
            r.tools.push_back(d.tool);
        for (const auto& p : d.params) {
            Param q = p;
            q.id = prefix + p.id;
            q.label = std::to_string(step) + ". " + d.title + ": " + p.label;
            q.def = value_of(n, p);
            r.params.push_back(std::move(q));
        }
    }
    r.intent = intent + ".";
    r.tmpl = compile_tree(f, lib, [](const Node& n, const NodeDef& d) { return namespaced(d.tmpl, n.id + "."); });

    std::string err;
    const auto g = parse_grimoire(encode_grimoire({r}), err);
    if (!g || g->recipes.size() != 1) { res.error = "The flow did not check out: " + err; return res; }
    res.recipe = g->recipes[0];

    // What a learner should know before running it (as for a plan).
    Values sample = defaults(*res.recipe);
    for (const auto& p : res.recipe->params)
        if (sample[p.id].empty())
            sample[p.id] = p.kind == ParamKind::Number ? "1" : p.kind == ParamKind::Bool ? "true" : "x";
    if (const auto script = assemble(*res.recipe, sample, err)) {
        const LexParser lp;
        for (const auto& dg : dangers(*script, lp.parse(*script)))
            res.notes.push_back("It uses " + dg.what + ": " + dg.why + ".");
    }
    return res;
}

std::optional<std::string> flow_script(const Flow& f, const NodeLibrary& lib, std::string& error) {
    const auto res = flow_to_recipe(f, lib);
    if (!res.recipe) { error = res.error; return std::nullopt; }
    return assemble(*res.recipe, defaults(*res.recipe), error);
}

std::optional<std::string> flow_run_script(const Flow& f, const NodeLibrary& lib, std::string& error) {
    auto res = flow_to_recipe(f, lib);
    if (!res.recipe) { error = res.error; return std::nullopt; }
    res.recipe->tmpl = compile_tree(f, lib, [](const Node& n, const NodeDef& d) { return namespaced(d.tmpl, n.id + "."); },
                                    true);
    return assemble(*res.recipe, defaults(*res.recipe), error);
}

std::string flow_shape(const Flow& f, const NodeLibrary& lib) {
    for (const auto& n : f.nodes)
        if (!lib.find(n.def)) return {};
    const std::string body = compile_tree(f, lib, [](const Node& n, const NodeDef& d) { return box_line(n, d); });
    if (body.empty()) return {};
    std::string title = f.title.empty() ? "Untitled flow" : f.title;
    for (auto& c : title) if (c == '\n' || c == '\r') c = ' ';
    return "#!/usr/bin/env bash\n# " + title + "\n" + body + "\n";
}

// ── JSON ────────────────────────────────────────────────────────────────────

std::string encode_flow(const Flow& f) {
    using ojson = nlohmann::ordered_json;   // version first, as a person would write it
    ojson j = {{"version", 1}, {"title", f.title}, {"nodes", ojson::array()}, {"wires", ojson::array()}};
    for (const auto& n : f.nodes) {
        ojson vals = ojson::object();
        for (const auto& [k, v] : n.values) vals[k] = v;
        j["nodes"].push_back({{"id", n.id}, {"def", n.def}, {"values", vals}, {"x", n.x}, {"y", n.y}, {"note", n.note}, {"open", n.open}});
    }
    for (const auto& w : f.wires)
    {
        ojson wj = {{"from", w.from}, {"to", w.to}, {"kind", wire_name(w.kind)}};
        if (!w.port.empty()) wj["port"] = w.port;
        j["wires"].push_back(wj);
    }
    return j.dump(2);
}

std::optional<Flow> parse_flow(const std::string& text, std::string& error) {
    error.clear();
    json j;
    try { j = json::parse(text); }
    catch (const std::exception&) { error = "This is not a flow file (not JSON)."; return std::nullopt; }
    if (!j.is_object() || j.value("version", 0) != 1) { error = "This is not a version 1 flow file."; return std::nullopt; }
    if (!j.contains("nodes") || !j["nodes"].is_array()) { error = "The flow file has no boxes list."; return std::nullopt; }
    Flow f;
    f.title = str(j, "title");
    for (const auto& nj : j["nodes"]) {
        if (!nj.is_object()) { error = "A box in the flow file is not readable."; return std::nullopt; }
        Node n;
        n.id = str(nj, "id");
        n.def = str(nj, "def");
        n.note = str(nj, "note");
        if (n.id.empty() || n.def.empty()) { error = "A box in the flow file has no id or kind."; return std::nullopt; }
        if (nj.contains("x") && nj["x"].is_number()) n.x = nj["x"].get<double>();
        if (nj.contains("y") && nj["y"].is_number()) n.y = nj["y"].get<double>();
        if (nj.contains("open") && nj["open"].is_boolean()) n.open = nj["open"].get<bool>();
        if (nj.contains("values") && nj["values"].is_object())
            for (const auto& [k, v] : nj["values"].items()) {
                if (!v.is_string()) { error = "Box \"" + n.id + "\": the field \"" + k + "\" is not text."; return std::nullopt; }
                n.values[k] = v.get<std::string>();
            }
        f.nodes.push_back(std::move(n));
    }
    if (j.contains("wires") && j["wires"].is_array())
        for (const auto& wj : j["wires"]) {
            Wire w;
            w.from = str(wj, "from");
            w.to = str(wj, "to");
            const auto k = wire_from(str(wj, "kind").empty() ? "text" : str(wj, "kind"));
            if (w.from.empty() || w.to.empty() || !k) { error = "A wire in the flow file is not readable."; return std::nullopt; }
            w.kind = *k;
            w.port = str(wj, "port");
            if (!w.port.empty() && w.port != "yes" && w.port != "no") { error = "A wire in the flow file has an unknown side."; return std::nullopt; }
            f.wires.push_back(std::move(w));
        }
    return f;
}

std::optional<std::vector<Flow>> parse_flow_examples(const std::string& text, std::string& error) {
    error.clear();
    json j;
    try { j = json::parse(text); }
    catch (const std::exception& e) { error = std::string("not valid JSON: ") + e.what(); return std::nullopt; }
    if (!j.is_object() || j.value("version", 0) != 1 || !j.contains("examples") || !j["examples"].is_array()) {
        error = "not a version 1 examples file";
        return std::nullopt;
    }
    std::vector<Flow> out;
    for (const auto& ej : j["examples"]) {
        auto f = parse_flow(ej.dump(), error);
        if (!f) { error = "example " + std::to_string(out.size() + 1) + ": " + error; return std::nullopt; }
        out.push_back(std::move(*f));
    }
    return out;
}

// ── The stack ───────────────────────────────────────────────────────────────

namespace {

// The boxes in stack order: the chain when there is one, else as listed.
std::vector<Node> stacked(const Flow& f) {
    const auto order = chain_order(f);
    if (order.empty()) return f.nodes;
    std::vector<Node> out;
    for (const auto& id : order) out.push_back(*f.find(id));
    return out;
}

// One wire between each pair, of the upper box's out kind; boxes laid out top down.
Flow restack(const Flow& f, std::vector<Node> nodes, const NodeLibrary& lib) {
    Flow g;
    g.version = f.version;
    g.title = f.title;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        nodes[i].x = 0;
        nodes[i].y = static_cast<double>(i);
        if (i > 0) {
            const NodeDef* d = lib.find(nodes[i - 1].def);
            g.wires.push_back({nodes[i - 1].id, nodes[i].id, d && d->out ? *d->out : WireKind::Text});
        }
    }
    g.nodes = std::move(nodes);
    return g;
}

std::string next_id(const Flow& f) {
    int n = 1;
    while (f.find("n" + std::to_string(n))) ++n;
    return "n" + std::to_string(n);
}

}  // namespace

Flow stack_insert(const Flow& f, const NodeLibrary& lib, std::size_t at, const std::string& def, std::string* new_id) {
    auto nodes = stacked(f);
    Node n;
    n.id = next_id(f);
    n.def = def;
    if (const NodeDef* d = lib.find(def))
        for (const auto& p : d->params) n.values[p.id] = p.def;
    if (new_id) *new_id = n.id;
    nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(std::min(at, nodes.size())), std::move(n));
    return restack(f, std::move(nodes), lib);
}

Flow stack_append(const Flow& f, const NodeLibrary& lib, const std::string& def, std::string* new_id) {
    return stack_insert(f, lib, f.nodes.size(), def, new_id);
}

Flow stack_remove(const Flow& f, const NodeLibrary& lib, const std::string& node) {
    auto nodes = stacked(f);
    std::erase_if(nodes, [&](const Node& n) { return n.id == node; });
    return restack(f, std::move(nodes), lib);
}

Flow stack_move(const Flow& f, const NodeLibrary& lib, const std::string& node, std::size_t to) {
    auto nodes = stacked(f);
    const auto it = std::find_if(nodes.begin(), nodes.end(), [&](const Node& n) { return n.id == node; });
    if (it == nodes.end()) return f;
    Node moved = *it;
    nodes.erase(it);
    nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(std::min(to, nodes.size())), std::move(moved));
    return restack(f, std::move(nodes), lib);
}

Flow set_value(const Flow& f, const std::string& node, const std::string& param, const std::string& value) {
    Flow g = f;
    for (auto& n : g.nodes)
        if (n.id == node) n.values[param] = value;
    return g;
}

Flow make_chain(const NodeLibrary& lib, const std::string& title,
                const std::vector<std::pair<std::string, Values>>& boxes) {
    Flow f;
    f.title = title;
    for (const auto& [def, vals] : boxes) {
        std::string id;
        f = stack_append(f, lib, def, &id);
        for (const auto& [k, v] : vals) f = set_value(f, id, k, v);
    }
    return f;
}

// ── F2 helpers ──────────────────────────────────────────────────────────────

std::string box_line(const Node& n, const NodeDef& d) {
    Recipe r;
    r.title = d.title;
    r.tmpl = d.tmpl;
    Values v;
    for (const auto& p : d.params) {
        Param q = p;
        q.optional = true;   // shown, never refused: an empty field becomes its NAME
        std::string val = value_of(n, p);
        if (val.empty() && !p.optional) {
            for (const char c : p.id) val += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        if (p.kind == ParamKind::Number && val.find_first_not_of("0123456789") != std::string::npos)
            val = p.def.empty() ? "1" : p.def;
        if (p.kind == ParamKind::Number) q.kind = ParamKind::Text;
        v[p.id] = val;
        r.params.push_back(std::move(q));
    }
    std::string err;
    const auto script = assemble(r, v, err);
    if (!script) return d.tmpl;
    // "#!/usr/bin/env bash\n# title\n<line>\n" -> the line
    std::string line = *script;
    for (int i = 0; i < 2; ++i) line.erase(0, line.find('\n') + 1);
    while (!line.empty() && line.back() == '\n') line.pop_back();
    return line;
}

std::vector<std::size_t> preview_stages(const Flow& f, const NodeLibrary& lib) {
    std::vector<std::size_t> out;
    std::size_t stage = 0;
    bool first = true;
    for (const auto& id : pipeline_part(f, lib)) {
        const NodeDef* d = lib.find(f.find(id)->def);
        if (!first && !(d && d->join == Join::Redirect)) ++stage;
        first = false;
        out.push_back(stage);
    }
    return out;
}

// ── F3: the canvas ──────────────────────────────────────────────────────────


Flow add_node(const Flow& f, const NodeLibrary& lib, const std::string& def, double x, double y, std::string* new_id) {
    const NodeDef* d = lib.find(def);
    if (!d) return f;
    Flow g = f;
    Node n;
    n.id = next_id(f);
    n.def = def;
    n.x = x;
    n.y = y;
    for (const auto& p : d->params) n.values[p.id] = p.def;
    if (new_id) *new_id = n.id;
    g.nodes.push_back(std::move(n));
    return g;
}

bool can_connect(const Flow& f, const NodeLibrary& lib, const std::string& from, const std::string& to, std::string* why,
                 const std::string& port) {
    const auto no = [&](const std::string& w) { if (why) *why = w; return false; };
    const Node* a = f.find(from);
    const Node* b = f.find(to);
    if (!a || !b) return no("That box is not there.");
    if (from == to) return no("A box cannot feed itself.");
    const NodeDef* da = lib.find(a->def);
    const NodeDef* db = lib.find(b->def);
    if (!da || !db) return no("Mage does not know one of these boxes.");
    if (!da->out) return no(box_name(*a, lib) + " is the end of a chain; nothing comes out of it.");
    if (da->kind == NodeKind::Test && port != "yes" && port != "no")
        return no("Wire " + box_name(*a, lib) + " from its yes side or its no side.");
    if (da->kind != NodeKind::Test && !port.empty()) return no(box_name(*a, lib) + " has only one way out.");
    if (!db->in) return no(box_name(*b, lib) + " is a source; nothing goes into it.");
    if (*da->out != *db->in)
        return no(box_name(*a, lib) + " gives " + wire_words(*da->out) + ", but " + box_name(*b, lib) + " takes " +
                  wire_words(*db->in) + ".");
    // A circle: some box downstream of `to` is `from`.
    std::set<std::string> seen;
    std::vector<std::string> todo{to};
    while (!todo.empty()) {
        const std::string id = todo.back();
        todo.pop_back();
        if (id == from) return no("That wire would make a circle.");
        if (!seen.insert(id).second) continue;
        for (const auto& w : f.wires)
            if (w.from == id) todo.push_back(w.to);
    }
    return true;
}

Flow connect(const Flow& f, const NodeLibrary& lib, const std::string& from, const std::string& to, std::string* why,
             const std::string& port) {
    if (!can_connect(f, lib, from, to, why, port)) return f;
    Flow g = f;
    // A text output keeps its other wires (a new one is a branch); any other
    // kind has one wire out, so the new one replaces it.
    const bool branch = can_branch(*lib.find(f.find(from)->def));
    std::erase_if(g.wires, [&](const Wire& w) { return (!branch && w.from == from && w.port == port) || w.to == to; });
    g.wires.push_back({from, to, *lib.find(f.find(from)->def)->out, port});
    return g;
}

Flow disconnect(const Flow& f, const std::string& from, const std::string& to) {
    Flow g = f;
    std::erase_if(g.wires, [&](const Wire& w) { return w.from == from && w.to == to; });
    return g;
}

Flow insert_after(const Flow& f, const NodeLibrary& lib, const std::string& after, const std::string& def,
                  double x, double y, std::string* new_id, const std::string& port_in) {
    std::string id;
    Flow g = add_node(f, lib, def, x, y, &id);
    if (id.empty()) return f;
    if (new_id) *new_id = id;
    std::string port = port_in;
    if (const Node* a = f.find(after); a && port.empty())
        if (const NodeDef* da = lib.find(a->def); da && da->kind == NodeKind::Test)
            port = next_of(f, after, "yes").empty() || !next_of(f, after, "no").empty() ? "yes" : "no";
    const std::string next = next_of(g, after, port);
    if (!can_connect(g, lib, after, id, nullptr, port)) return g;   // placed, not wired
    g = connect(g, lib, after, id, nullptr, port);
    // What it pushed aside hangs on after it (an If passes it on by yes).
    const NodeDef* dn = lib.find(def);
    const std::string on = dn && dn->kind == NodeKind::Test ? "yes" : "";
    if (!next.empty() && can_connect(g, lib, id, next, nullptr, on)) g = connect(g, lib, id, next, nullptr, on);
    return g;
}

Flow add_branch(const Flow& f, const NodeLibrary& lib, const std::string& from, const std::string& def, double x, double y,
                std::string* new_id, const std::string& port) {
    const Node* a = f.find(from);
    const NodeDef* da = a ? lib.find(a->def) : nullptr;
    if (!da || !can_branch(*da) || !port.empty() || next_of(f, from, "").empty())
        return insert_after(f, lib, from, def, x, y, new_id, port);
    std::string id;
    Flow g = add_node(f, lib, def, x, y, &id);
    if (id.empty()) return f;
    if (new_id) *new_id = id;
    if (can_connect(g, lib, from, id)) g = connect(g, lib, from, id);
    return g;
}

Flow remove_node(const Flow& f, const NodeLibrary& lib, const std::string& id) {
    const Wire* in = wire_in(f, id);
    const std::string prev = in ? in->from : std::string(), prev_port = in ? in->port : std::string();
    std::vector<std::string> nexts;
    for (const auto& w : f.wires)
        if (w.from == id) nexts.push_back(w.to);
    Flow g = f;
    std::erase_if(g.nodes, [&](const Node& n) { return n.id == id; });
    std::erase_if(g.wires, [&](const Wire& w) { return w.from == id || w.to == id; });
    // The chain heals when there was one way on; an If with both sides wired leaves them loose.
    if (!prev.empty() && nexts.size() == 1 && can_connect(g, lib, prev, nexts[0], nullptr, prev_port))
        g = connect(g, lib, prev, nexts[0], nullptr, prev_port);
    return g;
}

Flow move_node(const Flow& f, const std::string& id, double x, double y) {
    Flow g = f;
    for (auto& n : g.nodes)
        if (n.id == id) { n.x = std::max(0.0, x); n.y = std::max(0.0, y); }
    return g;
}

Flow set_open(const Flow& f, const std::string& id, bool open) {
    Flow g = f;
    for (auto& n : g.nodes)
        if (n.id == id) n.open = open;
    return g;
}

Flow make_room(const Flow& f, const std::string& id, double dx) {
    const Node* me = f.find(id);
    if (!me) return f;
    // The nearest box to the right on about this row: is there room already?
    double nearest = 1e18;
    for (const auto& n : f.nodes)
        if (n.id != id && n.x > me->x && std::abs(n.y - me->y) < 200) nearest = std::min(nearest, n.x);
    const double need = me->x + kTileStep + dx;
    Flow g = f;
    if (nearest < need) {
        const double shift = need - nearest;
        for (auto& n : g.nodes)
            if (n.id != id && n.x > me->x && std::abs(n.y - me->y) < 200) n.x += shift;
    }
    // An open tile is taller too: a box just below it, in its column (an If's
    // no side), moves down out of the way.
    double below = 1e18;
    for (const auto& n : g.nodes)
        if (n.id != id && n.y > me->y && std::abs(n.x - me->x) < kTileStep / 2) below = std::min(below, n.y);
    if (below < me->y + kOpenTall) {
        const double down = me->y + kOpenTall - below;
        for (auto& n : g.nodes)
            if (n.id != id && n.y >= below && n.x > me->x - kTileStep / 2) n.y += down;
    }
    return g;
}

std::vector<const NodeDef*> fits_after(const NodeLibrary& lib, std::optional<WireKind> kind) {
    std::vector<const NodeDef*> out;
    for (const auto& d : lib.defs)
        if (d.in == kind && !d.raw) out.push_back(&d);
    return out;
}

bool needs_layout(const Flow& f) {
    if (f.nodes.size() < 2) return false;
    for (const auto& n : f.nodes)
        if (n.x != 0) return false;
    return true;   // every box in one column at x = 0: a stack
}

Flow auto_layout(const Flow& f, const std::function<double(const std::string&)>& height,
                 const std::function<double(const std::string&)>& width) {
    Flow g = f;
    std::map<std::string, std::pair<int, int>> at;   // id -> column, row
    int rows = 0;
    const auto order = walk_order(f);
    if (!order.empty()) {
        // Left to right along each way; an If's no side starts a row below its yes side.
        std::function<int(const std::string&, int, int)> lay = [&](const std::string& id, int col, int row) {
            at[id] = {col, row};
            int last = row;
            const auto ons = nexts_of(f, id, "");
            for (std::size_t i = 0; i < ons.size(); ++i)   // a branch starts a row below what is there
                last = std::max(last, lay(ons[i], col + 1, i == 0 ? row : last + 1));
            const std::string yes = next_of(f, id, "yes"), no = next_of(f, id, "no");
            if (!yes.empty()) last = std::max(last, lay(yes, col + 1, row));
            if (!no.empty()) last = std::max(last, lay(no, col + 1, yes.empty() ? row : last + 1));
            return last;
        };
        rows = lay(order.front(), 0, 0) + 1;
    }
    int lc = 0;
    for (const auto& n : f.nodes)
        if (!at.contains(n.id)) at[n.id] = {lc++, rows};
    // s021: a row is as tall as its tallest box and a column as wide as its
    // widest (an open box shows its fields), so an open box covers no other.
    int cols = 0;
    for (const auto& [id, cr] : at) cols = std::max(cols, cr.first + 1);
    std::vector<double> tall(static_cast<std::size_t>(rows) + 1, 0.0), wide(static_cast<std::size_t>(cols), 0.0);
    for (const auto& n : f.nodes) {
        const auto [c, r] = at[n.id];
        const double h = height ? height(n.id) : -1, w = width ? width(n.id) : -1;
        tall[static_cast<std::size_t>(r)] = std::max(tall[static_cast<std::size_t>(r)], h > 0 ? h : n.open ? kOpenTall : kTileRow);
        wide[static_cast<std::size_t>(c)] = std::max(wide[static_cast<std::size_t>(c)], w > 0 ? w : 0.0);
    }
    std::vector<double> top(tall.size(), 40.0), left(wide.size(), 40.0);
    for (std::size_t i = 1; i < tall.size(); ++i) top[i] = top[i - 1] + std::max(kBranchRow, tall[i - 1] + 50);
    for (std::size_t i = 1; i < wide.size(); ++i) left[i] = left[i - 1] + std::max(kTileStep, wide[i - 1] + 40);
    for (auto& n : g.nodes) {
        const auto [c, r] = at[n.id];
        n.x = left[static_cast<std::size_t>(c)];
        n.y = top[static_cast<std::size_t>(r)];
    }
    return g;
}

// ── F6: a pipeline as a flow ────────────────────────────────────────────────

namespace {

struct Word { std::string text; bool special = false; };

// Shell words, unquoted. Null when the text has more than words (; & | < > ( )
// or a backtick) or a quote is not closed. `special`: the word had an
// unquoted $ * ? [ { ~ or a quoted $ / backtick -- bash would change it.
std::optional<std::vector<Word>> shell_words(const std::string& s) {
    std::vector<Word> out;
    Word cur;
    bool in_word = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n') {
            if (in_word) { out.push_back(cur); cur = {}; in_word = false; }
            continue;
        }
        in_word = true;
        if (c == '\'') {
            const auto e = s.find('\'', i + 1);
            if (e == std::string::npos) return std::nullopt;
            cur.text += s.substr(i + 1, e - i - 1);
            i = e;
            continue;
        }
        if (c == '"') {
            std::size_t j = i + 1;
            for (; j < s.size() && s[j] != '"'; ++j) {
                if (s[j] == '\\' && j + 1 < s.size() && std::strchr("\\\"$`", s[j + 1])) { cur.text += s[++j]; continue; }
                if (s[j] == '$' || s[j] == '`') cur.special = true;
                cur.text += s[j];
            }
            if (j >= s.size()) return std::nullopt;
            i = j;
            continue;
        }
        if (c == '\\') { if (i + 1 < s.size()) cur.text += s[++i]; continue; }
        if (std::strchr(";&|<>()`", c)) return std::nullopt;
        if (std::strchr("$*?[{~", c)) cur.special = true;
        cur.text += c;
    }
    if (in_word) out.push_back(cur);
    return out;
}

struct Slot { std::string id; std::vector<std::string> filters; };
struct Item {
    std::vector<std::string> pats;     // words, with \x01N\x02 where slot N goes
    bool        optional = false;
    std::string cond;                  // the {{id?TEXT}} this item is
    bool        cond_bool = false;     // its input is a check box
    bool        cond_value = false;    // TEXT holds the input ($)
};

bool pure_slot(const std::string& p) { return p.size() >= 3 && p.front() == '\x01' && p.back() == '\x02' && p.find('\x01', 1) == std::string::npos; }
bool has_slot(const std::string& p) { return p.find('\x01') != std::string::npos; }

// A def's template as items, or nullopt when it cannot be matched word by word.
std::optional<std::pair<std::vector<Item>, std::vector<Slot>>> template_items(const NodeDef& d) {
    std::vector<Slot> slots;
    std::vector<Item> items;
    std::string t;
    struct Cond { std::string id, text; };
    std::map<std::size_t, Cond> conds;   // slot -> its {{id?TEXT}}
    std::size_t at = 0;
    while (true) {
        const auto open = d.tmpl.find("{{", at);
        if (open == std::string::npos) { t += d.tmpl.substr(at); break; }
        const auto close = d.tmpl.find("}}", open);
        if (close == std::string::npos) return std::nullopt;
        t += d.tmpl.substr(at, open - at);
        const std::string inner = d.tmpl.substr(open + 2, close - open - 2);
        const std::size_t k = slots.size();
        if (const auto q = inner.find('?'); q != std::string::npos) {
            conds[k] = {inner.substr(0, q), inner.substr(q + 1)};
            slots.push_back({inner.substr(0, q), {}});
        } else {
            Slot sl;
            std::size_t b = 0;
            for (std::size_t e = 0; e <= inner.size(); ++e)
                if (e == inner.size() || inner[e] == '|') {
                    (sl.id.empty() ? sl.id : sl.filters.emplace_back()) = inner.substr(b, e - b);
                    b = e + 1;
                }
            for (const auto& fl : sl.filters)
                if (fl == "exts" || fl == "raw") return std::nullopt;
            slots.push_back(sl);
        }
        t += "\x01" + std::to_string(k) + "\x02";
        at = close + 2;
    }
    const auto words = shell_words(t);
    if (!words) return std::nullopt;
    for (const auto& w : *words) {
        if (pure_slot(w.text)) {
            const std::size_t k = std::stoul(w.text.substr(1, w.text.size() - 2));
            if (const auto c = conds.find(k); c != conds.end()) {
                Item it;
                it.optional = true;
                it.cond = c->second.id;
                const Param* p = nullptr;
                for (const auto& q : d.params) if (q.id == it.cond) p = &q;
                it.cond_bool = p && p->kind == ParamKind::Bool;
                const auto tw = shell_words(c->second.text);
                if (!tw) return std::nullopt;
                for (const auto& x : *tw) {
                    std::string pat;
                    for (const char ch : x.text) {
                        if (ch == '$') {
                            const std::size_t v = slots.size();
                            slots.push_back({it.cond, {}});
                            pat += "\x01" + std::to_string(v) + "\x02";
                            it.cond_value = true;
                        } else pat += ch;
                    }
                    it.pats.push_back(pat);
                }
                items.push_back(std::move(it));
                continue;
            }
        } else if (w.text.find('\x01') != std::string::npos) {
            for (const auto& [k, c] : conds)
                if (w.text.find("\x01" + std::to_string(k) + "\x02") != std::string::npos) return std::nullopt;
        }
        Item it;
        it.pats.push_back(w.text);
        it.optional = w.text == "--";   // people often leave the -- out
        items.push_back(std::move(it));
    }
    return std::make_pair(std::move(items), std::move(slots));
}

std::string regex_escape(const std::string& s) {
    std::string o;
    for (const char c : s) {
        if (std::strchr(".^$|()[]{}*+?\\", c)) o += '\\';
        o += c;
    }
    return o;
}

bool match_word(const std::string& pat, const Word& w, const std::vector<Slot>& slots, Values& v) {
    if (!has_slot(pat)) return !w.special && pat == w.text;
    if (w.special) return false;   // a $var or a glob would become literal text in a field
    std::string re;
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < pat.size();) {
        if (pat[i] == '\x01') {
            const auto e = pat.find('\x02', i);
            const std::size_t k = std::stoul(pat.substr(i + 1, e - i - 1));
            const auto& fl = slots[k].filters;
            re += std::find(fl.begin(), fl.end(), "int") != fl.end() ? "([0-9]+)" : "([\\s\\S]*?)";
            order.push_back(k);
            i = e + 1;
        } else {
            re += regex_escape(std::string(1, pat[i]));
            ++i;
        }
    }
    std::smatch m;
    if (!std::regex_match(w.text, m, std::regex(re))) return false;
    for (std::size_t g = 0; g < order.size(); ++g) {
        const Slot& sl = slots[order[g]];
        std::string val = m[static_cast<int>(g + 1)].str();
        const bool re = std::find(sl.filters.begin(), sl.filters.end(), "sedre") != sl.filters.end();
        const bool rep = std::find(sl.filters.begin(), sl.filters.end(), "sedrep") != sl.filters.end();
        if (re || rep) {
            // The field is literal text: a sed pattern that uses regex (an
            // unescaped . [ * ^ $, or & in a replacement) is not, so no match.
            const std::string_view special = re ? ".[]*^$/" : "&/";
            std::string u;
            for (std::size_t i = 0; i < val.size(); ++i) {
                if (val[i] == '\\' && i + 1 < val.size()) { u += val[++i]; continue; }
                if (special.find(val[i]) != std::string_view::npos) return false;
                u += val[i];
            }
            val = u;
        }
        if (val.empty() && !rep) return false;
        if (const auto it = v.find(sl.id); it != v.end() && it->second != val) return false;
        v[sl.id] = val;
    }
    return true;
}

bool match_items(const std::vector<Item>& items, std::size_t i, const std::vector<Word>& words, std::size_t j,
                 const std::vector<Slot>& slots, Values& v) {
    if (i == items.size()) return j == words.size();
    const Item& it = items[i];
    if (j + it.pats.size() <= words.size()) {
        Values v2 = v;
        bool ok = true;
        for (std::size_t k = 0; ok && k < it.pats.size(); ++k) ok = match_word(it.pats[k], words[j + k], slots, v2);
        if (ok && !it.cond.empty() && !it.cond_value) v2[it.cond] = "true";
        if (ok && match_items(items, i + 1, words, j + it.pats.size(), slots, v2)) { v = v2; return true; }
    }
    // -d, for -d ,  (a short flag with its value stuck on)
    if (it.pats.size() == 1 && !has_slot(it.pats[0]) && it.pats[0].size() == 2 && it.pats[0][0] == '-' &&
        i + 1 < items.size() && items[i + 1].pats.size() == 1 && pure_slot(items[i + 1].pats[0]) && j < words.size() &&
        words[j].text.size() > 2 && words[j].text.rfind(it.pats[0], 0) == 0) {
        std::vector<Word> w2(words.begin(), words.end());
        const Word rest{words[j].text.substr(2), words[j].special};
        w2[j].text = it.pats[0];
        w2[j].special = false;
        w2.insert(w2.begin() + static_cast<std::ptrdiff_t>(j) + 1, rest);
        Values v2 = v;
        if (match_items(items, i, w2, j, slots, v2)) { v = v2; return true; }
    }
    if (it.optional) {
        Values v2 = v;
        if (!it.cond.empty()) v2[it.cond] = it.cond_bool ? "false" : "";
        if (match_items(items, i + 1, words, j, slots, v2)) { v = v2; return true; }
    }
    return false;
}

// -rn -> -r -n (only letters; only when the plain words do not match).
std::vector<Word> split_flags(const std::vector<Word>& ws) {
    std::vector<Word> out;
    for (const auto& w : ws) {
        const bool letters = w.text.size() > 2 && w.text[0] == '-' && w.text[1] != '-' && !w.special &&
                             std::all_of(w.text.begin() + 1, w.text.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)); });
        if (!letters) { out.push_back(w); continue; }
        for (std::size_t i = 1; i < w.text.size(); ++i) out.push_back({std::string("-") + w.text[i], false});
    }
    return out;
}

// The box for one stage: (def id, its values), or a "your own command" box.
std::pair<std::string, Values> box_for(const std::string& stage, bool first, const NodeLibrary& lib, bool& own) {
    own = false;
    if (const auto words = shell_words(stage)) {
        for (const auto& ws : {*words, split_flags(*words)})
            for (const auto& d : lib.defs) {
                if (d.raw || d.out != WireKind::Text) continue;
                if (first ? d.kind != NodeKind::Source : (d.kind != NodeKind::Filter || d.in != WireKind::Text)) continue;
                const auto ti = template_items(d);
                if (!ti) continue;
                // Flags may come in any order (sort -r -n): put runs of short
                // flags in the order the template has them.
                std::vector<std::string> order;
                for (const auto& it : ti->first)
                    for (const auto& pt : it.pats)
                        if (pt.size() == 2 && pt[0] == '-') order.push_back(pt);
                auto rank = [&](const Word& w) {
                    const auto f = std::find(order.begin(), order.end(), w.text);
                    return f == order.end() ? -1 : static_cast<int>(f - order.begin());
                };
                std::vector<Word> wo = ws;
                for (std::size_t a = 0; a < wo.size();) {
                    std::size_t b = a;
                    while (b < wo.size() && rank(wo[b]) >= 0) ++b;
                    if (b > a + 1)
                        std::stable_sort(wo.begin() + static_cast<std::ptrdiff_t>(a), wo.begin() + static_cast<std::ptrdiff_t>(b),
                                         [&](const Word& x, const Word& y) { return rank(x) < rank(y); });
                    a = b > a ? b : a + 1;
                }
                Values v;
                if (match_items(ti->first, 0, wo, 0, ti->second, v)) {
                    for (const auto& p : d.params)
                        if (!v.contains(p.id)) v[p.id] = p.kind == ParamKind::Bool ? "false" : p.def;
                    return {d.id, v};
                }
            }
    }
    own = true;
    return {first ? "own-source" : "own-filter", {{"command", stage}}};
}

std::string trimmed(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    return s.substr(b);
}

}  // namespace

FlowFromScript flow_from_script(const std::string& script, std::size_t at, const NodeLibrary& lib,
                                const std::string& title) {
    FlowFromScript res;
    const LexParser lp;
    const auto runs = lp.parse(script);
    const auto ps = pipelines(script, runs);
    const Pipeline* p = pipeline_at(ps, at);
    if (!p) {
        res.error = "There is no pipeline here to open as a flow: a flow is commands joined by | (like cat file | grep x).";
        return res;
    }
    res.preamble = pipe_preamble(script, runs, *p);
    std::vector<std::string> stages;
    for (const auto& sp : p->stages) stages.push_back(trimmed(script.substr(sp.begin, sp.end - sp.begin)));

    // A last stage ending in > file or >> file: that is a Save box.
    std::string sink, target;
    {
        std::string& last = stages.back();
        bool sq = false, dq = false;
        std::size_t gt = std::string::npos;
        for (std::size_t i = 0; i < last.size(); ++i) {
            const char c = last[i];
            if (c == '\\' && !sq) { ++i; continue; }
            if (c == '\'' && !dq) sq = !sq;
            else if (c == '"' && !sq) dq = !dq;
            else if (c == '>' && !sq && !dq) { gt = i; break; }
        }
        if (gt != std::string::npos && gt > 0 && !std::isdigit(static_cast<unsigned char>(last[gt - 1]))) {
            const bool append = gt + 1 < last.size() && last[gt + 1] == '>';
            const std::string rest = trimmed(last.substr(gt + (append ? 2 : 1)));
            const auto w = shell_words(rest);
            if (w && w->size() == 1 && !(*w)[0].special && rest.find('&') == std::string::npos) {
                sink = append ? "append-file" : "save-file";
                target = (*w)[0].text;
                last = trimmed(last.substr(0, gt));
            }
        }
    }
    std::vector<std::pair<std::string, Values>> boxes;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        bool own = false;
        boxes.push_back(box_for(stages[i], i == 0, lib, own));
        if (own) ++res.own;
    }
    if (!sink.empty() && lib.find(sink)) boxes.push_back({sink, {{"file", target}}});
    for (const auto& [def, v] : boxes)
        if (!lib.find(def)) { res.error = "Mage's boxes are missing \"" + def + "\"."; return res; }
    Flow f = make_chain(lib, title, boxes);
    if (needs_layout(f)) f = auto_layout(f);
    res.flow = std::move(f);
    return res;
}

}  // namespace mage::model
