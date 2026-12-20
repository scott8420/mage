#pragma once
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Tutor -- Claude as tutor (s021). GTK-free.
//
// REQUIREMENTS.md: "Claude as tutor -- why each tool, what the alternatives
// were." The person asks about the script at hand (the Script page, or a
// journal entry), optionally with a question of their own. Claude answers in
// a fixed JSON shape (structured outputs), so Mage lays it out the same way
// every time and can keep it in the journal as plain text:
//
//   answer      the person's own question answered first ("" when none)
//   summary     what the script does, two or three sentences
//   pieces[]    piece (a command or construct as written), why (why it is
//               the tool for this), alternatives[] { instead, trade }
//   watch_out[] mistakes and surprises to know about
//   concepts[]  ids from Mage's Concepts page, so the answer links lessons
//   try_next    one small change to try, to learn by doing
//
// The tutor explains; it never runs anything and never edits the script.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Catalog;
struct Inventory;

struct TutorAlternative { std::string instead, trade; };
struct TutorPiece {
    std::string piece, why;
    std::vector<TutorAlternative> alternatives;
};

struct TutorAnswer {
    std::string error;            // why there is no answer, for a person ("" = fine)
    std::string answer, summary, try_next;
    std::vector<TutorPiece> pieces;
    std::vector<std::string> watch_out;
    std::vector<std::string> concepts;   // only ids Mage knows
    std::string model;
    long tokens_in = 0, tokens_out = 0;
};

inline constexpr std::size_t kMaxTutorScript = 24 * 1024;   // longer scripts are cut (and Claude is told)

const std::string& tutor_schema();

// The Messages API request body. `question` may be empty. `inv` (may be null)
// lets Claude say which alternatives are installed here.
std::string tutor_request_body(const std::string& script, const std::string& question, const Catalog& cat,
                               const Inventory* inv, const std::string& model);

TutorAnswer read_tutor_response(int http_status, const std::string& body);

// The answer as plain text, for the journal's notes ("Asked Claude, <date>").
std::string tutor_text(const TutorAnswer& a, const std::string& question, const std::string& when);

}  // namespace mage::model
