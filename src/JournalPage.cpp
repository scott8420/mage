#include "JournalPage.hpp"
#include "ScriptView.hpp"
#include "model/Run.hpp"

#include <gtkmm/alertdialog.h>
#include <gtkmm/window.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>

#include <ctime>

namespace mage {

namespace {

Glib::ustring esc(const std::string& s) { return Glib::Markup::escape_text(s); }

std::string day_words(std::int64_t unix_s, bool with_time) {
    if (unix_s <= 0) return "";
    const auto t = static_cast<time_t>(unix_s);
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[64];
    std::strftime(b, sizeof b, with_time ? "%b %e, %H:%M" : "%b %e", &tm);
    std::string s = b;
    // "%e" pads with a space: "Dec  3" -> "Dec 3"
    for (std::size_t at; (at = s.find("  ")) != std::string::npos;) s.erase(at, 1);
    return s;
}

std::string last_words(const model::LogEntry& e) {
    if (e.runs == 0) return "not run yet";
    return model::exit_words(e.last_exit, e.last_signaled, e.last_signal);
}

const char* dot_colour(const model::LogEntry& e) {
    if (e.runs == 0) return "#8b949e";
    return !e.last_signaled && e.last_exit == 0 ? "#2ec27e" : "#ff7b72";
}

}  // namespace

JournalPage::JournalPage(std::string_view name)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_list("shell.journal.list"),
      m_count("shell.journal.count"),
      m_right("shell.journal.right", Gtk::Orientation::VERTICAL, 8),
      m_empty("shell.journal.empty"),
      m_title("shell.journal.title"),
      m_meta("shell.journal.meta"),
      m_open("shell.journal.open", "Open as script"),
      m_open_flow("shell.journal.open_flow", "Open as flow"),
      m_ask("shell.journal.ask", "Ask Claude about it"),
      m_forget("shell.journal.forget", "Forget"),
      m_script_scroll("shell.journal.script_scroll"),
      m_note_scroll("shell.journal.note_scroll"),
      m_script("shell.journal.script"),
      m_note("shell.journal.note") {
    // ── the list ──
    auto left = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    left->set_margin(12);
    left->set_size_request(280, -1);
    auto head = Gtk::make_managed<Gtk::Label>();
    head->set_markup("<b>Journal</b>");
    head->set_xalign(0.0f);
    left->append(*head);
    m_search = Gtk::make_managed<Gtk::SearchEntry>();
    m_search->set_placeholder_text("Find in titles, notes and scripts");
    m_search->signal_search_changed().connect([this] { rebuild_list(); });
    left->append(*m_search);
    m_list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_list.add_css_class("navigation-sidebar");
    m_list.signal_row_selected().connect([this](Gtk::ListBoxRow* r) {
        if (m_painting || !r) return;
        const int i = r->get_index();
        if (i < 0 || static_cast<std::size_t>(i) >= m_ids.size()) return;
        const std::string id = m_ids[static_cast<std::size_t>(i)];
        Glib::signal_idle().connect_once([this, id] { show(id); });
    });
    auto list_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    list_scroll->set_child(m_list);
    list_scroll->set_vexpand(true);
    list_scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    left->append(*list_scroll);
    m_count.set_xalign(0.0f);
    m_count.set_wrap(true);
    m_count.add_css_class("dim");
    left->append(m_count);
    append(*left);

    // ── the entry ──
    m_right.set_margin(12);
    m_right.set_hexpand(true);
    m_empty.set_wrap(true);
    m_empty.set_xalign(0.0f);
    m_empty.add_css_class("dim");
    m_empty.set_text("Nothing here yet. Every script you run from the Script page or the Flow page lands here, "
                     "with how each run went, so you can come back to it. Write notes beside it: what it is for, "
                     "what you learned, what to try next. On the Script page, Ask Claude explains a script, and its "
                     "answer can be kept here too.");
    m_right.append(m_empty);
    m_title.set_xalign(0.0f);
    m_title.set_wrap(true);
    m_title.add_css_class("title-2");
    auto top = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    m_title.set_hexpand(true);
    top->append(m_title);
    m_open.add_css_class("suggested-action");
    m_open.add_css_class("act");
    m_open.set_tooltip_text("Put this script on the Script page, as a new unsaved script");
    m_open_flow.add_css_class("act");
    m_open_flow.set_tooltip_text("Open the flow it was run from on the Flow page");
    m_ask.add_css_class("ghost");
    m_ask.set_tooltip_text("Open it on the Script page and ask Claude why each tool is there and what else would do");
    m_forget.add_css_class("ghost");
    m_forget.set_tooltip_text("Take it out of the journal (asks first)");
    m_open.signal_clicked().connect([this] { flush_note(); if (on_open_script && !m_id.empty()) on_open_script(m_id); });
    m_open_flow.signal_clicked().connect([this] { flush_note(); if (on_open_flow && !m_id.empty()) on_open_flow(m_id); });
    m_ask.signal_clicked().connect([this] { flush_note(); if (on_ask && !m_id.empty()) on_ask(m_id); });
    m_forget.signal_clicked().connect([this] {
        flush_note();
        auto* win = dynamic_cast<Gtk::Window*>(get_root());
        const auto* e = m_book ? m_book->find(m_id) : nullptr;
        if (!win || !e) return;
        auto ask = Gtk::AlertDialog::create("Forget \u201c" + e->title + "\u201d?");
        ask->set_detail(e->note.empty() ? "It leaves the journal. The script's own file, if it has one, is not touched."
                                        : "It leaves the journal with your notes on it. The script's own file, if it has one, is not touched.");
        ask->set_buttons({"Cancel", "Forget"});
        ask->set_cancel_button(0);
        ask->set_default_button(0);
        ask->set_modal(true);
        const std::string id = m_id;
        ask->choose(*win, [this, ask, id](const Glib::RefPtr<Gio::AsyncResult>& r) {
            int a = 0;
            try { a = ask->choose_finish(r); } catch (const Glib::Error&) { return; }
            if (a == 1 && on_forget) on_forget(id);
        });
    });
    top->append(m_open);
    top->append(m_open_flow);
    top->append(m_ask);
    top->append(m_forget);
    m_right.append(*top);
    m_meta.set_xalign(0.0f);
    m_meta.set_wrap(true);
    m_meta.add_css_class("dim");
    m_right.append(m_meta);

    m_script.set_editable(false);
    m_script.set_cursor_visible(false);
    m_script.set_monospace(true);
    m_script.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_script.set_left_margin(10);
    m_script.set_top_margin(8);
    m_script.set_bottom_margin(8);
    m_script.add_css_class("detail");
    m_script_scroll.set_child(m_script);
    m_script_scroll.set_max_content_height(320);
    m_script_scroll.set_propagate_natural_height(true);
    m_right.append(m_script_scroll);

    auto notes = Gtk::make_managed<Gtk::Label>();
    notes->set_markup("<b>Your notes</b> <span alpha=\"60%\">(kept as you type)</span>");
    notes->set_xalign(0.0f);
    notes->set_margin_top(4);
    m_right.append(*notes);
    m_note.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_note.set_left_margin(10);
    m_note.set_right_margin(10);
    m_note.set_top_margin(8);
    m_note.set_bottom_margin(8);
    m_note.add_css_class("detail");
    m_note.get_buffer()->signal_changed().connect([this] {
        if (m_painting || m_id.empty()) return;
        m_note_pending = true;
        m_note_timer.disconnect();
        m_note_timer = Glib::signal_timeout().connect([this] { flush_note(); return false; }, 700);
    });
    m_note_scroll.set_child(m_note);
    m_note_scroll.set_vexpand(true);
    m_note_scroll.set_min_content_height(120);
    m_right.append(m_note_scroll);
    append(m_right);
    paint_entry();
}

JournalPage::~JournalPage() {
    m_note_timer.disconnect();
}

void JournalPage::set_colour(const model::Inventory* inv, bool dark) {
    m_colour = std::make_unique<ScriptView>("shell.journal.legend", m_script, inv, dark);
}

void JournalPage::set_logbook(const model::Logbook* b) {
    m_book = b;
    refresh();
}

void JournalPage::flush_note() {
    m_note_timer.disconnect();
    if (!m_note_pending) return;
    m_note_pending = false;
    if (on_note && !m_id.empty()) on_note(m_id, m_note.get_buffer()->get_text(true));
}

void JournalPage::refresh() {
    if (m_book && !m_id.empty() && !m_book->find(m_id)) m_id.clear();
    if (m_id.empty() && m_book && !m_book->entries.empty()) m_id = m_book->entries.front().id;
    rebuild_list();
    paint_entry();
}

void JournalPage::show(const std::string& id) {
    if (id != m_id) flush_note();
    m_id = id;
    rebuild_list();
    paint_entry();
}

void JournalPage::rebuild_list() {
    m_painting = true;
    while (auto* row = m_list.get_row_at_index(0)) m_list.remove(*row);
    m_ids.clear();
    const auto found = m_book ? model::log_search(*m_book, m_search->get_text()) : std::vector<const model::LogEntry*>{};
    for (const auto* e : found) {
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_xalign(0.0f);
        l->set_ellipsize(Pango::EllipsizeMode::END);
        std::string sub = e->runs == 0 ? std::string("not run yet")
                                       : std::to_string(e->runs) + (e->runs == 1 ? " run" : " runs");
        sub += " \u00b7 " + day_words(e->last, false);
        if (e->from == "flow") sub += " \u00b7 flow";
        if (!e->note.empty()) sub += " \u00b7 notes";
        l->set_markup(std::string("<span foreground=\"") + dot_colour(*e) + "\">\u25cf</span>  <b>" + esc(e->title) +
                      "</b>\n<small><span alpha=\"65%\">" + esc(sub) + "</span></small>");
        l->set_margin(4);
        m_list.append(*l);
        m_ids.push_back(e->id);
        if (e->id == m_id) m_list.select_row(*m_list.get_row_at_index(static_cast<int>(m_ids.size() - 1)));
    }
    const std::size_t all = m_book ? m_book->entries.size() : 0;
    const std::string q = m_search->get_text();
    m_count.set_text(all == 0 ? std::string()
                     : q.empty() ? std::to_string(all) + (all == 1 ? " script" : " scripts")
                                 : std::to_string(found.size()) + " of " + std::to_string(all));
    m_painting = false;
}

void JournalPage::paint_entry() {
    const auto* e = m_book && !m_id.empty() ? m_book->find(m_id) : nullptr;
    m_painting = true;
    m_empty.set_visible(!e);
    for (Gtk::Widget* w : std::initializer_list<Gtk::Widget*>{&m_title, &m_meta, &m_open, &m_ask, &m_forget, &m_script_scroll,
                                                               &m_note_scroll})
        w->set_visible(e != nullptr);
    if (auto* top = m_title.get_parent()) top->set_visible(e != nullptr);
    if (auto* notes = m_note_scroll.get_prev_sibling()) notes->set_visible(e != nullptr);
    m_open_flow.set_visible(e && e->from == "flow" && !e->flow.empty());
    if (!e) { m_painting = false; return; }
    m_title.set_text(e->title);
    std::string meta;
    if (e->runs == 0) meta = "Not run yet";
    else meta = "Ran " + (e->runs == 1 ? std::string("once") : std::to_string(e->runs) + " times") + ", " +
                (e->clean == e->runs ? std::string(e->runs == 1 ? "cleanly" : "all cleanly")
                                     : std::to_string(e->clean) + " cleanly");
    meta += " \u00b7 first " + day_words(e->first, false) + " \u00b7 last " + day_words(e->last, true);
    if (e->runs > 0) meta += " \u00b7 last run: " + last_words(*e) + (e->last_sandbox ? " (sandbox)" : " (a folder)");
    if (e->from == "flow") meta += " \u00b7 from the Flow page";
    m_meta.set_text(meta);
    if (m_script.get_buffer()->get_text(true).raw() != e->script) {
        m_script.get_buffer()->set_text(e->script);
        if (m_colour) m_colour->recolor();
    }
    if (!m_note_pending && m_note.get_buffer()->get_text(true).raw() != e->note) m_note.get_buffer()->set_text(e->note);
    m_painting = false;
}

}  // namespace mage
