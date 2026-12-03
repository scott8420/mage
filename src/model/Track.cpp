#include "model/Track.hpp"

#include <algorithm>
#include <cctype>

namespace mage::model {

namespace {

TrackStep concept_step(const char* id, const char* title, const char* why) {
    return {id, StepKind::Concept, title, why, id, id, {}};
}

}  // namespace

const std::vector<Track>& tracks() {
    static const std::vector<Track> all = {
        {"text", "Text wrangling",
         "Find, count and reshape the lines in a file, one small program at a time.",
         {
             concept_step("streams", "Where text comes from and goes to",
                          "Every program reads stdin and writes stdout and stderr. Everything in this track "
                          "is text flowing through those."),
             {"grep-warn", StepKind::Script, "Keep only the warnings",
              "grep prints the lines that match a pattern and drops the rest. server.log is in the sandbox.",
              "grep WARN server.log\n", "arguments", {}},
             {"grep-case", StepKind::Script, "Upper case, lower case, either",
              "Patterns match exactly, so warn misses WARN. One flag changes that.",
              "grep -i warn server.log\n", "arguments",
              {"Which flag makes grep ignore upper and lower case?", {"-i", "--ignore-case"},
               "It is one letter: the i in \"ignore\". Flags start with a dash."}},
             concept_step("pipes", "Joining programs with |",
                          "The one idea that makes the shell powerful: one program's output becomes the "
                          "next one's input."),
             {"count", StepKind::Script, "Count them",
              "grep finds the lines; another small program counts them. The | joins the two.",
              "grep -i error server.log | wc -l\n", "pipes",
              {"Which program counts lines? Write it with its flag.", {"wc -l"},
               "wc counts words, lines and bytes; -l asks for lines only."}},
             {"top-words", StepKind::Script, "The words that come up most",
              "Five programs in a row: one word per line, sorted, counted, biggest first, top five. "
              "Press Data flow to see each stage.",
              "tr -s ' ' '\\n' < notes.txt | sort | uniq -c | sort -rn | head -n 5\n", "pipes",
              {"Which flags make sort put the biggest numbers first?", {"-rn", "-nr", "-r -n", "-n -r"},
               "Two letters: n for \"compare as numbers\", r for \"reverse\"."}},
             {"replace", StepKind::Recipe, "Replace text in a file",
              "A recipe: Mage writes the sed for you and quotes everything. Try it on notes.txt.",
              "replace-text", "regex", {}},
             concept_step("quoting", "Why Mage quotes everything",
                          "Patterns and file names with spaces, $ or * in them need quotes, or bash "
                          "changes them before the program sees them."),
         }},

        {"files", "Files & permissions",
         "Find your way around folders, pick files with patterns, and decide who may do what.",
         {
             concept_step("paths", "Where a file lives",
                          "Absolute and relative paths, the current folder, . and .. and ~."),
             {"look-around", StepKind::Script, "Where am I, and what is here?",
              "pwd prints the folder a script runs in; ls -la lists everything in it, hidden files too.",
              "pwd\nls -la\n", "paths", {}},
             concept_step("globbing", "Picking files with * and ?",
                          "bash turns *.txt into the list of matching names before the program runs."),
             {"only-text", StepKind::Script, "Only the text files",
              "ls gets the list bash made from the pattern, not the pattern itself.",
              "ls -l *.txt\n", "globbing",
              {"Which pattern matches every file whose name ends in .txt?", {"*.txt"},
               "A star matches any text; the rest must match exactly."}},
             concept_step("permissions", "Who may read, write, run",
                          "rwx for the owner, the group and everyone else."),
             {"runnable", StepKind::Script, "Make a script runnable",
              "A new file cannot be run until it has the x permission. Watch ls -l change.",
              "printf 'echo hello from a script\\n' > hello.sh\nls -l hello.sh\nchmod u+x hello.sh\n"
              "ls -l hello.sh\n./hello.sh\n",
              "permissions",
              {"Which chmod change lets you, the owner, run the file?", {"u+x", "+x", "a+x", "755", "744", "700"},
               "u is the owner, x is \"execute\", + adds it."}},
             {"biggest", StepKind::Recipe, "Find what is big",
              "A recipe that sorts files by size. Point it at a folder of your own.",
              "biggest-files", "paths", {}},
             {"by-name", StepKind::Recipe, "Find files by name",
              "find walks a whole tree of folders, not just one.",
              "find-by-name", "globbing", {}},
         }},

        {"backups", "Automating backups",
         "Build a small backup script step by step, make it safe, then let it run every day on its own.",
         {
             concept_step("variables", "Keeping a value in a name",
                          "A backup needs a date in its file name; variables hold it."),
             {"dated-name", StepKind::Script, "A file name with today's date",
              "$( ) runs date and puts what it prints into the variable.",
              "today=\"$(date +%F)\"\necho \"backup-$today.tar.gz\"\n", "substitution",
              {"Which date format prints 2026-12-03 (year-month-day)?", {"+%F", "%F", "+%Y-%m-%d", "%Y-%m-%d"},
               "date +FORMAT; %F is short for %Y-%m-%d."}},
             {"pack", StepKind::Recipe, "Pack a folder",
              "The recipe that makes a .tar.gz: one file you can copy anywhere.",
              "archive-folder", "paths", {}},
             {"back-up-notes", StepKind::Script, "Back up the notes",
              "The two ideas together: a folder for backups and a dated archive in it.",
              "mkdir -p backups\ntar -czf \"backups/notes-$(date +%F).tar.gz\" notes.txt\nls -l backups\n",
              "substitution", {}},
             concept_step("exit-codes", "Knowing when something failed",
                          "Every command reports success or failure; a backup script should stop on the first "
                          "failure, not carry on."),
             {"stop-on-fail", StepKind::Script, "Stop at the first failure",
              "One line at the top makes the script stop instead of carrying on after an error.",
              "set -euo pipefail\nmkdir -p backups\ncp notes.txt backups/ && echo \"copied\"\n", "exit-codes",
              {"Which line makes a script stop at the first command that fails?",
               {"set -e", "set -eu", "set -euo pipefail", "set -o errexit"},
               "It starts with set; the letter is e, for \"exit on error\"."}},
             concept_step("timers", "Letting systemd run it",
                          "A timer starts a script at set times, with Mage closed."),
             {"daily", StepKind::Trigger, "Run it every day",
              "Make the trigger opens a new trigger with a real backup script: it packs Mage's own settings "
              "into ~/Backups. Install it, then press Run now and read the journal.",
              "#!/usr/bin/env bash\n# Back up Mage's settings, once a day.\nset -euo pipefail\n"
              "mkdir -p ~/Backups\ntar -czf ~/Backups/mage-settings-\"$(date +%F)\".tar.gz -C ~/.config mage\n"
              "echo \"Backed up to ~/Backups\"\n",
              "timers", {}},
         }},
    };
    return all;
}

const Track* find_track(const std::string& id) {
    for (const auto& t : tracks())
        if (t.id == id) return &t;
    return nullptr;
}

std::string step_key(const Track& t, const TrackStep& s) { return t.id + "/" + s.id; }

bool quiz_right(const Quiz& q, const std::string& answer) {
    std::string a = answer;
    const auto trim = [](std::string& s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    };
    trim(a);
    if (a.size() >= 2 && (a.front() == '\'' || a.front() == '"') && a.back() == a.front()) {
        a = a.substr(1, a.size() - 2);
        trim(a);
    }
    // inner runs of blanks count as one
    std::string squeezed;
    for (const char c : a)
        if (!(std::isspace(static_cast<unsigned char>(c)) && !squeezed.empty() && squeezed.back() == ' '))
            squeezed += std::isspace(static_cast<unsigned char>(c)) ? ' ' : c;
    return !squeezed.empty() && std::find(q.answers.begin(), q.answers.end(), squeezed) != q.answers.end();
}

bool step_done(const Track& t, const TrackStep& s, const Mastery& m) {
    if (m.steps.count(step_key(t, s))) return true;
    if (s.kind == StepKind::Concept) {
        const auto it = m.concepts.find(s.target);
        return it != m.concepts.end() && (it->second.seen || it->second.said > 0);
    }
    return false;
}

bool step_asks(const TrackStep& s, const Mastery& m) {
    if (s.quiz.question.empty()) return false;
    return s.idea.empty() || !m.known(s.idea);
}

std::size_t steps_done(const Track& t, const Mastery& m) {
    return static_cast<std::size_t>(
        std::count_if(t.steps.begin(), t.steps.end(), [&](const TrackStep& s) { return step_done(t, s, m); }));
}

const TrackStep* next_step(const Track& t, const Mastery& m) {
    for (const auto& s : t.steps)
        if (!step_done(t, s, m)) return &s;
    return nullptr;
}

std::vector<std::string> lint_tracks(const std::set<std::string>& recipe_ids) {
    std::vector<std::string> out;
    std::set<std::string> track_ids;
    for (const auto& t : tracks()) {
        if (!track_ids.insert(t.id).second) out.push_back("duplicate track " + t.id);
        if (t.title.empty() || t.line.empty() || t.steps.size() < 5) out.push_back(t.id + ": thin");
        std::set<std::string> ids;
        for (const auto& s : t.steps) {
            const std::string k = step_key(t, s);
            if (!ids.insert(s.id).second) out.push_back("duplicate step " + k);
            if (s.title.empty() || s.why.empty() || s.target.empty()) out.push_back(k + ": empty");
            if (!s.idea.empty() && !find_concept(s.idea)) out.push_back(k + ": no concept " + s.idea);
            if (s.kind == StepKind::Concept && !find_concept(s.target)) out.push_back(k + ": no concept " + s.target);
            if (s.kind == StepKind::Recipe && !recipe_ids.count(s.target)) out.push_back(k + ": no recipe " + s.target);
            if (!s.quiz.question.empty()) {
                if (s.quiz.answers.empty() || s.quiz.hint.empty()) out.push_back(k + ": quiz without answers or hint");
                // the answer the person gives must be in what they then see
                if (s.kind == StepKind::Script &&
                    std::none_of(s.quiz.answers.begin(), s.quiz.answers.end(),
                                 [&](const std::string& a) { return s.target.find(a) != std::string::npos; }))
                    out.push_back(k + ": none of the answers is in the script");
            }
        }
    }
    return out;
}

}  // namespace mage::model
