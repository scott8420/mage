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
#include "model/Tutor.hpp"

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
class PipeView;

class RunPanel : public widgets::Box {
public:
    // `editor` holds the script; `colour` is its ScriptView (the guardrails
    // come from its last parse). Both outlive the panel.
    RunPanel(std::string_view name, Gtk::TextView& editor, ScriptView& colour);
    ~RunPanel() override;

    std::function<std::string()> title;   // the document's name, for the history

    // s007 -- the teaching layer. After a run, the concepts its end teaches
    // (exit 127 -> commands ...) are linked under the output while
    // teaching() says so; a clean run tells the Shell which script ran, so
    // mastery can count it. Data flow shows the pipeline at the cursor.
    std::function<bool()>                        teaching;
    std::function<void(const std::string& id)>   on_concept;
    std::function<void(const std::string& script)> on_ran_clean;
    std::function<void()> on_wants_room;   // Data flow opened: the boxes need height
    void data_flow();
    void sync_teaching();   // the Shell's mode changed

    void check();
    void run_sandbox();
    void run_folder();
    void stop();
    bool busy() const;

    // s021 -- the journal: a real run (not a Check) ended; the Shell keeps it.
    std::function<void(const model::RunRecord& rec, const std::string& script)> on_ran;

    // s021 -- Claude as tutor. "Ask Claude" opens the tutor view; Ask hands the
    // script and the question to the Shell (false: not sent, it said why via
    // tutor_status), which calls tutor_answer() when Claude answers.
    std::function<bool(const std::string& script, const std::string& question)> on_ask;
    std::function<void()> on_cancel_ask;
    std::function<void(const std::string& script, const std::string& text)> on_keep;   // Keep in the journal
    void ask_tutor(const std::string& question = {});   // show the tutor view (and ask, if a question is given)
    void tutor_status(const std::string& markup, bool busy);
    void tutor_answer(const model::TutorAnswer& a);
    void tutor_kept(bool ok);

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
    void show_view(const char* which);   // "output", "history", "flow", "tutor"
    void send_ask();
    void set_learn(const std::vector<std::string>& ids);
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
    widgets::ToggleButton    m_flow_toggle;     // s007
    widgets::Label           m_learn;           // s007: concept links after a run
    std::vector<std::string> m_learn_ids;
    std::string              m_ran_script;      // the text of the run in flight
    bool                     m_view_painting = false;
    // s021: the tutor view
    widgets::ToggleButton    m_tutor_toggle;
    widgets::Box             m_tutor;
    widgets::Entry           m_question;
    widgets::Button          m_ask, m_ask_cancel, m_keep;
    widgets::ScrolledWindow  m_tutor_scroll;
    widgets::Label           m_tutor_text, m_tutor_state;
    model::TutorAnswer       m_answer;
    std::string              m_asked_script, m_asked_question;
    bool                     m_asking = false;
    widgets::Label           m_warning;
    widgets::Stack           m_stack;
    widgets::ScrolledWindow  m_out_scroll;
    widgets::TextView        m_out;
    widgets::ScrolledWindow  m_hist_scroll;
    widgets::ListBox         m_hist_list;
    std::unique_ptr<PipeView> m_flow;
    Glib::RefPtr<Gtk::TextTag> m_tag_err, m_tag_note, m_tag_ok, m_tag_bad;
};

}  // namespace mage
