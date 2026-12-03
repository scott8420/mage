#include "model/Run.hpp"

#include "json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

namespace mage::model {

namespace {

std::string text_of(const std::string& s, const Run& r) {
    return s.substr(r.begin, r.end - r.begin);
}

bool is_command(const Run& r) {
    return r.owner == Owner::External || r.owner == Owner::Builtin || r.owner == Owner::Function;
}

// The flags (and arguments) after command run `i`, up to the next command or
// plumbing. Short flags are split into letters: "-rf" -> r, f.
struct After {
    std::set<char>        letters;
    std::set<std::string> longs;
    std::vector<std::string> args;    // every word after it, flags too, as written
    std::size_t next = 0;   // index of the first run after the command's words
};

After words_after(const std::string& s, const std::vector<Run>& runs, std::size_t i) {
    After a;
    std::size_t j = i + 1;
    for (; j < runs.size(); ++j) {
        const Run& r = runs[j];
        if (r.owner == Owner::Plumbing || r.owner == Owner::Keyword || r.owner == Owner::Comment) break;
        if (is_command(r)) break;
        const std::string t = text_of(s, r);
        a.args.push_back(t);
        if (r.owner == Owner::Flag) {
            if (t.rfind("--", 0) == 0) a.longs.insert(t.substr(2, t.find('=') == std::string::npos
                                                                     ? std::string::npos : t.find('=') - 2));
            else if (t.size() > 1 && t[0] == '-') for (char c : t.substr(1)) a.letters.insert(c);
        }
    }
    a.next = j;
    return a;
}

bool has(const After& a, char c, const char* lng = nullptr) {
    return a.letters.count(c) || (lng && a.longs.count(lng));
}

}  // namespace

std::vector<Danger> dangers(const std::string& script, const std::vector<Run>& runs) {
    std::vector<Danger> out;
    auto add = [&](const Run& r, std::string what, std::string why) {
        out.push_back({r.begin, r.end, std::move(what), std::move(why)});
    };
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const Run& r = runs[i];
        // sudo / doas / pkexec put the next word in "command position" for a
        // human, but bash sees it as sudo's argument: check those words too.
        std::string w = text_of(script, r);
        const auto slash = w.rfind('/');
        if (slash != std::string::npos) w = w.substr(slash + 1);   // /bin/rm -> rm
        const bool cmd = is_command(r);
        const bool after_root = r.owner == Owner::Argument &&
                                (r.cmd == "sudo" || r.cmd == "doas" || r.cmd == "pkexec");
        if (!cmd && !after_root) continue;

        const After a = words_after(script, runs, i);
        if (w == "sudo" || w == "doas" || w == "pkexec" || (w == "su" && cmd)) {
            add(r, w, "runs what follows as root (the administrator): it can change or delete anything on the system");
        } else if (w == "rm") {
            const bool rec = has(a, 'r', "recursive") || has(a, 'R');
            const bool force = has(a, 'f', "force");
            std::string what = "rm";
            if (rec || force) what += std::string(" -") + (rec ? "r" : "") + (force ? "f" : "");
            add(r, what, rec ? "deletes files and whole folders; there is no trash and no undo"
                             : "deletes files; there is no trash and no undo");
        } else if (w == "rmdir" || w == "unlink") {
            add(r, w, "deletes; there is no trash and no undo");
        } else if (w == "dd") {
            add(r, "dd", "copies raw bytes; pointed at the wrong of= it overwrites a whole disk");
        } else if (w.rfind("mkfs", 0) == 0 || w == "wipefs" || w == "fdisk" || w == "parted" || w == "sfdisk") {
            add(r, w, "rewrites a disk or partition; everything on it is lost");
        } else if (w == "shred") {
            add(r, "shred", "overwrites files so they can never be recovered");
        } else if ((w == "chmod" || w == "chown" || w == "chgrp") && has(a, 'R', "recursive")) {
            add(r, w + " -R", "changes permissions or owner of every file under a folder at once");
        } else if (w == "find" && std::find(a.args.begin(), a.args.end(), "-delete") != a.args.end()) {
            add(r, "find -delete", "deletes every file it finds; there is no trash and no undo");
        } else if (w == "find" && std::find(a.args.begin(), a.args.end(), "-exec") != a.args.end() &&
                   std::find(a.args.begin(), a.args.end(), "rm") != a.args.end()) {
            add(r, "find -exec rm", "deletes every file it finds; there is no trash and no undo");
        } else if (w == "reboot" || w == "shutdown" || w == "poweroff" || w == "halt") {
            add(r, w, "turns the computer off or restarts it");
        } else if (w == "kill" || w == "killall" || w == "pkill") {
            add(r, w, "stops running programs; unsaved work in them is lost");
        } else if (w == "curl" || w == "wget") {
            // download | bash: runs whatever the server sends, unseen.
            std::size_t j = a.next;
            if (j < runs.size() && runs[j].owner == Owner::Plumbing && text_of(script, runs[j]) == "|") {
                std::size_t k = j + 1;
                while (k < runs.size() && !is_command(runs[k]) && runs[k].owner == Owner::Argument) ++k;
                if (k < runs.size() && is_command(runs[k])) {
                    std::string sh = text_of(script, runs[k]);
                    const auto sl = sh.rfind('/');
                    if (sl != std::string::npos) sh = sh.substr(sl + 1);
                    if (sh == "sudo" && k + 1 < runs.size()) {
                        sh = text_of(script, runs[k + 1]);
                    }
                    if (sh == "bash" || sh == "sh" || sh == "zsh" || sh == "dash" || sh == "python3" ||
                        sh == "python" || sh == "perl")
                        add(r, w + " | " + sh, "runs whatever the server sends, without you seeing it first");
                }
            }
        }
        if (w == "eval" && cmd) {
            add(r, "eval", "runs text as a command; with outside input that is a door left open");
        }
    }
    // Writing straight onto a disk device: > /dev/sda
    for (std::size_t i = 0; i + 1 < runs.size(); ++i) {
        const std::string t = text_of(script, runs[i]);
        if (runs[i].owner == Owner::Plumbing && (t == ">" || t == ">>" || t == "1>")) {
            const std::string to = text_of(script, runs[i + 1]);
            if (to.rfind("/dev/", 0) == 0 && to != "/dev/null" && to != "/dev/stdout" &&
                to != "/dev/stderr" && to.rfind("/dev/tty", 0) != 0 && to.rfind("/dev/fd/", 0) != 0)
                out.push_back({runs[i].begin, runs[i + 1].end, "> " + to,
                               "writes straight onto a device; on a disk that destroys what is on it"});
        }
    }
    std::sort(out.begin(), out.end(), [](const Danger& x, const Danger& y) { return x.begin < y.begin; });
    return out;
}

