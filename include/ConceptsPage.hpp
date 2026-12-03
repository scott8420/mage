#pragma once
// ConceptsPage -- s007, milestone 6: the ideas behind every script, one short
// lesson each (model::concepts()), and where you stand with each one.
//
//   list of concepts (new / read / known)  |  the lesson: what it is, a tiny
//                                          |  example (Open as script), see
//                                          |  also, and "I know this" /
//                                          |  "Keep explaining" / "Let Mage decide"
//
// Every concept link in Mage (the Script page's bar, the Recipes page, the run
// output) lands here. Opening a lesson counts as having read it.
#include "widgets/Widgets.hpp"
#include "model/Concept.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace mage {

class ConceptsPage : public widgets::Box {
public:
    explicit ConceptsPage(std::string_view name);

    void set_mastery(const model::Mastery* m);   // kept by pointer (the Shell owns it)
    void show(const std::string& id);             // select + show its lesson
    void refresh();                               // after mastery changed

    std::function<void(const std::string& id)>          on_seen;
    std::function<void(const std::string& id, int said)> on_say;
    std::function<void(const std::string& script)>      on_try;

private:
    void rebuild_list();
    void paint(const std::string& id);

    const model::Mastery* m_mastery = nullptr;
    std::string           m_id;
    bool                  m_painting = false;

    widgets::ScrolledWindow m_list_scroll;
    widgets::ListBox        m_list;
    widgets::ScrolledWindow m_right_scroll;
    widgets::Box            m_right;
    widgets::Label          m_title, m_line, m_status, m_lesson, m_example_head, m_example, m_see;
    widgets::Box            m_say;
    widgets::Button         m_know, m_keep, m_decide, m_try;
};

}  // namespace mage
