#include "FlowPage.hpp"
#include "PipeView.hpp"
#include "ScriptView.hpp"
#include "Log.hpp"

#include <gtkmm/alertdialog.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/entry.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/filefilter.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/separator.h>
#include <gtkmm/window.h>
#include <giomm/file.h>
#include <giomm/liststore.h>
#include <glibmm/markup.h>

#include <filesystem>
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
      m_palette("shell.flow.palette"),
      m_title("shell.flow.title"),
      m_file("shell.flow.file"),
      m_new("shell.flow.new", "New"),
      m_open("shell.flow.open", "Open…"),
      m_save("shell.flow.save", "Save"),
      m_save_as("shell.flow.save_as", "Save as…"),
      m_scroll("shell.flow.scroll"),
      m_main("shell.flow.main", Gtk::Orientation::VERTICAL, 10),
      m_cards_box("shell.flow.cards", Gtk::Orientation::VERTICAL, 0),
      m_empty("shell.flow.empty"),
      m_problems("shell.flow.problems"),
      m_teach_bar("shell.flow.teach"),
      m_bash("shell.flow.bash"),
      m_preview_note("shell.flow.preview_note"),
      m_preview("shell.flow.preview", "Preview"),
      m_open_script("shell.flow.open_script", "Open as script") {
    set_hexpand(true);
    set_vexpand(true);

    // ── the palette ──
    auto left = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    left->set_margin(12);
    left->set_size_request(250, -1);
    left->append(*text_label("<b>Boxes</b>"));
    left->append(*text_label("<small>Pick one to add it under the chosen box (or at the end). "
                             "Each box is one tool; the wires are pipes.</small>", "dim"));
    m_palette.set_selection_mode(Gtk::SelectionMode::NONE);
    m_palette.add_css_class("navigation-sidebar");
    m_palette.signal_row_activated().connect([this](Gtk::ListBoxRow* row) {
        for (const auto& r : m_palette_rows)
            if (r.row == row && !r.def.empty()) { add_box(r.def); return; }
    });
    auto pal_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    pal_scroll->set_child(m_palette);
    pal_scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    pal_scroll->set_vexpand(true);
    left->append(*pal_scroll);
    append(*left);
    append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    // ── the flow ──
    m_main.set_margin(16);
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
    m_main.append(m_file);

    m_empty.set_xalign(0.0f);
    m_empty.set_wrap(true);
    m_empty.add_css_class("detail");
    m_empty.set_markup("<b>Start with a source.</b> Pick <b>Read a file</b> or <b>List files in a folder</b> on the "
                       "left, then add boxes under it: each one takes the lines the box above gives it, does one "
                       "thing, and passes the result down. Mage writes the bash as you go.");
    m_main.append(m_empty);
    m_main.append(m_cards_box);

    m_problems.set_xalign(0.0f);
    m_problems.set_wrap(true);
    m_problems.set_visible(false);
    m_main.append(m_problems);

    m_teach_bar.on_mode = [this](bool teach) {
        if (on_teach) on_teach("flow", teach);
        m_revealed = false;
        sync_teaching();
    };
    m_teach_bar.on_explain = [this] { m_revealed = true; sync_teaching(); };
    m_teach_bar.on_concept = [this](const std::string& id) { if (on_concept) on_concept(id); };
    m_main.append(m_teach_bar);

    m_main.append(*text_label("<b>The script Mage writes</b>"));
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
    m_main.append(m_bash);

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
    actions->append(m_preview);
    actions->append(m_open_script);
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
    m_main.append(m_preview_note);

    // Data flow runs the stages; its own boxes stay hidden, its output lands on ours.
    m_pipe = std::make_unique<PipeView>("shell.flow.pipe");
    m_pipe->set_visible(false);
    m_pipe->on_painted = [this](std::size_t stage, const std::string& markup) {
        const auto order = model::chain_order(m_store.flow);
        std::size_t k = 0;
        for (const auto& id : order) {
            const auto* d = m_lib ? m_lib->find(m_store.flow.find(id)->def) : nullptr;
            if (d && d->join == model::Join::Redirect) continue;   // not in the preview
            if (k++ == stage) { m_preview_out[id] = markup; break; }
        }
        repaint_cards_state();
    };
    m_main.append(*m_pipe);

    m_scroll.set_child(m_main);
    m_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    m_scroll.set_hexpand(true);
    append(m_scroll);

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
    rebuild_palette();
}

