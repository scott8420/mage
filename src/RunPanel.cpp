#include "RunPanel.hpp"
#include "Log.hpp"
#include "Runner.hpp"
#include "ScriptView.hpp"
#include "PipeView.hpp"
#include "model/Concept.hpp"

#include <gtkmm/alertdialog.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/window.h>
#include <giomm/file.h>
#include <glibmm/fileutils.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>
#include <glibmm/miscutils.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace mage {

namespace {

// Show a path the way a person thinks of it: ~/Documents, not /home/scott/Documents.
std::string pretty(const std::string& path) {
    const std::string home = Glib::get_home_dir();
    if (!home.empty() && path.rfind(home, 0) == 0) return "~" + path.substr(home.size());
    return path;
}

std::string seconds(std::int64_t ms) {
    if (ms < 1000) return std::to_string(ms) + " ms";
    char b[32];
    std::snprintf(b, sizeof b, "%.1f s", static_cast<double>(ms) / 1000.0);
    return b;
}

std::string when_words(std::int64_t unix_s) {
    const auto t = static_cast<time_t>(unix_s);
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[64];
    std::strftime(b, sizeof b, "%b %e, %H:%M", &tm);
    return b;
}

Glib::ustring esc(const std::string& s) { return Glib::Markup::escape_text(s); }

}  // namespace

