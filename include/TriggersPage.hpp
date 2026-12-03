#pragma once
// TriggersPage -- s008, milestone 7: scripts that run on their own.
//
//   Your triggers            | Back up photos
//   ● Back up photos  on     |   Runs   (the script, coloured)  [Take the Script page's script]
//     every day at 09:00     |   When   [Every day ▾]  at [09:00]
//   [New trigger]            |   In     [~            ] [Choose…]
//                            |   What Mage writes: ~/.config/systemd/user/mage-….service / .timer
//                            |   [Install] [Run now] [Remove]     status
//                            |   Next run … · last run … · last result …
//                            |   Last runs (the journal)
//
// The page keeps the triggers (model::Trigger, saved as JSON) and talks to
// your user's systemd through the Systemd seam. The unit files are shown
// before anything is installed: they are part of the lesson.
#include "widgets/Widgets.hpp"
#include "model/Trigger.hpp"
#include "Systemd.hpp"

#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class ScriptView;
namespace model { struct Inventory; }

class TriggersPage : public widgets::Box {
public:
    TriggersPage(std::string_view name, const model::Inventory* inv, bool dark);
    ~TriggersPage() override;

    // Where things live (the Shell resolves the XDG paths).
    void set_paths(std::string triggers_file, std::string scripts_dir, std::string units_dir, std::string home);

    // The script on the Script page: (title, text). Empty text = none open.
    std::function<std::pair<std::string, std::string>()> script_source;
    std::function<void(const std::string& id)> on_concept;

    // From the Script page ("Run it on a trigger…"): a new trigger for it.
    void new_from_script();
    // s009: a new trigger for a given script (a lesson track's last step).
    void new_from(const std::string& title, const std::string& text);
    std::function<void(const std::string& id)> on_installed;

private:
    void rebuild_list();
    void select(const std::string& id);      // "" = the new draft
    void load_fields();                      // m_draft -> the form
    void read_fields();                      // the form -> m_draft
    void repaint();                          // preview, errors, buttons
    void save();
    void install();
    void install_units(const std::string& id);
    void remove();
    void run_now();
    void refresh_status();
    void set_busy(bool busy, const std::string& status);
    void choose_path(bool folder, Gtk::Entry* entry);
    model::Trigger* find(const std::string& id);

    std::unique_ptr<Systemd>    m_systemd;
    std::vector<model::Trigger> m_triggers;
    model::Trigger              m_draft;
    std::string                 m_sel;      // id of the selected saved trigger, "" = a new draft
    std::string                 m_file, m_scripts_dir, m_units_dir, m_home;
    bool                        m_painting = false, m_busy = false;
    std::shared_ptr<bool>       m_alive = std::make_shared<bool>(true);

    widgets::ListBox        m_list;
    widgets::Label          m_empty;
    widgets::Button         m_new;
    widgets::ScrolledWindow m_right_scroll;
    widgets::Box            m_right;
    widgets::Entry          m_name;
    widgets::Label          m_source;
    widgets::TextView       m_script;
    widgets::Button         m_take;
    Gtk::DropDown*          m_when = nullptr;
    widgets::Stack          m_when_stack;
    Gtk::DropDown*          m_every = nullptr;
    Gtk::DropDown*          m_weekday = nullptr;
    widgets::Entry          m_time;
    widgets::Entry          m_calendar;
    widgets::Entry          m_path;
    widgets::Entry          m_workdir;
    Gtk::CheckButton*       m_persistent = nullptr;
    widgets::Label          m_error;
    widgets::Label          m_units;
    widgets::Button         m_install, m_run, m_remove;
    widgets::Label          m_status;
    widgets::Label          m_state;
    widgets::Label          m_journal;
    widgets::Label          m_note;
    std::unique_ptr<ScriptView> m_colour;
};

}  // namespace mage