// ── the one door ────────────────────────────────────────────────────────────

void FlowPage::edit(const std::string& label, const model::Flow& next, const std::string& merge_key,
                    bool rebuild, std::optional<std::string> select_after) {
    if (next == m_store.flow) return;
    m_journal.run(label, {"flow"}, [&] {
        m_store.put("flow", next);
        if (select_after) m_selected = *select_after;
    }, merge_key);
    m_pipe->stop();
    m_preview_out.clear();
    m_preview_note.set_visible(false);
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
    const auto order = model::chain_order(m_store.flow);
    std::size_t at = m_store.flow.nodes.size();
    for (std::size_t i = 0; i < order.size(); ++i)
        if (order[i] == m_selected) at = i + 1;
    std::string id;
    const auto next = model::stack_insert(m_store.flow, *m_lib, at, def, &id);
    edit("Add " + quoted(d->title), next, {}, true, id);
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
    if (rebuild) rebuild_cards();
    repaint_cards_state();
    repaint_script();
    m_file.set_text(display_name() + (dirty() ? "  \u2022  not saved" : ""));
    sync_teaching();
}

void FlowPage::rebuild_palette() {
    while (auto* c = m_palette.get_first_child()) m_palette.remove(*c);
    m_palette_rows.clear();
    if (!m_lib) return;
    const std::pair<model::NodeKind, const char*> groups[] = {
        {model::NodeKind::Source, "Start with"}, {model::NodeKind::Filter, "Then"}, {model::NodeKind::Sink, "End with"}};
    for (const auto& [kind, heading] : groups) {
        auto hrow = Gtk::make_managed<Gtk::ListBoxRow>();
        hrow->set_activatable(false);
        hrow->set_selectable(false);
        auto h = text_label(std::string("<small><b>") + heading + "</b></small>", "dim");
        h->set_margin_top(6);
        hrow->set_child(*h);
        m_palette.append(*hrow);
        m_palette_rows.push_back({"", hrow});
        for (const auto& d : m_lib->defs) {
            if (d.kind != kind) continue;
            const model::Entry* e = (m_inv && !d.tool.empty()) ? m_inv->find(d.tool) : nullptr;
            const bool missing = e && e->state != model::State::Ready;
            auto row = Gtk::make_managed<Gtk::ListBoxRow>();
            auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
            auto words = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 0);
            words->set_hexpand(true);
            words->append(*text_label(esc(d.title)));
            words->append(*text_label("<small><tt>" + esc(d.tool.empty() ? d.tmpl.substr(0, d.tmpl.find(' ')) : d.tool) +
                                      "</tt></small>", "dim"));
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
            m_palette.append(*row);
            m_palette_rows.push_back({d.id, row});
        }
    }
}