RunPanel::RunPanel(std::string_view name, Gtk::TextView& editor, ScriptView& colour)
    : widgets::Box(name, Gtk::Orientation::VERTICAL, 6),
      m_editor(editor), m_colour(colour),
      m_runner(std::make_unique<BashRunner>()),
      m_bar("shell.run.bar", Gtk::Orientation::HORIZONTAL, 6),
      m_check("shell.run.check", "Check"),
      m_run_sandbox("shell.run.sandbox", "Run in sandbox"),
      m_run_folder("shell.run.folder", "Run in folder…"),
      m_stop("shell.run.stop", "Stop"),
      m_status("shell.run.status"),
      m_history_toggle("shell.run.history_toggle", "History"),
      m_flow_toggle("shell.run.flow_toggle", "Data flow"),
      m_learn("shell.run.learn"),
      m_tutor_toggle("shell.run.tutor_toggle", "Ask Claude"),
      m_tutor("shell.run.tutor", Gtk::Orientation::VERTICAL, 6),
      m_question("shell.run.tutor.question"),
      m_ask("shell.run.tutor.ask", "Ask"),
      m_ask_cancel("shell.run.tutor.cancel", "Cancel"),
      m_keep("shell.run.tutor.keep", "Keep in the journal"),
      m_tutor_scroll("shell.run.tutor.scroll"),
      m_tutor_text("shell.run.tutor.text"),
      m_tutor_state("shell.run.tutor.state"),
      m_warning("shell.run.warning"),
      m_stack("shell.run.stack"),
      m_out_scroll("shell.run.out_scroll"),
      m_out("shell.run.out"),
      m_hist_scroll("shell.run.history_scroll"),
      m_hist_list("shell.run.history") {
    set_margin_start(12);
    set_margin_end(12);
    set_margin_top(6);
    set_margin_bottom(8);

    m_check.set_tooltip_text("bash reads the script and reports mistakes. Nothing runs. (F7)");
    m_run_sandbox.set_tooltip_text(
        "Run it in a scratch folder of sample files, made fresh each time. "
        "Not a jail: the script can still reach the rest of your system. (F5)");
    m_run_folder.set_tooltip_text("Run it in a folder you choose, on the real files there. Mage asks first.");
    m_stop.set_tooltip_text("Stop the script and anything it started. (Shift+F5)");
    m_run_sandbox.add_css_class("suggested-action");
    m_run_sandbox.add_css_class("act");
    for (auto* b : {&m_check, &m_run_folder}) b->add_css_class("ghost");
    m_stop.add_css_class("destructive-action");
    m_stop.add_css_class("stop");
    m_history_toggle.add_css_class("ghost");
    m_flow_toggle.add_css_class("ghost");
    m_flow_toggle.set_tooltip_text("Show what flows between the stages of the pipeline at the cursor: "
                                   "Mage runs it in the sandbox one stage at a time");
    m_status.set_hexpand(true);
    m_status.set_xalign(1.0f);
    m_status.set_ellipsize(Pango::EllipsizeMode::END);
    m_status.add_css_class("dim");
    m_status.set_text("Not run yet");

    m_check.signal_clicked().connect([this] { check(); });
    m_run_sandbox.signal_clicked().connect([this] { run_sandbox(); });
    m_run_folder.signal_clicked().connect([this] { run_folder(); });
    m_stop.signal_clicked().connect([this] { stop(); });
    m_history_toggle.signal_toggled().connect([this] {
        if (m_view_painting) return;
        show_view(m_history_toggle.get_active() ? "history" : "output");
    });
    m_flow_toggle.signal_toggled().connect([this] {
        if (m_view_painting) return;
        if (m_flow_toggle.get_active()) data_flow();
        else show_view("output");
    });
    m_bar.append(m_check);
    m_bar.append(m_run_sandbox);
    m_bar.append(m_run_folder);
    m_bar.append(m_stop);
    m_bar.append(m_status);
    m_tutor_toggle.add_css_class("ghost");
    m_tutor_toggle.set_tooltip_text("Ask Claude about this script: why each tool, and what else would do the job");
    m_tutor_toggle.signal_toggled().connect([this] {
        if (m_view_painting) return;
        if (m_tutor_toggle.get_active()) ask_tutor();
        else show_view("output");
    });
    m_bar.append(m_tutor_toggle);
    m_bar.append(m_flow_toggle);
    m_bar.append(m_history_toggle);
    append(m_bar);

    // The guardrails this script trips: shown whenever there are any, before
    // anyone presses Run.
    m_warning.set_xalign(0.0f);
    m_warning.set_wrap(true);
    m_warning.set_visible(false);
    append(m_warning);

    m_out.set_editable(false);
    m_out.set_cursor_visible(false);
    m_out.set_monospace(true);
    m_out.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_out.set_left_margin(8);
    m_out.set_right_margin(8);
    m_out.set_top_margin(6);
    m_out.set_bottom_margin(6);
    m_out.add_css_class("detail");
    auto buf = m_out.get_buffer();
    m_tag_err = buf->create_tag("err");
    m_tag_err->property_foreground() = "#ff7b72";
    m_tag_note = buf->create_tag("note");
    m_tag_note->property_foreground() = "#8b949e";
    m_tag_note->property_style() = Pango::Style::ITALIC;
    m_tag_ok = buf->create_tag("ok");
    m_tag_ok->property_foreground() = "#2ec27e";
    m_tag_ok->property_weight() = 700;
    m_tag_bad = buf->create_tag("bad");
    m_tag_bad->property_foreground() = "#ff7b72";
    m_tag_bad->property_weight() = 700;
    buf->set_text("");
    write("Check reads the script without running it. Run in sandbox runs it in a scratch folder "
           "of sample files (notes.txt, data.csv, server.log, words.txt, photos/). Its output lands here: "
           "what it prints in the normal colour, its complaints (stderr) in red.\n", "note");
    m_out_scroll.set_child(m_out);
    m_out_scroll.set_vexpand(true);
    m_out_scroll.set_min_content_height(120);

    m_hist_list.set_selection_mode(Gtk::SelectionMode::NONE);
    m_hist_list.set_activate_on_single_click(true);
    m_hist_list.add_css_class("navigation-sidebar");
    m_hist_list.signal_row_activated().connect([this](Gtk::ListBoxRow* row) {
        const int i = row->get_index();
        if (i < 0 || static_cast<std::size_t>(i) >= m_history.size()) return;
        show_record(m_history[static_cast<std::size_t>(i)]);
        show_view("output");
    });
    m_hist_scroll.set_child(m_hist_list);
    m_hist_scroll.set_vexpand(true);

    m_stack.add(m_out_scroll, "output");
    m_stack.add(m_hist_scroll, "history");
    // s007: the pipe visualizer.
    m_flow = std::make_unique<PipeView>("shell.run.flow");
    m_flow->on_concept = [this](const std::string& id) { if (on_concept) on_concept(id); };
    m_stack.add(*m_flow, "flow");
    // s021: the tutor.
    {
        auto row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        m_question.set_hexpand(true);
        m_question.set_placeholder_text("Ask something about this script (or leave it empty: Claude explains it)");
        m_question.signal_activate().connect([this] { send_ask(); });
        m_ask.add_css_class("suggested-action");
        m_ask.add_css_class("act");
        m_ask.set_tooltip_text("Send the script and your question to Claude. It explains; it changes nothing.");
        m_ask.signal_clicked().connect([this] { send_ask(); });
        m_ask_cancel.add_css_class("ghost");
        m_ask_cancel.set_visible(false);
        m_ask_cancel.signal_clicked().connect([this] {
            if (on_cancel_ask) on_cancel_ask();
            tutor_status("Cancelled.", false);
        });
        row->append(m_question);
        row->append(m_ask);
        row->append(m_ask_cancel);
        m_tutor.append(*row);
        m_tutor_text.set_xalign(0.0f);
        m_tutor_text.set_yalign(0.0f);
        m_tutor_text.set_wrap(true);
        m_tutor_text.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        m_tutor_text.set_selectable(true);
        m_tutor_text.set_margin(8);
        m_tutor_text.set_markup("<span alpha=\"70%\">Claude reads the script above and says why each tool is there, "
                                "what else could do the job, and what to watch out for. Ask your own question too. "
                                "It needs your Claude API key (the menu, Claude API key).</span>");
        m_tutor_text.signal_activate_link().connect([this](const Glib::ustring& uri) {
            const std::string u = uri;
            if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
            return true;
        }, false);
        m_tutor_scroll.set_child(m_tutor_text);
        m_tutor_scroll.set_vexpand(true);
        m_tutor_scroll.add_css_class("detail");
        m_tutor.append(m_tutor_scroll);
        auto foot = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        m_tutor_state.set_hexpand(true);
        m_tutor_state.set_xalign(0.0f);
        m_tutor_state.set_wrap(true);
        m_tutor_state.add_css_class("dim");
        m_keep.add_css_class("ghost");
        m_keep.set_tooltip_text("Add this answer to the script's notes on the Journal page");
        m_keep.set_visible(false);
        m_keep.signal_clicked().connect([this] {
            if (!on_keep) return;
            const auto t = static_cast<std::time_t>(std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
            on_keep(m_asked_script, model::tutor_text(m_answer, m_asked_question, when_words(t)));
        });
        foot->append(m_tutor_state);
        foot->append(m_keep);
        m_tutor.append(*foot);
        m_stack.add(m_tutor, "tutor");
    }
    m_stack.set_vexpand(true);
    append(m_stack);

    // s007: what the last run's end teaches, as links to the Concepts page.
    m_learn.set_xalign(0.0f);
    m_learn.set_wrap(true);
    m_learn.set_visible(false);
    m_learn.signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
        return true;
    }, false);
    append(m_learn);

    m_colour.on_recolored = [this] { sync_warning(); };
    sync_buttons();
}

