#include "FlowPage.hpp"
#include "PipeView.hpp"
#include "ScriptView.hpp"
#include "Log.hpp"

#include <gtkmm/alertdialog.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/entry.h>
#include <gtkmm/expander.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/textview.h>
#include <gdk/gdkkeysyms.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/filefilter.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/separator.h>
#include <gtkmm/window.h>
#include <giomm/file.h>
#include <giomm/liststore.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>
#include <glibmm/spawn.h>
#include "model/Run.hpp"
#include "model/FlowCpp.hpp"
#include <giomm/resource.h>

#include <cmath>
#include <unistd.h>
#include <filesystem>
#include <regex>
#include <fstream>
#include <set>
#include <sstream>

namespace mage {

namespace {

std::string esc(const std::string& s) { return Glib::Markup::escape_text(s); }

Gtk::Label* text_label(const std::string& markup, const char* css = nullptr) {
    auto l = Gtk::make_managed<Gtk::Label>();
    l->set_markup(markup);
    l->set_xalign(0.0f);
    l->set_wrap(true);
    if (css) l->add_css_class(css);
    return l;
}

const char* kRed = "#ff7b72";

std::string quoted(const std::string& s) { return "\u201C" + s + "\u201D"; }

}  // namespace

FlowPage::FlowPage(std::string_view name, const model::Inventory* inv, bool dark)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_inv(inv),
      m_title("shell.flow.title"),
      m_file("shell.flow.file"),
      m_new("shell.flow.new", "New"),
      m_open("shell.flow.open", "Open…"),
      m_save("shell.flow.save", "Save"),
      m_save_as("shell.flow.save_as", "Save as…"),
      m_tidy("shell.flow.tidy", "Tidy up"),
      m_scroll("shell.flow.scroll"),
      m_main("shell.flow.main", Gtk::Orientation::VERTICAL, 10),
      m_canvas_scroll("shell.flow.canvas"),
      m_empty("shell.flow.empty"),
      m_problems("shell.flow.problems"),
      m_teach_bar("shell.flow.teach"),
      m_bash("shell.flow.bash"),
      m_preview_note("shell.flow.preview_note"),
      m_preview("shell.flow.preview", "Preview"),
      m_open_script("shell.flow.open_script", "Open as script"),
      m_run_sandbox("shell.flow.run_sandbox", "Run in sandbox"),
      m_run_folder("shell.flow.run_folder", "Run in folder\u2026"),
      m_pause("shell.flow.pause", "Pause"),
      m_stop("shell.flow.stop", "Stop"),
      m_run_status("shell.flow.run_status"),
      m_run_out("shell.flow.run_out"),
      m_run_scroll("shell.flow.run_scroll") {
    set_hexpand(true);
    set_vexpand(true);

    // ── the palette ──
    auto left = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    left->set_margin(12);
    // s018b (Scott: "real estate is not used well"): the palette keeps its
    // width; set outright, because a row's hexpand would otherwise spread up
    // to here and give the palette half of a wide window.
    left->set_size_request(240, -1);
    left->set_hexpand(false);
    left->append(*text_label("<b>Boxes</b>"));
    auto intro = text_label("<small>Pick one to add it after the chosen box, wired in. Or drag a wire out of "
                            "a box's right-hand dot and let go on empty canvas.</small>", "dim");
    intro->set_max_width_chars(30);
    left->append(*intro);
    // s022 (Scott: "hundreds of apps could be added as verbs"): find a box by
    // what it does, its program, or its group.
    m_palette_search = Gtk::make_managed<Gtk::SearchEntry>();
    m_palette_search->set_placeholder_text("Find a box (pdf, zip, resize\u2026)");
    m_palette_search->signal_search_changed().connect([this] { rebuild_palette(); });
    left->append(*m_palette_search);
    auto pal_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    pal_scroll->set_child(m_palette);
    pal_scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    pal_scroll->set_vexpand(true);
    left->append(*pal_scroll);
    m_box_problems = text_label("", "dim");
    m_box_problems->set_max_width_chars(30);
    m_box_problems->set_selectable(true);
    m_box_problems->set_visible(false);
    left->append(*m_box_problems);
    append(*left);
    append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    // ── the flow ──
    // The canvas takes the room; under it the Preview / Run row, and under
    // that a part that folds away: the ideas, the script, the run's output.
    m_main.set_margin(16);
    m_main.set_hexpand(true);
    m_main.set_vexpand(true);
    auto lower = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 10);
    auto top = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    m_title.set_placeholder_text("Name this flow");
    m_title.set_hexpand(true);
    m_title.add_css_class("title-3");
    m_title.signal_changed().connect([this] {
        if (m_painting) return;
        model::Flow next = m_store.flow;
        next.title = m_title.get_text();
        edit("Rename the flow", next, "title", false);
    });
    top->append(m_title);
    for (auto* b : {&m_new, &m_open, &m_save, &m_save_as}) {
        b->add_css_class("ghost");
        top->append(*b);
    }
    m_new.set_tooltip_text("An empty flow (asks to save this one first)");
    m_open.set_tooltip_text("Open a saved flow (.mageflow)");
    m_save.set_tooltip_text("Save this flow");
    m_new.signal_clicked().connect([this] { do_new(); });
    m_open.signal_clicked().connect([this] { do_open(); });
    m_save.signal_clicked().connect([this] { do_save(); });
    m_save_as.signal_clicked().connect([this] { do_save_as(); });
    m_main.append(*top);
    m_file.set_xalign(0.0f);
    m_file.add_css_class("dim");
    m_file.set_hexpand(true);
    auto file_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    file_row->append(m_file);
    m_tidy.add_css_class("flat");
    m_tidy.set_tooltip_text("Line the boxes up left to right; an If's no side goes a row below");
    m_tidy.signal_clicked().connect([this] {
        // Rows as tall as the boxes really are (an open box shows its fields).
        const auto size = [this](const std::string& id, bool tall) {
            for (const auto& c : m_cards)
                if (c.id == id && c.frame) return static_cast<double>(tall ? c.frame->get_height() : c.frame->get_width());
            return -1.0;
        };
        edit("Tidy up", model::auto_layout(m_store.flow, [&](const std::string& id) { return size(id, true); },
                                           [&](const std::string& id) { return size(id, false); }), {}, true);
    });
    file_row->append(m_tidy);
    m_examples_button.set_label("Examples");
    m_examples_button.add_css_class("flat");
    m_examples_button.set_tooltip_text("Flows that come with Mage, to open and change");
    m_examples_button.set_visible(false);
    file_row->append(m_examples_button);
    m_main.append(*file_row);

