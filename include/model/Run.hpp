#pragma once
#include "model/Script.hpp"

#include <cstdint>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Run -- running a script, the GTK-free half (s005, milestone 4).
//
//   dangers()       the guardrails: rm, dd, mkfs, shred, sudo / doas / pkexec,
//                   chmod / chown -R, piping a download into a shell, ...
//                   found on the owner runs, so a word inside quotes or a
//                   comment never trips them. The page asks before a run.
//   exit_words()    an exit status in plain words (127: command not found).
//   RunRecord /     one run, and the last few, persisted as JSON (the same
//   History         pump shape as Recents: encode + decode side by side).
//   make_sandbox()  a throwaway folder with sample files to run in. It is a
//                   scratch folder, NOT a jail: the script can still reach
//                   the rest of the system. The page says so.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Danger {
    std::size_t begin = 0, end = 0;   // bytes: the command word
    std::string what;                  // "rm -rf"
    std::string why;                   // "deletes files and folders without asking; there is no trash"
};

std::vector<Danger> dangers(const std::string& script, const std::vector<Run>& runs);

// "Success", "Command not found (127)", "Stopped by Ctrl+C / SIGINT (130)" ...
std::string exit_words(int exit_code, bool signaled, int signal);

struct RunRecord {
    std::int64_t when = 0;        // unix seconds
    std::string  title;           // the document's name, or "Untitled"
    std::string  where;           // the folder it ran in
    bool         sandbox = false;
    bool         check_only = false;   // a Check (bash -n), not a run
    int          exit_code = 0;
    bool         signaled = false;
    int          signal = 0;
    std::int64_t ms = 0;
    std::string  output;          // stdout and stderr, interleaved, capped
};

inline constexpr std::size_t kMaxHistory = 20;
inline constexpr std::size_t kMaxOutput  = 64 * 1024;

void history_add(std::vector<RunRecord>& h, RunRecord r);   // newest first, capped; output capped
std::vector<RunRecord> load_history(const std::string& file);
bool save_history(const std::string& file, const std::vector<RunRecord>& h);

// Create `dir` (emptying it first if it exists) with sample files: notes.txt,
// data.csv, server.log, words.txt and a photos/ folder of placeholders.
// Returns false with `why` on failure.
bool make_sandbox(const std::string& dir, std::string& why);

}  // namespace mage::model
