#pragma once
#include "model/Recipe.hpp"

#include <optional>
#include <functional>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Flow -- the flow editor's graph (s012, stage F1 on the `flow` branch).
// GTK-free. docs/flow-editor.md.
//
// A flow is boxes of work wired into a pipeline. Each box (a Node) is an
// instance of a node DEFINITION -- data, resources/flow/nodes.json, like the
// catalog and the recipes: which catalog tool, what it takes in and gives
// out, its fields as Params, and its template in the recipe template language
// ({{id}}, {{id|filter}}, {{id?TEXT}}). A node is a one-step recipe with
// ports, so the quoting rules are the recipes' rules.
//
// A flow compiles to a Recipe (flow_to_recipe), the way a plan does: the
// chain's templates joined with " | " (a "redirect" sink joins with a space:
// "... > out.txt"), each node's fields namespaced ("n3.word"). The recipe goes
// through parse_grimoire, so a flow can never produce bash a recipe could not.
//
// F1 is linear: a chain from a source through filters to a sink (or stdout).
// Wires are kept in the model anyway, so the canvas (F5, branches) has the
// same data under it. The stack_* edits are pure (old flow in, new flow out)
// so F2's undo can run each one through Journal::run as one step.
//
// On disk (*.mageflow, version 1):
//   { "version": 1, "title": "Warnings, counted",
//     "nodes": [ { "id": "n1", "def": "read-file", "values": { "file": "server.log" },
//                  "x": 0, "y": 0, "note": "" }, ... ],
//     "wires": [ { "from": "n1", "to": "n2", "kind": "text" }, ... ] }
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Catalog;

// Where a box may sit. F4 adds the loop: Each ("For each file", turns a list
// of files into one file at a time), Step (does something to "$file") and
// Test ("If ...", with a yes and a no way out).
enum class NodeKind { Source, Filter, Sink, Each, Step, Test };
// stdout -> stdin; a list of paths, one per line; one file at a time ("$file").
enum class WireKind { Text, Files, File };
enum class Join { Pipe, Redirect };             // how a node follows the one before it

// One kind of box, from nodes.json.
struct NodeDef {
    std::string             id;        // "keep-lines"
    std::string             title;     // "Keep lines with a word"
    std::string             what;      // one line for a learner
    std::string             tool;      // catalog tool name ("" only for a redirect sink)
    std::string             concept_id;// "pipes", for the hover (may be "")
    NodeKind                kind = NodeKind::Filter;
    std::optional<WireKind> in;        // nullopt for a source
    std::optional<WireKind> out;       // nullopt for a sink
    Join                    join = Join::Pipe;
    std::vector<Param>      params;
    std::string             tmpl;
    bool                    raw = false;   // F6: a command as written ({{command|raw}}); not offered in the palette
    std::string             group;     // s022: the palette group (box_groups() id), from "group" or the tool's category
    bool                    yours = false;   // s022: from ~/.local/share/mage/boxes, not shipped
};

// s022: the palette's groups, in order: (id, title). A box names one in
// "group"; without it, its tool's catalog category decides (processes and
// build -> system), and a box with no tool goes by what it works on.
const std::vector<std::pair<std::string, std::string>>& box_groups();

struct NodeLibrary {
    int                  version = 0;
    std::vector<NodeDef> defs;
    const NodeDef* find(const std::string& id) const;
};

// Parse + validate nodes.json: version 1, unique ids, a title, a known kind
// and wire kinds that fit it (a source has no in, a sink no out), a template
// whose {{ids}} are its params, a tool in `cat` (when given). Every def is
// also checked as a one-step recipe through parse_grimoire.
std::optional<NodeLibrary> parse_node_library(const std::string& json, const Catalog* cat,
                                              std::string& error);

// s022: add `more` (a person's own box file, parsed the same way) to `lib`.
// A box whose id is already there is skipped and named in `skipped`.
void merge_node_library(NodeLibrary& lib, const NodeLibrary& more, std::vector<std::string>& skipped);

// s022: the boxes whose title, what, tool, group title or template hold every
// word of `query` (case-folded); raw boxes never. "" -> every offered box.
std::vector<const NodeDef*> find_boxes(const NodeLibrary& lib, const std::string& query);

struct Node {
    std::string id;        // "n3", unique in its flow
    std::string def;       // NodeDef::id
    Values      values;    // param id -> text; missing = the def's default
    double      x = 0, y = 0;
    std::string note;
    bool        open = false;   // s014: the tile shows its insides (fields, output)
    bool operator==(const Node&) const = default;
};