std::string exit_words(int code, bool signaled, int sig) {
    auto signame = [](int s) -> std::string {
        switch (s) {
            case 1:  return "Hung up (SIGHUP)";
            case 2:  return "Stopped by Ctrl+C (SIGINT)";
            case 3:  return "Quit (SIGQUIT)";
            case 6:  return "Aborted (SIGABRT)";
            case 9:  return "Killed (SIGKILL)";
            case 11: return "Crashed: bad memory access (SIGSEGV)";
            case 13: return "Pipe closed (SIGPIPE)";
            case 15: return "Stopped (SIGTERM)";
            default: return "Stopped by signal " + std::to_string(s);
        }
    };
    if (signaled) return signame(sig);
    switch (code) {
        case 0:   return "Success (0)";
        case 1:   return "Failed (1)";
        case 2:   return "Wrong usage or a syntax error (2)";
        case 126: return "Found but could not run: not executable or no permission (126)";
        case 127: return "Command not found (127)";
        default:  break;
    }
    if (code > 128 && code < 128 + 65) return signame(code - 128) + " (" + std::to_string(code) + ")";
    return "Failed (" + std::to_string(code) + ")";
}

namespace {
std::string cap_output(std::string s) {
    if (s.size() <= kMaxOutput) return s;
    // Keep the tail -- the end of the output is where the error is -- and cut
    // on a UTF-8 boundary.
    std::size_t from = s.size() - kMaxOutput;
    while (from < s.size() && (static_cast<unsigned char>(s[from]) & 0xC0) == 0x80) ++from;
    return "[... earlier output cut ...]\n" + s.substr(from);
}
}  // namespace

void history_add(std::vector<RunRecord>& h, RunRecord r) {
    r.output = cap_output(std::move(r.output));
    h.insert(h.begin(), std::move(r));
    if (h.size() > kMaxHistory) h.resize(kMaxHistory);
}

