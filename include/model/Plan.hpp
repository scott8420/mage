#pragma once
#include "model/Recipe.hpp"

#include <optional>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// model/Plan -- Claude plans, Mage writes (s006, milestone 5). GTK-free.
//
// The person describes a task in plain words. Claude answers with a PLAN in
// JSON (the schema below, enforced by the API's structured outputs): the
// inputs to ask for, and a pipeline of steps, each a command from the
// catalog with its arguments. An argument is a list of parts -- literal text,
// or an input -- and Mage quotes every part itself. Claude never writes a
// line of bash: plan_to_recipe turns the plan into an ordinary Recipe, and
// the Recipes page's form, preview, explain pane and assembly do the rest.
//
//   step:  { command, what, args: [ { parts: [ {text, input, filter} ], only_if } ] }
//   part:  input == ""  -> the literal text, shell-quoted by Mage
//          input == id  -> that input, quoted for where it lands (filter:
//                          "", "int", "sedre", "sedrep" as in recipes)
//   only_if: an input id -- the argument appears only when that input is set
//            (a check box, or an optional field)
//
// Checked before anything is shown: every command is in the catalog (or is
// echo / printf), inputs are well formed and used, only_if names an input,
// a save target is a "save" input; then the recipe goes through
// parse_grimoire like any shipped recipe.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::model {

struct Catalog;
struct Inventory;

inline constexpr const char* kDefaultPlanModel = "claude-opus-5-5";

// The models the settings offer, best first. (id, words)
const std::vector<std::pair<std::string, std::string>>& plan_models();

// Whether the request asks for the server-side refusal fallback (then the
// beta header "server-side-fallback-2026-07-01" must go with it).
bool plan_uses_fallbacks(const std::string& model);

// The chosen model, kept in ~/.config/mage/planner.json. Unknown -> default.
std::string load_plan_model(const std::string& file);
bool save_plan_model(const std::string& file, const std::string& model);

// The JSON schema of a plan (for output_config.format).
const std::string& plan_schema();

// The whole Messages API request body for `ask`: the system prompt (how to
// plan, the format) and the catalog's commands with what is installed here.
std::string plan_request_body(const std::string& ask, const Catalog& cat, const Inventory* inv,
                              const std::string& model);

struct PlanResult {
    std::optional<Recipe>    recipe;
    std::string              error;      // why there is no recipe, for a person
    std::string              explain;    // Claude's few lines on the approach
    std::vector<std::string> notes;      // guardrails the script trips, tools not installed ...
    std::string              model;      // which model answered (a fallback may differ)
    long                     tokens_in = 0, tokens_out = 0;
};

// An HTTP status that is not 200 (0 = no answer) in plain words, with the
// API's own message after it. Shared with the tutor (s021).
std::string api_error_words(int http_status, const std::string& body);

// A plan's JSON -> a recipe (id "plan-...", category "planned").
PlanResult plan_to_recipe(const std::string& plan_json, const Catalog& cat);

// The API's answer (HTTP status + body) -> a recipe, or what went wrong in
// plain words (bad key, rate limit, a refusal, a plan that does not check).
PlanResult read_plan_response(int http_status, const std::string& body, const Catalog& cat);

// Recipes as the recipes.json format, so planned ones can be kept and read
// back with parse_grimoire. (s006: ~/.local/share/mage/grimoire/mine.json)
std::string encode_grimoire(const std::vector<Recipe>& recipes);
std::vector<Recipe> load_user_recipes(const std::string& file);   // missing / broken -> empty
bool save_user_recipes(const std::string& file, const std::vector<Recipe>& recipes);

}  // namespace mage::model