    m_empty.set_xalign(0.0f);
    m_empty.set_wrap(true);
    m_empty.add_css_class("detail");
    m_empty.set_markup("<b>Start with a source.</b> Pick <b>Read a file</b> or <b>List files in a folder</b> on the "
                       "left, then add boxes after it: each one takes the lines the box before it gives it, does "
                       "one thing, and passes the result on along the wire. Mage writes the bash as you go.\n"
                       "To work on files one by one, start with <b>Files of a type in a folder</b> and add "
                       "<b>For each file</b>: the boxes after it run once per file, and an <b>If</b> box "
                       "sends each file down its yes side or its no side.\n"
                       "Or open one from <b>Examples</b> and change it.");
    m_main.append(m_empty);
    // The canvas: tiles in a Fixed, the wires and dots drawn over them (the
    // drawing never takes a click; the Fixed hears the dots in its capture phase).
    m_fixed.add_css_class("flow-canvas");
    m_canvas.set_child(m_fixed);
    m_wires.set_can_target(false);
    m_wires.set_draw_func(sigc::mem_fun(*this, &FlowPage::draw_wires));
    m_canvas.add_overlay(m_wires);
    m_canvas_scroll.set_child(m_canvas);
    m_canvas_scroll.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::AUTOMATIC);
    m_canvas_scroll.set_min_content_height(260);
    m_canvas_scroll.set_vexpand(true);
    m_canvas_scroll.add_css_class("detail");
    m_main.append(m_canvas_scroll);

    auto wiring = Gtk::GestureDrag::create();
    wiring->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    wiring->signal_drag_begin().connect([this, w = wiring.get()](double x, double y) {
        std::string node, port;
        bool is_out = false;
        if (!port_at(x, y, node, is_out, port)) { w->set_state(Gtk::EventSequenceState::DENIED); return; }
        m_wiring = {};
        if (is_out) {
            m_wiring.from = node;
            m_wiring.port = port;
        } else {
            // Grab the wire coming into this dot, to move it or drop it.
            const model::Wire* in = nullptr;
            for (const auto& wi : m_store.flow.wires) if (wi.to == node) in = &wi;
            if (!in) { w->set_state(Gtk::EventSequenceState::DENIED); return; }
            m_wiring.from = in->from;
            m_wiring.port = in->port;
            m_wiring.lifted_to = node;
        }
        w->set_state(Gtk::EventSequenceState::CLAIMED);
        m_wiring.on = true;
        m_wiring.sx = m_wiring.x = x;
        m_wiring.sy = m_wiring.y = y;
        select(m_wiring.from);
        m_wires.queue_draw();
    });
    wiring->signal_drag_update().connect([this](double dx, double dy) {
        if (!m_wiring.on) return;
        m_wiring.x = m_wiring.sx + dx;
        m_wiring.y = m_wiring.sy + dy;
        m_wires.queue_draw();
    });
    wiring->signal_drag_end().connect([this](double dx, double dy) {
        if (!m_wiring.on || !m_lib) return;
        const Wiring wr = m_wiring;
        m_wiring.on = false;
        m_wires.queue_draw();
        const double x = wr.sx + dx, y = wr.sy + dy;
        std::string node, port;
        bool is_out = false;
        const auto* from = m_store.flow.find(wr.from);
        const auto* fd = from ? m_lib->find(from->def) : nullptr;
        const std::string from_name = fd ? fd->title : wr.from;
        if (port_at(x, y, node, is_out, port, 18) && !is_out) {
            if (node == wr.lifted_to) return;   // put back where it was
            std::string why;
            model::Flow next = m_store.flow;
            if (!wr.lifted_to.empty()) next = model::disconnect(next, wr.from, wr.lifted_to);
            if (!model::can_connect(next, *m_lib, wr.from, node, &why, wr.port)) {
                m_preview_note.set_markup(std::string("<span foreground=\"") + kRed + "\">" + esc(why) + "</span>");
                m_preview_note.set_visible(true);
                return;
            }
            const auto* to = m_store.flow.find(node);
            const auto* td = to ? m_lib->find(to->def) : nullptr;
            edit("Wire " + quoted(from_name) + " to " + quoted(td ? td->title : node),
                 model::connect(next, *m_lib, wr.from, node, nullptr, wr.port), {}, true, node);
            return;
        }
        if (!wr.lifted_to.empty()) {   // picked up and dropped on nothing: the wire goes
            edit("Unwire " + quoted(from_name), model::disconnect(m_store.flow, wr.from, wr.lifted_to), {}, true);
            return;
        }
        if (std::hypot(dx, dy) > 24) offer_boxes(wr.from, wr.port, x, y);
    });
    m_fixed.add_controller(wiring);
    auto background = Gtk::GestureClick::create();
    background->signal_pressed().connect([this](int, double x, double y) {
        // A press inside the card is the card's own (its buttons act on release).
        if (auto* w = m_fixed.pick(x, y); w && (w == &m_offer || w->is_ancestor(m_offer))) return;
        hide_offer();
    });
    m_fixed.add_controller(background);

    // Delete removes the chosen box -- unless the keyboard is in a field.
    auto keys = Gtk::EventControllerKey::create();
    keys->signal_key_pressed().connect([this](guint keyval, guint, Gdk::ModifierType) {
        if (keyval == GDK_KEY_Escape && m_offer_shown) { hide_offer(); return true; }
        if (keyval != GDK_KEY_Delete || m_selected.empty() || !m_lib) return false;
        if (auto* root = get_root())
            if (auto* fw = root->get_focus(); fw && (dynamic_cast<Gtk::Editable*>(fw) || dynamic_cast<Gtk::TextView*>(fw)))
                return false;
        const auto* n = m_store.flow.find(m_selected);
        const auto* d = n ? m_lib->find(n->def) : nullptr;
        edit("Remove " + quoted(d ? d->title : m_selected), model::remove_node(m_store.flow, *m_lib, m_selected), {}, true,
             std::string());
        return true;
    }, false);
    add_controller(keys);

    m_offer.add_css_class("flow-tile");
    m_offer.set_size_request(240, -1);
    m_offer.add_css_class("flow-offer");

    m_problems.set_xalign(0.0f);
    m_problems.set_wrap(true);
    m_problems.set_visible(false);
    m_main.append(m_problems);
    // F8: the programs the boxes call that are not here, each with Install.
    m_needs.set_visible(false);
    m_main.append(m_needs);

    m_teach_bar.on_mode = [this](bool teach) {
        if (on_teach) on_teach("flow", teach);
        m_revealed = false;
        sync_teaching();
    };
    m_teach_bar.on_explain = [this] { m_revealed = true; sync_teaching(); };
    m_teach_bar.on_concept = [this](const std::string& id) { if (on_concept) on_concept(id); };
    lower->append(m_teach_bar);

    // F8: the same flow as bash or as the C++ program Build a tool writes.
    auto heading = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    auto what = text_label("<b>What Mage writes</b>");
    what->set_hexpand(true);
    heading->append(*what);
    auto pair = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 0);
    pair->add_css_class("linked");
    m_show_bash.set_label("Bash");
    m_show_cpp.set_label("C++");
    m_show_cpp.set_group(m_show_bash);
    m_show_bash.set_active(true);
    m_show_bash.set_tooltip_text("The flow as the bash script it runs");
    m_show_cpp.set_tooltip_text("The flow as the C++ program Build a tool makes: each box a function, its bash line above it");
    m_show_cpp.signal_toggled().connect([this] { show_cpp(m_show_cpp.get_active()); });
    pair->append(m_show_bash);
    pair->append(m_show_cpp);
    // What leaves the flow: the bash to the Script page, the C++ built into a program.
    heading->append(m_open_script);
    heading->append(m_build);
    heading->append(*pair);
    lower->append(*heading);
    m_bash.set_editable(false);
    m_bash.set_monospace(true);
    m_bash.set_cursor_visible(false);
    m_bash.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_bash.set_top_margin(8);
    m_bash.set_bottom_margin(8);
    m_bash.set_left_margin(10);
    m_bash.set_right_margin(10);
    m_bash.add_css_class("detail");
    m_colour = std::make_unique<ScriptView>("shell.flow.legend", m_bash, m_inv, dark);
    m_colour->teaching = [this] { return explaining(); };
    m_colour->known = [this](const std::string& id) { return m_mastery && m_mastery->known(id); };
    lower->append(m_bash);
    m_cpp.set_editable(false);
    m_cpp.set_monospace(true);
    m_cpp.set_cursor_visible(false);
    m_cpp.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_cpp.set_top_margin(8);
    m_cpp.set_bottom_margin(8);
    m_cpp.set_left_margin(10);
    m_cpp.set_right_margin(10);
    m_cpp.add_css_class("detail");
    m_cpp.set_visible(false);
    lower->append(m_cpp);
    m_cpp_note.set_xalign(0.0f);
    m_cpp_note.set_wrap(true);
    m_cpp_note.add_css_class("dim");
    m_cpp_note.set_visible(false);
    lower->append(m_cpp_note);

    auto actions = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    m_preview.add_css_class("act");
    m_preview.set_tooltip_text("Run the flow in the sandbox, one box at a time, and show what comes out of "
                               "each box on the box (5 s each; Save boxes do not write during a preview)");
    m_preview.signal_clicked().connect([this] { preview(); });
    m_open_script.add_css_class("suggested-action");
    m_open_script.add_css_class("act");
    m_open_script.set_tooltip_text("Put this script on the Script page: Run, Check, History and triggers are there");
    m_open_script.signal_clicked().connect([this] {
        if (!m_script.empty() && on_open_script) on_open_script(m_script);
    });
    m_script_toggle.set_label("Script");
    m_script_toggle.set_active(true);
    m_script_toggle.set_tooltip_text("Show or hide the script Mage writes (and a run's output)");
    m_script_toggle.signal_toggled().connect([this] { m_script_reveal.set_reveal_child(m_script_toggle.get_active()); });
    actions->append(m_script_toggle);
    actions->append(m_preview);
    // F7: run the whole flow here, branches and loops included.
    m_runner = std::make_unique<BashRunner>();
    m_run_sandbox.add_css_class("act");
    m_run_sandbox.set_tooltip_text("Run the whole flow in the sandbox, a throwaway folder with sample files: "
                                   "nothing of yours is touched");
    m_run_sandbox.signal_clicked().connect([this] { run_flow(m_sandbox, true); });
    m_run_folder.add_css_class("act");
    m_run_folder.set_tooltip_text("Run the whole flow in a folder you pick (relative paths start there); "
                                  "Mage lists the boxes that change files first");
    m_run_folder.signal_clicked().connect([this] { run_in_folder(); });
    m_pause.set_tooltip_text("Hold the run where it is, and let it go on");
    m_pause.signal_clicked().connect([this] {
        if (!m_runner->busy()) return;
        m_paused = !m_paused;
        m_runner->pause(m_paused);
        if (m_paused) {
            m_run_status.set_markup("<b>Paused.</b> Every program the flow started is held where it is "
                                    "(<tt>SIGSTOP</tt>); Go on lets them carry on (<tt>SIGCONT</tt>).");
        } else {
            m_run_status.set_markup("Running in " + esc(m_run_where) + "\u2026");
        }
        run_buttons();
    });
    m_stop.add_css_class("destructive-action");
    m_stop.set_tooltip_text("Stop the run (and every program it started)");
    m_stop.signal_clicked().connect([this] { m_runner->stop(); });
    auto gap = Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL);
    actions->append(*gap);
    actions->append(m_run_sandbox);
    actions->append(m_run_folder);
    actions->append(m_pause);
    actions->append(m_stop);
    m_build.add_css_class("act");
    m_build.set_tooltip_text("Write the flow as a C++ program (a CMake project) in a folder you pick, and build it: "
                             "a command-line tool with --help and an option for each field");
    m_build.signal_clicked().connect([this] { build_tool(); });
    m_main.append(*actions);
    m_preview_note.set_xalign(0.0f);
    m_preview_note.set_wrap(true);
    m_preview_note.add_css_class("dim");
    m_preview_note.set_visible(false);
    m_preview_note.signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
        return true;
    }, false);
    lower->append(m_preview_note);

    m_run_status.set_xalign(0.0f);
    m_run_status.set_wrap(true);
    m_run_status.set_visible(false);
    m_main.append(m_run_status);
    m_run_out.set_editable(false);
    m_run_out.set_cursor_visible(false);
    m_run_out.set_monospace(true);
    m_run_out.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_run_out.add_css_class("detail");
    m_run_out.get_buffer()->create_tag("err")->property_foreground() = kRed;
    m_run_scroll.set_child(m_run_out);
    m_run_scroll.set_min_content_height(100);
    m_run_scroll.set_max_content_height(200);
    m_run_scroll.set_propagate_natural_height(true);
    m_run_scroll.set_visible(false);

    // Data flow runs the stages; its own boxes stay hidden, its output lands on ours.
    m_pipe = std::make_unique<PipeView>("shell.flow.pipe");
    m_pipe->set_visible(false);
    m_pipe->on_painted = [this](std::size_t stage, const std::string& markup) {
        const auto order = m_lib ? model::pipeline_part(m_store.flow, *m_lib) : std::vector<std::string>{};
        std::size_t k = 0;
        for (const auto& id : order) {
            const auto* d = m_lib ? m_lib->find(m_store.flow.find(id)->def) : nullptr;
            if (d && d->join == model::Join::Redirect) continue;   // not in the preview
            if (k++ == stage) { m_preview_out[id] = markup; break; }
        }
        repaint_cards_state();
    };
    m_main.append(*m_pipe);

    // The part that folds away: the script scrolls in its own space, the
    // run's output under it, so the canvas keeps most of the window.
    m_scroll.set_child(*lower);
    m_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    m_scroll.set_propagate_natural_height(true);
    m_scroll.set_max_content_height(260);
    auto folded = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    folded->append(m_scroll);
    folded->append(m_run_scroll);
    m_script_reveal.set_child(*folded);
    m_script_reveal.set_transition_type(Gtk::RevealerTransitionType::SLIDE_UP);
    m_script_reveal.set_reveal_child(true);
    m_main.append(m_script_reveal);
    append(m_main);

    m_journal.set_selection_source([this] {
        return std::vector<std::string>{m_selected};
    });
    m_journal.set_on_change([this] { if (on_journal) on_journal(); });
    m_saved = m_store.flow;
}

FlowPage::~FlowPage() = default;

void FlowPage::set_library(const model::NodeLibrary* lib) {
    m_lib = lib;
    rebuild_palette();
    repaint(true);
}

void FlowPage::refresh_needs() {
    repaint_needs();
    rebuild_palette();
}

// ── the one door ────────────────────────────────────────────────────────────

void FlowPage::edit(const std::string& label, const model::Flow& next, const std::string& merge_key,
                    bool rebuild, std::optional<std::string> select_after) {
    if (next == m_store.flow) return;
    hide_offer();
    const model::Flow before = m_store.flow;
    m_journal.run(label, {"flow"}, [&] {
        m_store.put("flow", next);
        if (select_after) m_selected = *select_after;
    }, merge_key);
    // Moving or opening a tile changes nothing the script does: the preview stays.
    const auto work = [](model::Flow f) {
        for (auto& n : f.nodes) { n.x = n.y = 0; n.open = false; }
        return f;
    };
    if (!(work(before) == work(m_store.flow))) {
        m_pipe->stop();
        m_preview_out.clear();
        m_preview_note.set_visible(false);
    }
    repaint(rebuild);
}

void FlowPage::undo() {
    const auto r = m_journal.undo();
    if (!r.done) return;
    m_selected = r.selection.empty() ? std::string{} : r.selection.front();
    m_pipe->stop();
    m_preview_out.clear();
    m_preview_note.set_visible(false);
    repaint(true);
}

void FlowPage::redo() {
    const auto r = m_journal.redo();
    if (!r.done) return;
    m_selected = r.selection.empty() ? std::string{} : r.selection.front();
    m_pipe->stop();
    m_preview_out.clear();
    m_preview_note.set_visible(false);
    repaint(true);
}