// ── The pump: encode and decode side by side, so a field added to one is seen
// missing from the other.
namespace {
nlohmann::json encode(const RunRecord& r) {
    return {{"when", r.when}, {"title", r.title}, {"where", r.where}, {"sandbox", r.sandbox},
            {"check_only", r.check_only}, {"exit_code", r.exit_code}, {"signaled", r.signaled},
            {"signal", r.signal}, {"ms", r.ms}, {"output", r.output}};
}
RunRecord decode(const nlohmann::json& j) {
    RunRecord r;
    r.when       = j.value("when", std::int64_t{0});
    r.title      = j.value("title", std::string{});
    r.where      = j.value("where", std::string{});
    r.sandbox    = j.value("sandbox", false);
    r.check_only = j.value("check_only", false);
    r.exit_code  = j.value("exit_code", 0);
    r.signaled   = j.value("signaled", false);
    r.signal     = j.value("signal", 0);
    r.ms         = j.value("ms", std::int64_t{0});
    r.output     = cap_output(j.value("output", std::string{}));
    return r;
}
}  // namespace

std::vector<RunRecord> load_history(const std::string& file) {
    std::vector<RunRecord> out;
    std::ifstream f(file);
    if (!f) return out;
    try {
        nlohmann::json j;
        f >> j;
        if (j.contains("runs") && j["runs"].is_array())
            for (const auto& e : j["runs"])
                if (e.is_object() && out.size() < kMaxHistory) out.push_back(decode(e));
    } catch (const std::exception&) {
        out.clear();
    }
    return out;
}

bool save_history(const std::string& file, const std::vector<RunRecord>& h) {
    try {
        fs::create_directories(fs::path(file).parent_path());
        nlohmann::json j;
        j["version"] = 1;
        j["runs"] = nlohmann::json::array();
        for (const auto& r : h) j["runs"].push_back(encode(r));
        const std::string tmp = file + ".tmp";
        {
            std::ofstream f(tmp);
            if (!f) return false;
            // replace: output from a script may hold bytes that are not UTF-8
            f << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
            if (!f) return false;
        }
        fs::rename(tmp, file);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool make_sandbox(const std::string& dir, std::string& why) {
    try {
        const fs::path d(dir);
        if (d.empty() || d == d.root_path()) { why = "refusing to use " + dir + " as a sandbox"; return false; }
        std::error_code ec;
        if (fs::exists(d, ec)) {
            // Only empty a folder that Mage made: it carries a marker.
            if (!fs::exists(d / ".mage-sandbox", ec)) {
                why = dir + " exists and is not a Mage sandbox; leaving it alone";
                return false;
            }
            fs::remove_all(d);
        }
        fs::create_directories(d / "photos");
        std::ofstream(d / ".mage-sandbox") << "A scratch folder made by Mage. It is emptied before each sandbox run.\n";
        std::ofstream(d / "notes.txt")
            << "Shopping: milk, eggs, bread\n"
               "TODO: call the bank\n"
               "Idea: a script that renames my photos by date\n"
               "TODO: back up the laptop\n"
               "Remember: the cat's vet visit is on Friday\n";
        std::ofstream(d / "data.csv")
            << "name,city,age,score\n"
               "Ada,London,36,91\n"
               "Linus,Helsinki,28,77\n"
               "Grace,New York,45,88\n"
               "Ken,Murray Hill,41,95\n"
               "Margaret,Boston,33,82\n";
        std::ofstream(d / "server.log")
            << "2026-12-01 09:00:01 INFO  started\n"
               "2026-12-01 09:00:05 INFO  listening on port 8080\n"
               "2026-12-01 09:14:22 WARN  slow request: /search took 2.1s\n"
               "2026-12-01 09:15:03 ERROR database timeout\n"
               "2026-12-01 09:15:04 INFO  retrying\n"
               "2026-12-01 09:15:05 INFO  database ok\n"
               "2026-12-01 10:02:44 ERROR disk almost full: 97%\n"
               "2026-12-01 10:30:00 INFO  shutting down\n";
        std::ofstream(d / "words.txt")
            << "apple\nbanana\ncherry\napple\ndate\nbanana\napple\nelderberry\nfig\ngrape\n";
        for (const char* p : {"beach.jpg", "birthday.jpg", "cat.jpg", "IMG_0042.JPG", "holiday 2025.png"})
            std::ofstream(d / "photos" / p) << "(a placeholder, not a real picture)\n";
        return true;
    } catch (const std::exception& e) {
        why = e.what();
        return false;
    }
}

}  // namespace mage::model