struct Wire {
    std::string from, to;
    WireKind    kind = WireKind::Text;
    std::string port;   // F4: "yes" / "no" out of an If; "" for every other box
    bool operator==(const Wire&) const = default;
};

struct Flow {
    int               version = 1;
    std::string       title;
    std::vector<Node> nodes;
    std::vector<Wire> wires;
    const Node* find(const std::string& id) const;
    bool operator==(const Flow&) const = default;
};

// A problem, in plain words. `node` names the box it is about ("" = the flow).
// A blocking problem stops the flow from compiling; an empty field does not
// (the recipe form asks for it, like any recipe).
struct FlowProblem {
    std::string node;
    std::string words;
    bool        blocking = true;
};

// Everything wrong, blocking first: unknown boxes, wires to nowhere, more
// than one in or out, a cycle, boxes not on the one chain, a chain that does
// not start at a source, a box after a sink, wire kinds that do not match;
// then required fields left empty.
std::vector<FlowProblem> check_flow(const Flow& f, const NodeLibrary& lib);

// The chain's node ids, first to last; empty when the flow is not one chain.
std::vector<std::string> chain_order(const Flow& f);

// F4: the flow is a tree (an If has two ways out). Its boxes from the start,
// each If's yes side before its no side; empty when it is not one tree.
std::vector<std::string> walk_order(const Flow& f);
// The ways out of a box: {""} for most, {"yes", "no"} for an If, {} for a sink.
std::vector<std::string> out_ports(const NodeDef& d);
// The boxes before the first For each (all of them when there is no loop):
// the pipeline part, which a preview can run as it is.
std::vector<std::string> pipeline_part(const Flow& f, const NodeLibrary& lib);
// The script's shape with each box's own line (box_line: empty fields in
// CAPITALS) -- for showing a flow whose fields are not all filled yet.
std::string flow_shape(const Flow& f, const NodeLibrary& lib);

// The flow as a recipe (id "flow-<title>", category "flows"): params "n3.word",
// labelled "3. Keep lines with a word: Word"; defaults = the boxes' values.
struct FlowResult {
    std::optional<Recipe>    recipe;
    std::string              error;   // the first blocking problem, for a person
    std::vector<std::string> notes;   // guardrails the script trips
};
FlowResult flow_to_recipe(const Flow& f, const NodeLibrary& lib);

// The bash the flow writes with its boxes' current values (assemble()).
std::optional<std::string> flow_script(const Flow& f, const NodeLibrary& lib, std::string& error);
// F7: the same script for a run inside Mage: inside a loop it also writes
// "\036file PATH" and "\036box ID" lines on stderr, so the page can show
// which file and which box are working. Never shown, never saved.
std::optional<std::string> flow_run_script(const Flow& f, const NodeLibrary& lib, std::string& error);

// JSON round-trip (*.mageflow).
std::string            encode_flow(const Flow& f);
std::optional<Flow>    parse_flow(const std::string& json, std::string& error);

// F6: a pipeline on the Script page (the one at byte `at`, else the first)
// as a flow. Each stage that matches a box's template becomes that box with
// its fields filled; a stage Mage has no box for becomes a "your own command"
// box holding it as written. A trailing > file / >> file becomes Save / Add
// to a file.
struct FlowFromScript {
    std::optional<Flow> flow;
    std::string         error;       // why there is no flow, for a person
    int                 own = 0;     // how many stages became "your own command"
    std::string         preamble;    // set-up lines before the pipeline (dir=..., set -e): not in the flow
};
FlowFromScript flow_from_script(const std::string& script, std::size_t at, const NodeLibrary& lib,
                                const std::string& title);

// F5: the example flows that ship with Mage (resources/flow/examples.json:
// { "version": 1, "examples": [ <a .mageflow object>, ... ] }).
std::optional<std::vector<Flow>> parse_flow_examples(const std::string& json, std::string& error);

// ── The stack (F2's page): pure edits that keep the wires a single chain. ────
// A new box gets the next free id "nN", the def's defaults, and a wire from
// the box before it of that box's out kind.
Flow stack_append(const Flow& f, const NodeLibrary& lib, const std::string& def, std::string* new_id = nullptr);
Flow stack_insert(const Flow& f, const NodeLibrary& lib, std::size_t at, const std::string& def,
                  std::string* new_id = nullptr);
Flow stack_remove(const Flow& f, const NodeLibrary& lib, const std::string& node);
Flow stack_move(const Flow& f, const NodeLibrary& lib, const std::string& node, std::size_t to);
Flow set_value(const Flow& f, const std::string& node, const std::string& param, const std::string& value);

