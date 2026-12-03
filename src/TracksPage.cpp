#include "TracksPage.hpp"

#include <gtkmm/progressbar.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>

namespace mage {

namespace {

Glib::ustring esc(const std::string& s) { return Glib::Markup::escape_text(s); }

const char* kind_word(model::StepKind k) {
    switch (k) {
        case model::StepKind::Concept: return "Lesson";
        case model::StepKind::Script:  return "Script";
        case model::StepKind::Recipe:  return "Recipe";
        case model::StepKind::Trigger: return "Trigger";
    }
    return "";
}

const char* try_word(model::StepKind k) {
    switch (k) {
        case model::StepKind::Concept: return "Open the lesson";
        case model::StepKind::Script:  return "Try it";
        case model::StepKind::Recipe:  return "Open the recipe";
        case model::StepKind::Trigger: return "Make the trigger";
    }
    return "Try it";
}

const char* done_when(model::StepKind k) {
    switch (k) {
        case model::StepKind::Concept: return "Done when you have read it.";
        case model::StepKind::Script:  return "Done when it runs cleanly: Try it puts it on the Script page; press Run in sandbox.";
        case model::StepKind::Recipe:  return "Done when a script from it runs cleanly: fill it in, Open as script, Run in sandbox.";
        case model::StepKind::Trigger: return "Done when the trigger is installed.";
    }
    return "";
}

}  // namespace

TracksPage::TracksPage(std::string_view name)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_list("shell.tracks.list"),
      m_right_scroll("shell.tracks.right_scroll"),
      m_right("shell.tracks.right", Gtk::Orientation::VERTICAL, 8),
      m_title("shell.tracks.title"),
      m_line("shell.tracks.line"),
      m_count("shell.tracks.count"),
      m_steps("shell.tracks.steps", Gtk::Orientation::VERTICAL, 10) {
    auto left = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    left->set_margin(12);
    left->set_size_request(250, -1);
    auto head = Gtk::make_managed<Gtk::Label>();
    head->set_markup("<b>Tracks</b>");
    head->set_xalign(0.0f);
    left->append(*head);
    m_list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_list.add_css_class("navigation-sidebar");
    m_list.signal_row_selected().connect([this](Gtk::ListBoxRow* r) {
        if (m_painting || !r) return;
        const int i = r->get_index();
        const auto& all = model::tracks();
        if (i < 0 || static_cast<std::size_t>(i) >= all.size()) return;
        const std::string id = all[static_cast<std::size_t>(i)].id;
        Glib::signal_idle().connect_once([this, id] { show(id); });
    });
    left->append(m_list);
    auto about = Gtk::make_managed<Gtk::Label>();
    about->set_wrap(true);
    about->set_xalign(0.0f);
    about->add_css_class("dim");
    about->set_text("Short courses through what Mage already has: lessons, scripts to run in the sandbox, "
                    "recipes, and a trigger. Some steps ask you for the flag before they show the script.");
    left->append(*about);
    append(*left);

    m_right.set_margin(18);
    m_title.set_xalign(0.0f);
    m_title.add_css_class("hero-title");
    m_title.add_css_class("title-2");
    m_right.append(m_title);
    m_line.set_xalign(0.0f);
    m_line.set_wrap(true);
    m_line.add_css_class("hero-sub");
    m_right.append(m_line);
    auto prog = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
    m_bar = Gtk::make_managed<Gtk::ProgressBar>();
    m_bar->set_hexpand(true);
    m_bar->set_valign(Gtk::Align::CENTER);
    prog->append(*m_bar);
    m_count.add_css_class("dim");
    prog->append(m_count);
    m_right.append(*prog);
    m_steps.set_margin_top(8);
    m_right.append(m_steps);
    m_right_scroll.set_child(m_right);
    m_right_scroll.set_hexpand(true);
    m_right_scroll.set_vexpand(true);
    m_right_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    append(m_right_scroll);

    m_track = model::tracks().front().id;
    rebuild_list();
    show(m_track);   // (the constructor: no card is emitting yet)
}

void TracksPage::set_mastery(const model::Mastery* m) {
    m_mastery = m;
    refresh();
}

void TracksPage::refresh() {
    // Often called from a button inside a step card: rebuild after it returns.
    Glib::signal_idle().connect_once([this] {
        rebuild_list();
        show(m_track);
    });
}

void TracksPage::rebuild_list() {
    static const model::Mastery none;
    const auto& ms = m_mastery ? *m_mastery : none;
    m_painting = true;
    while (auto* r = m_list.get_row_at_index(0)) m_list.remove(*r);
    const auto& all = model::tracks();
    for (const auto& t : all) {
        const auto done = model::steps_done(t, ms);
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_xalign(0.0f);
        l->set_margin(4);
        const bool finished = done == t.steps.size();
        l->set_markup((finished ? "<span foreground=\"#2ec27e\">✓</span> " : "") + std::string("<b>") +
                      esc(t.title) + "</b>\n<small><span alpha=\"60%\">" + std::to_string(done) + " of " +
                      std::to_string(t.steps.size()) + " steps</span></small>");
        m_list.append(*l);
    }
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].id == m_track)
            if (auto* r = m_list.get_row_at_index(static_cast<int>(i))) m_list.select_row(*r);
    m_painting = false;
}