void FlowPage::add_box(const std::string& def) {
    if (!m_lib) return;
    const auto* d = m_lib->find(def);
    if (!d) return;
    const model::Flow& f = m_store.flow;
    // After the chosen box (or the end of the chain): wired in, one step right.
    std::string after = m_selected;
    if (after.empty() || !f.find(after)) {
        const auto order = model::walk_order(f);
        after = !order.empty() ? order.back() : (f.nodes.empty() ? std::string() : f.nodes.back().id);
    }
    std::string id;
    model::Flow next;
    if (const auto* a = f.find(after)) {
        next = model::insert_after(f, *m_lib, after, def, a->x + model::kTileStep, a->y, &id);
        // On an If's no side: a row below its yes side.
        for (const auto& w : next.wires)
            if (w.to == id && w.port == "no")
                next = model::move_node(next, id, a->x + model::kTileStep, a->y + model::kBranchRow);
        // Whatever it pushed aside moves one step right too.
        for (const auto& w : next.wires)
            if (w.from == id)
                if (const auto* b = next.find(w.to); b && b->x < a->x + 2 * model::kTileStep)
                    for (auto& n : next.nodes)
                        if (n.x >= a->x + model::kTileStep && n.id != id) n.x += model::kTileStep;
    } else {
        next = model::add_node(f, *m_lib, def, 40, 40, &id);
    }
    edit("Add " + quoted(d->title), next, {}, true, id);
}

void FlowPage::hide_offer() {
    if (!m_offer_shown) return;
    m_fixed.remove(m_offer);
    m_offer_shown = false;
}

void FlowPage::offer_boxes(const std::string& from, const std::string& port, double x, double y) {
    if (!m_lib) return;
    const auto* n = m_store.flow.find(from);
    const auto* d = n ? m_lib->find(n->def) : nullptr;
    if (!d || !d->out) return;
    hide_offer();
    while (auto* c = m_offer.get_first_child()) m_offer.remove(*c);
    auto head = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 4);
    head->add_css_class("tile-head");
    auto t = text_label("<b>Add a box here</b>");
    t->set_hexpand(true);
    head->append(*t);
    auto close = Gtk::make_managed<Gtk::Button>();
    close->set_icon_name("window-close-symbolic");
    close->add_css_class("flat");
    close->set_tooltip_text("Never mind (Esc)");
    close->signal_clicked().connect([this] { hide_offer(); });
    head->append(*close);
    m_offer.append(*head);
    // s022: with a hundred boxes that fit, type to narrow them down.
    auto find = Gtk::make_managed<Gtk::SearchEntry>();
    find->set_placeholder_text("Find a box\u2026");
    find->set_margin_start(6);
    find->set_margin_end(6);
    m_offer.append(*find);
    auto list = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 0);
    auto scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    const int rows = static_cast<int>(model::fits_after(*m_lib, d->out).size());
    scroll->set_min_content_height(std::min(230, rows * 36 + 6));
    scroll->set_max_content_height(230);
    scroll->set_propagate_natural_height(true);
    scroll->set_child(*list);
    m_offer.append(*scroll);
    for (const auto* fit : model::fits_after(*m_lib, d->out)) {
        auto b = Gtk::make_managed<Gtk::Button>(fit->title);
        b->add_css_class("flat");
        if (auto* l = dynamic_cast<Gtk::Label*>(b->get_child())) l->set_xalign(0.0f);
        b->set_tooltip_text(fit->what);
        b->signal_clicked().connect([this, from, port, def = fit->id, title = fit->title, x, y] {
            hide_offer();
            std::string id;
            // Like a mindmap: a wire pulled out to empty canvas starts a branch
            // when the box already feeds one (a text box can feed several).
            const auto next = model::add_branch(m_store.flow, *m_lib, from, def, x, std::max(0.0, y - 22), &id, port);
            edit("Add " + quoted(title), next, {}, true, id);
        });
        b->set_name(fit->id);   // for the search below
        list->append(*b);
    }
    find->signal_search_changed().connect([this, find, list] {
        std::set<std::string> keep;
        for (const auto* f : model::find_boxes(*m_lib, find->get_text())) keep.insert(f->id);
        for (auto* c = list->get_first_child(); c; c = c->get_next_sibling()) c->set_visible(keep.contains(c->get_name()));
    });
    find->signal_stop_search().connect([this] { hide_offer(); });
    Glib::signal_idle().connect_once([find] { find->grab_focus(); });
    // Inside what the canvas shows, so the list is not cut off at its bottom edge.
    const auto va = m_canvas_scroll.get_vadjustment();
    const double bottom = va->get_value() + va->get_page_size();
    const double cy = std::max(va->get_value(), std::min(y - 10, bottom - 310));
    m_fixed.put(m_offer, std::max(0.0, x - 10), std::max(0.0, cy));
    m_offer_shown = true;
    // Room for it: the canvas grows to hold the card.
    int cw = 0, ch = 0;
    m_fixed.get_size_request(cw, ch);
    m_fixed.set_size_request(std::max(cw, static_cast<int>(x) + 280), std::max(ch, static_cast<int>(y) + 320));
    if (auto lg = log::get(log::Area::Shell))
        lg->info("flow: offer {} boxes at {:.0f},{:.0f}", model::fits_after(*m_lib, d->out).size(), x, y);
}

void FlowPage::select(const std::string& id) {
    if (m_selected == id) return;
    m_selected = id;
    repaint_cards_state();
}

// ── painting ────────────────────────────────────────────────────────────────

void FlowPage::repaint(bool rebuild) {
    m_painting = true;
    if (m_title.get_text().raw() != m_store.flow.title) m_title.set_text(m_store.flow.title);
    m_painting = false;
    if (rebuild) rebuild_canvas();
    repaint_cards_state();
    repaint_script();
    m_file.set_text(display_name() + (dirty() ? "  \u2022  not saved" : ""));
    sync_teaching();
}

void FlowPage::set_box_problems(const std::string& text) {
    if (!m_box_problems) return;
    m_box_problems->set_markup(text.empty() ? std::string()
                                            : "<small><span foreground=\"" + std::string(kRed) + "\">Some of your boxes did not load:</span>\n" +
                                                  esc(text) + "</small>");
    m_box_problems->set_visible(!text.empty());
}

void FlowPage::rebuild_palette() {
    while (auto* c = m_palette.get_first_child()) m_palette.remove(*c);
    m_palette_rows.clear();
    if (!m_lib) return;
    // s022: a disclosure per group (what the box works on), a search over
    // all of them; where a box may sit is a small tag on its row.
    const std::string query = m_palette_search ? std::string(m_palette_search->get_text()) : std::string();
    const auto found = model::find_boxes(*m_lib, query);
    if (found.empty()) {
        m_palette.append(*text_label("<small>No box does that yet. Your own command boxes come from a script "
                                     "(Open as flow), or add a box file to ~/.local/share/mage/boxes.</small>", "dim"));
        return;
    }
    const auto tag_of = [](const model::NodeDef& d) -> std::string {
        switch (d.kind) {
            case model::NodeKind::Source: return d.out == model::WireKind::Files ? "starts: files" : "starts";
            case model::NodeKind::Filter: return "";
            case model::NodeKind::Sink:   return "ends";
            case model::NodeKind::Each:   return "loop";
            case model::NodeKind::Step:   return "each file";
            case model::NodeKind::Test:   return "if";
        }
        return "";
    };
    for (const auto& [group, heading] : model::box_groups()) {
        std::vector<const model::NodeDef*> in;
        for (const auto* d : found) if (d->group == group) in.push_back(d);
        if (in.empty()) continue;
        // Kinds in flow order inside a group: what starts, then filters, loops, steps, ifs, ends.
        const auto rank = [](model::NodeKind k) {
            switch (k) {
                case model::NodeKind::Source: return 0;
                case model::NodeKind::Filter: return 1;
                case model::NodeKind::Each:   return 2;
                case model::NodeKind::Step:   return 3;
                case model::NodeKind::Test:   return 4;
                case model::NodeKind::Sink:   return 5;
            }
            return 6;
        };
        std::stable_sort(in.begin(), in.end(), [&](const auto* x, const auto* y) { return rank(x->kind) < rank(y->kind); });
        auto ex = Gtk::make_managed<Gtk::Expander>();
        ex->set_use_markup(true);
        ex->set_label("<b>" + esc(heading) + "</b> <span alpha=\"55%\">" + std::to_string(in.size()) + "</span>");
        ex->set_margin_top(4);
        ex->set_expanded(!query.empty() || m_palette_open.count(group) > 0);
        if (query.empty())
            ex->property_expanded().signal_changed().connect([this, ex, g = group] {
                if (ex->get_expanded()) m_palette_open.insert(g);
                else m_palette_open.erase(g);
            });
        auto list = Gtk::make_managed<Gtk::ListBox>();
        list->set_selection_mode(Gtk::SelectionMode::NONE);
        list->add_css_class("navigation-sidebar");
        list->signal_row_activated().connect([this](Gtk::ListBoxRow* row) {
            for (const auto& r : m_palette_rows)
                if (r.row == row && !r.def.empty()) { add_box(r.def); return; }
        });
        for (const auto* dp : in) {
            const auto& d = *dp;
            const model::Entry* e = (m_inv && !d.tool.empty()) ? m_inv->find(d.tool) : nullptr;
            const bool missing = e && e->state != model::State::Ready;
            auto row = Gtk::make_managed<Gtk::ListBoxRow>();
            auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
            auto words = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 0);
            words->set_hexpand(true);
            auto title = text_label(esc(d.title));
            title->set_max_width_chars(24);
            words->append(*title);
            const std::string shows = !d.tool.empty()                  ? d.tool
                                      : d.kind == model::NodeKind::Test ? "[[ ]]"
                                      : d.kind == model::NodeKind::Each ? "while read"
                                                                        : d.tmpl.substr(0, d.tmpl.find(' '));
            const std::string tag = tag_of(d);
            words->append(*text_label("<small><tt>" + esc(shows) + "</tt>" +
                                      (tag.empty() ? std::string() : "  \u00b7 " + esc(tag)) +
                                      (d.yours ? "  \u00b7 yours" : "") + "</small>", "dim"));
            box->append(*words);
            if (missing) {
                words->set_opacity(0.55);
                if (e->package) {
                    auto inst = Gtk::make_managed<Gtk::Button>("Install");
                    inst->add_css_class("ghost");
                    inst->set_valign(Gtk::Align::CENTER);
                    inst->set_tooltip_text(d.tool + " is not installed here. Install " + *e->package + ".");
                    inst->signal_clicked().connect([this, tool = d.tool, pkg = *e->package] {
                        if (on_install) on_install(tool, pkg);
                    });
                    box->append(*inst);
                }
            }
            row->set_child(*box);
            row->set_tooltip_text(d.what + (missing ? "\n(" + d.tool + " is not installed here.)" : ""));
            list->append(*row);
            m_palette_rows.push_back({d.id, row});
        }
        ex->set_child(*list);
        m_palette.append(*ex);
    }
}

void FlowPage::rebuild_canvas() {
    hide_offer();
    m_painting = true;
    // Keep the view where it was: taking the tiles out shrinks the canvas for a moment.
    const double hx = m_canvas_scroll.get_hadjustment()->get_value();
    const double vy = m_canvas_scroll.get_vadjustment()->get_value();
    for (auto& c : m_cards)
        if (c.frame) m_fixed.remove(*c.frame);
    m_cards.clear();
    const model::Flow& f = m_store.flow;
    m_empty.set_visible(f.nodes.empty());
    m_canvas_scroll.set_visible(!f.nodes.empty());
    m_script_reveal.set_visible(!f.nodes.empty());   // nothing to show yet
    m_script_toggle.set_visible(!f.nodes.empty());
    m_tidy.set_visible(f.nodes.size() > 1);
    for (const auto& n : f.nodes) {
        const model::NodeDef* d = m_lib ? m_lib->find(n.def) : nullptr;
        Gtk::Widget* tile = build_tile(n, d);
        m_fixed.put(*tile, n.x, n.y);
    }
    grow_canvas();
    m_painting = false;
    m_wires.queue_draw();
    if (hx > 0 || vy > 0)
        Glib::signal_idle().connect_once([this, hx, vy] {
            m_canvas_scroll.get_hadjustment()->set_value(hx);
            m_canvas_scroll.get_vadjustment()->set_value(vy);
        });
}

