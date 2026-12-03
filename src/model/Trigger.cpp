#include "model/Trigger.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace mage::model {

const std::vector<int>& every_choices() {
    static const std::vector<int> v = {5, 10, 15, 30, 60, 120, 180, 240, 360, 720};
    return v;
}

const std::vector<std::string>& weekdays() {
    static const std::vector<std::string> v = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    return v;
}

const char* when_label(When w) {
    switch (w) {
        case When::Every:       return "Every few minutes or hours";
        case When::Daily:       return "Every day";
        case When::Weekly:      return "Every week";
        case When::Calendar:    return "On a calendar (systemd's words)";
        case When::FileChanged: return "When a file or folder changes";
        case When::Login:       return "When I log in";
    }
    return "";
}

std::string slug(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) && u < 0x80) out += static_cast<char>(std::tolower(u));
        else if (!out.empty() && out.back() != '-') out += '-';
        if (out.size() >= 40) break;
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "trigger" : out;
}

std::string service_unit(const Trigger& t) { return "mage-" + t.id + ".service"; }

std::string trigger_unit(const Trigger& t) {
    switch (t.when) {
        case When::FileChanged: return "mage-" + t.id + ".path";
        case When::Login:       return "";
        default:                return "mage-" + t.id + ".timer";
    }
}

std::string enable_unit(const Trigger& t) {
    const auto u = trigger_unit(t);
    return u.empty() ? service_unit(t) : u;
}

namespace {

bool good_time(const std::string& t) {
    if (t.size() != 5 || t[2] != ':') return false;
    for (const int i : {0, 1, 3, 4})
        if (!std::isdigit(static_cast<unsigned char>(t[static_cast<std::size_t>(i)]))) return false;
    const int h = std::stoi(t.substr(0, 2)), m = std::stoi(t.substr(3, 2));
    return h < 24 && m < 60;
}

std::string day_name(const std::string& d) {
    static const std::map<std::string, std::string> names = {
        {"Mon", "Monday"}, {"Tue", "Tuesday"}, {"Wed", "Wednesday"}, {"Thu", "Thursday"},
        {"Fri", "Friday"}, {"Sat", "Saturday"}, {"Sun", "Sunday"}};
    const auto it = names.find(d);
    return it == names.end() ? d : it->second;
}

std::string tilde(const std::string& p, const std::string& home) {
    if (!home.empty() && p.rfind(home, 0) == 0 && (p.size() == home.size() || p[home.size()] == '/'))
        return "~" + p.substr(home.size());
    return p;
}

bool has_control(const std::string& s) {
    return std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

}  // namespace

std::string describe(const Trigger& t, const std::string& home) {
    switch (t.when) {
        case When::Every: {
            const int m = t.every_minutes;
            if (m % 60 == 0) return m == 60 ? "every hour" : "every " + std::to_string(m / 60) + " hours";
            return "every " + std::to_string(m) + " minutes";
        }
        case When::Daily:       return "every day at " + t.time;
        case When::Weekly:      return "every " + day_name(t.weekday) + " at " + t.time;
        case When::Calendar:    return "on systemd's calendar: " + t.calendar;
        case When::FileChanged: return "when " + tilde(t.path, home) + " changes";
        case When::Login:       return "when you log in";
    }
    return "";
}

std::string on_calendar(const Trigger& t) {
    switch (t.when) {
        case When::Every: {
            const int m = t.every_minutes;
            if (m < 60) return "*:0/" + std::to_string(m);
            if (m == 60) return "hourly";
            return "*-*-* 0/" + std::to_string(m / 60) + ":00:00";
        }
        case When::Daily:    return "*-*-* " + t.time + ":00";
        case When::Weekly:   return t.weekday + " *-*-* " + t.time + ":00";
        case When::Calendar: return t.calendar;
        default:             return "";
    }
}

std::string check_trigger(const Trigger& t) {
    if (t.name.find_first_not_of(" \t") == std::string::npos) return "Give it a name.";
    if (has_control(t.name)) return "The name has to be one line.";
    if (t.id.empty() || t.id != slug(t.id)) return "Mage could not make a unit name from that name.";
    if (t.script.find_first_not_of(" \t\r\n") == std::string::npos) return "There is no script to run.";
    if (!t.workdir.empty() && (t.workdir[0] != '/' || has_control(t.workdir)))
        return "The folder it runs in has to be a full path (starting with /).";
    switch (t.when) {
        case When::Every: {
            const auto& c = every_choices();
            if (std::find(c.begin(), c.end(), t.every_minutes) == c.end()) return "Pick how often from the list.";
            break;
        }
        case When::Daily:
        case When::Weekly:
            if (!good_time(t.time)) return "The time is HH:MM on a 24-hour clock, like 09:00 or 18:30.";
            if (t.when == When::Weekly &&
                std::find(weekdays().begin(), weekdays().end(), t.weekday) == weekdays().end())
                return "Pick a day of the week.";
            break;
        case When::Calendar:
            if (t.calendar.find_first_not_of(" \t") == std::string::npos) return "Write a calendar, like Mon..Fri 08:30.";
            if (has_control(t.calendar)) return "The calendar has to be one line.";
            break;
        case When::FileChanged:
            if (t.path.empty() || t.path[0] != '/') return "Choose the file or folder to watch (a full path).";
            if (has_control(t.path)) return "That path has a line break in it.";
            break;
        case When::Login:
            break;
    }
    return "";
}

std::string systemd_value(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '%') out += "%%";
        else if (c == '\n' || c == '\r') out += ' ';
        else out += c;
    }
    return out;
}