void FlowPage::rebuild_cards() {
    m_painting = true;
    while (auto* c = m_cards_box.get_first_child()) m_cards_box.remove(*c);
    m_cards.clear();
    const model::Flow& f = m_store.flow;
    auto order = model::chain_order(f);
    if (order.empty())   // not one chain (a hand-edited file): show them as listed
        for (const auto& n : f.nodes) order.push_back(n.id);
    m_empty.set_visible(order.empty());

    std::size_t number = 0;
    for (const auto& id : order) {
        const model::Node& n = *f.find(id);
        const model::NodeDef* d = m_lib ? m_lib->find(n.def) : nullptr;
        ++number;
        if (number > 1) {
            const bool redirect = d && d->join == model::Join::Redirect;
            auto arrow = Gtk::make_managed<Gtk::Label>();
            arrow->set_markup(std::string("<span size=\"large\" alpha=\"70%\">\u2193</span>  <tt><span alpha=\"55%\">") +
                              (redirect ? "&gt;" : "|") + "</span></tt>");
            arrow->set_tooltip_text(redirect ? "Into a file: the lines go to a file instead of the screen"
                                             : "A pipe: the box above's output is this box's input");
            arrow->set_margin_top(2);
            arrow->set_margin_bottom(2);
            m_cards_box.append(*arrow);
        }

        Card card;
        card.id = id;
        auto frame = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
        frame->add_css_class("detail");
        frame->add_css_class("flow-box");
        card.frame = frame;
        auto click = Gtk::GestureClick::create();
        click->signal_pressed().connect([this, id](int, double, double) { select(id); });
        frame->add_controller(click);

        // Head: number, title, tool, and the stack verbs.
        auto head = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto num = Gtk::make_managed<Gtk::Label>();
        num->set_markup("<span alpha=\"60%\"><b>" + std::to_string(number) + "</b></span>");
        head->append(*num);
        auto title = text_label("<b>" + esc(d ? d->title : n.def) + "</b>" +
                                (d && !d->tool.empty() ? "   <small><tt><span alpha=\"60%\">" + esc(d->tool) +
                                                         "</span></tt></small>" : std::string()));
        title->set_hexpand(true);
        head->append(*title);
        const auto verb = [&](const char* icon, const char* tip, std::function<void()> fn) {
            auto b = Gtk::make_managed<Gtk::Button>();
            b->set_icon_name(icon);
            b->add_css_class("flat");
            b->set_tooltip_text(tip);
            b->signal_clicked().connect(std::move(fn));
            head->append(*b);
            return b;
        };
        const std::string name = d ? d->title : n.def;
        auto up = verb("go-up-symbolic", "Move up", [this, id, name, number] {
            if (number < 2 || !m_lib) return;
            edit("Move " + quoted(name) + " up", model::stack_move(m_store.flow, *m_lib, id, number - 2), {}, true, id);
        });
        up->set_sensitive(number > 1);
        auto down = verb("go-down-symbolic", "Move down", [this, id, name, number] {
            if (!m_lib) return;
            edit("Move " + quoted(name) + " down", model::stack_move(m_store.flow, *m_lib, id, number), {}, true, id);
        });
        down->set_sensitive(number < order.size());
        verb("window-close-symbolic", "Remove this box", [this, id, name, number, order] {
            if (!m_lib) return;
            // The box above takes the selection (or the one below, for the first).
            const std::string next_sel = number >= 2 ? order[number - 2] : (order.size() > 1 ? order[1] : std::string());
            edit("Remove " + quoted(name), model::stack_remove(m_store.flow, *m_lib, id), {}, true, next_sel);
        });
        frame->append(*head);

        if (d && !d->what.empty()) frame->append(*text_label("<small>" + esc(d->what) + "</small>", "dim"));

        // Fields.
        if (d && !d->params.empty()) {
            auto grid = Gtk::make_managed<Gtk::Grid>();
            grid->set_row_spacing(6);
            grid->set_column_spacing(10);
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
                    grid->attach(*cb, 1, row++, 2, 1);
                    continue;
                }
                auto lab = Gtk::make_managed<Gtk::Label>(p.label + (p.optional ? "" : " *"));
                lab->set_xalign(1.0f);
                lab->add_css_class("dim");
                grid->attach(*lab, 0, row, 1, 1);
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
                    grid->attach(*entry, 1, row, 1, 1);
                    auto pick = Gtk::make_managed<Gtk::Button>("…");
                    pick->set_tooltip_text(p.kind == model::ParamKind::Folder ? "Choose a folder" : "Choose a file");
                    pick->signal_clicked().connect([this, p, entry] { pick_path(p, entry); });
                    grid->attach(*pick, 2, row, 1, 1);
                } else {
                    grid->attach(*entry, 1, row, 2, 1);
                }
                ++row;
            }
            frame->append(*grid);
        }

        // Teach: the bash this box stands for, and the idea behind it.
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
        if (d && !d->concept_id.empty())
            if (const auto* c = model::find_concept(d->concept_id))
                card.idea->set_markup("<small>Idea: <a href=\"concept:" + esc(c->id) + "\">" + esc(c->title) +
                                      "</a> \u2014 " + esc(c->line) + "</small>");

        // The preview, after Preview.
        card.out = text_label("");
        card.out->set_selectable(true);
        card.out->set_focusable(false);
        card.out->add_css_class("pipe-stage");
        frame->append(*card.out);

        m_cards_box.append(*frame);
        m_cards.push_back(std::move(card));
    }
    m_painting = false;
}