void FlowPage::grow_canvas() {
    double w = 600, h = 360;
    for (const auto& n : m_store.flow.nodes) {
        w = std::max(w, n.x + model::kTileStep + 300);
        h = std::max(h, n.y + (n.open ? 520 : 160));
    }
    m_fixed.set_size_request(static_cast<int>(w), static_cast<int>(h));
}

Gtk::Widget* FlowPage::build_tile(const model::Node& n, const model::NodeDef* d) {
    const std::string id = n.id;
    Card card;
    card.id = id;
    auto frame = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 4);
    frame->add_css_class("flow-tile");
    if (d && d->raw) frame->add_css_class("tile-own");   // F6: a command as written, not a box
    frame->add_css_class(!d ? "tile-filter" : d->kind == model::NodeKind::Source ? "tile-source"
                                            : d->kind == model::NodeKind::Sink   ? "tile-sink"
                                            : d->kind == model::NodeKind::Each   ? "tile-loop"
                                            : d->kind == model::NodeKind::Test   ? "tile-test" : "tile-filter");
    frame->set_size_request(n.open ? 320 : 220, -1);
    card.frame = frame;
    auto click = Gtk::GestureClick::create();
    click->signal_pressed().connect([this, id](int, double, double) { select(id); });
    frame->add_controller(click);

    // Head: the band you drag by -- title, tool, open / fold, remove.
    auto head = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 4);
    head->add_css_class("tile-head");
    const std::string name = d ? d->title : n.def;
    auto title = text_label("<b>" + esc(name) + "</b>" +
                            (d && !d->tool.empty() ? "  <small><tt><span alpha=\"70%\">" + esc(d->tool) +
                                                     "</span></tt></small>" : std::string()));
    title->set_wrap(false);
    title->set_ellipsize(Pango::EllipsizeMode::END);
    title->set_hexpand(true);
    head->append(*title);
    auto fold = Gtk::make_managed<Gtk::Button>();
    fold->set_icon_name(n.open ? "pan-down-symbolic" : "pan-end-symbolic");
    fold->add_css_class("flat");
    fold->set_tooltip_text(n.open ? "Fold this box" : "Open this box: its fields and what comes out");
    fold->signal_clicked().connect([this, id, name, open = n.open] {
        model::Flow next = model::set_open(m_store.flow, id, !open);
        if (!open) next = model::make_room(next, id, 110);   // an open tile is wider: the ones to its right step aside
        edit((open ? "Fold " : "Open ") + quoted(name), next, {}, true, id);
    });
    head->append(*fold);
    auto del = Gtk::make_managed<Gtk::Button>();
    del->set_icon_name("window-close-symbolic");
    del->add_css_class("flat");
    del->set_tooltip_text("Remove this box (Delete)");
    del->signal_clicked().connect([this, id, name] {
        if (!m_lib) return;
        edit("Remove " + quoted(name), model::remove_node(m_store.flow, *m_lib, id), {}, true, std::string());
    });
    head->append(*del);
    auto move = Gtk::GestureDrag::create();
    move->signal_drag_begin().connect([this, id, frame](double, double) {
        select(id);
        m_fixed.get_child_position(*frame, m_move_x, m_move_y);
    });
    move->signal_drag_update().connect([this, frame](double dx, double dy) {
        m_fixed.move(*frame, std::max(0.0, m_move_x + dx), std::max(0.0, m_move_y + dy));
        m_wires.queue_draw();
    });
    move->signal_drag_end().connect([this, id, name](double dx, double dy) {
        if (std::hypot(dx, dy) < 3) return;
        model::Flow next = model::move_node(m_store.flow, id, m_move_x + dx, m_move_y + dy);
        edit("Move " + quoted(name), next, {}, false, id);
        grow_canvas();
    });
    head->add_controller(move);
    frame->append(*head);

    // Folded: one line -- the bash it stands for -- and the preview's count.
    card.summary = text_label("");
    card.summary->set_wrap(false);
    card.summary->set_ellipsize(Pango::EllipsizeMode::END);
    frame->append(*card.summary);

    if (n.open) {
        if (d && !d->what.empty()) frame->append(*text_label("<small>" + esc(d->what) + "</small>", "dim"));
        if (d && !d->params.empty()) {
            auto grid = Gtk::make_managed<Gtk::Grid>();
            grid->set_row_spacing(6);
            grid->set_column_spacing(8);
            int row = 0;
            for (const auto& p : d->params) {
                const auto it = n.values.find(p.id);
                const std::string val = it != n.values.end() ? it->second : p.def;
                const std::string key = "field:" + id + "." + p.id;
                if (p.kind == model::ParamKind::Bool) {
                    auto cb = Gtk::make_managed<Gtk::CheckButton>(p.label);
                    cb->set_active(val == "true");
                    cb->signal_toggled().connect([this, cb, id, pid = p.id, label = p.label] {
                        if (m_painting) return;
                        edit((cb->get_active() ? "Tick " : "Untick ") + quoted(label),
                             model::set_value(m_store.flow, id, pid, cb->get_active() ? "true" : "false"), {}, false, id);
                    });
                    grid->attach(*cb, 0, row++, 3, 1);
                    continue;
                }
                auto lab = Gtk::make_managed<Gtk::Label>(p.label + (p.optional ? "" : " *"));
                lab->set_xalign(0.0f);
                lab->add_css_class("dim");
                grid->attach(*lab, 0, row++, 3, 1);
                auto entry = Gtk::make_managed<Gtk::Entry>();
                entry->set_text(val);
                entry->set_hexpand(true);
                if (!p.help.empty()) entry->set_tooltip_text(p.help);
                if (p.kind == model::ParamKind::Number) entry->set_input_purpose(Gtk::InputPurpose::DIGITS);
                entry->signal_changed().connect([this, entry, id, pid = p.id, label = p.label, key] {
                    if (m_painting) return;
                    edit("Change " + quoted(label), model::set_value(m_store.flow, id, pid, entry->get_text()), key, false, id);
                });
                auto focus = Gtk::EventControllerFocus::create();
                focus->signal_enter().connect([this, id] { select(id); });
                entry->add_controller(focus);
                card.entries[p.id] = entry;
                if (p.kind == model::ParamKind::File || p.kind == model::ParamKind::Folder ||
                    p.kind == model::ParamKind::Save) {
                    grid->attach(*entry, 0, row, 2, 1);
                    auto pick = Gtk::make_managed<Gtk::Button>("…");
                    pick->set_tooltip_text(p.kind == model::ParamKind::Folder ? "Choose a folder" : "Choose a file");
                    pick->signal_clicked().connect([this, p, entry] { pick_path(p, entry); });
                    grid->attach(*pick, 2, row, 1, 1);
                } else {
                    grid->attach(*entry, 0, row, 3, 1);
                }
                ++row;
            }
            frame->append(*grid);
        }
    }
    card.line = text_label("");
    card.line->set_selectable(true);
    card.line->set_focusable(false);
    frame->append(*card.line);
    card.idea = text_label("");
    card.idea->signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
        return true;
    }, false);
    frame->append(*card.idea);
    if (n.open && d && !d->concept_id.empty())
        if (const auto* c = model::find_concept(d->concept_id))
            card.idea->set_markup("<small>Idea: <a href=\"concept:" + esc(c->id) + "\">" + esc(c->title) +
                                  "</a> \u2014 " + esc(c->line) + "</small>");
    card.out = text_label("");
    card.out->set_selectable(true);
    card.out->set_focusable(false);
    card.out->add_css_class("pipe-stage");
    frame->append(*card.out);
    m_cards.push_back(std::move(card));
    return frame;
}

bool FlowPage::tile_box(const std::string& id, double& x, double& y, double& w) const {
    for (const auto& c : m_cards)
        if (c.id == id && c.frame) {
            const_cast<Gtk::Fixed&>(m_fixed).get_child_position(*c.frame, x, y);
            w = c.frame->get_width();
            if (w <= 0) w = 220;
            return true;
        }
    return false;
}

namespace {
constexpr double kPortY = 20;   // the dots sit on the head band
// An If's no dot sits below its yes dot.
double port_y(const std::string& port) { return port == "no" ? kPortY + 30 : kPortY; }
}  // namespace

bool FlowPage::port_at(double px, double py, std::string& node, bool& is_out, std::string& port, double reach) const {
    if (!m_lib) return false;
    double best = reach * reach;
    bool found = false;
    for (const auto& n : m_store.flow.nodes) {
        const auto* d = m_lib->find(n.def);
        double x, y, w;
        if (!d || !tile_box(n.id, x, y, w)) continue;
        const auto test = [&](double cx, double cy, bool out, const std::string& pt) {
            const double dd = (px - cx) * (px - cx) + (py - cy) * (py - cy);
            if (dd <= best) { best = dd; node = n.id; is_out = out; port = pt; found = true; }
        };
        if (d->in) test(x, y + kPortY, false, "");
        for (const auto& pt : model::out_ports(*d)) test(x + w, y + port_y(pt), true, pt);
    }
    return found;
}

void FlowPage::draw_wires(const Cairo::RefPtr<Cairo::Context>& cr, int, int) {
    if (!m_lib) return;
    const auto colour = [&](model::WireKind k, double a) {
        if (k == model::WireKind::Files) cr->set_source_rgba(0.45, 0.68, 1.0, a);
        else if (k == model::WireKind::File) cr->set_source_rgba(1.0, 0.72, 0.38, a);
        else cr->set_source_rgba(0.55, 0.88, 0.62, a);
    };
    const auto curve = [&](double x1, double y1, double x2, double y2) {
        const double mx = std::max(40.0, std::abs(x2 - x1) / 2);
        cr->move_to(x1, y1);
        cr->curve_to(x1 + mx, y1, x2 - mx, y2, x2, y2);
    };
    cr->set_line_width(3);
    for (const auto& wi : m_store.flow.wires) {
        if (m_wiring.on && wi.from == m_wiring.from && wi.to == m_wiring.lifted_to) continue;   // in the hand
        double ax, ay, aw, bx, by, bw;
        if (!tile_box(wi.from, ax, ay, aw) || !tile_box(wi.to, bx, by, bw)) continue;
        colour(wi.kind, 0.85);
        curve(ax + aw, ay + port_y(wi.port), bx, by + kPortY);
        cr->stroke();
    }
    // The dots. While a wire is drawn, the ones it could go into grow.
    for (const auto& n : m_store.flow.nodes) {
        const auto* d = m_lib->find(n.def);
        double x, y, w;
        if (!d || !tile_box(n.id, x, y, w)) continue;
        const auto dot = [&](double cx, double cy, model::WireKind k, bool hot) {
            colour(k, 1.0);
            cr->arc(cx, cy, hot ? 9 : 6, 0, 2 * M_PI);
            cr->fill_preserve();
            cr->set_source_rgba(1, 1, 1, hot ? 1.0 : 0.8);
            cr->set_line_width(2);
            cr->stroke();
        };
        bool hot = false;
        if (m_wiring.on && d->in) {
            model::Flow probe = m_store.flow;
            if (!m_wiring.lifted_to.empty()) probe = model::disconnect(probe, m_wiring.from, m_wiring.lifted_to);
            hot = model::can_connect(probe, *m_lib, m_wiring.from, n.id, nullptr, m_wiring.port);
        }
        if (d->in) dot(x, y + kPortY, *d->in, hot);
        for (const auto& pt : model::out_ports(*d)) {
            dot(x + w, y + port_y(pt), *d->out, false);
            if (pt.empty()) continue;
            // "yes" above its dot, "no" below its own: outside the tile, clear of the wires.
            cr->select_font_face("Sans", Cairo::ToyFontFace::Slant::NORMAL, Cairo::ToyFontFace::Weight::BOLD);
            cr->set_font_size(11);
            cr->set_source_rgba(1.0, 0.78, 0.5, 0.95);
            cr->move_to(x + w + 9, y + port_y(pt) + (pt == "yes" ? -9 : 17));
            cr->show_text(pt);
            cr->begin_new_path();   // show_text leaves a current point; the next arc would join it
        }
    }
    if (m_wiring.on) {
        double ax, ay, aw;
        if (tile_box(m_wiring.from, ax, ay, aw)) {
            const auto* n = m_store.flow.find(m_wiring.from);
            const auto* d = n ? m_lib->find(n->def) : nullptr;
            cr->set_line_width(3);
            colour(d && d->out ? *d->out : model::WireKind::Text, 0.95);
            std::vector<double> dash{8, 6};
            cr->set_dash(dash, 0);
            curve(ax + aw, ay + port_y(m_wiring.port), m_wiring.x, m_wiring.y);
            cr->stroke();
            cr->unset_dash();
        }
    }
}

