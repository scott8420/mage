#include "ConceptsPage.hpp"

#include <glibmm/main.h>
#include <glibmm/markup.h>

namespace mage {

namespace {
Glib::ustring esc(const std::string& s) { return Glib::Markup::escape_text(s); }
}  // namespace

ConceptsPage::ConceptsPage(std::string_view name)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_list_scroll("shell.concepts.list_scroll"),
      m_list("shell.concepts.list"),
      m_right_scroll("shell.concepts.right_scroll"),
      m_right("shell.concepts.right", Gtk::Orientation::VERTICAL, 10),
      m_title("shell.concepts.title"),
      m_line("shell.concepts.line"),
      m_status("shell.concepts.status"),
      m_lesson("shell.concepts.lesson"),
      m_example_head("shell.concepts.example_head"),
      m_example("shell.concepts.example"),
      m_see("shell.concepts.see"),
      m_say("shell.concepts.say", Gtk::Orientation::HORIZONTAL, 6),
      m_know("shell.concepts.know", "I know this"),
      m_keep("shell.concepts.keep", "Keep explaining it"),
      m_decide("shell.concepts.decide", "Let Mage decide"),
      m_try("shell.concepts.try", "Open as script") {
    m_list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_list.add_css_class("navigation-sidebar");
    m_list.signal_row_selected().connect([this](Gtk::ListBoxRow* row) {
        if (m_painting || !row) return;
        const int i = row->get_index();
        const auto& all = model::concepts();
        if (i < 0 || static_cast<std::size_t>(i) >= all.size()) return;
        // Not from inside the selection signal: show() rebuilds the list.
        const std::string id = all[static_cast<std::size_t>(i)].id;
        Glib::signal_idle().connect_once([this, id] { show(id); });
    });
    m_list_scroll.set_child(m_list);
    m_list_scroll.set_size_request(250, -1);
    m_list_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    append(m_list_scroll);

    m_right.set_margin(18);
    m_title.set_xalign(0.0f);
    m_title.add_css_class("hero-title");
    m_title.add_css_class("title-2");
    m_right.append(m_title);
    m_line.set_xalign(0.0f);
    m_line.set_wrap(true);
    m_line.add_css_class("hero-sub");
    m_right.append(m_line);
    m_status.set_xalign(0.0f);
    m_status.set_wrap(true);
    m_status.add_css_class("dim");
    m_right.append(m_status);

    m_know.set_tooltip_text("Stop explaining this one: hovers and the explain pane fold it away");
    m_keep.set_tooltip_text("Always explain this one, however often you use it");
    m_decide.set_tooltip_text("Known once you've read this and three scripts that use it ran cleanly");
    for (auto* b : {&m_know, &m_keep, &m_decide}) {
        b->add_css_class("ghost");
        m_say.append(*b);
    }
    m_know.signal_clicked().connect([this] { if (on_say && !m_id.empty()) on_say(m_id, 1); });
    m_keep.signal_clicked().connect([this] { if (on_say && !m_id.empty()) on_say(m_id, -1); });
    m_decide.signal_clicked().connect([this] { if (on_say && !m_id.empty()) on_say(m_id, 0); });
    m_right.append(m_say);

    m_lesson.set_xalign(0.0f);
    m_lesson.set_wrap(true);
    m_lesson.set_selectable(true);
    m_lesson.set_focusable(false);
    m_lesson.set_max_width_chars(80);
    m_lesson.set_margin_top(6);
    m_right.append(m_lesson);

    m_example_head.set_xalign(0.0f);
    m_example_head.set_markup("<b>Try it</b>");
    m_right.append(m_example_head);
    m_example.set_xalign(0.0f);
    m_example.set_selectable(true);
    m_example.set_focusable(false);
    m_example.add_css_class("detail");
    m_example.add_css_class("monospace");
    m_example.set_margin_start(2);
    m_right.append(m_example);
    m_try.add_css_class("ghost");
    m_try.set_halign(Gtk::Align::START);
    m_try.set_tooltip_text("Put this example on the Script page, to run it in the sandbox");
    m_try.signal_clicked().connect([this] {
        if (const auto* c = model::find_concept(m_id); c && on_try)
            on_try("#!/usr/bin/env bash\n# " + c->title + ": " + c->line + "\n\n" + c->example + "\n");
    });
    m_right.append(m_try);

    m_see.set_xalign(0.0f);
    m_see.set_wrap(true);
    m_see.signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0) show(u.substr(8));
        return true;
    }, false);
    m_right.append(m_see);

    m_right_scroll.set_child(m_right);
    m_right_scroll.set_hexpand(true);
    m_right_scroll.set_vexpand(true);
    m_right_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    append(m_right_scroll);

    rebuild_list();
    paint(model::concepts().front().id);   // not show(): opening the page is not reading a lesson
}