std::string systemd_quote(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '%':  out += "%%"; break;
            case '$':  out += "$$"; break;
            case '\n': out += "\\n"; break;
            default:   out += c;
        }
    }
    return out + "\"";
}

Units units(const Trigger& t, const std::string& script_file, const std::string& home) {
    Units u;
    const std::string name = systemd_value(t.name);
    const std::string words = systemd_value(describe(t, home));
    u.service_name = service_unit(t);
    u.service_text =
        "# Written by Mage for the trigger \"" + name + "\" (" + words + ").\n"
        "# Remove it on Mage's Triggers page, or: systemctl --user disable --now " + enable_unit(t) + "\n"
        "[Unit]\n"
        "Description=Mage: " + name + "\n"
        "\n"
        "[Service]\n"
        "# oneshot: the script runs to the end, then the service is done until next time.\n"
        "Type=oneshot\n"
        "WorkingDirectory=" + systemd_value(t.workdir.empty() ? home : t.workdir) + "\n"
        "ExecStart=/bin/bash " + systemd_quote(script_file) + "\n";
    if (t.when == When::Login)
        u.service_text += "\n[Install]\n"
                          "# Started with your session: default.target is \"you are logged in\".\n"
                          "WantedBy=default.target\n";

    if (t.when == When::FileChanged) {
        u.trigger_name = trigger_unit(t);
        u.trigger_text =
            "# Written by Mage: starts " + u.service_name + " " + words + ".\n"
            "[Unit]\n"
            "Description=Mage: " + name + " (watch)\n"
            "\n"
            "[Path]\n"
            "# PathChanged: when the file is written and closed, or the folder's list of files changes.\n"
            "PathChanged=" + systemd_value(t.path) + "\n"
            "Unit=" + u.service_name + "\n"
            "\n"
            "[Install]\n"
            "WantedBy=default.target\n";
    } else if (t.when != When::Login) {
        u.trigger_name = trigger_unit(t);
        u.trigger_text =
            "# Written by Mage: starts " + u.service_name + " " + words + ".\n"
            "[Unit]\n"
            "Description=Mage: " + name + " (timer)\n"
            "\n"
            "[Timer]\n"
            "OnCalendar=" + systemd_value(on_calendar(t)) + "\n" +
            (t.persistent ? "# Persistent: if the computer was off at that time, run once when it is back.\n"
                            "Persistent=true\n"
                          : std::string()) +
            "Unit=" + u.service_name + "\n"
            "\n"
            "[Install]\n"
            "WantedBy=timers.target\n";
    }
    return u;
}

std::string script_file(const Trigger& t, const std::string& scripts_dir) {
    return (fs::path(scripts_dir) / (t.id + ".sh")).string();
}

namespace {

bool mage_wrote(const fs::path& unit) {
    std::ifstream f(unit);
    std::string first;
    std::getline(f, first);
    return first.rfind("# Written by Mage", 0) == 0;
}

bool write_file(const fs::path& p, const std::string& text, fs::perms perms) {
    const fs::path tmp = p.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << text;
        if (!f) return false;
    }
    fs::permissions(tmp, perms, fs::perm_options::replace);
    fs::rename(tmp, p);
    return true;
}

// Every unit name a trigger with this id could have (the kind may have changed).
std::vector<std::string> all_unit_names(const Trigger& t) {
    return {"mage-" + t.id + ".service", "mage-" + t.id + ".timer", "mage-" + t.id + ".path"};
}

}  // namespace

