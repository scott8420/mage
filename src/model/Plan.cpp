#include "model/Plan.hpp"
#include "model/Catalog.hpp"
#include "model/Inventory.hpp"
#include "model/Run.hpp"
#include "model/Script.hpp"

#include "json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <regex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;
using nlohmann::json;

namespace mage::model {

namespace {

// Builtins a plan may use besides the catalog: they only print.
const std::set<std::string> kBuiltins = {"echo", "printf"};

const char* kind_name(ParamKind k) {
    switch (k) {
        case ParamKind::File:   return "file";
        case ParamKind::Folder: return "folder";
        case ParamKind::Save:   return "save";
        case ParamKind::Text:   return "text";
        case ParamKind::Number: return "number";
        case ParamKind::Bool:   return "bool";
    }
    return "text";
}

std::optional<ParamKind> kind_from(const std::string& k) {
    for (auto p : {ParamKind::File, ParamKind::Folder, ParamKind::Save, ParamKind::Text, ParamKind::Number,
                   ParamKind::Bool})
        if (k == kind_name(p)) return p;
    return std::nullopt;
}

// The catalog tool a command belongs to ("rg" -> "ripgrep"); "" if none.
std::string tool_of(const Catalog& cat, const std::string& command) {
    for (const auto& t : cat.tools)
        for (const auto& c : t.commands)
            if (c == command) return t.name;
    return "";
}

const char* kSystem = R"(You plan small shell tasks for Mage, a Linux app that teaches bash. A person describes a task in plain words; you answer with a plan in the JSON format required, never with bash. Mage turns the plan into a form (one field per input), writes the script itself and quotes every value, so a plan can never inject anything.

The plan:
- "possible": false (and "why_not": one or two plain sentences) when the task cannot be done as a short pipeline of the commands listed below, needs root, or is unsafe or unclear. Otherwise true and "why_not": "".
- "title": a short name for the task, in sentence case ("Count the errors in a log").
- "intent": one or two sentences for a learner: what it does and which program does the real work.
- "inputs": what to ask the person. "id": lower_snake_case. "kind": "file" (an existing file), "folder", "save" (a file to write), "text", "number" (a whole number), or "bool" (a check box). "label": a short field label. "optional": true when it may be left empty (bools are always optional). "default": a sensible default or "". "help": one short line or "".
- "steps": the commands, joined left to right with pipes (|). Each step: "command" (exactly one of the commands listed below), "what" (a few words on what this step does), "args" (its arguments in order).
- Each argument is a list of "parts" joined into one word. A part is literal text ("text": "-i", "input": "", "filter": "") or an input ("text": "", "input": "pattern", "filter": ""). Never quote anything yourself: write awk's program as the plain text {print $2}; Mage adds the quotes. To put an input inside a larger word, use several parts: awk's {print $N} with N from an input is three parts: "{print $", the input with "filter": "int", and "}". Filters: "int" (a whole number), "sedre" (an input used as literal text inside a sed regular expression), "sedrep" (an input used as literal text in a sed replacement), or "".
- "only_if": an input id when the argument should appear only when that input is set (a bool's flag such as -i, or an optional input with its flag), else "".
- "save_to": the id of a "save" input when the last step's output should be written to that file, else "".
- "explain": two or three sentences for a learner on how the pipeline works.

Rules: use only the commands listed; prefer ones marked installed, but use a better one that is not installed when it is clearly the right tool (Mage offers to install it). One pipeline: no loops, no if, no variables, no redirections other than save_to, no sudo. Prefer reading files given as arguments over cat. Never delete or overwrite the person's files unless they clearly asked; when they did, say so in "intent". Keep it to the fewest steps that do the job.)";

}  // namespace

const std::vector<std::pair<std::string, std::string>>& plan_models() {
    static const std::vector<std::pair<std::string, std::string>> k = {
        {"claude-opus-5-5",   "Claude Opus 5.5 -- the best plans (about $4 / $20 per million tokens in / out)"},
        {"claude-sonnet-5-5", "Claude Sonnet 5.5 -- faster, half the price"},
        {"claude-haiku-5-5",  "Claude Haiku 5.5 -- fastest and cheapest; simpler plans"},
    };
    return k;
}

bool plan_uses_fallbacks(const std::string& model) {
    return model.rfind("claude-haiku", 0) != 0;
}

std::string load_plan_model(const std::string& file) {
    std::ifstream f(file);
    try {
        json j;
        if (f && (f >> j, j.is_object())) {
            const std::string m = j.value("model", std::string());
            for (const auto& [id, words] : plan_models())
                if (id == m) return m;
        }
    } catch (const std::exception&) {
    }
    return kDefaultPlanModel;
}

bool save_plan_model(const std::string& file, const std::string& model) {
    try {
        fs::create_directories(fs::path(file).parent_path());
        std::ofstream f(file);
        f << json{{"model", model}}.dump(2) << "\n";
        return static_cast<bool>(f);
    } catch (const std::exception&) {
        return false;
    }
}

const std::string& plan_schema() {
    static const std::string s = [] {
        const json str = {{"type", "string"}};
        const json boolean = {{"type", "boolean"}};
        const json part = {
            {"type", "object"}, {"additionalProperties", false},
            {"required", {"text", "input", "filter"}},
            {"properties", {{"text", str}, {"input", str},
                            {"filter", {{"type", "string"}, {"enum", {"", "int", "sedre", "sedrep"}}}}}}};
        const json arg = {
            {"type", "object"}, {"additionalProperties", false},
            {"required", {"parts", "only_if"}},
            {"properties", {{"parts", {{"type", "array"}, {"items", part}}}, {"only_if", str}}}};
        const json step = {
            {"type", "object"}, {"additionalProperties", false},
            {"required", {"command", "what", "args"}},
            {"properties", {{"command", str}, {"what", str}, {"args", {{"type", "array"}, {"items", arg}}}}}};
        const json input = {
            {"type", "object"}, {"additionalProperties", false},
            {"required", {"id", "kind", "label", "optional", "default", "help"}},
            {"properties", {{"id", str},
                            {"kind", {{"type", "string"}, {"enum", {"file", "folder", "save", "text", "number", "bool"}}}},
                            {"label", str}, {"optional", boolean}, {"default", str}, {"help", str}}}};
        const json plan = {
            {"type", "object"}, {"additionalProperties", false},
            {"required", {"possible", "why_not", "title", "intent", "inputs", "steps", "save_to", "explain"}},
            {"properties", {{"possible", boolean}, {"why_not", str}, {"title", str}, {"intent", str},
                            {"inputs", {{"type", "array"}, {"items", input}}},
                            {"steps", {{"type", "array"}, {"items", step}}},
                            {"save_to", str}, {"explain", str}}}};
        return plan.dump();
    }();
    return s;
}

std::string plan_request_body(const std::string& ask, const Catalog& cat, const Inventory* inv,
                              const std::string& model) {
    // The commands, one line each: what it is for, and whether it is here.
    std::string tools = "The commands you may use (installed = on this computer now):\n";
    for (const auto& t : cat.tools) {
        bool here = false;
        if (inv)
            if (const auto* e = inv->find(t.name)) here = e->state == State::Ready;
        std::string cmds;
        for (const auto& c : t.commands) cmds += (cmds.empty() ? "" : " / ") + c;
        tools += "- " + cmds + ": " + t.summary + (inv ? (here ? " [installed]" : " [not installed]") : "") + "\n";
    }
    tools += "- echo / printf: print text (part of bash) [installed]\n";

    json body = {
        {"model", model.empty() ? kDefaultPlanModel : model},
        {"max_tokens", 16000},
        {"system", std::string(kSystem)},
        {"output_config", {{"effort", "medium"},
                           {"format", {{"type", "json_schema"}, {"schema", json::parse(plan_schema())}}}}},
        {"messages", json::array({{{"role", "user"},
                                   {"content", tools + "\nThe task, in the person's words:\n" + ask}}})},
    };
    // A request a safety check declines is re-run on another model inside the
    // same call (Opus and Sonnet only; Haiku has no fallback).
    if (plan_uses_fallbacks(body["model"].get<std::string>())) body["fallbacks"] = "default";
    return body.dump();
}

PlanResult plan_to_recipe(const std::string& plan_json, const Catalog& cat) {
    PlanResult out;
    json p;
    try {
        p = json::parse(plan_json);
    } catch (const std::exception&) {
        out.error = "The plan was not readable (not JSON).";
        return out;
    }
    if (!p.is_object()) { out.error = "The plan was not readable."; return out; }
    const auto S = [](const json& j, const char* k) {
        return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string();
    };
    if (!p.value("possible", false)) {
        const std::string why = S(p, "why_not");
        out.error = why.empty() ? "Claude found no way to do this with the catalog's commands." : why;
        return out;
    }
    out.explain = S(p, "explain");

    Recipe r;
    r.title = S(p, "title");
    r.intent = S(p, "intent");
    r.category = "planned";
    if (r.title.empty()) r.title = "Planned task";

    // Inputs.
    static const std::regex id_re("^[a-z][a-z0-9_]{0,30}$");
    std::set<std::string> ids;
    if (!p.contains("inputs") || !p["inputs"].is_array()) { out.error = "The plan has no inputs list."; return out; }
    for (const auto& ij : p["inputs"]) {
        Param prm;
        prm.id = S(ij, "id");
        const auto k = kind_from(S(ij, "kind"));
        if (!std::regex_match(prm.id, id_re) || !k) { out.error = "The plan has an input Mage cannot use (\"" + prm.id + "\")."; return out; }
        if (!ids.insert(prm.id).second) { out.error = "The plan asks for \"" + prm.id + "\" twice."; return out; }
        prm.kind = *k;
        prm.label = S(ij, "label");
        if (prm.label.empty()) prm.label = prm.id;
        prm.def = S(ij, "default");
        prm.help = S(ij, "help");
        prm.optional = ij.value("optional", false) || prm.kind == ParamKind::Bool;
        if (prm.kind == ParamKind::Bool && prm.def != "true") prm.def = "false";
        r.params.push_back(prm);
    }
    const auto param = [&](const std::string& id) -> const Param* {
        for (const auto& x : r.params) if (x.id == id) return &x;
        return nullptr;
    };

    // Steps -> one pipeline.
    if (!p.contains("steps") || !p["steps"].is_array() || p["steps"].empty()) { out.error = "The plan has no steps."; return out; }
    if (p["steps"].size() > 8) { out.error = "The plan has more steps than Mage will take (8)."; return out; }
    std::set<std::string> used;
    std::string line;
    for (const auto& sj : p["steps"]) {
        const std::string cmd = S(sj, "command");
        const std::string tool = tool_of(cat, cmd);
        if (tool.empty() && !kBuiltins.count(cmd)) {
            out.error = "The plan uses \"" + cmd + "\", which is not in Mage's catalog.";
            return out;
        }
        if (!tool.empty() && std::find(r.tools.begin(), r.tools.end(), tool) == r.tools.end()) r.tools.push_back(tool);
        std::string step = cmd;
        if (!sj.contains("args") || !sj["args"].is_array() || sj["args"].size() > 40) {
            out.error = "A step of the plan (" + cmd + ") has no usable arguments.";
            return out;
        }
        for (const auto& aj : sj["args"]) {
            const std::string only_if = S(aj, "only_if");
            if (!only_if.empty() && !param(only_if)) { out.error = "The plan refers to an input it does not ask for (\"" + only_if + "\")."; return out; }
            if (!aj.contains("parts") || !aj["parts"].is_array() || aj["parts"].empty()) { out.error = "The plan has an empty argument."; return out; }
            std::string word;
            std::string lone_input;   // the word is exactly one input
            bool all_literal = true;
            for (const auto& pj : aj["parts"]) {
                const std::string in = S(pj, "input");
                const std::string filter = S(pj, "filter");
                if (in.empty()) {
                    const std::string text = S(pj, "text");
                    if (text.find("{{") != std::string::npos || text.find("}}") != std::string::npos ||
                        text.find('\n') != std::string::npos) {
                        out.error = "The plan has an argument Mage will not write (\"" + text + "\").";
                        return out;
                    }
                    word += shell_quote(text);
                } else {
                    const Param* prm = param(in);
                    if (!prm) { out.error = "The plan refers to an input it does not ask for (\"" + in + "\")."; return out; }
                    if (prm->kind == ParamKind::Bool) { out.error = "The plan uses the check box \"" + in + "\" as text."; return out; }
                    if (!filter.empty() && filter != "int" && filter != "sedre" && filter != "sedrep") {
                        out.error = "The plan uses an unknown filter (\"" + filter + "\")."; return out;
                    }
                    word += "{{" + in + (filter.empty() ? "" : "|" + filter) + "}}";
                    used.insert(in);
                    all_literal = false;
                    lone_input = aj["parts"].size() == 1 && filter.empty() ? in : "";
                }
            }
            if (!only_if.empty()) {
                used.insert(only_if);
                if (all_literal) {
                    if (word.find('$') != std::string::npos) { out.error = "The plan has a conditional argument with a $ in it."; return out; }
                    word = "{{" + only_if + "?" + word + "}}";
                } else if (lone_input == only_if) {
                    word = "{{" + only_if + "?$}}";
                } else {
                    out.error = "The plan makes an argument with an input depend on another input.";
                    return out;
                }
            } else if (!lone_input.empty() && param(lone_input)->optional) {
                word = "{{" + lone_input + "?$}}";   // an optional input left empty is no argument at all
            }
            step += " " + word;
        }
        line += (line.empty() ? "" : " | ") + step;
    }
    const std::string save_to = S(p, "save_to");
    if (!save_to.empty()) {
        const Param* prm = param(save_to);
        if (!prm || prm->kind != ParamKind::Save) { out.error = "The plan saves to something that is not a file to write."; return out; }
        line += " > {{" + save_to + "}}";
        used.insert(save_to);
    }
    for (const auto& prm : r.params)
        if (!used.count(prm.id)) { out.error = "The plan asks for \"" + prm.label + "\" but never uses it."; return out; }
    r.tmpl = line;
    r.id = "plan-" + std::to_string(std::hash<std::string>{}(r.title + "\n" + r.tmpl) % 1000000007ULL);

    // The same gate as a shipped recipe.
    std::string err;
    const auto g = parse_grimoire(encode_grimoire({r}), err);
    if (!g || g->recipes.size() != 1) { out.error = "The plan did not check out: " + err; return out; }
    out.recipe = g->recipes[0];

    // What a learner should know before running it.
    Values sample = defaults(r);
    for (const auto& prm : r.params)
        if (sample[prm.id].empty())
            sample[prm.id] = prm.kind == ParamKind::Number ? "1" : prm.kind == ParamKind::Bool ? "true" : "x";
    if (const auto script = assemble(*out.recipe, sample, err)) {
        const LexParser lp;
        for (const auto& d : dangers(*script, lp.parse(*script)))
            out.notes.push_back("It uses " + d.what + ": " + d.why + ".");
    }
    return out;
}

std::string api_error_words(int status, const std::string& body) {
    json j;
    try {
        j = json::parse(body);
    } catch (const std::exception&) {
        j = json();
    }
    std::string msg = j.is_object() && j.contains("error") && j["error"].is_object()
                          ? j["error"].value("message", std::string()) : std::string();
    std::string out;
    switch (status) {
        case 0:   out = "Could not reach the Claude API. Check the internet connection."; break;
        case 401: out = "The API key was not accepted. Check it in Claude API key."; break;
        case 403: out = "This API key may not use that model (403)."; break;
        case 429: out = "Too many requests or out of credit for now (429). Try again in a minute."; break;
        case 529: out = "Claude is overloaded right now (529). Try again in a minute."; break;
        default:  out = "The Claude API said no (" + std::to_string(status) + ")."; break;
    }
    if (!msg.empty() && status != 0) out += " " + msg;
    return out;
}

PlanResult read_plan_response(int status, const std::string& body, const Catalog& cat) {
    PlanResult out;
    json j;
    try {
        j = json::parse(body);
    } catch (const std::exception&) {
        j = json();
    }
    if (status != 200) {
        out.error = api_error_words(status, body);
        return out;
    }
    if (!j.is_object()) { out.error = "The answer from the Claude API was not readable."; return out; }
    const std::string stop = j.value("stop_reason", std::string());
    if (stop == "refusal") {
        out.error = "Claude declined to plan this. Try describing the task another way.";
        return out;
    }
    if (stop == "max_tokens") { out.error = "The plan ran too long and was cut off. Try a smaller task."; return out; }
    std::string text;
    if (j.contains("content") && j["content"].is_array())
        for (const auto& b : j["content"])
            if (b.is_object() && b.value("type", std::string()) == "text") text = b.value("text", std::string());
    if (text.empty()) { out.error = "The answer from the Claude API had no plan in it."; return out; }
    PlanResult r = plan_to_recipe(text, cat);
    r.model = j.value("model", std::string());
    if (j.contains("usage") && j["usage"].is_object()) {
        r.tokens_in = j["usage"].value("input_tokens", 0L);
        r.tokens_out = j["usage"].value("output_tokens", 0L);
    }
    return r;
}

std::string encode_grimoire(const std::vector<Recipe>& recipes) {
    json j = {{"version", 1}, {"recipes", json::array()}};
    for (const auto& r : recipes) {
        json rj = {{"id", r.id}, {"title", r.title}, {"intent", r.intent}, {"category", r.category},
                   {"tools", r.tools}, {"params", json::array()}, {"template", r.tmpl}};
        for (const auto& p : r.params)
            rj["params"].push_back({{"id", p.id}, {"kind", kind_name(p.kind)}, {"label", p.label},
                                    {"default", p.def}, {"help", p.help}, {"optional", p.optional}});
        j["recipes"].push_back(rj);
    }
    return j.dump(2);
}

std::vector<Recipe> load_user_recipes(const std::string& file) {
    std::ifstream f(file);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    std::string err;
    const auto g = parse_grimoire(ss.str(), err);
    return g ? g->recipes : std::vector<Recipe>{};
}

bool save_user_recipes(const std::string& file, const std::vector<Recipe>& recipes) {
    try {
        fs::create_directories(fs::path(file).parent_path());
        const std::string tmp = file + ".tmp";
        {
            std::ofstream f(tmp);
            if (!f) return false;
            f << encode_grimoire(recipes) << "\n";
            if (!f) return false;
        }
        fs::rename(tmp, file);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace mage::model
