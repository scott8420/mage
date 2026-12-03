#pragma once
// ScriptView -- s003, milestone 2: a TextView's bash, coloured by owner.
//
// Attaches to an existing TextView (the Document page's editor) and adds:
//   * one tag per model::Owner, re-applied on an idle after each edit;
//   * a legend (legend()) whose chips spotlight one owner and dim the rest;
//   * hover: the owner and a line on what the piece does (model::explain),
//     with the inventory's word on external apps.
//   * s005: the guardrails (model::dangers) underlined in red, always on;
//     hover one and it says what it can do.
// The parsing is model::ScriptParser's; this class only paints. Colouring
// never marks the document modified.
#include "widgets/Widgets.hpp"
#include "model/Script.hpp"
#include "model/Run.hpp"

#include <gtkmm/textbuffer.h>
#include <gtkmm/texttag.h>
#include <gtkmm/textview.h>
#include <gtkmm/togglebutton.h>

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

namespace model { struct Inventory; }

class ScriptView {
public:
    // `dark`: the palette for a dark ground (the look) or a light one.
    ScriptView(std::string_view name, Gtk::TextView& view, const model::Inventory* inv, bool dark);

    Gtk::Widget& legend() { return m_legend; }
    void recolor();   // now (after a load); edits queue it themselves

    // As of the last recolor (s005): the run panel asks before a run.
    const std::vector<model::Danger>& dangers() const { return m_dangers; }
    std::function<void()> on_recolored;   // after each recolor

    // s007 -- the teaching layer.
    const std::string& text() const { return m_text; }
    const std::vector<model::Run>& runs() const { return m_runs; }
    std::size_t cursor_byte() const;            // the insert mark, as a byte offset into text()
    std::function<bool()> teaching;             // false: no hovers (Just do it)
    std::function<bool(const std::string&)> known;   // a concept the person knows
    std::function<void()> on_parsed;            // after each recolor, for the concept bar

private:
    void queue_recolor();
    void apply_spotlight();
    bool on_query_tooltip(int x, int y, bool keyboard, const Glib::RefPtr<Gtk::Tooltip>& tip);

    Gtk::TextView&                 m_view;
    const model::Inventory*        m_inv;
    bool                           m_dark;
    std::unique_ptr<model::ScriptParser> m_parser;
    std::array<Glib::RefPtr<Gtk::TextTag>, model::kOwnerCount> m_tags;
    Glib::RefPtr<Gtk::TextTag>     m_danger_tag;
    std::vector<model::Danger>     m_dangers;
    std::array<Gtk::ToggleButton*, model::kOwnerCount> m_chips{};
    int                            m_spot = -1;   // the spotlit owner, -1 = none
    bool                           m_queued = false;
    bool                           m_chip_painting = false;

    std::string                    m_text;        // what m_runs were parsed from
    std::vector<model::Run>        m_runs;
    std::vector<int>               m_byte_of_char;   // char offset -> byte offset

    widgets::Box                   m_legend;
};

}  // namespace mage