void ConceptsPage::set_mastery(const model::Mastery* m) {
    m_mastery = m;
    refresh();
}

void ConceptsPage::rebuild_list() {
    m_painting = true;
    while (auto* row = m_list.get_row_at_index(0)) m_list.remove(*row);
    for (const auto& c : model::concepts()) {
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_xalign(0.0f);
        l->set_margin(4);
        const bool known = m_mastery && m_mastery->known(c.id);
        std::string where = m_mastery ? model::progress_words(*m_mastery, c.id) : "new";
        if (where.rfind("lesson read", 0) == 0) where = "read";
        else if (where.rfind("lesson not read", 0) == 0) where = "used, not read";
        else if (where.rfind("known", 0) == 0) where = "known";
        else if (where.rfind("always", 0) == 0) where = "always explained";
        l->set_markup((known ? "<span foreground=\"#2ec27e\">✓</span> " : "<span alpha=\"40%\">○</span> ") +
                      std::string("<b>") + esc(c.title) + "</b>\n<small><span alpha=\"60%\">" + esc(where) +
                      "</span></small>");
        m_list.append(*l);
    }
    const auto& all = model::concepts();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].id == m_id)
            if (auto* row = m_list.get_row_at_index(static_cast<int>(i))) m_list.select_row(*row);
    m_painting = false;
}

void ConceptsPage::refresh() {
    rebuild_list();
    if (!m_id.empty()) paint(m_id);
}

void ConceptsPage::show(const std::string& id) {
    if (!model::find_concept(id)) return;
    if (on_seen) on_seen(id);   // the Shell saves, then calls refresh()
    paint(id);
    rebuild_list();
}

void ConceptsPage::paint(const std::string& id) {
    const auto* c = model::find_concept(id);
    if (!c) return;
    m_id = id;
    m_title.set_text(c->title);
    m_line.set_text(c->line);
    const std::string words = m_mastery ? model::progress_words(*m_mastery, id) : "new";
    m_status.set_text("Where you are: " + words + ".");
    const int said = m_mastery && m_mastery->concepts.count(id) ? m_mastery->concepts.at(id).said : 0;
    m_know.set_sensitive(said != 1);
    m_keep.set_sensitive(said != -1);
    m_decide.set_visible(said != 0);

    std::string lesson;
    std::size_t at = 0;
    while (at <= c->lesson.size()) {
        const auto e = c->lesson.find("\n\n", at);
        lesson += esc(c->lesson.substr(at, e == std::string::npos ? std::string::npos : e - at));
        if (e == std::string::npos) break;
        lesson += "\n\n";
        at = e + 2;
    }
    m_lesson.set_markup(lesson);
    m_example.set_text(c->example);
    m_example_head.set_visible(!c->example.empty());
    m_example.set_visible(!c->example.empty());
    m_try.set_visible(!c->example.empty());

    std::string see;
    for (const auto& s : c->see)
        if (const auto* o = model::find_concept(s))
            see += std::string(see.empty() ? "" : "  ·  ") + "<a href=\"concept:" + s + "\">" + esc(o->title) + "</a>";
    m_see.set_markup(see.empty() ? "" : "<span alpha=\"70%\">See also:</span>  " + see);
    m_see.set_visible(!see.empty());
    m_right_scroll.get_vadjustment()->set_value(0);
}

}  // namespace mage
