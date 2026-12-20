#pragma once
// JournalPage -- s021: history as a journal (model::Logbook).
//
//   Journal                   |  Count the warnings                       [Open as script] [Ask Claude about it] [Forget]
//   [ search             ]    |  Ran 5 times, 4 cleanly · first Dec 3 · last Dec 20, 14:02 · last run: Success
//   ● Count the warnings      |  ┌ the script (read-only, coloured as bash) ┐
//     5 runs · Dec 20         |  Your notes
//   ● Pull the audio out ...  |  ┌ what you write, kept as you type ┐
//
// Every real run on the Script and Flow pages lands here (the Shell records
// it); a tutor answer can be kept into the notes.
#include "widgets/Widgets.hpp"
#include "model/Logbook.hpp"

#include <gtkmm/searchentry.h>
#include <sigc++/connection.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class ScriptView;
namespace model { struct Inventory; }

class JournalPage : public widgets::Box {
public:
    explicit JournalPage(std::string_view name);
    ~JournalPage() override;

    void set_logbook(const model::Logbook* b);   // kept by pointer
    void set_colour(const model::Inventory* inv, bool dark);   // the script coloured as on the Script page
    void refresh();                               // the entries changed (keeps the one shown)
    void show(const std::string& id);             // select and show one entry

    std::function<void(const std::string& id, const std::string& note)> on_note;
    std::function<void(const std::string& id)> on_open_script, on_open_flow, on_ask, on_forget;

private:
    void rebuild_list();
    void paint_entry();
    void flush_note();   // a pending note edit goes out now

    const model::Logbook*    m_book = nullptr;
    std::string              m_id;                // the entry shown
    std::vector<std::string> m_ids;               // the list's rows
    bool                     m_painting = false;
    bool                     m_note_pending = false;
    sigc::connection         m_note_timer;

    Gtk::SearchEntry*        m_search = nullptr;
    widgets::ListBox         m_list;
    widgets::Label           m_count;
    widgets::Box             m_right;
    widgets::Label           m_empty, m_title, m_meta;
    widgets::Button          m_open, m_open_flow, m_ask, m_forget;
    widgets::ScrolledWindow  m_script_scroll, m_note_scroll;
    widgets::TextView        m_script, m_note;
    std::unique_ptr<ScriptView> m_colour;
};

}  // namespace mage