// A flow made from defs in order (tests, and F3's "plan as a flow").
Flow make_chain(const NodeLibrary& lib, const std::string& title,
                const std::vector<std::pair<std::string, Values>>& boxes);

// ── F2: what the page needs from the model ──────────────────────────────────

// The bash one box stands for, with its values ("grep -i -- WARN"); empty
// fields shown as their names in capitals (PATTERN). For the box's hover.
std::string box_line(const Node& n, const NodeDef& d);

// For each box in chain order, which stage of the pipeline it is: a pipe box
// starts a new stage, a redirect sink shares the stage before it. The Data
// flow preview runs per stage; the page paints each stage's output on its box.
std::vector<std::size_t> preview_stages(const Flow& f, const NodeLibrary& lib);

// ── F3: the canvas. Free placement; the user draws the wires. ───────────────
// Each is pure, like the stack edits. `why` (when given) says in words why an
// edit was refused; a refused edit returns the flow unchanged.

Flow add_node(const Flow& f, const NodeLibrary& lib, const std::string& def, double x, double y,
              std::string* new_id = nullptr);
// A new box wired after `after`; if `after` already fed a box and the kinds
// fit, the new one goes in between (a -> new -> b), like a mindmap branch.
Flow insert_after(const Flow& f, const NodeLibrary& lib, const std::string& after, const std::string& def,
                  double x, double y, std::string* new_id = nullptr, const std::string& port = "");
// A wire from -> to. Replaces from's wire out and to's wire in (a chain for
// now). Refused: to itself, a sink's out, a source's in, kinds that differ,
// a wire that would close a circle.
// `port` names the way out of an If ("yes" / "no"); "" for every other box.
// F7: a text output may feed several boxes (a branch; the script uses tee):
// a new wire from it is added. Any other output has one wire, which a new one replaces.
Flow connect(const Flow& f, const NodeLibrary& lib, const std::string& from, const std::string& to,
             std::string* why = nullptr, const std::string& port = "");
bool can_connect(const Flow& f, const NodeLibrary& lib, const std::string& from, const std::string& to,
                 std::string* why = nullptr, const std::string& port = "");
// F7: a new box on a new branch from `from` (a wire dropped on empty canvas,
// like a mindmap) -- or, where a box cannot branch, insert_after.
Flow add_branch(const Flow& f, const NodeLibrary& lib, const std::string& from, const std::string& def, double x,
                double y, std::string* new_id = nullptr, const std::string& port = "");
Flow disconnect(const Flow& f, const std::string& from, const std::string& to);
// Remove a box and its wires; when it sat between two boxes whose kinds fit,
// they are wired together (the chain heals).
Flow remove_node(const Flow& f, const NodeLibrary& lib, const std::string& id);
Flow move_node(const Flow& f, const std::string& id, double x, double y);
Flow set_open(const Flow& f, const std::string& id, bool open);
// Boxes to the right of `id`, on about its row, move `dx` further right --
// unless there is already that much room (opening a tile makes it wider).
// Boxes just below it in its column move down (an open tile is taller).
Flow make_room(const Flow& f, const std::string& id, double dx);

// The defs a wire of `kind` can go into (kind = nullopt: the sources).
std::vector<const NodeDef*> fits_after(const NodeLibrary& lib, std::optional<WireKind> kind);

// Left to right in chain order (loose boxes on a row below), for flows made
// as a stack (F2 files, make_chain) where every box sits at x = 0.
inline constexpr double kTileStep = 260, kTileRow = 60, kBranchRow = 190, kOpenTall = 330;
bool needs_layout(const Flow& f);
// `height` / `width` (optional): a box's size on screen as drawn (<= 0:
// unknown; then an open box counts as kOpenTall high). Rows grow to fit their
// tallest box and columns their widest.
Flow auto_layout(const Flow& f, const std::function<double(const std::string&)>& height = {},
                 const std::function<double(const std::string&)>& width = {});

// The undo store (core::Journal's contract): one record, "flow", whose value is
// the whole flow. Every edit is put(new flow) inside Journal::run, so undo puts
// the old flow back whole. A flow is small; copying it is cheaper than being
// clever.
struct FlowStore {
    using Id    = std::string;
    using Value = Flow;
    Flow flow;
    std::optional<Flow> get(const Id&) const { return flow; }
    void put(const Id&, const std::optional<Flow>& v) { if (v) flow = *v; }
};

}  // namespace mage::model
