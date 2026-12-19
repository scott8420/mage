#include "model/Flow.hpp"
#include "model/Catalog.hpp"
#include "model/Plan.hpp"
#include "model/Run.hpp"
#include "model/Script.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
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
        const bool builtin_ok = d.kind == NodeKind::Each || d.kind == NodeKind::Step || d.kind == NodeKind::Test;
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
}  // namespace

std::vector<std::string> out_ports(const NodeDef& d) {
    if (!d.out) return {};
    if (d.kind == NodeKind::Test) return {"yes", "no"};
    return {""};
}

std::vector<std::string> walk_order(const Flow& f) {
    if (f.nodes.empty()) return {};
    std::set<std::pair<std::string, std::string>> outs;
    std::set<std::string> known, fed;
    for (const auto& n : f.nodes) known.insert(n.id);
    for (const auto& w : f.wires) {
        if (!known.contains(w.from) || !known.contains(w.to) || w.from == w.to) return {};
        if (!outs.insert({w.from, w.port}).second) return {};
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
        for (int i = 2; i >= 0; --i)   // pushed backwards: "", then yes, then no come off first
            if (const auto nx = next_of(f, id, kPorts[i]); !nx.empty()) todo.push_back(nx);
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
std::string body_of(const Flow& f, const NodeLibrary& lib, const std::string& start, int depth, const Piece& piece) {
    const std::string ind(static_cast<std::size_t>(depth) * 4, ' ');
    if (start.empty()) return ind + ":\n";   // nothing to do yet: bash needs a command
    std::string out;
    for (std::string id = start; !id.empty();) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (d.kind == NodeKind::Test) {
            out += ind + "if " + piece(n, d) + "; then\n";
            out += body_of(f, lib, next_of(f, id, "yes"), depth + 1, piece);
            if (const auto no = next_of(f, id, "no"); !no.empty())
                out += ind + "else\n" + body_of(f, lib, no, depth + 1, piece);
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
std::string compile_tree(const Flow& f, const NodeLibrary& lib, const Piece& piece) {
    const auto order = walk_order(f);
    if (order.empty()) return {};
    std::string out;
    bool first = true;
    for (std::string id = order.front(); !id.empty(); id = next_of(f, id, "")) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (d.kind == NodeKind::Each) {
            out += (first ? "" : " |\n") + piece(n, d) + "\n";
            out += body_of(f, lib, next_of(f, id, ""), 1, piece);
            out += "done";
            return out;
        }
        if (!first) out += d.join == Join::Redirect ? " " : " | ";
        out += piece(n, d);
        first = false;
    }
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
        if (++outs[w.from + '\x1f' + w.port] == 2)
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
    std::erase_if(g.wires, [&](const Wire& w) { return (w.from == from && w.port == port) || w.to == to; });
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
        if (d.in == kind) out.push_back(&d);
    return out;
}

bool needs_layout(const Flow& f) {
    if (f.nodes.size() < 2) return false;
    for (const auto& n : f.nodes)
        if (n.x != 0) return false;
    return true;   // every box in one column at x = 0: a stack
}

Flow auto_layout(const Flow& f) {
    Flow g = f;
    std::set<std::string> placed;
    const auto put = [&](const std::string& id, double x, double y) {
        for (auto& n : g.nodes)
            if (n.id == id) { n.x = x; n.y = y; }
        placed.insert(id);
    };
    int rows = 0;
    const auto order = walk_order(f);
    if (!order.empty()) {
        // Left to right along each way; an If's no side starts a row below its yes side.
        std::function<int(const std::string&, double, int)> lay = [&](const std::string& id, double x, int row) {
            put(id, x, 40 + row * kBranchRow);
            int last = row;
            const std::string on = next_of(f, id, "");
            if (!on.empty()) last = std::max(last, lay(on, x + kTileStep, row));
            const std::string yes = next_of(f, id, "yes"), no = next_of(f, id, "no");
            if (!yes.empty()) last = std::max(last, lay(yes, x + kTileStep, row));
            if (!no.empty()) last = std::max(last, lay(no, x + kTileStep, yes.empty() ? row : last + 1));
            return last;
        };
        rows = lay(order.front(), 40, 0) + 1;
    }
    double lx = 40;
    for (const auto& n : f.nodes)
        if (!placed.contains(n.id)) {
            for (auto& m : g.nodes)
                if (m.id == n.id) { m.x = lx; m.y = 40 + (rows == 0 ? 0 : rows * kBranchRow); }
            lx += kTileStep;
        }
    return g;
}

}  // namespace mage::model
