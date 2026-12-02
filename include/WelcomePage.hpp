#pragma once
// WelcomePage -- s002, the document-lifecycle stone (from Noodle s016): what
// the document area shows while no document is open. Centred on the theme's
// background: the app logo, a heading, a line under it, New / Open..., and
// the recent documents (the same list and labels as File > Open recent).
//
// It owns no rules. The Shell wires the three callbacks to its own verbs, so
// "Save changes?" and "a gone recent is pruned" stay where they already are.
// A seeded app changes the words in Texts and keeps the rest.
#include "widgets/Widgets.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class WelcomePage : public widgets::Box {
public:
    struct Texts {
        std::string icon     = "mage-logo-symbolic";
        std::string heading  = "No document open";
        std::string line     = "Start a new one, or open one you made before.";
        std::string recent   = "Recent documents";
        std::string new_verb = "New";
    };

    WelcomePage(std::string_view name, Texts texts);

    // `paths` most recent first; `labels` from core::recents_labels.
    void set_recents(const std::vector<std::string>& paths, const std::vector<std::string>& labels);
    void focus_first();   // the keyboard on New

    std::function<void()>                   on_new, on_open;
    std::function<void(const std::string&)> on_recent;

private:
    widgets::Box    m_column;
    widgets::Label  m_recent_title;
    widgets::Box    m_recent_list;
    widgets::Button m_new;
    widgets::Button m_open;
};

}  // namespace mage