void TracksPage::show(const std::string& id) {
    const auto* t = model::find_track(id);
    if (!t) return;
    const bool same = id == m_track;
    m_track = id;
    static const model::Mastery none;
    const auto& ms = m_mastery ? *m_mastery : none;
    m_title.set_text(t->title);
    m_line.set_text(t->line);
    const auto done = model::steps_done(*t, ms);
    m_bar->set_fraction(t->steps.empty() ? 0.0 : static_cast<double>(done) / static_cast<double>(t->steps.size()));
    m_count.set_text(done == t->steps.size() ? "All " + std::to_string(done) + " done"
                                             : std::to_string(done) + " of " + std::to_string(t->steps.size()));
    const double scroll = m_right_scroll.get_vadjustment()->get_value();
    while (auto* c = m_steps.get_first_child()) m_steps.remove(*c);
    const auto* next = model::next_step(*t, ms);
    int n = 0;
    for (const auto& s : t->steps) m_steps.append(*step_card(*t, s, &s == next, ++n));
    if (!same) rebuild_list();
    // keep the reader's place when a step changes; start at the top for a new track
    const double to = same ? scroll : 0.0;
    Glib::signal_idle().connect_once([this, to] { m_right_scroll.get_vadjustment()->set_value(to); });
}

Gtk::Widget* TracksPage::step_card(const model::Track& t, const model::TrackStep& s, bool next, int n) {
    static const model::Mastery none;
    const auto& ms = m_mastery ? *m_mastery : none;
    const std::string key = model::step_key(t, s);
    const bool done = model::step_done(t, s, ms);

    auto card = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    card->add_css_class("detail");
    if (next) card->add_css_class("track-next");
    card->set_opacity(done || next ? 1.0 : 0.75);

    auto head = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    auto mark = Gtk::make_managed<Gtk::Label>();
    mark->set_markup(done ? "<span foreground=\"#2ec27e\" size=\"large\">✓</span>"
                          : std::string("<span alpha=\"60%\" size=\"large\">") + std::to_string(n) + "</span>");
    mark->set_size_request(22, -1);
    head->append(*mark);
    auto title = Gtk::make_managed<Gtk::Label>();
    title->set_xalign(0.0f);
    title->set_hexpand(true);
    title->set_wrap(true);
    title->set_markup("<b>" + esc(s.title) + "</b>" + (next ? "  <span alpha=\"70%\"><small>next</small></span>" : ""));
    head->append(*title);
    auto chip = Gtk::make_managed<Gtk::Label>(kind_word(s.kind));
    chip->add_css_class("status-chip");
    chip->set_valign(Gtk::Align::CENTER);
    head->append(*chip);
    card->append(*head);

    // Finished steps and ones further down stay short: title only, unless next.
    if (done && !next) {
        auto again = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto b = Gtk::make_managed<Gtk::Button>(s.kind == model::StepKind::Concept ? "Read it again" : "Do it again");
        b->add_css_class("ghost");
        b->signal_clicked().connect([this, &t, &s, key] {
            m_answered.insert(key);   // done once: no need to ask again
            if (s.kind == model::StepKind::Concept && on_concept) on_concept(s.target);
            else if (s.kind == model::StepKind::Script && on_try_script) on_try_script(key, s.target);
            else if (s.kind == model::StepKind::Recipe && on_try_recipe) on_try_recipe(key, s.target);
            else if (s.kind == model::StepKind::Trigger && on_try_trigger) on_try_trigger(key, s.target);
            (void)t;
        });
        again->append(*b);
        if (s.kind != model::StepKind::Concept && ms.steps.count(key)) {
            auto undo = Gtk::make_managed<Gtk::Button>("Not done");
            undo->add_css_class("ghost");
            undo->signal_clicked().connect([this, key] { if (on_mark) on_mark(key, false); });
            again->append(*undo);
        }
        again->set_margin_start(30);
        card->append(*again);
        return card;
    }

    auto body = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    body->set_margin_start(30);
    auto why = Gtk::make_managed<Gtk::Label>();
    why->set_xalign(0.0f);
    why->set_wrap(true);
    why->set_text(s.why);
    body->append(*why);

    const bool asks = model::step_asks(s, ms) && !m_answered.count(key) && !done;
    const bool shows_script = s.kind == model::StepKind::Script || s.kind == model::StepKind::Trigger;
    if (asks) {
        // Graduated hand-off: the question before the script.
        auto q = Gtk::make_managed<Gtk::Label>();
        q->set_xalign(0.0f);
        q->set_wrap(true);
        q->set_markup("<b>Your turn:</b> " + esc(s.quiz.question));
        body->append(*q);
        auto row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto entry = Gtk::make_managed<Gtk::Entry>();
        entry->set_width_chars(22);
        entry->set_placeholder_text("type it here");
        row->append(*entry);
        auto check = Gtk::make_managed<Gtk::Button>("Check");
        check->add_css_class("suggested-action");
        check->add_css_class("act");
        auto give = Gtk::make_managed<Gtk::Button>("Show me");
        give->add_css_class("ghost");
        row->append(*check);
        row->append(*give);
        body->append(*row);
        auto feedback = Gtk::make_managed<Gtk::Label>();
        feedback->set_xalign(0.0f);
        feedback->set_wrap(true);
        feedback->set_visible(false);
        body->append(*feedback);
        const auto try_answer = [this, entry, feedback, &s, key] {
            if (model::quiz_right(s.quiz, entry->get_text())) {
                m_answered.insert(key);
                refresh();
                return;
            }
            feedback->set_markup("<span foreground=\"#ff7b72\">Not quite.</span> " + esc(s.quiz.hint));
            feedback->set_visible(true);
        };
        check->signal_clicked().connect(try_answer);
        entry->signal_activate().connect(try_answer);
        give->signal_clicked().connect([this, key] { m_answered.insert(key); refresh(); });
        if (next) Glib::signal_idle().connect_once([entry] { entry->grab_focus(); });
    } else if (shows_script) {
        if (m_answered.count(key) && !s.quiz.question.empty() && !done) {
            auto ok = Gtk::make_managed<Gtk::Label>();
            ok->set_xalign(0.0f);
            ok->set_wrap(true);
            ok->set_markup("<span foreground=\"#2ec27e\">✓</span> The answer is <tt>" + esc(s.quiz.answers.front()) +
                           "</tt>. Here it is in the script:");
            body->append(*ok);
        }
        auto code = Gtk::make_managed<Gtk::Label>();
        code->set_xalign(0.0f);
        code->set_selectable(true);
        code->set_focusable(false);
        code->set_wrap(true);
        std::string text = s.target;
        while (!text.empty() && text.back() == '\n') text.pop_back();
        code->set_markup("<tt>" + esc(text) + "</tt>");
        code->add_css_class("detail");
        body->append(*code);
    }

    if (!asks) {
        auto acts = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto go = Gtk::make_managed<Gtk::Button>(try_word(s.kind));
        go->add_css_class(next ? "suggested-action" : "ghost");
        if (next) go->add_css_class("act");
        go->signal_clicked().connect([this, &s, key] {
            if (s.kind == model::StepKind::Concept && on_concept) on_concept(s.target);
            else if (s.kind == model::StepKind::Script && on_try_script) on_try_script(key, s.target);
            else if (s.kind == model::StepKind::Recipe && on_try_recipe) on_try_recipe(key, s.target);
            else if (s.kind == model::StepKind::Trigger && on_try_trigger) on_try_trigger(key, s.target);
        });
        acts->append(*go);
        if (s.kind != model::StepKind::Concept) {
            auto mark_b = Gtk::make_managed<Gtk::Button>("Mark done");
            mark_b->add_css_class("ghost");
            mark_b->set_tooltip_text("Done it another way? Tick it off.");
            mark_b->signal_clicked().connect([this, key] { if (on_mark) on_mark(key, true); });
            acts->append(*mark_b);
        }
        body->append(*acts);
        auto when = Gtk::make_managed<Gtk::Label>();
        when->set_xalign(0.0f);
        when->set_wrap(true);
        when->add_css_class("dim");
        when->set_markup("<small>" + esc(done_when(s.kind)) + "</small>");
        body->append(*when);
    }
    card->append(*body);
    return card;
}

}  // namespace mage