RunPanel::~RunPanel() {
    m_colour.on_recolored = nullptr;
    m_flow.reset();
    m_runner.reset();   // ends a run in flight; no callbacks after this
    if (!m_tmp.empty()) ::unlink(m_tmp.c_str());
}

void RunPanel::set_paths(std::string sandbox_dir, std::string history_file) {
    m_sandbox_dir = std::move(sandbox_dir);
    m_history_file = std::move(history_file);
    m_history = model::load_history(m_history_file);
    rebuild_history();
}

bool RunPanel::busy() const { return m_runner->busy(); }

void RunPanel::check()       { begin(Mode::Check, ""); }
void RunPanel::run_sandbox() { begin(Mode::Sandbox, m_sandbox_dir); }
void RunPanel::stop()        { m_runner->stop(); }

void RunPanel::run_folder() {
    if (busy()) return;
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title("Run the script in which folder?");
    dialog->set_accept_label("Run here");
    dialog->set_initial_folder(Gio::File::create_for_path(m_last_folder.empty() ? Glib::get_home_dir()
                                                                                 : m_last_folder));
    dialog->select_folder(*win, [this, dialog](const Glib::RefPtr<Gio::AsyncResult>& r) {
        try {
            auto f = dialog->select_folder_finish(r);
            if (!f) return;
            m_last_folder = f->get_path();
            begin(Mode::Folder, m_last_folder);
        } catch (const Glib::Error&) {
            // dismissed
        }
    });
}