void FlowPage::repaint_cards_state() {
    const bool teach = explaining();
    for (auto& c : m_cards) {
        const model::Node* n = m_store.flow.find(c.id);
        const model::NodeDef* d = (n && m_lib) ? m_lib->find(n->def) : nullptr;
        const bool open = n && n->open;
        if (c.id == m_selected) c.frame->add_css_class("selected-box");
        else c.frame->remove_css_class("selected-box");
        if (!m_running_box.empty() && (m_running_box == "*" || c.id == m_running_box)) c.frame->add_css_class("running-box");
        else c.frame->remove_css_class("running-box");
        const std::string line = (n && d) ? model::box_line(*n, *d) : std::string();
        // Folded, a box of several lines shows its last one: the line that does the work.
        // (Your own command shows its first line instead: it may be a whole loop.)
        const bool many = line.find('\n') != std::string::npos;
        const std::string last = !many ? line
                                 : (d && d->raw) ? line.substr(0, line.find('\n')) + " \u2026"
                                                 : line.substr(line.rfind('\n') + 1);
        c.summary->set_markup("<small><tt><span alpha=\"80%\">" + esc(last) + "</span></tt></small>");
        c.summary->set_visible(!open);
        c.frame->set_tooltip_text(open ? std::string() : line);   // open, the line is inside already
        c.line->set_markup("<small><tt><span alpha=\"75%\">" + esc(line) + "</span></tt></small>");
        c.line->set_visible(open && teach && d);
        c.idea->set_visible(open && teach && !c.idea->get_label().empty());
        const auto it = m_preview_out.find(c.id);
        if (it == m_preview_out.end()) {
            c.out->set_visible(false);
        } else if (open) {
            c.out->set_markup(it->second);
            c.out->set_visible(true);
        } else {
            // Folded: only the count ("8 lines"), or the first words of a note.
            static const std::regex count(R"((\d+) (lines?|files?|times?))");
            std::smatch mm;
            const std::string& mk = it->second;
            if (std::regex_search(mk, mm, count)) c.out->set_markup("<small><span alpha=\"70%\">\u2192 " + mm.str(0) + "</span></small>");
            else c.out->set_markup("<small><span alpha=\"70%\">\u2192 " + esc(Glib::Markup::escape_text("").raw()) +
                                   (mk.find("running") != std::string::npos ? "running…" : mk.find("waiting") != std::string::npos ? "waiting" :
                                    mk.find("no output") != std::string::npos ? "no output" : "see inside") + "</span></small>");
            c.out->set_visible(true);
        }
    }
    m_wires.queue_draw();
}

void FlowPage::repaint_script() {
    m_script.clear();
    std::string shown;
    std::string problems;
    if (m_lib) {
        for (const auto& p : model::check_flow(m_store.flow, *m_lib)) {
            if (m_store.flow.nodes.empty()) break;   // the empty page says it already
            problems += (problems.empty() ? "" : "\n") +
                        (p.blocking ? std::string("<span foreground=\"") + kRed + "\">\u2022 " + esc(p.words) + "</span>"
                                    : "<span alpha=\"70%\">\u2022 " + esc(p.words) + "</span>");
        }
        std::string err;
        if (const auto s = model::flow_script(m_store.flow, *m_lib, err)) {
            m_script = *s;
            shown = m_script;
        } else {
            // Not every field is filled: show the shape, the empty ones in CAPITALS.
            shown = model::flow_shape(m_store.flow, *m_lib);
        }
    }
    m_problems.set_markup(problems);
    m_problems.set_visible(!problems.empty());
    auto buf = m_bash.get_buffer();
    if (buf->get_text(true).raw() != shown) {
        buf->set_text(shown);
        m_colour->recolor();
    }
    m_bash.set_visible(!shown.empty());
    m_open_script.set_sensitive(!m_script.empty());
    repaint_needs();
    if (m_show_cpp.get_active()) show_cpp(true);
    m_preview.set_sensitive(!m_script.empty() && !m_sandbox.empty());
    run_buttons();
}

bool FlowPage::explaining() const {
    return (teaching ? teaching("flow") : true) || m_revealed;
}

void FlowPage::sync_teaching() {
    std::vector<std::string> ids;
    std::set<std::string> seen;
    if (m_lib)
        for (const auto& n : m_store.flow.nodes)
            if (const auto* d = m_lib->find(n.def); d && !d->concept_id.empty() && seen.insert(d->concept_id).second)
                ids.push_back(d->concept_id);
    if (seen.insert("pipes").second && m_store.flow.nodes.size() > 1) ids.insert(ids.begin(), "pipes");
    m_teach_bar.set(teaching ? teaching("flow") : true, m_revealed, ids,
                    [this](const std::string& id) { return m_mastery && m_mastery->known(id); });
    repaint_cards_state();
    m_colour->recolor();
}

void FlowPage::pick_path(const model::Param& p, Gtk::Entry* entry) {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title(p.label);
    const auto done = [dialog, entry, kind = p.kind](const Glib::RefPtr<Gio::AsyncResult>& r) {
        try {
            Glib::RefPtr<Gio::File> f;
            if (kind == model::ParamKind::Folder)    f = dialog->select_folder_finish(r);
            else if (kind == model::ParamKind::Save) f = dialog->save_finish(r);
            else                                     f = dialog->open_finish(r);
            if (f) entry->set_text(f->get_path());   // -> signal_changed -> one undo step
        } catch (const Glib::Error&) {
        }
    };
    if (p.kind == model::ParamKind::Folder)    dialog->select_folder(*win, done);
    else if (p.kind == model::ParamKind::Save) dialog->save(*win, done);
    else                                       dialog->open(*win, done);
}

// ── preview ─────────────────────────────────────────────────────────────────

void FlowPage::preview() {
    if (!m_lib || m_sandbox.empty() || m_script.empty()) return;
    const bool loop = std::any_of(m_store.flow.nodes.begin(), m_store.flow.nodes.end(), [&](const model::Node& n) {
        const auto* d = m_lib->find(n.def);
        return d && d->kind == model::NodeKind::Each;
    });
    if (loop) { preview_loop(); return; }
    // The preview follows the main line (a branch shows when the flow runs),
    // and never writes files: the Save boxes come off.
    const auto main_line = model::pipeline_part(m_store.flow, *m_lib);
    const auto on_main = [&](const std::string& id) { return std::find(main_line.begin(), main_line.end(), id) != main_line.end(); };
    model::Flow f;
    f.title = m_store.flow.title;
    std::vector<std::string> sinks;
    for (const auto& n : m_store.flow.nodes)
        if (on_main(n.id)) {
            const auto* d = m_lib->find(n.def);
            if (d && d->join == model::Join::Redirect) sinks.push_back(n.id);
            else f.nodes.push_back(n);
        }
    for (const auto& w : m_store.flow.wires)
        if (f.find(w.from) && f.find(w.to)) f.wires.push_back(w);
    std::string err;
    const auto script = model::flow_script(f, *m_lib, err);
    m_preview_out.clear();
    for (const auto& id : sinks)
        m_preview_out[id] = "<span alpha=\"60%\"><i>A preview does not write files; this box saves when you run "
                            "the script.</i></span>";
    for (const auto& n : m_store.flow.nodes)
        if (!on_main(n.id))
            m_preview_out[n.id] = "<span alpha=\"60%\"><i>On a branch: the preview follows the main line. "
                                  "Run the flow to see this one.</i></span>";
    if (!script) { repaint_cards_state(); return; }
    const std::size_t at = script->rfind('\n', script->size() - 2) + 1;
    if (f.nodes.size() < 2) {
        // One box is not a pipeline: Data flow needs a |. Run it as a stage of one.
        m_preview_note.set_markup("Add a second box to see the data change from box to box.");
        m_preview_note.set_visible(true);
        repaint_cards_state();
        return;
    }
    m_pipe->show(*script, at, m_sandbox);
    const std::string intro = m_pipe->intro_markup();
    m_preview_note.set_markup("Each box shows what comes out of it, from a run in the sandbox "
                              "(<tt>" + esc(m_sandbox) + "</tt>, with sample files like <tt>server.log</tt> and "
                              "<tt>data.csv</tt>) cut off after that box. "
                              "<span foreground=\"#ff7b72\">Red</span> is stderr, which a "
                              "<a href=\"concept:pipes\">pipe</a> does not carry.");
    if (intro.find("Not shown") != std::string::npos || intro.find("Could not") != std::string::npos ||
        intro.find("No pipeline") != std::string::npos)
        m_preview_note.set_markup(intro);
    m_preview_note.set_visible(true);
    repaint_cards_state();
}

