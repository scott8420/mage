#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Logbook -- the Journal page's data (s021): every script you ran, kept
// with its text, how its runs went, and your own notes. GTK-free.
//
// (Named Logbook in code because core::Journal is the undo journal; the page
// and the person call it the Journal.)
//
//   One entry per script TEXT: running the same text again counts another
//   run on the same entry (the newest title wins); a changed script is a new
//   entry, so the journal shows how a script grew. Checks (bash -n) are not
//   runs and are not kept. A run from the Flow page keeps the flow too, so it
//   can open as a flow again.
//
//   Newest first. Past kMaxEntries the oldest entry with no note goes; an
//   entry you wrote a note on is never dropped by the cap.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct LogEntry {
    std::string  id;              // from the script text (stable across runs)
    std::string  title;           // the document's / flow's name when it last ran
    std::string  script;
    std::string  from = "script"; // "script" or "flow"
    std::string  flow;            // the .mageflow JSON, for "flow" entries
    std::int64_t first = 0, last = 0;   // unix seconds
    int          runs = 0, clean = 0;
    int          last_exit = 0;
    bool         last_signaled = false;
    int          last_signal = 0;
    bool         last_sandbox = true;
    std::string  note;            // the person's own words (and kept tutor answers)
};

struct Logbook {
    std::vector<LogEntry> entries;   // newest run first
    const LogEntry* find(const std::string& id) const;
    LogEntry*       find(const std::string& id);
};

inline constexpr std::size_t kMaxEntries = 300;
inline constexpr std::size_t kMaxScript  = 256 * 1024;   // longer scripts are not kept

std::string log_id(const std::string& script);

struct LogRun {
    std::string  title, script, from = "script", flow;
    std::int64_t when = 0;
    int          exit_code = 0;
    bool         signaled = false;
    int          signal = 0;
    bool         sandbox = true;
};

// Count a run. Returns the entry's id ("" when the script is empty or too long).
std::string log_run(Logbook& b, const LogRun& r);
// The entry for this script, made (with no runs) when there is none yet, e.g.
// to keep a tutor answer about a script that never ran. "" = empty / too long.
std::string log_entry(Logbook& b, const std::string& title, const std::string& script, std::int64_t when);
bool        log_note(Logbook& b, const std::string& id, const std::string& note);
// Add a paragraph under the note (a tutor answer kept); a blank line between.
bool        log_append(Logbook& b, const std::string& id, const std::string& text);
bool        log_forget(Logbook& b, const std::string& id);

// The entries whose title, note or script hold every word of `query`
// (case-folded ASCII); "" -> all. Newest first.
std::vector<const LogEntry*> log_search(const Logbook& b, const std::string& query);

Logbook load_logbook(const std::string& file);   // missing / broken -> empty
bool    save_logbook(const std::string& file, const Logbook& b);

}  // namespace mage::model
