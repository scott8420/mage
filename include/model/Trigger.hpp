#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// s008 -- milestone 7: triggers. A script that runs on its own: on a timer,
// when a file or folder changes, or when you log in.
//
// Mage does not run a scheduler of its own. A trigger becomes systemd user
// units (no root): a .service that runs a copy of the script, plus a .timer
// (OnCalendar=) or a .path (PathChanged=) that starts it, or, for "at login",
// the service wanted by default.target. This file is the data, the words and
// the unit text; the Triggers page shows that text before it is installed,
// because the units are part of the lesson. Running systemctl / journalctl is
// the Systemd seam's job (Systemd.hpp).
//
// GTK-free; the selftest runs every unit through `systemd-analyze verify`.
// docs/triggers.md.
// ─────────────────────────────────────────────────────────────────────────────
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mage::model {

enum class When { Every, Daily, Weekly, Calendar, FileChanged, Login };

struct Trigger {
    std::string id;                // "back-up-photos": the units are mage-<id>.*
    std::string name;              // "Back up photos"
    When        when = When::Daily;
    int         every_minutes = 60;     // Every: one of every_choices()
    std::string time = "09:00";         // Daily / Weekly: HH:MM, 24-hour
    std::string weekday = "Mon";        // Weekly: Mon .. Sun
    std::string calendar;               // Calendar: systemd's OnCalendar= words
    std::string path;                   // FileChanged: an absolute file or folder
    std::string workdir;                // where it runs (absolute); "" = home
    std::string script;                 // the script; installed as a copy
    bool        persistent = true;      // timers: run a missed one after boot
    bool        installed = false;      // Mage installed it (as far as Mage knows)
    std::int64_t created = 0;           // unix seconds
};

// The choices for "every": 5, 10, 15, 30 minutes; 1, 2, 3, 4, 6, 12 hours.
// Each divides the hour or the day, so it is an exact OnCalendar=.
const std::vector<int>& every_choices();
const std::vector<std::string>& weekdays();   // Mon .. Sun
const char* when_label(When w);               // "Every …", "When a file or folder changes"

// A unit-safe id from a name: "Back up photos!" -> "back-up-photos".
std::string slug(const std::string& name);
// The name of each unit.
std::string service_unit(const Trigger& t);   // mage-<id>.service
std::string trigger_unit(const Trigger& t);   // mage-<id>.timer / .path / "" (login)
std::string enable_unit(const Trigger& t);    // what `systemctl --user enable` gets

// In words: "every 15 minutes", "every day at 09:00", "every Monday at 09:00",
// "when ~/Photos changes", "when you log in", "on systemd's calendar: ...".
std::string describe(const Trigger& t, const std::string& home = "");
// The OnCalendar= value for timer kinds; "" for the others.
std::string on_calendar(const Trigger& t);

// "" when the trigger can be installed, else what is wrong, in words.
std::string check_trigger(const Trigger& t);

// systemd's own quoting for a value in ExecStart= ("..." with \ " escaped,
// % -> %%, $ -> $$), and for a whole-line value (% -> %%).
std::string systemd_quote(const std::string& s);
std::string systemd_value(const std::string& s);

struct Units {
    std::string service_name, service_text;
    std::string trigger_name, trigger_text;   // empty for at-login
};
// The unit files for a trigger whose script copy lives at `script_file`.
// `home` is the default working folder. Commented, for people to read.
Units units(const Trigger& t, const std::string& script_file, const std::string& home);

// The files of an installed trigger: the script copy in `scripts_dir`
// (<id>.sh, 0700) and the units in `units_dir` (~/.config/systemd/user).
// Never overwrites a unit Mage did not write. false + `why` on failure.
std::string script_file(const Trigger& t, const std::string& scripts_dir);
bool write_trigger_files(const Trigger& t, const std::string& scripts_dir, const std::string& units_dir,
                         const std::string& home, std::string& why);
// Removes them again (only files Mage wrote). Missing files are fine.
bool remove_trigger_files(const Trigger& t, const std::string& scripts_dir, const std::string& units_dir,
                          std::string& why);

// Kept triggers (~/.local/share/mage/triggers.json), with their scripts.
std::vector<Trigger> load_triggers(const std::string& file);   // missing / broken -> none
bool save_triggers(const std::string& file, const std::vector<Trigger>& ts);
// An id not used by any of `ts` (adds -2, -3 ...).
std::string unique_id(const std::string& id, const std::vector<Trigger>& ts, const std::string& except = "");

// `systemctl show -p A,B` output (A=x\nB=y) as a map.
std::map<std::string, std::string> parse_show(const std::string& text);
// A systemd timestamp from `show` ("Wed 2026-12-02 09:00:00 UTC", "", "n/a")
// as words: "" when unset.
std::string when_words(const std::string& stamp);

}  // namespace mage::model