void FlowPage::preview_loop() {
    // The part before For each only lists files, so it is safe to run; the
    // loop's boxes copy and move, so the loop runs when the script does.
    const auto part = model::pipeline_part(m_store.flow, *m_lib);
    m_preview_out.clear();
    if (part.empty()) return;
    model::Flow f;
    f.title = m_store.flow.title;
    for (const auto& id : part) f.nodes.push_back(*m_store.flow.find(id));
    for (const auto& w : m_store.flow.wires)
        if (std::find(part.begin(), part.end(), w.from) != part.end() && std::find(part.begin(), part.end(), w.to) != part.end())
            f.wires.push_back(w);
    std::string err;
    const auto script = model::flow_script(f, *m_lib, err);
    if (!script) return;
    std::string why;
    if (!model::make_sandbox(m_sandbox, why)) {
        m_preview_note.set_markup("<span foreground=\"" + std::string(kRed) + "\">" + esc(why) + "</span>");
        m_preview_note.set_visible(true);
        return;
    }
    std::string out, errs;
    int status = 0;
    try {
        Glib::spawn_sync(m_sandbox, std::vector<std::string>{"bash", "-c", *script}, {}, Glib::SpawnFlags::SEARCH_PATH, {},
                         &out, &errs, &status);
    } catch (const Glib::Error& e) {
        m_preview_note.set_markup("<span foreground=\"" + std::string(kRed) + "\">Could not run it: " + esc(e.what()) + "</span>");
        m_preview_note.set_visible(true);
        return;
    }
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < out.size();) {
        const auto nl = out.find('\n', at);
        lines.push_back(out.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
        at = nl == std::string::npos ? out.size() : nl + 1;
    }
    const std::size_t n = lines.size();
    std::string shown;
    for (std::size_t i = 0; i < std::min<std::size_t>(n, 8); ++i) shown += (i ? "\n" : "") + lines[i];
    if (n > 8) shown += "\n...";
    const std::string files = std::to_string(n) + (n == 1 ? " file" : " files");
    m_preview_out[part.back()] =
        "<small><b>" + files + "</b></small>" + (n ? "\n<small><tt>" + esc(shown) + "</tt></small>" : std::string()) +
        (errs.empty() ? std::string() : "\n<small><span foreground=\"#ff7b72\">" + esc(errs.substr(0, 300)) + "</span></small>");
    for (const auto& w : m_store.flow.wires)
        if (w.from == part.back())
            m_preview_out[w.to] = "<small>Runs the boxes after it <b>" + std::to_string(n) + (n == 1 ? " time" : " times") +
                                  "</b>, once per file, with <tt>$file</tt> set to each path.</small>";
    m_preview_note.set_markup("The file list comes from a run in the sandbox (<tt>" + esc(m_sandbox) +
                              "</tt>, with sample files like <tt>notes.txt</tt> and <tt>photos/</tt>). The "
                              "<a href=\"concept:loops\">loop</a> itself runs when you run the script "
                              "(Open as script, then Run), because its boxes can copy and move files.");
    m_preview_note.set_visible(true);
    repaint_cards_state();
}

// ── the document ────────────────────────────────────────────────────────────

bool FlowPage::dirty() const { return !(m_store.flow == m_saved); }

std::string FlowPage::display_name() const {
    if (!m_path.empty()) return std::filesystem::path(m_path).filename().string();
    return m_store.flow.title.empty() ? "Untitled flow" : m_store.flow.title;
}

void FlowPage::note_saved() {
    m_saved = m_store.flow;
    m_file.set_text(display_name());
}

void FlowPage::confirm_discard(std::function<void()> then) {
    if (!dirty()) { then(); return; }
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) { then(); return; }
    auto dialog = Gtk::AlertDialog::create("Save changes to the flow " + quoted(display_name()) + "?");
    dialog->set_detail("Your changes will be lost if you don't save them.");
    dialog->set_buttons({"Cancel", "Don't Save", "Save"});
    dialog->set_cancel_button(0);
    dialog->set_default_button(2);
    dialog->set_modal(true);
    dialog->choose(*win, [this, dialog, then](const Glib::RefPtr<Gio::AsyncResult>& result) {
        int answer = 0;
        try { answer = dialog->choose_finish(result); } catch (const Glib::Error&) { answer = 0; }
        if (answer == 1) { m_saved = m_store.flow; then(); return; }
        if (answer == 2) do_save(then);
    });
}

void FlowPage::do_new() {
    confirm_discard([this] {
        m_store.flow = model::Flow{};
        m_saved = m_store.flow;
        m_path.clear();
        m_selected.clear();
        m_journal.clear();
        m_pipe->stop();
        m_preview_out.clear();
        m_preview_note.set_visible(false);
        repaint(true);
    });
}

namespace {
Glib::RefPtr<Gio::ListModel> flow_filters() {
    auto filter = Gtk::FileFilter::create();
    filter->set_name("Mage flows (*.mageflow)");
    filter->add_pattern("*.mageflow");
    auto list = Gio::ListStore<Gtk::FileFilter>::create();
    list->append(filter);
    return list;
}
}  // namespace

void FlowPage::do_open() {
    confirm_discard([this] {
        auto* win = dynamic_cast<Gtk::Window*>(get_root());
        if (!win) return;
        auto dialog = Gtk::FileDialog::create();
        dialog->set_title("Open a flow");
        dialog->set_filters(flow_filters());
        dialog->open(*win, [this, dialog](const Glib::RefPtr<Gio::AsyncResult>& r) {
            try {
                if (auto f = dialog->open_finish(r)) load(f->get_path());
            } catch (const Glib::Error&) {
            }
        });
    });
}

void FlowPage::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string err;
    auto f = in ? model::parse_flow(ss.str(), err) : std::nullopt;
    if (!f) {
        if (auto* win = dynamic_cast<Gtk::Window*>(get_root())) {
            auto dialog = Gtk::AlertDialog::create("Could not open " + quoted(std::filesystem::path(path).filename().string()));
            dialog->set_detail(in ? err : "The file could not be read.");
            dialog->set_modal(true);
            dialog->show(*win);
        }
        return;
    }
    open_flow(std::move(*f), path);
}

void FlowPage::set_examples(std::vector<model::Flow> examples) {
    m_examples = std::move(examples);
    auto pop = Gtk::make_managed<Gtk::Popover>();
    auto list = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 0);
    for (std::size_t i = 0; i < m_examples.size(); ++i) {
        auto b = Gtk::make_managed<Gtk::Button>(m_examples[i].title);
        b->add_css_class("flat");
        if (auto* l = dynamic_cast<Gtk::Label*>(b->get_child())) l->set_xalign(0.0f);
        b->signal_clicked().connect([this, i, pop] {
            pop->popdown();
            confirm_discard([this, i] { open_flow(m_examples[i], ""); });
        });
        list->append(*b);
    }
    pop->set_child(*list);
    m_examples_button.set_popover(*pop);
    m_examples_button.set_visible(!m_examples.empty());
}

void FlowPage::open_from(model::Flow f, const std::string& note) {
    confirm_discard([this, f = std::move(f), note]() mutable {
        open_flow(std::move(f), "");
        if (!note.empty()) {
            m_preview_note.set_markup(note);
            m_preview_note.set_visible(true);
        }
    });
}

void FlowPage::open_flow(model::Flow flow, const std::string& path) {
    m_store.flow = std::move(flow);
    if (model::needs_layout(m_store.flow)) m_store.flow = model::auto_layout(m_store.flow);   // an F2 stack, an example
    m_saved = m_store.flow;   // an example opens clean too; Save asks where
    m_path = path;
    m_selected.clear();
    m_journal.clear();
    m_pipe->stop();
    m_preview_out.clear();
    m_preview_note.set_visible(false);
    // s021: what the last run or build printed belongs to the flow that was here.
    if (!m_runner->busy()) {
        m_run_out.get_buffer()->set_text("");
        m_run_scroll.set_visible(false);
        m_run_status.set_text("");
        m_run_status.set_visible(false);
    }
    repaint(true);
    if (auto lg = log::get(log::Area::Io))
        lg->info("flow opened: {} ({} boxes)", path.empty() ? m_store.flow.title : path, m_store.flow.nodes.size());
}

bool FlowPage::save_to(const std::string& path) {
    try {
        const std::string tmp = path + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("The folder could not be written to.");
            out << model::encode_flow(m_store.flow) << "\n";
            if (!out) throw std::runtime_error("The file could not be written.");
        }
        std::filesystem::rename(tmp, path);
    } catch (const std::exception& e) {
        if (auto* win = dynamic_cast<Gtk::Window*>(get_root())) {
            auto dialog = Gtk::AlertDialog::create("Could not save the flow");
            dialog->set_detail(e.what());
            dialog->set_modal(true);
            dialog->show(*win);
        }
        return false;
    }
    m_path = path;
    note_saved();
    if (auto lg = log::get(log::Area::Io)) lg->info("flow saved: {}", path);
    return true;
}

void FlowPage::do_save(std::function<void()> then) {
    if (m_path.empty()) { do_save_as(std::move(then)); return; }
    if (save_to(m_path) && then) then();
}

void FlowPage::do_save_as(std::function<void()> then) {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title("Save the flow");
    dialog->set_filters(flow_filters());
    std::string base = m_store.flow.title.empty() ? "flow" : m_store.flow.title;
    for (auto& c : base) if (c == '/' || c == '\n' || c == '\r') c = ' ';
    dialog->set_initial_name(m_path.empty() ? base + ".mageflow" : std::filesystem::path(m_path).filename().string());
    dialog->save(*win, [this, dialog, then](const Glib::RefPtr<Gio::AsyncResult>& r) {
        try {
            if (auto f = dialog->save_finish(r)) {
                std::string path = f->get_path();
                if (std::filesystem::path(path).extension() != ".mageflow") path += ".mageflow";
                if (save_to(path) && then) then();
            }
        } catch (const Glib::Error&) {
        }
    });
}

}  // namespace mage

// ── F7: running inside Mage ─────────────────────────────────────────────────

namespace mage {

void FlowPage::run_buttons() {
    const bool busy = m_runner && m_runner->busy();
    // Pause and Stop take the Run buttons' place while a run goes (the row stays as wide).
    m_run_sandbox.set_visible(!busy);
    m_run_folder.set_visible(!busy);
    m_build.set_visible(!busy);
    m_build.set_sensitive(!m_script.empty());
    m_run_sandbox.set_sensitive(!m_script.empty() && !m_sandbox.empty());
    m_run_folder.set_sensitive(!m_script.empty());
    m_pause.set_visible(busy);
    m_stop.set_visible(busy);
    m_pause.set_label(m_paused ? "Go on" : "Pause");
    m_preview.set_sensitive(!busy && !m_script.empty() && !m_sandbox.empty());
}

std::vector<std::string> FlowPage::writing_boxes() const {
    std::vector<std::string> out;
    if (!m_lib) return out;
    int k = 0;
    for (const auto& n : m_store.flow.nodes) {
        ++k;
        const auto* d = m_lib->find(n.def);
        if (!d) continue;
        const bool writes = d->kind == model::NodeKind::Sink || d->raw ||
                            d->tmpl.find("mkdir -p") != std::string::npos;
        if (!writes) continue;
        std::string what = d->title;
        for (const auto& p : d->params)
            if (p.kind == model::ParamKind::Save || p.kind == model::ParamKind::Folder) {
                const auto it = n.values.find(p.id);
                if (it != n.values.end() && !it->second.empty() && d->kind != model::NodeKind::Source)
                    what += ": " + it->second;
            }
        if (d->raw) what += " (your own command: it may change anything)";
        out.push_back(std::to_string(k) + ". " + what);
    }
    return out;
}

void FlowPage::run_in_folder() {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win || m_script.empty()) return;
    auto pick = Gtk::FileDialog::create();
    pick->set_title("Run the flow in which folder?");
    pick->select_folder(*win, [this, pick, win](const Glib::RefPtr<Gio::AsyncResult>& r) {
        Glib::RefPtr<Gio::File> f;
        try { f = pick->select_folder_finish(r); } catch (const Glib::Error&) { return; }
        if (!f) return;
        const std::string dir = f->get_path();
        const auto writes = writing_boxes();
        auto ask = Gtk::AlertDialog::create("Run " + quoted(display_name()) + " in " + quoted(dir) + "?");
        std::string detail = "Relative paths in the boxes start in that folder.";
        if (writes.empty()) {
            detail += "\n\nNo box writes files: this flow only reads and prints.";
        } else {
            detail += "\n\nThese boxes change files:";
            for (const auto& w : writes) detail += "\n\u2022 " + w;
            detail += "\n\nThe copy, move and convert boxes do not write over a file that is already there.";
        }
        ask->set_detail(detail);
        ask->set_buttons({"Cancel", "Run"});
        ask->set_cancel_button(0);
        ask->set_default_button(writes.empty() ? 1 : 0);
        ask->set_modal(true);
        ask->choose(*win, [this, ask, dir](const Glib::RefPtr<Gio::AsyncResult>& res) {
            int answer = 0;
            try { answer = ask->choose_finish(res); } catch (const Glib::Error&) { answer = 0; }
            if (answer == 1) run_flow(dir, false);
        });
    });
}

