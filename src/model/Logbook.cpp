#include "model/Logbook.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using nlohmann::json;

namespace mage::model {

namespace {

std::string fold(const std::string& s) {
    std::string o = s;
    for (auto& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

// FNV-1a 64: the same text gives the same id on every machine and run.
std::string fnv(const std::string& s) {
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

void trim_to_cap(Logbook& b) {
    while (b.entries.size() > kMaxEntries) {
        // the oldest entry without a note
        auto it = std::find_if(b.entries.rbegin(), b.entries.rend(), [](const LogEntry& e) { return e.note.empty(); });
        if (it == b.entries.rend()) break;
        b.entries.erase(std::next(it).base());
    }
}

// An unsaved script has no name: use its first comment line ("# Count the
// words ..."), the way a person would label it.
std::string name_for(const std::string& title, const std::string& script) {
    if (!title.empty() && title != "Untitled") return title;
    std::istringstream in(script);
    for (std::string line; std::getline(in, line);) {
        const auto b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        if (line.compare(b, 2, "#!") == 0) continue;
        if (line[b] != '#') break;
        std::string t = line.substr(line.find_first_not_of("# \t", b) == std::string::npos ? line.size() : line.find_first_not_of("# \t", b));
        while (!t.empty() && (t.back() == ' ' || t.back() == '.' || t.back() == '\r')) t.pop_back();
        if (t.empty()) continue;
        if (t.size() > 60) t = t.substr(0, 57) + "...";
        return t;
    }
    return "Untitled";
}

}  // namespace

const LogEntry* Logbook::find(const std::string& id) const {
    for (const auto& e : entries) if (e.id == id) return &e;
    return nullptr;
}
LogEntry* Logbook::find(const std::string& id) {
    for (auto& e : entries) if (e.id == id) return &e;
    return nullptr;
}

std::string log_id(const std::string& script) {
    // Trailing blank lines and spaces do not make a new script.
    std::string s = script;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return fnv(s);
}

std::string log_run(Logbook& b, const LogRun& r) {
    if (r.script.find_first_not_of(" \t\r\n") == std::string::npos || r.script.size() > kMaxScript) return {};
    const std::string id = log_id(r.script);
    LogEntry e;
    if (auto it = std::find_if(b.entries.begin(), b.entries.end(), [&](const LogEntry& x) { return x.id == id; });
        it != b.entries.end()) {
        e = std::move(*it);
        b.entries.erase(it);
    } else {
        e.id = id;
        e.script = r.script;
        e.first = r.when;
    }
    // An unsaved script is "Untitled"; it does not wipe the name it had (opened from the journal).
    if (!r.title.empty() && !(r.title == "Untitled" && !e.title.empty())) e.title = name_for(r.title, r.script);
    if (e.title.empty()) e.title = name_for("", r.script);
    e.from = r.from == "flow" ? "flow" : "script";
    if (!r.flow.empty()) e.flow = r.flow;
    e.last = r.when;
    ++e.runs;
    const bool ok = !r.signaled && r.exit_code == 0;
    if (ok) ++e.clean;
    e.last_exit = r.exit_code;
    e.last_signaled = r.signaled;
    e.last_signal = r.signal;
    e.last_sandbox = r.sandbox;
    b.entries.insert(b.entries.begin(), std::move(e));
    trim_to_cap(b);
    return id;
}

std::string log_entry(Logbook& b, const std::string& title, const std::string& script, std::int64_t when) {
    if (script.find_first_not_of(" \t\r\n") == std::string::npos || script.size() > kMaxScript) return {};
    const std::string id = log_id(script);
    if (b.find(id)) return id;
    LogEntry e;
    e.id = id;
    e.title = name_for(title, script);
    e.script = script;
    e.first = e.last = when;
    b.entries.insert(b.entries.begin(), std::move(e));
    trim_to_cap(b);
    return id;
}

bool log_note(Logbook& b, const std::string& id, const std::string& note) {
    auto* e = b.find(id);
    if (!e) return false;
    e->note = note;
    return true;
}

bool log_append(Logbook& b, const std::string& id, const std::string& text) {
    auto* e = b.find(id);
    if (!e) return false;
    std::string n = e->note;
    while (!n.empty() && (n.back() == '\n' || n.back() == ' ')) n.pop_back();
    e->note = n.empty() ? text : n + "\n\n" + text;
    return true;
}

bool log_forget(Logbook& b, const std::string& id) {
    const auto n = b.entries.size();
    std::erase_if(b.entries, [&](const LogEntry& e) { return e.id == id; });
    return b.entries.size() != n;
}

std::vector<const LogEntry*> log_search(const Logbook& b, const std::string& query) {
    std::vector<std::string> words;
    {
        std::istringstream in(fold(query));
        for (std::string w; in >> w;) words.push_back(w);
    }
    std::vector<const LogEntry*> out;
    for (const auto& e : b.entries) {
        const std::string hay = fold(e.title + "\n" + e.note + "\n" + e.script);
        if (std::all_of(words.begin(), words.end(), [&](const std::string& w) { return hay.find(w) != std::string::npos; }))
            out.push_back(&e);
    }
    return out;
}

Logbook load_logbook(const std::string& file) {
    Logbook b;
    std::ifstream f(file);
    if (!f) return b;
    try {
        json j;
        f >> j;
        if (!j.contains("entries") || !j["entries"].is_array()) return b;
        for (const auto& x : j["entries"]) {
            if (!x.is_object()) continue;
            LogEntry e;
            e.title = x.value("title", std::string());
            e.script = x.value("script", std::string());
            if (e.script.empty()) continue;
            e.id = log_id(e.script);
            e.from = x.value("from", std::string("script")) == "flow" ? "flow" : "script";
            e.flow = x.value("flow", std::string());
            e.first = x.value("first", std::int64_t{0});
            e.last = x.value("last", std::int64_t{0});
            e.runs = x.value("runs", 0);
            e.clean = x.value("clean", 0);
            e.last_exit = x.value("last_exit", 0);
            e.last_signaled = x.value("last_signaled", false);
            e.last_signal = x.value("last_signal", 0);
            e.last_sandbox = x.value("last_sandbox", true);
            e.note = x.value("note", std::string());
            if (!b.find(e.id)) b.entries.push_back(std::move(e));
        }
        std::stable_sort(b.entries.begin(), b.entries.end(), [](const LogEntry& a, const LogEntry& c) { return a.last > c.last; });
    } catch (const std::exception&) {
        b.entries.clear();
    }
    return b;
}

bool save_logbook(const std::string& file, const Logbook& b) {
    try {
        fs::create_directories(fs::path(file).parent_path());
        json j = {{"version", 1}, {"entries", json::array()}};
        for (const auto& e : b.entries) {
            json x = {{"title", e.title}, {"script", e.script}, {"from", e.from}, {"first", e.first}, {"last", e.last},
                      {"runs", e.runs}, {"clean", e.clean}, {"last_exit", e.last_exit},
                      {"last_signaled", e.last_signaled}, {"last_signal", e.last_signal},
                      {"last_sandbox", e.last_sandbox}, {"note", e.note}};
            if (!e.flow.empty()) x["flow"] = e.flow;
            j["entries"].push_back(x);
        }
        const std::string tmp = file + ".tmp";
        {
            std::ofstream f(tmp);
            if (!f) return false;
            f << j.dump(2, ' ', false, json::error_handler_t::replace) << "\n";
            if (!f) return false;
        }
        fs::rename(tmp, file);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace mage::model
