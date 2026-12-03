#pragma once
// RunPanel -- s005, milestone 4: running the script on the Script page.
//
//   [Check] [Run in sandbox] [Run in folder...] [Stop]      status   [History]
//   ⚠ the guardrails this script trips, by line
//   output: stdout plain, stderr red, a note line before and after
//
//   Check           bash -n: bash reads the script and reports mistakes; it
//                   runs nothing. The guardrails are listed with it.
//   Run in sandbox  in a scratch folder of sample files Mage makes fresh each
//                   time (~/.cache/mage/sandbox). Not a jail: the page says so.
//   Run in folder   in a folder you choose, on the real files there. Always
//                   asks first.
//   Any run of a script that trips a guardrail asks first, naming each one.
//
// The running is Runner's (a seam); the guardrails, the exit words, the
// history and the sandbox are model::Run's. The panel only wires and paints.
#include "widgets/Widgets.hpp"
#include "model/Run.hpp"

#include <gtkmm/textbuffer.h>
#include <gtkmm/texttag.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class Runner;
struct RunEnd;
class ScriptView;

class RunPanel : public widgets::Box {
public:
    // `editor` holds the script; `colour` is its ScriptView (the guardrails
    // come from its last parse). Both outlive the panel.
    RunPanel(std::string_view name, Gtk::TextView& editor, ScriptView& colour);
    ~RunPanel() override;

    std::function<std::string()> title;   // the document's name, for the history

    void check();
    void run_sandbox();
    void run_folder();
    void stop();
    bool busy() const;

    // Where the sandbox and the history live (Shell resolves XDG paths).
    void set_paths(std::string sandbox_dir, std::string history_file);

private:
    enum class Mode { Check, Sandbox, Folder };
    void begin(Mode mode, const std::string& dir);
    void confirm_then(Mode mode, const std::string& dir, std::function<void()> go);
    void go(Mode mode, const std::string& dir);
    void finish(const RunEnd& end);
    void write(const std::string& text, const char* tag);   // to the output view
    void sync_buttons();
    void sync_warning();
    void rebuild_history();
    void show_record(const model::RunRecord& r);
    std::string line_of(std::size_t byte) const;

    Gtk::TextView&           m_editor;
    ScriptView&              m_colour;
    std::unique_ptr<Runner>  m_runner;
    std::string              m_sandbox_dir, m_history_file, m_last_folder;
    std::vector<model::RunRecord> m_history;

    // The run in flight.
    model::RunRecord         m_rec;
    std::string              m_tmp;          // the script's temp file
    std::size_t              m_shown = 0;    // bytes put in the output view
    bool                     m_cut_noted = false;
    Mode                     m_mode = Mode::Check;

    widgets::Box             m_bar;
    widgets::Button          m_check, m_run_sandbox, m_run_folder, m_stop;
    widgets::Label           m_status;
    widgets::ToggleButton    m_history_toggle;
    widgets::Label           m_warning;
    widgets::Stack           m_stack;
    widgets::ScrolledWindow  m_out_scroll;
    widgets::TextView        m_out;
    widgets::ScrolledWindow  m_hist_scroll;
    widgets::ListBox         m_hist_list;
    Glib::RefPtr<Gtk::TextTag> m_tag_err, m_tag_note, m_tag_ok, m_tag_bad;
};

}  // namespace mage