std::optional<std::vector<std::string>> FlowPage::list_files(const std::string& cwd, std::string& errs) const {
    const auto part = model::pipeline_part(m_store.flow, *m_lib);
    if (part.empty()) return std::nullopt;
    model::Flow f;
    for (const auto& id : part) f.nodes.push_back(*m_store.flow.find(id));
    for (const auto& w : m_store.flow.wires)
        if (f.find(w.from) && f.find(w.to)) f.wires.push_back(w);
    std::string err;
    const auto script = model::flow_script(f, *m_lib, err);
    if (!script) return std::nullopt;
    std::string out;
    int status = 0;
    try {
        Glib::spawn_sync(cwd, std::vector<std::string>{"bash", "-c", *script}, {}, Glib::SpawnFlags::SEARCH_PATH, {},
                         &out, &errs, &status);
    } catch (const Glib::Error& e) {
        errs = e.what();
        return std::nullopt;
    }
    std::vector<std::string> lines;
    std::istringstream in(out);
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    return lines;
}

void FlowPage::run_text(const std::string& text, bool is_err) {
    auto buf = m_run_out.get_buffer();
    if (is_err) buf->insert_with_tag(buf->end(), text, "err");
    else        buf->insert(buf->end(), text);
    // Keep the last ~200 000 characters: a long run should not eat memory.
    if (buf->get_char_count() > 200000) {
        auto cut = buf->get_iter_at_offset(buf->get_char_count() - 150000);
        cut.forward_line();
        buf->erase(buf->begin(), cut);
    }
    auto end = buf->end();
    auto mark = buf->create_mark(end);
    m_run_out.scroll_to(mark);
    buf->delete_mark(mark);
}

void FlowPage::run_err_lines(const std::string& chunk) {
    m_err_buf += chunk;
    std::string red;
    bool moved = false;
    for (;;) {
        const auto nl = m_err_buf.find('\n');
        if (nl == std::string::npos) break;
        const std::string line = m_err_buf.substr(0, nl);
        m_err_buf.erase(0, nl + 1);
        if (line.rfind("\036file ", 0) == 0) {
            ++m_run_done;
            const std::string file = line.substr(6);
            const std::string of = m_run_total >= 0 ? " of " + std::to_string(m_run_total) : std::string();
            m_run_status.set_markup("Running in " + esc(m_run_where) + ": file <b>" + std::to_string(m_run_done) + of +
                                    "</b>, <tt>" + esc(file) + "</tt>");
            if (!m_each.empty())
                m_preview_out[m_each] = "<small>Working on file <b>" + std::to_string(m_run_done) + of +
                                        "</b>\n<tt>" + esc(file) + "</tt></small>";
            moved = true;
        } else if (line.rfind("\036box ", 0) == 0) {
            m_running_box = line.substr(5);
            moved = true;
        } else {
            red += line + "\n";
        }
    }
    if (!red.empty()) run_text(red, true);
    if (moved) repaint_cards_state();
}

void FlowPage::run_flow(const std::string& dir, bool sandbox) {
    if (!m_lib || m_script.empty() || dir.empty() || m_runner->busy()) return;
    if (!ready_to_run()) return;
    m_building = false;
    std::string err;
    const auto script = model::flow_run_script(m_store.flow, *m_lib, err);
    if (!script) {
        m_run_status.set_markup("<span foreground=\"" + std::string(kRed) + "\">" + esc(err) + "</span>");
        m_run_status.set_visible(true);
        return;
    }
    if (sandbox) {
        std::string why;
        if (!model::make_sandbox(dir, why)) {
            m_run_status.set_markup("<span foreground=\"" + std::string(kRed) + "\">" + esc(why) + "</span>");
            m_run_status.set_visible(true);
            return;
        }
    }
    // s021: what the journal keeps of this run -- the readable script and the flow.
    {
        std::string e2;
        const auto readable = model::flow_script(m_store.flow, *m_lib, e2);
        m_ran_script = readable ? *readable : *script;
        m_ran_flow = model::encode_flow(m_store.flow);
        m_ran_sandbox = sandbox;
    }
    m_each.clear();
    for (const auto& n : m_store.flow.nodes)
        if (const auto* d = m_lib->find(n.def); d && d->kind == model::NodeKind::Each) { m_each = n.id; break; }
    m_run_where = sandbox ? "the sandbox" : dir;
    m_run_total = -1;
    m_run_done = 0;
    m_err_buf.clear();
    m_paused = false;
    m_preview_out.clear();
    m_preview_note.set_visible(false);
    if (!m_each.empty()) {
        // Listing the files is quick and only reads: do it first, for "file 3 of 12".
        std::string errs;
        if (const auto files = list_files(dir, errs)) m_run_total = static_cast<int>(files->size());
    }
    m_running_box = m_each.empty() ? "*" : std::string();
    m_run_out.get_buffer()->set_text("");
    m_run_scroll.set_visible(true);
    m_script_toggle.set_active(true);   // the output is in the part that folds
    m_run_status.set_markup("Running in " + esc(m_run_where) +
                            (m_run_total >= 0 ? ": " + std::to_string(m_run_total) + (m_run_total == 1 ? " file" : " files") + " to go"
                                              : std::string()) + "\u2026");
    m_run_status.set_visible(true);
    if (auto lg = log::get(log::Area::Run)) lg->info("flow: run in {} ({} boxes)", dir, m_store.flow.nodes.size());
    const bool ok = m_runner->start({"bash", "-c", *script, "mage-flow"}, dir,
        [this](const std::string& chunk, bool is_err) {
            if (is_err) run_err_lines(chunk);
            else run_text(chunk, false);
        },
        [this](const RunEnd& end) { run_end(end); });
    if (!ok) m_running_box.clear();
    run_buttons();
    repaint_cards_state();
}

void FlowPage::run_end(const RunEnd& end) {
    if (m_building) {
        m_building = false;
        m_running_box.clear();
        char secs[32];
        std::snprintf(secs, sizeof secs, "%.1f s", static_cast<double>(end.ms) / 1000.0);
        const std::string bin = m_build_dir + "/build/" + m_build_name;
        if (end.failed.empty() && !end.stopped && !end.signaled && end.exit_code == 0 && std::filesystem::exists(bin)) {
            m_run_status.set_markup("<b>Built</b> in " + std::string(secs) + ": <tt>" + esc(bin) + "</tt>\nTry it in a terminal: <tt>" +
                                    esc(bin) + " --help</tt>. The source is in <tt>" + esc(m_build_dir) +
                                    "</tt> (main.cpp, mage_tool.hpp, CMakeLists.txt, README.md).");
        } else if (end.stopped) {
            m_run_status.set_markup("The build was stopped.");
        } else {
            m_run_status.set_markup("<span foreground=\"" + std::string(kRed) + "\">The build did not work</span> (the red lines say why). "
                                    "The project is in <tt>" + esc(m_build_dir) + "</tt>.");
        }
        run_buttons();
        repaint_cards_state();
        return;
    }
    if (!m_err_buf.empty()) { run_text(m_err_buf + "\n", true); m_err_buf.clear(); }
    m_running_box.clear();
    m_paused = false;
    if (on_ran && end.failed.empty() && !m_ran_script.empty())
        on_ran(m_store.flow.title.empty() ? std::string("Untitled flow") : m_store.flow.title, m_ran_script, m_ran_flow,
               end.exit_code, end.signaled, end.signal, m_ran_sandbox);
    m_ran_script.clear();
    char secs[32];
    std::snprintf(secs, sizeof secs, "%.1f s", static_cast<double>(end.ms) / 1000.0);
    std::string how;
    if (!end.failed.empty())
        how = "<span foreground=\"" + std::string(kRed) + "\">Could not start: " + esc(end.failed) + "</span>";
    else if (end.stopped)
        how = "Stopped after " + std::string(secs) + ".";
    else if (end.signaled)
        how = "<span foreground=\"" + std::string(kRed) + "\">Ended by signal " + std::to_string(end.signal) + " after " + secs + ".</span>";
    else if (end.exit_code == 0)
        how = "Done in " + std::string(secs) + ", in " + esc(m_run_where) + ".";
    else
        how = "<span foreground=\"" + std::string(kRed) + "\">Ended with exit status " + std::to_string(end.exit_code) +
              " after " + secs + "</span> (the red lines say why).";
    if (!m_each.empty()) {
        how += " The loop ran " + std::to_string(m_run_done) + (m_run_done == 1 ? " time." : " times.");
        m_preview_out[m_each] = "<small>Ran <b>" + std::to_string(m_run_done) + (m_run_done == 1 ? " file" : " files") +
                                "</b></small>";
    }
    if (m_run_out.get_buffer()->get_char_count() == 0) run_text("(nothing printed)\n", false);
    m_run_status.set_markup(how);
    run_buttons();
    repaint_cards_state();
}

}  // namespace mage

// ── F8: build a tool ────────────────────────────────────────────────────────