std::string RunPanel::line_of(std::size_t byte) const {
    const std::string text = m_editor.get_buffer()->get_text(true);
    std::size_t line = 1;
    for (std::size_t i = 0; i < byte && i < text.size(); ++i)
        if (text[i] == '\n') ++line;
    return std::to_string(line);
}

void RunPanel::sync_warning() {
    const auto& ds = m_colour.dangers();
    if (ds.empty()) { m_warning.set_visible(false); return; }
    std::string m = "<span foreground=\"#ff7b72\"><b>⚠ Careful.</b></span> This script ";
    for (std::size_t i = 0; i < ds.size(); ++i) {
        if (i == 3 && ds.size() > 4) {
            m += " and " + std::to_string(ds.size() - 3) + " more";
            break;
        }
        if (i) m += (i + 1 == ds.size()) ? " and " : ", ";
        else   m += "uses ";
        m += "<b>" + esc(ds[i].what) + "</b> (line " + line_of(ds[i].begin) + ")";
    }
    m += ". They are underlined in red; hover one to see what it does. Mage asks before a run.";
    m_warning.set_markup(m);
    m_warning.set_visible(true);
}

void RunPanel::sync_buttons() {
    const bool b = busy();
    m_check.set_sensitive(!b);
    m_run_sandbox.set_sensitive(!b);
    m_run_folder.set_sensitive(!b);
    m_stop.set_sensitive(b);
}

void RunPanel::write(const std::string& text, const char* tag) {
    auto buf = m_out.get_buffer();
    if (tag) buf->insert_with_tag(buf->end(), text, tag);
    else     buf->insert(buf->end(), text);
    auto mark = buf->get_mark("end");
    if (!mark) mark = buf->create_mark("end", buf->end(), false);
    else       buf->move_mark(mark, buf->end());
    m_out.scroll_to(mark);
}

void RunPanel::begin(Mode mode, const std::string& dir) {
    if (busy()) return;
    m_colour.recolor();   // the guardrails as of this very text
    const std::string text = m_editor.get_buffer()->get_text(true);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        m_status.set_text("Nothing to run yet");
        return;
    }
    if (mode == Mode::Sandbox && m_sandbox_dir.empty()) return;
    confirm_then(mode, dir, [this, mode, dir] { go(mode, dir); });
}

// A real run asks first when the script trips a guardrail, and a run in a
// chosen folder always asks: it works on real files.
void RunPanel::confirm_then(Mode mode, const std::string& dir, std::function<void()> then) {
    const auto& ds = m_colour.dangers();
    if (mode == Mode::Check || (mode == Mode::Sandbox && ds.empty())) { then(); return; }
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;

    std::string heading, detail;
    if (!ds.empty()) {
        heading = "This script can do damage. Run it anyway?";
        for (const auto& d : ds) detail += "• Line " + line_of(d.begin) + ", " + d.what + ": " + d.why + ".\n";
        detail += "\n";
    } else {
        heading = "Run it in " + pretty(dir) + "?";
    }
    if (mode == Mode::Folder)
        detail += "It runs in " + pretty(dir) + ", on the real files there. There is no undo.";
    else
        detail += "The sandbox is a scratch folder, not a jail: the script can still reach the rest "
                  "of your system.";

    auto dialog = Gtk::AlertDialog::create(heading);
    dialog->set_detail(detail);
    dialog->set_buttons({"Cancel", mode == Mode::Folder ? "Run in this folder" : "Run anyway"});
    dialog->set_cancel_button(0);
    dialog->set_default_button(0);   // Enter does the safe thing
    dialog->set_modal(true);
    dialog->choose(*win, [dialog, then](const Glib::RefPtr<Gio::AsyncResult>& result) {
        int answer = 0;
        try { answer = dialog->choose_finish(result); } catch (const Glib::Error&) { answer = 0; }
        if (answer == 1) then();
    });
}

