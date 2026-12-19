#pragma once
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Recipe -- the Grimoire's spells (s004, milestone 3). GTK-free.
//
// A recipe is DATA (resources/recipes/recipes.json, in the gresource): an
// intent in plain words, the inputs it needs, the tools it uses, and a
// template. Mage assembles the bash itself (REQUIREMENTS: Claude plans, Mage
// writes): every input is quoted for exactly the place it lands, so a file
// called  it's "fun" $(rm -rf).txt  is still one harmless word.
//
// Template (version 1): plain bash, plus
//   {{id}}            the input, made safe for where it sits: a bare word when
//                     it is one (letters, digits, _ . / - + : , @ %), else
//                     single-quoted; inside '...' in the template, only its
//                     quotes are escaped
//   {{id|f1|f2}}      filters first: int (digits only, else an error),
//                     sedre (a literal for a sed regex), sedrep (a literal for
//                     a sed replacement), exts ("mp4 mkv" -> find's
//                     \( -iname '*.mp4' -o -iname '*.mkv' \); empty -> nothing),
//                     raw (the value is bash, put in as it is: only the flow
//                     editor's "your own command" boxes use it; a plan cannot)
//   {{id?TEXT}}       TEXT when the input is set (non-empty, not "false");
//                     a $ inside TEXT is the input itself, made safe
// Braces that are not doubled are bash's own: awk '{print $1}' needs nothing.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

enum class ParamKind { File, Folder, Save, Text, Number, Bool };

struct Param {
    std::string id;
    std::string label;      // "File to search"
    ParamKind   kind = ParamKind::Text;
    std::string def;        // default value ("" = none)
    std::string help;       // one line under the field
    bool        optional = false;
};

struct Recipe {
    std::string              id;
    std::string              title;      // "Keep lines containing a word"
    std::string              intent;     // what it does, for a learner
    std::string              category;   // the catalog's category ids
    std::vector<std::string> tools;      // catalog tool names it needs
    std::vector<Param>       params;
    std::string              tmpl;
};

struct Grimoire {
    int                 version = 0;
    std::vector<Recipe> recipes;
    const Recipe* find(const std::string& id) const;
};

// Parse + validate: version 1, unique ids, a title and template each, unique
// param ids, every {{id}} in a template names one of its params.
std::optional<Grimoire> parse_grimoire(const std::string& json, std::string& error);

using Values = std::map<std::string, std::string>;

// The inputs with defaults filled in.
Values defaults(const Recipe& r);

// The script: "#!/usr/bin/env bash", a comment with the title, the command.
// nullopt + `error` naming the input when one is missing or invalid.
std::optional<std::string> assemble(const Recipe& r, const Values& v, std::string& error);

// s010: the Recipes list is grouped. Claude's plans and my recipes first,
// then the catalog's categories in its order; unknown ones last.
int         category_rank(const std::string& category);
std::string category_title(const std::string& category);   // "Text", "Planned by Claude"
// The recipes' indices in list order (stable within a category).
std::vector<std::size_t> list_order(const Grimoire& g);

// Quoting, exposed for the selftest.
std::string shell_quote(const std::string& s);      // a safe bare word, or '...'
std::string in_single_quotes(const std::string& s); // ' -> '\''

}  // namespace mage::model