namespace mage {

std::vector<std::pair<std::string, std::string>> FlowPage::missing_tools() const {
    std::vector<std::pair<std::string, std::string>> out;
    if (!m_lib || !m_inv) return out;
    std::set<std::string> seen;
    for (const auto& n : m_store.flow.nodes) {
        const auto* d = m_lib->find(n.def);
        if (!d || d->tool.empty() || !seen.insert(d->tool).second) continue;
        const model::Entry* e = m_inv->find(d->tool);
        if (e && e->state != model::State::Ready) out.push_back({d->tool, e->package.value_or("")});
    }
    return out;
}

std::string FlowPage::install_line(const std::vector<std::string>& tools, std::string* where) const {
    if (!m_inv) return {};
    std::vector<std::string> pkgs;
    for (const auto& t : tools) {
        const model::Entry* e = m_inv->find(t);
        if (!e || !e->tool) continue;
        if (const auto p = model::package_for(*e->tool, m_inv->distro); p && std::find(pkgs.begin(), pkgs.end(), *p) == pkgs.end())
            pkgs.push_back(*p);
    }
    if (where) {
        const std::string place = model::install_place([](const char* p) { return ::access(p, F_OK) == 0; });
        *where = place == "toolbox"   ? "Mage is running inside a toolbox: run the command in the toolbox (the Install button may not reach it)."
                 : place == "flatpak" ? "Mage is running as a Flatpak: install on the host, in a terminal outside the Flatpak."
                 : place == "container" ? "Mage is running inside a container: run the command in the container."
                                        : std::string();
    }
    return m_inv->distro.install_command(pkgs);
}

void FlowPage::repaint_needs() {
    while (auto* c = m_needs.get_first_child()) m_needs.remove(*c);
    const auto miss = missing_tools();
    m_needs.set_visible(!miss.empty());
    if (miss.empty()) return;
    m_needs.append(*text_label("<b>Needs</b> <span alpha=\"70%\">(not installed here)</span>"));
    for (const auto& [tool, pkg] : miss) {
        if (pkg.empty()) {
            m_needs.append(*text_label("<tt>" + esc(tool) + "</tt> <span alpha=\"60%\">(no package offers it here)</span>"));
            continue;
        }
        auto b = Gtk::make_managed<Gtk::Button>("Install " + tool);
        b->add_css_class("ghost");
        b->set_tooltip_text("Install " + pkg + ", which gives " + tool);
        b->signal_clicked().connect([this, tool, pkg] { if (on_install) on_install(tool, pkg); });
        m_needs.append(*b);
    }
    std::vector<std::string> tools;
    for (const auto& [tool, pkg] : miss) tools.push_back(tool);
    std::string where;
    const std::string cmd = install_line(tools, &where);
    if (!cmd.empty() || !where.empty()) {
        auto l = text_label("<small>" + (cmd.empty() ? std::string() : "Or in a terminal: <tt>" + esc(cmd) + "</tt>") +
                            (where.empty() ? std::string() : (cmd.empty() ? "" : " ") + esc(where)) + "</small>", "dim");
        l->set_selectable(true);
        l->set_hexpand(true);
        m_needs.append(*l);
    }
}

bool FlowPage::ready_to_run() {
    const auto miss = missing_tools();
    if (miss.empty()) return true;
    std::string names;
    for (const auto& [tool, pkg] : miss) names += (names.empty() ? "" : ", ") + std::string("<tt>") + esc(tool) + "</tt>";
    m_run_status.set_markup("<span foreground=\"" + std::string(kRed) + "\">Not yet: this flow uses " + names +
                            ", which " + (miss.size() == 1 ? "is" : "are") + " not installed here.</span> Install from <b>Needs</b> above, then run it.");
    m_run_status.set_visible(true);
    return false;
}

void FlowPage::show_cpp(bool cpp) {
    m_bash.set_visible(!cpp && !m_bash.get_buffer()->get_text(true).empty());
    m_cpp.set_visible(cpp);
    m_cpp_note.set_visible(cpp);
    if (!cpp || !m_lib) return;
    std::string err;
    const auto t = model::flow_to_cpp(m_store.flow, *m_lib, err);
    const std::string text = t ? t->main_cpp : std::string();
    if (m_cpp.get_buffer()->get_text(true).raw() != text) m_cpp.get_buffer()->set_text(text);
    m_cpp.set_visible(t.has_value());
    if (!t) {
        m_cpp_note.set_markup("The C++ comes once the flow makes a script: " + esc(err));
        return;
    }
    std::string note = "<b>" + esc(t->name) + "</b>, a C++23 program. ";
    note += t->by_program.empty() ? std::string(t->libraries.empty() ? "Every box is plain C++ (the standard library: &lt;regex&gt;, &lt;filesystem&gt;)."
                                                                       : "Every box is C++.")
                                  : std::to_string(t->in_cpp.size()) + " boxes are plain C++; " +
                                        std::to_string(t->by_program.size()) + " run the real program with bash (" +
                                        esc([&] { std::string s; for (const auto& b : t->by_program) s += (s.empty() ? "" : ", ") + b; return s; }()) + ").";
    if (!t->libraries.empty()) {
        const auto lmiss = missing_libraries(t->libraries);
        std::string have, lack;
        for (const auto& l : t->libraries) {
            const bool gone = std::any_of(lmiss.begin(), lmiss.end(), [&](const auto& m) { return m.first == l; });
            (gone ? lack : have) += ((gone ? lack : have).empty() ? "" : " and ") + l;
        }
        note += " The media boxes link " + esc(have.empty() ? lack : have) +
                (lack.empty() ? std::string(" (installed here).")
                              : have.empty() ? std::string(" when it is installed for building, else they call the program.")
                                             : " (installed here); " + esc(lack) + " is not, so those boxes call the program.");
    }
    if (!t->options.empty()) {
        note += " Options:";
        for (const auto& o : t->options) note += " <tt>" + esc(o) + "</tt>";
    }
    m_cpp_note.set_markup("<small>" + note + "</small>");
}

void FlowPage::build_tool() {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win || !m_lib || m_runner->busy()) return;
    // The build needs g++ and cmake, like any box needs its program.
    std::vector<std::pair<std::string, std::string>> miss;
    for (const char* t : {"g++", "cmake"}) {
        const model::Entry* e = m_inv ? m_inv->find(t) : nullptr;
        if (e && e->state != model::State::Ready) miss.push_back({t, e->package.value_or("")});
    }
    if (!miss.empty()) {
        std::string names;
        for (const auto& [t, p] : miss) names += (names.empty() ? "" : " and ") + t;
        auto ask = Gtk::AlertDialog::create("Building a tool needs " + names);
        std::vector<std::string> tools;
        for (const auto& [t, p] : miss) tools.push_back(t);
        std::string where;
        const std::string cmd = install_line(tools, &where);
        ask->set_detail("Mage writes the flow as C++ and builds it with g++ (the compiler) and cmake (which runs it). "
                        "Install them, then build again." +
                        (cmd.empty() ? std::string() : "\n\nOr in a terminal on " + m_inv->distro.name() + ":\n    " + cmd) +
                        (where.empty() ? std::string() : "\n\n" + where));
        std::vector<Glib::ustring> buttons{"Cancel"};
        for (const auto& [t, p] : miss) if (!p.empty()) buttons.push_back("Install " + t);
        ask->set_buttons(buttons);
        ask->set_cancel_button(0);
        ask->set_default_button(static_cast<int>(buttons.size()) - 1);
        ask->set_modal(true);
        ask->choose(*win, [this, ask, miss](const Glib::RefPtr<Gio::AsyncResult>& r) {
            int a = 0;
            try { a = ask->choose_finish(r); } catch (const Glib::Error&) { return; }
            int k = 0;
            for (const auto& [t, p] : miss)
                if (!p.empty() && ++k == a && on_install) on_install(t, p);
        });
        return;
    }
    std::string err;
    const auto t = model::flow_to_cpp(m_store.flow, *m_lib, err);
    if (!t) {
        m_run_status.set_markup("<span foreground=\"" + std::string(kRed) + "\">" + esc(err) + "</span>");
        m_run_status.set_visible(true);
        return;
    }
    // s020: media and image boxes link libav / Magick++ when their -devel files are
    // here. Missing: say so, and offer to install them or to build with the programs.
    const auto lmiss = missing_libraries(t->libraries);
    if (!lmiss.empty()) {
        std::string names, programs, pkgs;
        std::vector<std::string> libs;
        for (const auto& [l, p] : lmiss) {
            names += (names.empty() ? "" : " and ") + l;
            programs += (programs.empty() ? "" : " and ") + std::string(l == "libav" ? "ffmpeg" : "magick");
            libs.push_back(l);
        }
        std::string where;
        const std::string cmd = install_line(libs, &where);
        auto ask = Gtk::AlertDialog::create("This tool can use " + names + ", which " + (lmiss.size() == 1 ? "is" : "are") +
                                            " not installed for building");
        ask->set_detail("With " + names + ", the media boxes are done inside the tool itself. Without, the tool calls the " +
                        programs + " program" + (lmiss.size() == 1 ? "" : "s") + " instead, so " +
                        (lmiss.size() == 1 ? "it has" : "they have") + " to be installed wherever the tool runs.\n\n"
                        "Building against a library needs its development files (the headers), which come in a "
                        "separate package." +
                        (cmd.empty() ? std::string() : "\n\nIn a terminal on " + m_inv->distro.name() + ":\n    " + cmd) +
                        (where.empty() ? std::string() : "\n\n" + where));
        std::vector<Glib::ustring> buttons{"Cancel", "Build with the programs"};
        for (const auto& [l, p] : lmiss) if (!p.empty()) buttons.push_back("Install " + l);
        ask->set_buttons(buttons);
        ask->set_cancel_button(0);
        ask->set_default_button(static_cast<int>(buttons.size()) - 1);
        ask->set_modal(true);
        ask->choose(*win, [this, ask, lmiss](const Glib::RefPtr<Gio::AsyncResult>& r) {
            int a = 0;
            try { a = ask->choose_finish(r); } catch (const Glib::Error&) { return; }
            if (a == 1) { pick_build_folder(); return; }
            int k = 1;
            for (const auto& [l, p] : lmiss)
                if (!p.empty() && ++k == a && on_install) on_install(l, p);
        });
        return;
    }
    pick_build_folder();
}

std::vector<std::pair<std::string, std::string>> FlowPage::missing_libraries(const std::vector<std::string>& libs) const {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& l : libs) {
        const model::Entry* e = m_inv ? m_inv->find(l) : nullptr;
        if (e && e->state != model::State::Ready) out.push_back({l, e->package.value_or("")});
    }
    return out;
}

void FlowPage::pick_build_folder() {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    auto pick = Gtk::FileDialog::create();
    pick->set_title("Where should the tool's folder go?");
    pick->select_folder(*win, [this, pick](const Glib::RefPtr<Gio::AsyncResult>& r) {
        Glib::RefPtr<Gio::File> f;
        try { f = pick->select_folder_finish(r); } catch (const Glib::Error&) { return; }
        if (f) build_in(f->get_path());
    });
}

void FlowPage::build_in(const std::string& parent) {
    std::string err;
    std::vector<std::string> tools{"g++", "cmake"};
    if (const auto first = model::flow_to_cpp(m_store.flow, *m_lib, err)) {
        tools.insert(tools.end(), first->programs.begin(), first->programs.end());
        tools.insert(tools.end(), first->libraries.begin(), first->libraries.end());
    }
    const auto t = model::flow_to_cpp(m_store.flow, *m_lib, err, install_line(tools));
    if (!t || m_runner->busy()) return;
    const auto red = [&](const std::string& why) {
        m_run_status.set_markup("<span foreground=\"" + std::string(kRed) + "\">" + esc(why) + "</span>");
        m_run_status.set_visible(true);
    };
    std::string runtime;
    try {
        const auto bytes = Gio::Resource::lookup_data_global("/io/github/scott8420/Mage/mage_tool.hpp");
        gsize size = 0;
        const auto* data = static_cast<const char*>(bytes->get_data(size));
        runtime.assign(data, size);
    } catch (const Glib::Error& e) {
        red(std::string("mage_tool.hpp is missing from Mage itself: ") + e.what());
        return;
    }
    const std::filesystem::path dir = std::filesystem::path(parent) / t->name;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) { red("Could not make " + dir.string() + ": " + ec.message()); return; }
    for (const auto& [name, text] : std::vector<std::pair<std::string, std::string>>{
             {"main.cpp", t->main_cpp}, {"mage_tool.hpp", runtime}, {"CMakeLists.txt", t->cmake}, {"README.md", t->readme}}) {
        std::ofstream out(dir / name, std::ios::trunc);
        out << text;
        if (!out) { red("Could not write " + (dir / name).string()); return; }
    }
    m_building = true;
    m_build_dir = dir.string();
    m_build_name = t->name;
    m_run_where = m_build_dir;
    m_err_buf.clear();
    m_each.clear();
    m_running_box.clear();
    m_run_out.get_buffer()->set_text("");
    m_run_scroll.set_visible(true);
    m_script_toggle.set_active(true);
    m_run_status.set_markup("Building <b>" + esc(t->name) + "</b> in <tt>" + esc(m_build_dir) +
                            "</tt>: <tt>cmake -S . -B build &amp;&amp; cmake --build build</tt>\u2026");
    m_run_status.set_visible(true);
    if (auto lg = log::get(log::Area::Run)) lg->info("flow: build {} in {}", t->name, m_build_dir);
    const bool ok = m_runner->start({"bash", "-c", "cmake -S . -B build && cmake --build build", "mage-build"}, m_build_dir,
        [this](const std::string& chunk, bool is_err) { run_text(chunk, is_err); },
        [this](const RunEnd& end) { run_end(end); });
    if (!ok) m_building = false;
    run_buttons();
}

}  // namespace mage
