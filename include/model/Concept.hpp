#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// s007 -- milestone 6, the teaching layer: the concepts behind every script.
//
// A Concept is one idea of the shell (pipes, exit codes, quoting, ...) with a
// short lesson. Every piece of a script points at the concepts it uses
// (concepts_for), so the hover, the explain pane and the run output can link
// to the lesson. Mastery says which concepts the person already knows, so
// Teach mode stops explaining them. Pipelines are found here too, for the
// pipe visualizer (it runs each prefix of a pipeline in the sandbox).
//
// GTK-free; the selftest covers it. docs/teaching-layer.md.
// ─────────────────────────────────────────────────────────────────────────────
#include "model/Script.hpp"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mage::model {

struct Concept {
    std::string id;        // "pipes"
    std::string title;     // "Pipes"
    std::string line;      // one sentence, for hovers and lists
    std::string lesson;    // a few short paragraphs; blank line = new paragraph
    std::string example;   // a tiny script that shows it (may be empty)
    std::vector<std::string> see;   // related concept ids
};

// Every concept, in teaching order (streams first).
const std::vector<Concept>& concepts();
const Concept* find_concept(const std::string& id);

// The concepts one piece of a script uses, most specific first.
std::vector<std::string> concepts_for(const Run& run, const std::string& script);
// Every concept a script uses, each once, in teaching order.
std::vector<std::string> concepts_in(const std::string& script, const std::vector<Run>& runs);
// What a run's end teaches: exit 127 -> commands, a signal -> signals, a
// "Permission denied" on stderr -> permissions. Each once, most relevant first.
std::vector<std::string> concepts_for_end(int exit_code, bool signaled, const std::string& stderr_text);

// ── Mastery ──────────────────────────────────────────────────────────────────
// A concept is known once its lesson was opened and three scripts that use it
// ran cleanly (Scott can change kUsesToKnow), or when the person says so.
inline constexpr int kUsesToKnow = 3;

struct ConceptProgress {
    bool seen = false;    // the lesson was opened
    int  used = 0;        // clean runs of scripts that use it
    int  said = 0;        // 1 = "I know this", -1 = "keep explaining", 0 = let Mage decide
};

struct Mastery {
    std::map<std::string, ConceptProgress> concepts;
    std::vector<std::string> just_do_it;   // task keys switched to Just do it
    std::set<std::string> steps;           // s009: lesson-track steps done ("text/count")

    bool known(const std::string& id) const;
    void saw(const std::string& id);
    void ran_clean(const std::vector<std::string>& ids);   // +1 used each
    void say(const std::string& id, int said);
    bool teach(const std::string& task) const;              // false = Just do it
    void set_teach(const std::string& task, bool teach);
};

Mastery load_mastery(const std::string& file);   // missing or broken -> empty
bool save_mastery(const std::string& file, const Mastery& m);

// Words for where a concept stands: "known", "seen, used 1 of 3", "new".
std::string progress_words(const Mastery& m, const std::string& id);

// The explain pane with mastery: model::annotate's lines, each with the
// concepts it teaches. `known` = every concept it teaches is known and the
// piece is grammar (plumbing, a keyword, a quote ...), not a program or a
// flag -- knowing "pipes" says nothing about uniq -c. Teach mode folds those.
struct Note {
    std::string piece, what;
    std::vector<std::string> concepts;
    bool known = false;
};
std::vector<Note> notes(const std::string& script, const std::vector<Run>& runs, const Inventory* inv,
                        const Mastery& m);

// ── Pipelines (for the pipe visualizer) ──────────────────────────────────────
struct Span { std::size_t begin = 0, end = 0; };

struct Pipeline {
    Span                whole;       // the statement, from the first stage to the last
    std::vector<Span>   stages;      // two or more, trimmed, without the | between
};

// The top-level pipelines of a script (not ones inside a loop, an if or a
// $( ) -- those depend on what is around them).
std::vector<Pipeline> pipelines(const std::string& script, const std::vector<Run>& runs);
// The pipeline whose statement covers byte `at`, else the first; null if none.
const Pipeline* pipeline_at(const std::vector<Pipeline>& ps, std::size_t at);

// What runs before a pipeline so that its stages see the same variables and
// functions: the earlier top-level statements that start no program and
// write no file (assignments, set, function definitions, if / exit guards).
std::string pipe_preamble(const std::string& script, const std::vector<Run>& runs, const Pipeline& p);
// The script that shows what flows out of stage k: preamble + stages 0..k.
std::string pipe_prefix(const std::string& script, const std::vector<Run>& runs, const Pipeline& p,
                        std::size_t k);

// A sample of a stream for a stage box: the first `lines` lines (each cut to
// `width` bytes), and how many lines there were in all.
struct Sample {
    std::vector<std::string> lines;
    std::size_t total_lines = 0;
    std::size_t bytes = 0;
    bool        cut = false;   // more lines than shown
};
Sample sample_of(const std::string& out, std::size_t lines = 12, std::size_t width = 60);

}  // namespace mage::model