void FlowPage::repaint_cards_state() {
    const bool teach = explaining();
    for (auto& c : m_cards) {
        const model::Node* n = m_store.flow.find(c.id);
        const model::NodeDef* d = (n && m_lib) ? m_lib->find(n->def) : nullptr;
        if (c.id == m_selected) c.frame->add_css_class("selected-box");
        else c.frame->remove_css_class("selected-box");
        if (n && d) {
            c.line->set_markup("<small><tt><span alpha=\"75%\">" + esc(model::box_line(*n, *d)) + "</span></tt></small>");
            c.frame->set_tooltip_text(model::box_line(*n, *d));
        }
        c.line->set_visible(teach && d);
        c.idea->set_visible(teach && !c.idea->get_label().empty());
        const auto it = m_preview_out.find(c.id);
        if (it != m_preview_out.end()) {
            c.out->set_markup(it->second);
            c.out->set_visible(true);
        } else {
            c.out->set_visible(false);
        }
    }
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
        } else if (const auto order = model::chain_order(m_store.flow); !order.empty()) {
            // Not every field is filled: show the shape, the empty ones in CAPITALS.
            std::string title = m_store.flow.title.empty() ? "Untitled flow" : m_store.flow.title;
            for (auto& c : title) if (c == '\n' || c == '\r') c = ' ';
            shown = "#!/usr/bin/env bash\n# " + title + "\n";
            bool first = true;
            for (const auto& id : order) {
                const auto* n = m_store.flow.find(id);
                const auto* d = m_lib->find(n->def);
                if (!d) continue;
                if (!first) shown += d->join == model::Join::Redirect ? " " : " | ";
                shown += model::box_line(*n, *d);
                first = false;
            }
            shown += "\n";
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
    m_preview.set_sensitive(!m_script.empty() && !m_sandbox.empty());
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
    // A preview never writes files: the Save boxes come off first.
    model::Flow f = m_store.flow;
    std::vector<std::string> sinks;
    for (const auto& n : f.nodes)
        if (const auto* d = m_lib->find(n.def); d && d->join == model::Join::Redirect) sinks.push_back(n.id);
    for (const auto& id : sinks) f = model::stack_remove(f, *m_lib, id);
    std::string err;
    const auto script = model::flow_script(f, *m_lib, err);
    m_preview_out.clear();
    for (const auto& id : sinks)
        m_preview_out[id] = "<span alpha=\"60%\"><i>A preview does not write files; this box saves when you run "
                            "the script.</i></span>";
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
    m_store.flow = std::move(*f);
    m_saved = m_store.flow;
    m_path = path;
    m_selected.clear();
    m_journal.clear();
    m_pipe->stop();
    m_preview_out.clear();
    m_preview_note.set_visible(false);
    repaint(true);
    if (auto lg = log::get(log::Area::Io)) lg->info("flow opened: {} ({} boxes)", path, m_store.flow.nodes.size());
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
