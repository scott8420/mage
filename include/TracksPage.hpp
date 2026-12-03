#pragma once
// TracksPage -- s009, milestone 8: lesson tracks (model::Track).
//
//   Text wrangling   3 / 8  |  Text wrangling
//   Files & perm...  0 / 8  |  Find, count and reshape ...      [███░░░░] 3 of 8
//   Automating ...   0 / 8  |  ✓ 1 Where text comes from ...   Lesson
//                           |  ● 2 Keep only the warnings      Script   <- next
//                           |      why ... / the question first / the script
//                           |      [Try it] [Mark done]
//
// Try it opens the right place (the lesson, the Script page, the recipe, a
// new trigger); the Shell marks the step done when what it opened worked.
#include "widgets/Widgets.hpp"
#include "model/Track.hpp"

#include <gtkmm/progressbar.h>

#include <functional>
#include <set>
#include <string>
#include <string_view>

namespace mage {

class TracksPage : public widgets::Box {
public:
    explicit TracksPage(std::string_view name);

    void set_mastery(const model::Mastery* m);   // kept by pointer
    void refresh();                               // mastery changed

    std::function<void(const std::string& concept_id)>                     on_concept;
    std::function<void(const std::string& key, const std::string& script)> on_try_script;
    std::function<void(const std::string& key, const std::string& recipe)> on_try_recipe;
    std::function<void(const std::string& key, const std::string& script)> on_try_trigger;
    std::function<void(const std::string& key, bool done)>                 on_mark;

private:
    void rebuild_list();
    void show(const std::string& track_id);
    Gtk::Widget* step_card(const model::Track& t, const model::TrackStep& s, bool next, int n);

    const model::Mastery* m_mastery = nullptr;
    std::string           m_track;
    std::set<std::string> m_answered;   // steps whose question was answered (or given away)
    bool                  m_painting = false;

    widgets::ListBox        m_list;
    widgets::ScrolledWindow m_right_scroll;
    widgets::Box            m_right;
    widgets::Label          m_title, m_line, m_count;
    Gtk::ProgressBar*       m_bar = nullptr;
    widgets::Box            m_steps;
};

}  // namespace mage
