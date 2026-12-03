#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// s009 -- milestone 8: lesson tracks. A track is a short course built from
// what Mage already has: concept lessons, recipes, small scripts to run in
// the sandbox, and (for backups) a trigger. Each step says why it is there
// and when it counts as done:
//
//   Concept  the lesson was opened (mastery says so)
//   Script   the step's script ran cleanly after "Try it"
//   Recipe   a script from that recipe ran cleanly after "Try it"
//   Trigger  a trigger was installed after "Try it"
//
// Graduated hand-off: a step may carry a question ("Which flag makes grep
// ignore case?"). The answer is asked for before the script is shown; "Show
// me" gives it away. Once the step's concept is known, the question is
// skipped -- the person has shown they know it.
//
// GTK-free; tested. docs/lesson-tracks.md.
// ─────────────────────────────────────────────────────────────────────────────
#include "model/Concept.hpp"

#include <set>
#include <string>
#include <vector>

namespace mage::model {

enum class StepKind { Concept, Script, Recipe, Trigger };

struct Quiz {
    std::string question;               // "Which flag makes grep ignore case?"
    std::vector<std::string> answers;   // accepted, e.g. {"-i", "--ignore-case"}
    std::string hint;                   // shown after a wrong try
};

struct TrackStep {
    std::string id;          // unique in its track
    StepKind    kind = StepKind::Concept;
    std::string title;       // "Keep only the lines you want"
    std::string why;         // a sentence or two
    std::string target;      // concept id / recipe id / the script (Script, Trigger)
    std::string idea;        // the idea it practises (for Script / Recipe steps; may be "")
    Quiz        quiz;        // question empty = none
};

struct Track {
    std::string id, title, line;
    std::vector<TrackStep> steps;
};

const std::vector<Track>& tracks();
const Track* find_track(const std::string& id);
std::string step_key(const Track& t, const TrackStep& s);   // "text/keep-lines"

// Whether a quiz answer is right: trimmed, case kept for flags ("-i" is not
// "-I"), surrounding quotes ignored.
bool quiz_right(const Quiz& q, const std::string& answer);

// Done: a Concept step when its lesson was read; the others when marked.
bool step_done(const Track& t, const TrackStep& s, const Mastery& m);
// Ask the step's question? Not when it has none, or its concept is known.
bool step_asks(const TrackStep& s, const Mastery& m);
std::size_t steps_done(const Track& t, const Mastery& m);
// The first step not done; null when the track is finished.
const TrackStep* next_step(const Track& t, const Mastery& m);

// Problems in the track data (selftest): unknown concepts or recipes, empty
// steps, duplicate ids. `recipe_ids` are the recipes that exist.
std::vector<std::string> lint_tracks(const std::set<std::string>& recipe_ids);

}  // namespace mage::model