void RunPanel::go(Mode mode, const std::string& dir) {
    if (busy()) return;
    m_mode = mode;
    const std::string text = m_editor.get_buffer()->get_text(true);
    auto buf = m_out.get_buffer();
    buf->set_text("");
    m_shown = 0;
    m_cut_noted = false;
    show_view("output");
    m_ran_script = text;
    set_learn({});

    if (mode == Mode::Sandbox) {
        std::string why;
        if (!model::make_sandbox(dir, why)) {
            write("Could not make the sandbox: " + why + "\n", "bad");
            m_status.set_text("Sandbox failed");
            return;
        }
    }
    // The script goes to a temp file, so bash reads it the way it would read
    // a saved script: line numbers in its complaints match the editor's.
    try {
        std::string path;
        const int fd = Glib::file_open_tmp(path, "mage-run-XXXXXX.sh");
        ::close(fd);
        std::ofstream(path, std::ios::binary) << text;
        m_tmp = path;
    } catch (const Glib::Error& e) {
        write(std::string("Could not write the script to a temp file: ") + e.what() + "\n", "bad");
        return;
    }

    m_rec = {};
    m_rec.when = std::chrono::duration_cast<std::chrono::seconds>(
                     std::chrono::system_clock::now().time_since_epoch()).count();
    m_rec.title = title ? title() : "Untitled";
    m_rec.where = mode == Mode::Check ? "" : dir;
    m_rec.sandbox = mode == Mode::Sandbox;
    m_rec.check_only = mode == Mode::Check;

    std::vector<std::string> argv;
    std::string cwd;
    if (mode == Mode::Check) {
        argv = {"bash", "-n", m_tmp};
        cwd = Glib::get_tmp_dir();
        write("Checking “" + m_rec.title + "” with bash -n: bash reads every line and runs none.\n", "note");
    } else {
        argv = {"bash", m_tmp};
        cwd = dir;
        write("Running “" + m_rec.title + "” in " + pretty(dir) +
               (mode == Mode::Sandbox ? " (the sandbox)" : "") + ". No input: a read gets nothing.\n", "note");
    }
    m_status.set_text(mode == Mode::Check ? "Checking…" : "Running…");

    const std::string tmp_prefix = m_tmp + ": ";
    const bool started = m_runner->start(argv, cwd,
        [this, tmp_prefix](const std::string& chunk, bool is_err) {
            // bash names the temp file in its complaints; the reader knows it
            // as "line 3", so drop the path.
            std::string c = chunk;
            for (std::size_t at; (at = c.find(tmp_prefix)) != std::string::npos;) c.erase(at, tmp_prefix.size());
            m_rec.output += c;
            if (m_rec.output.size() > 2 * model::kMaxOutput)
                m_rec.output.erase(0, m_rec.output.size() - model::kMaxOutput);
            // The view keeps the first megabyte; past that the run goes on
            // but the screen stops filling (a `yes` would freeze it).
            if (m_shown > 1024 * 1024) {
                if (!m_cut_noted) write("\n[more output, not shown; it is still running]\n", "note");
                m_cut_noted = true;
                return;
            }
            m_shown += c.size();
            write(c, is_err ? "err" : nullptr);
        },
        [this](const RunEnd& end) { finish(end); });
    if (!started) return;
    sync_buttons();
}

