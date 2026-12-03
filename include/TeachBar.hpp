#pragma once
// TeachBar -- s007, milestone 6: one row that says how much Mage teaches for
// the task in front of you, and links to the concepts it uses.
//
//   Teach mode:      [Teach|Just do it]  Uses: Pipes · Quoting · ✓Redirection
//   Just do it:      [Teach|Just do it]  [Explain this]
//
// Teach / Just do it is per task (a script file, a recipe); the Shell keeps it
// in the mastery file. "Explain this" shows the explanations for this task
// once, without switching it back to Teach. A known concept shows dimmed with
// a tick; any link opens its lesson on the Concepts page.
#include "widgets/Widgets.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class TeachBar : public widgets::Box {
public:
    explicit TeachBar(std::string_view name);

    // teach: the task's mode; revealed: "Explain this" was pressed.
    void set(bool teach, bool revealed, const std::vector<std::string>& concept_ids,
             const std::function<bool(const std::string&)>& known);

    std::function<void(bool teach)>              on_mode;      // the switch moved
    std::function<void()>                        on_explain;   // "Explain this"
    std::function<void(const std::string& id)>   on_concept;   // a link

private:
    widgets::Box          m_switch;
    widgets::ToggleButton m_teach, m_just;
    widgets::Label        m_links;
    widgets::Button       m_explain;
    bool                  m_painting = false;
};

}  // namespace mage
