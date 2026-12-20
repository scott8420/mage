#include "model/Tutor.hpp"
#include "model/Catalog.hpp"
#include "model/Concept.hpp"
#include "model/Inventory.hpp"
#include "model/Plan.hpp"

#include "json.hpp"

#include <set>

using nlohmann::json;

namespace mage::model {

namespace {

const char* kTutorSystem = R"(You are the tutor inside Mage, a Linux app that teaches bash by building scripts. A learner shows you a bash script (often one Mage wrote for them) and maybe asks a question. Explain it the way a patient, practical friend would: plain words, short sentences, no jargon without a word on what it means. Answer in the JSON format required.

- "answer": when the learner asked a question, answer it here first, directly, in a few sentences. Otherwise "".
- "summary": two or three sentences on what the script does as a whole and which program does the real work.
- "pieces": the commands and constructs worth explaining, in script order, each once (a program with its flags as written, a pipe, a loop, a redirection, a quoting choice). "piece": the piece as written in the script, short. "why": why this is the right tool or construct here, in one or two sentences. "alternatives": up to three other ways to do the same step ("instead": the command or construct, "trade": one sentence on when it is better or worse, and say so when it is not installed here). Skip trivial pieces; six to ten pieces for a typical script.
- "watch_out": up to four mistakes or surprises a learner could hit with this script (file names with spaces, a missing file, locale and sort order, running it twice). [] when there is nothing worth saying.
- "concepts": ids from the list of Mage's lessons below that this script uses, most important first, at most five.
- "try_next": one small change the learner could make and run to learn something, one or two sentences.

Explain the script as it is; do not rewrite it. If something in it is wrong or risky, say so plainly in watch_out.)";

std::string S(const json& j, const char* k) {
    return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string();
}

}  // namespace

const std::string& tutor_schema() {
    static const std::string s = [] {
        const json str = {{"type", "string"}};
        const json alt = {{"type", "object"}, {"additionalProperties", false}, {"required", {"instead", "trade"}},
                          {"properties", {{"instead", str}, {"trade", str}}}};
        const json piece = {{"type", "object"}, {"additionalProperties", false}, {"required", {"piece", "why", "alternatives"}},
                            {"properties", {{"piece", str}, {"why", str}, {"alternatives", {{"type", "array"}, {"items", alt}}}}}};
        const json top = {
            {"type", "object"}, {"additionalProperties", false},
            {"required", {"answer", "summary", "pieces", "watch_out", "concepts", "try_next"}},
            {"properties", {{"answer", str}, {"summary", str},
                            {"pieces", {{"type", "array"}, {"items", piece}}},
                            {"watch_out", {{"type", "array"}, {"items", str}}},
                            {"concepts", {{"type", "array"}, {"items", str}}},
                            {"try_next", str}}}};
        return top.dump();
    }();
    return s;
}

std::string tutor_request_body(const std::string& script, const std::string& question, const Catalog& cat,
                               const Inventory* inv, const std::string& model) {
    std::string lessons = "Mage's lessons (id: title):\n";
    for (const auto& c : concepts()) lessons += "- " + c.id + ": " + c.title + "\n";

    // What is installed here, so "not installed" can be said of an alternative.
    std::string here;
    if (inv) {
        std::string yes, no;
        for (const auto& t : cat.tools) {
            const auto* e = inv->find(t.name);
            if (!e || t.commands.empty() || t.commands.front().rfind("pc:", 0) == 0) continue;
            (e->state == State::Ready ? yes : no) += (t.commands.front() + " ");
        }
        here = "Installed on this computer: " + yes + "\nNot installed: " + no + "\n";
    }

    std::string text = script;
    std::string cut;
    if (text.size() > kMaxTutorScript) {
        text.resize(kMaxTutorScript);
        cut = "\n(The script goes on; only its first part is shown.)\n";
    }
    std::string user = lessons + "\n" + here + "\nThe script:\n```bash\n" + text + (text.ends_with("\n") ? "" : "\n") + "```\n" + cut;
    user += question.find_first_not_of(" \t\r\n") == std::string::npos ? "\nThe learner asked no question: explain the script."
                                                                         : "\nThe learner's question:\n" + question;

    json body = {
        {"model", model.empty() ? kDefaultPlanModel : model},
        {"max_tokens", 8000},
        {"system", std::string(kTutorSystem)},
        {"output_config", {{"effort", "low"},
                           {"format", {{"type", "json_schema"}, {"schema", json::parse(tutor_schema())}}}}},
        {"messages", json::array({{{"role", "user"}, {"content", user}}})},
    };
    if (plan_uses_fallbacks(body["model"].get<std::string>())) body["fallbacks"] = "default";
    return body.dump(-1, ' ', false, json::error_handler_t::replace);
}

