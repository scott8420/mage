#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Script -- a bash script, every piece tagged by WHO READS IT (s003,
// milestone 2). GTK-free; the selftest feeds it scripts and checks the tags.
//
// The colours answer "who interprets this piece?" (docs/REQUIREMENTS.md):
//   Keyword     bash's grammar             if then fi for do done case [[
//   Builtin     part of bash, no program   echo cd read export local printf
//   Function    defined in this script     my_func
//   External    a separate program         grep ffmpeg awk
//   Flag        an option for that program -i --verbose
//   Argument    a word handed to it as-is  file.txt
//   Plumbing    bash wiring programs       | > >> 2>&1 && || ; & $( )
//   Variable    bash substitutes a value   $file ${name} $1 $?
//   Quote       literal text               'it''s'  "hello $name"
//   MiniLang    a language inside          grep's regex, sed's program, awk's
//   Comment     ignored                    # ...
//
// The seam: ScriptParser. LexParser is Mage's own tokenizer (s003); a
// tree-sitter-bash parser can replace it later without the page changing.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Inventory;

enum class Owner {
    Keyword, Builtin, Function, External, Flag, Argument,
    Plumbing, Variable, Quote, MiniLang, Comment,
};
inline constexpr int kOwnerCount = 11;

const char* owner_name(Owner o);   // "Bash keywords", "External apps", ...
const char* owner_line(Owner o);   // one line on who reads it

// A run of bytes with one owner. Runs never overlap and come in order;
// whitespace and newlines between them belong to nobody.
struct Run {
    std::size_t begin = 0, end = 0;   // byte offsets into the script
    Owner       owner = Owner::Argument;
    std::string cmd;    // the command it belongs to (Flag, Argument, MiniLang)
    std::string lang;   // MiniLang: "regex", "sed", "awk"
};

class ScriptParser {
public:
    virtual ~ScriptParser() = default;
    virtual std::vector<Run> parse(const std::string& script) const = 0;
};

// Mage's own bash tokenizer. Knows quoting, $vars, ${...}, $(...), $((...)),
// backticks, here-docs, redirections with fd numbers, [[ ]], for / case,
// functions defined in the script, and the pattern slots of grep, sed, awk
// and [[ =~ ]]. Not a full bash grammar: odd scripts may colour oddly, never
// crash.
class LexParser : public ScriptParser {
public:
    std::vector<Run> parse(const std::string& script) const override;
};

// The run covering byte `at`, or null (whitespace).
const Run* run_at(const std::vector<Run>& runs, std::size_t at);

// The hover text for a run: who reads it and what it does. With an
// inventory, an external app says whether it is installed and what it is
// for, and a flag says what the catalog says it does.
std::string explain(const Run& run, const std::string& script, const Inventory* inv);

// The explain pane (s004): one line per piece worth explaining -- apps,
// builtins, keywords, flags, mini-languages, plumbing -- in script order,
// each piece once. (piece, what it does)
std::vector<std::pair<std::string, std::string>>
annotate(const std::string& script, const std::vector<Run>& runs, const Inventory* inv);

// The script New starts with: short, and every owner appears in it.
const std::string& sample_script();

}  // namespace mage::model