void RunPanel::finish(const RunEnd& end) {
    if (!m_tmp.empty()) { ::unlink(m_tmp.c_str()); m_tmp.clear(); }
    m_rec.exit_code = end.exit_code;
    m_rec.signaled = end.signaled;
    m_rec.signal = end.signal;
    m_rec.ms = end.ms;

    auto buf = m_out.get_buffer();
    if (buf->get_char_count() > 0 && !buf->end().starts_line()) write("\n", nullptr);
    const bool ok = end.failed.empty() && !end.signaled && end.exit_code == 0;
    std::string words;
    if (!end.failed.empty()) {
        words = "Could not start bash: " + end.failed;
    } else if (m_mode == Mode::Check) {
        words = ok ? "No mistakes found. Nothing was run." : "bash found a mistake (see the line it names above).";
        const auto& ds = m_colour.dangers();
        if (ok && !ds.empty())
            words += " It trips " + std::to_string(ds.size()) + (ds.size() == 1 ? " guardrail" : " guardrails") +
                     ": Mage will ask before a run.";
    } else {
        if (end.stopped && end.signaled)
            words = end.signal == SIGKILL ? "Stopped by you (it ignored the polite stop, so SIGKILL)"
                                          : "Stopped by you (SIGTERM)";
        else
            words = model::exit_words(end.exit_code, end.signaled, end.signal);
    }
    write((ok ? "✔ " : "✖ ") + words + "  ·  " + seconds(end.ms) + "\n", ok ? "ok" : "bad");
    m_status.set_text(words + " · " + seconds(end.ms));

    // s007: what this end teaches, and a clean run counts toward mastery.
    if (end.failed.empty() && !end.stopped) {
        std::string err;
        // stderr is not kept apart in the record; the words bash uses are enough
        err = m_rec.output;
        set_learn(model::concepts_for_end(end.exit_code, end.signaled, ok ? std::string() : err));
        if (ok && m_mode != Mode::Check && on_ran_clean) on_ran_clean(m_ran_script);
    }

    if (m_mode != Mode::Check && end.failed.empty() && on_ran) on_ran(m_rec, m_ran_script);
    m_rec.output += "\n" + words + "\n";
    model::history_add(m_history, std::move(m_rec));
    if (!m_history_file.empty() && !model::save_history(m_history_file, m_history))
        if (auto lg = log::get(log::Area::Run)) lg->warn("run: could not save history to '{}'", m_history_file);
    rebuild_history();
    sync_buttons();
}

void RunPanel::rebuild_history() {
    while (auto* row = m_hist_list.get_row_at_index(0)) m_hist_list.remove(*row);
    if (m_history.empty()) {
        auto l = Gtk::make_managed<Gtk::Label>("No runs yet. Each Check and Run lands here, newest first.");
        l->add_css_class("dim");
        l->set_margin(12);
        m_hist_list.append(*l);
        return;
    }
    for (const auto& r : m_history) {
        const bool ok = !r.signaled && r.exit_code == 0;
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_xalign(0.0f);
        l->set_ellipsize(Pango::EllipsizeMode::END);
        const std::string kind = r.check_only ? "Check" : r.sandbox ? "Sandbox" : "Run in " + pretty(r.where);
        l->set_markup(std::string("<span foreground=\"") + (ok ? "#2ec27e" : "#ff7b72") + "\">●</span>  <b>" +
                      esc(r.title) + "</b>  ·  " + esc(kind) + "  ·  " +
                      esc(r.check_only ? (ok ? "no mistakes" : "a mistake")
                                       : model::exit_words(r.exit_code, r.signaled, r.signal)) +
                      "  <span alpha=\"60%\">" + esc(when_words(r.when)) + ", " + esc(seconds(r.ms)) + "</span>");
        l->set_margin(4);
        m_hist_list.append(*l);
    }
}

void RunPanel::show_record(const model::RunRecord& r) {
    m_out.get_buffer()->set_text("");
    const std::string kind = r.check_only ? "Check" : r.sandbox ? "Run in the sandbox" : "Run in " + pretty(r.where);
    write(kind + " of “" + r.title + "”, " + when_words(r.when) + " (from the history; stdout and "
           "stderr are not told apart here).\n", "note");
    write(r.output, nullptr);
}

// ── s007: the teaching layer ─────────────────────────────────────────────────
void RunPanel::show_view(const char* which) {
    const std::string w = which;
    m_view_painting = true;
    m_history_toggle.set_active(w == "history");
    m_flow_toggle.set_active(w == "flow");
    m_tutor_toggle.set_active(w == "tutor");
    m_view_painting = false;
    if (w != "flow" && m_flow) m_flow->stop();
    m_stack.set_visible_child(w);
    sync_teaching();   // the "what happened" links belong to the output
}

void RunPanel::data_flow() {
    show_view("flow");
    if (on_wants_room) on_wants_room();
    if (m_sandbox_dir.empty()) return;
    m_flow->show(m_editor.get_buffer()->get_text(true), m_colour.cursor_byte(), m_sandbox_dir);
}

void RunPanel::set_learn(const std::vector<std::string>& ids) {
    m_learn_ids = ids;
    sync_teaching();
}