bool write_trigger_files(const Trigger& t, const std::string& scripts_dir, const std::string& units_dir,
                         const std::string& home, std::string& why) {
    if (const auto bad = check_trigger(t); !bad.empty()) { why = bad; return false; }
    try {
        const fs::path sd(scripts_dir), ud(units_dir);
        fs::create_directories(sd);
        fs::create_directories(ud);
        for (const auto& n : all_unit_names(t))
            if (fs::exists(ud / n) && !mage_wrote(ud / n)) {
                why = (ud / n).string() + " exists and Mage did not write it; leaving it alone";
                return false;
            }
        const std::string sf = script_file(t, scripts_dir);
        std::string text = t.script;
        if (!text.empty() && text.back() != '\n') text += '\n';
        if (!write_file(sf, text, fs::perms::owner_all)) { why = "could not write " + sf; return false; }
        const auto u = units(t, sf, home);
        // A kind that changed leaves a stale timer / path behind: drop it.
        for (const auto& n : all_unit_names(t))
            if (n != u.service_name && n != u.trigger_name && fs::exists(ud / n)) fs::remove(ud / n);
        const auto rw = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::others_read;
        if (!write_file(ud / u.service_name, u.service_text, rw)) { why = "could not write " + u.service_name; return false; }
        if (!u.trigger_name.empty() && !write_file(ud / u.trigger_name, u.trigger_text, rw)) {
            why = "could not write " + u.trigger_name;
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        why = e.what();
        return false;
    }
}

bool remove_trigger_files(const Trigger& t, const std::string& scripts_dir, const std::string& units_dir,
                          std::string& why) {
    try {
        const fs::path ud(units_dir);
        for (const auto& n : all_unit_names(t))
            if (fs::exists(ud / n)) {
                if (!mage_wrote(ud / n)) { why = (ud / n).string() + " was not written by Mage; leaving it"; return false; }
                fs::remove(ud / n);
            }
        fs::remove(script_file(t, scripts_dir));
        return true;
    } catch (const std::exception& e) {
        why = e.what();
        return false;
    }
}

namespace {

const char* when_key(When w) {
    switch (w) {
        case When::Every:       return "every";
        case When::Daily:       return "daily";
        case When::Weekly:      return "weekly";
        case When::Calendar:    return "calendar";
        case When::FileChanged: return "file";
        case When::Login:       return "login";
    }
    return "daily";
}

std::optional<When> when_of(const std::string& k) {
    for (const When w : {When::Every, When::Daily, When::Weekly, When::Calendar, When::FileChanged, When::Login})
        if (k == when_key(w)) return w;
    return std::nullopt;
}

std::string str(const nlohmann::json& j, const char* k) {
    const auto it = j.find(k);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

}  // namespace

std::vector<Trigger> load_triggers(const std::string& file) {
    std::vector<Trigger> out;
    try {
        std::ifstream f(file);
        if (!f) return out;
        const auto j = nlohmann::json::parse(f, nullptr, false);
        if (!j.is_object() || !j.contains("triggers") || !j["triggers"].is_array()) return out;
        for (const auto& e : j["triggers"]) {
            if (!e.is_object()) continue;
            Trigger t;
            t.id = str(e, "id");
            t.name = str(e, "name");
            const auto w = when_of(str(e, "when"));
            if (!w || t.id.empty() || t.id != slug(t.id)) continue;
            t.when = *w;
            if (auto it = e.find("every_minutes"); it != e.end() && it->is_number_integer()) t.every_minutes = it->get<int>();
            if (auto s = str(e, "time"); !s.empty()) t.time = s;
            if (auto s = str(e, "weekday"); !s.empty()) t.weekday = s;
            t.calendar = str(e, "calendar");
            t.path = str(e, "path");
            t.workdir = str(e, "workdir");
            t.script = str(e, "script");
            if (auto it = e.find("persistent"); it != e.end() && it->is_boolean()) t.persistent = it->get<bool>();
            if (auto it = e.find("installed"); it != e.end() && it->is_boolean()) t.installed = it->get<bool>();
            if (auto it = e.find("created"); it != e.end() && it->is_number_integer()) t.created = it->get<std::int64_t>();
            if (std::any_of(out.begin(), out.end(), [&](const Trigger& o) { return o.id == t.id; })) continue;
            out.push_back(std::move(t));
        }
    } catch (const std::exception&) {
        out.clear();
    }
    return out;
}

bool save_triggers(const std::string& file, const std::vector<Trigger>& ts) {
    try {
        fs::create_directories(fs::path(file).parent_path());
        nlohmann::json j;
        j["version"] = 1;
        j["triggers"] = nlohmann::json::array();
        for (const auto& t : ts)
            j["triggers"].push_back({{"id", t.id}, {"name", t.name}, {"when", when_key(t.when)},
                                     {"every_minutes", t.every_minutes}, {"time", t.time},
                                     {"weekday", t.weekday}, {"calendar", t.calendar}, {"path", t.path},
                                     {"workdir", t.workdir}, {"script", t.script},
                                     {"persistent", t.persistent}, {"installed", t.installed},
                                     {"created", t.created}});
        const std::string tmp = file + ".tmp";
        {
            std::ofstream f(tmp);
            if (!f) return false;
            f << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
            if (!f) return false;
        }
        fs::rename(tmp, file);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string unique_id(const std::string& id, const std::vector<Trigger>& ts, const std::string& except) {
    const auto used = [&](const std::string& c) {
        return std::any_of(ts.begin(), ts.end(), [&](const Trigger& t) { return t.id == c && t.id != except; });
    };
    if (!used(id)) return id;
    for (int n = 2;; ++n) {
        const std::string c = id + "-" + std::to_string(n);
        if (!used(c)) return c;
    }
}

std::map<std::string, std::string> parse_show(const std::string& text) {
    std::map<std::string, std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        auto nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = text.substr(at, nl - at);
        if (const auto eq = line.find('='); eq != std::string::npos && eq > 0)
            out[line.substr(0, eq)] = line.substr(eq + 1);
        at = nl + 1;
    }
    return out;
}

std::string when_words(const std::string& stamp) {
    if (stamp.empty() || stamp == "n/a" || stamp == "0") return "";
    return stamp;
}

}  // namespace mage::model