TutorAnswer read_tutor_response(int status, const std::string& body) {
    TutorAnswer out;
    if (status != 200) { out.error = api_error_words(status, body); return out; }
    json j;
    try {
        j = json::parse(body);
    } catch (const std::exception&) {
        out.error = "The answer from the Claude API was not readable.";
        return out;
    }
    if (!j.is_object()) { out.error = "The answer from the Claude API was not readable."; return out; }
    const std::string stop = j.value("stop_reason", std::string());
    if (stop == "refusal") { out.error = "Claude declined to explain this script."; return out; }
    if (stop == "max_tokens") { out.error = "The answer ran too long and was cut off. Ask about a shorter part."; return out; }
    std::string text;
    if (j.contains("content") && j["content"].is_array())
        for (const auto& b : j["content"])
            if (b.is_object() && b.value("type", std::string()) == "text") text = b.value("text", std::string());
    json a;
    try {
        a = json::parse(text);
    } catch (const std::exception&) {
        a = json();
    }
    if (!a.is_object()) { out.error = "The answer from the Claude API had no explanation in it."; return out; }
    out.answer = S(a, "answer");
    out.summary = S(a, "summary");
    out.try_next = S(a, "try_next");
    if (a.contains("pieces") && a["pieces"].is_array())
        for (const auto& p : a["pieces"]) {
            if (!p.is_object()) continue;
            TutorPiece tp{S(p, "piece"), S(p, "why"), {}};
            if (p.contains("alternatives") && p["alternatives"].is_array())
                for (const auto& x : p["alternatives"])
                    if (x.is_object() && !S(x, "instead").empty()) tp.alternatives.push_back({S(x, "instead"), S(x, "trade")});
            if (!tp.piece.empty()) out.pieces.push_back(std::move(tp));
        }
    if (a.contains("watch_out") && a["watch_out"].is_array())
        for (const auto& w : a["watch_out"]) if (w.is_string() && !w.get<std::string>().empty()) out.watch_out.push_back(w);
    std::set<std::string> seen;
    if (a.contains("concepts") && a["concepts"].is_array())
        for (const auto& c : a["concepts"])
            if (c.is_string() && find_concept(c.get<std::string>()) && seen.insert(c.get<std::string>()).second)
                out.concepts.push_back(c);
    if (out.summary.empty() && out.answer.empty() && out.pieces.empty())
        out.error = "The answer from the Claude API had no explanation in it.";
    out.model = j.value("model", std::string());
    if (j.contains("usage") && j["usage"].is_object()) {
        out.tokens_in = j["usage"].value("input_tokens", 0L);
        out.tokens_out = j["usage"].value("output_tokens", 0L);
    }
    return out;
}

std::string tutor_text(const TutorAnswer& a, const std::string& question, const std::string& when) {
    std::string t = "Asked Claude" + (when.empty() ? std::string() : ", " + when) + ":";
    const bool asked = question.find_first_not_of(" \t\r\n") != std::string::npos;
    t += asked ? " " + question + "\n" : "\n";
    if (!a.answer.empty()) t += a.answer + "\n";
    if (!a.summary.empty()) t += (a.answer.empty() ? "" : "\n") + a.summary + "\n";
    for (const auto& p : a.pieces) {
        t += "\n- " + p.piece + ": " + p.why + "\n";
        for (const auto& x : p.alternatives) t += "    instead: " + x.instead + (x.trade.empty() ? "" : " -- " + x.trade) + "\n";
    }
    if (!a.watch_out.empty()) {
        t += "\nWatch out:\n";
        for (const auto& w : a.watch_out) t += "- " + w + "\n";
    }
    if (!a.try_next.empty()) t += "\nTry next: " + a.try_next + "\n";
    while (!t.empty() && t.back() == '\n') t.pop_back();
    return t;
}

}  // namespace mage::model