void RunPanel::sync_teaching() {
    const bool teach = !teaching || teaching();
    std::string m;
    for (const auto& id : m_learn_ids)
        if (const auto* c = model::find_concept(id))
            m += std::string(m.empty() ? "" : "  ·  ") + "<a href=\"concept:" + id + "\" title=\"" +
                 esc(c->line) + "\">" + esc(c->title) + "</a>";
    m_learn.set_markup(m.empty() ? "" : "<span alpha=\"70%\">What happened here:</span>  " + m);
    m_learn.set_visible(teach && !m.empty() && m_stack.get_visible_child_name() == "output");
}

// ── s021: Claude as tutor ────────────────────────────────────────────────────
void RunPanel::ask_tutor(const std::string& question) {
    show_view("tutor");
    if (on_wants_room) on_wants_room();
    if (!question.empty()) {
        m_question.set_text(question);
        send_ask();
    } else {
        m_question.grab_focus();
    }
}

void RunPanel::send_ask() {
    if (m_asking) return;
    const std::string text = m_editor.get_buffer()->get_text(true);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        tutor_status("There is no script to ask about yet.", false);
        return;
    }
    m_asked_script = text;
    m_asked_question = m_question.get_text();
    if (!on_ask || !on_ask(m_asked_script, m_asked_question)) return;
    tutor_status("Asking Claude\u2026 (it reads the whole script; this takes a little while)", true);
}

void RunPanel::tutor_status(const std::string& markup, bool busy) {
    m_asking = busy;
    m_tutor_state.set_markup(markup);
    m_ask.set_sensitive(!busy);
    m_ask_cancel.set_visible(busy);
    if (busy) m_keep.set_visible(false);
}

void RunPanel::tutor_answer(const model::TutorAnswer& a) {
    const auto E = [](const std::string& t) { return std::string(Glib::Markup::escape_text(t)); };
    m_asking = false;
    m_ask.set_sensitive(true);
    m_ask_cancel.set_visible(false);
    if (!a.error.empty()) {
        tutor_status("<span foreground=\"#ff7b72\">" + E(a.error) + "</span>", false);
        return;
    }
    m_answer = a;
    std::string m;
    if (!m_asked_question.empty() && !a.answer.empty())
        m += "<b>" + E(m_asked_question) + "</b>\n" + E(a.answer) + "\n\n";
    if (!a.summary.empty()) m += E(a.summary) + "\n";
    if (!a.pieces.empty()) m += "\n<b>Why each piece</b>\n";
    for (const auto& p : a.pieces) {
        m += "\n<tt>" + E(p.piece) + "</tt>\n" + E(p.why) + "\n";
        for (const auto& x : p.alternatives)
            m += "    <span alpha=\"75%\">instead</span> <tt>" + E(x.instead) + "</tt>" +
                 (x.trade.empty() ? std::string() : " <span alpha=\"75%\">\u2014 " + E(x.trade) + "</span>") + "\n";
    }
    if (!a.watch_out.empty()) {
        m += "\n<b>Watch out</b>\n";
        for (const auto& w : a.watch_out) m += "\u2022 " + E(w) + "\n";
    }
    if (!a.try_next.empty()) m += "\n<b>Try next</b>\n" + E(a.try_next) + "\n";
    if (!a.concepts.empty()) {
        m += "\n<span alpha=\"70%\">Lessons:</span> ";
        bool first = true;
        for (const auto& id : a.concepts)
            if (const auto* c = model::find_concept(id)) {
                m += std::string(first ? "" : "  \u00b7  ") + "<a href=\"concept:" + id + "\">" + E(c->title) + "</a>";
                first = false;
            }
        m += "\n";
    }
    m_tutor_text.set_markup(m);
    m_tutor_scroll.get_vadjustment()->set_value(0);
    std::string st = "Answered by " + E(a.model.empty() ? std::string("Claude") : a.model);
    if (a.tokens_in || a.tokens_out)
        st += " \u00b7 " + std::to_string(a.tokens_in) + " tokens in, " + std::to_string(a.tokens_out) + " out";
    m_tutor_state.set_markup(st);
    m_keep.set_visible(static_cast<bool>(on_keep));
    m_keep.set_sensitive(true);
    m_keep.set_label("Keep in the journal");
}

void RunPanel::tutor_kept(bool ok) {
    m_keep.set_label(ok ? "Kept in the journal" : "Could not keep it");
    m_keep.set_sensitive(!ok);
}

}  // namespace mage
