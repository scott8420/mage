#include "TriggersPage.hpp"
#include "Log.hpp"
#include "ScriptView.hpp"
#include "model/Run.hpp"
#include "model/Script.hpp"

#include <gtkmm/alertdialog.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/stringlist.h>
#include <gtkmm/window.h>
#include <giomm/file.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>

#include <chrono>

namespace mage {

namespace {

Glib::ustring esc(const std::string& s) { return Glib::Markup::escape_text(s); }

Gtk::Label* heading(const std::string& text) {
    auto l = Gtk::make_managed<Gtk::Label>();
    l->set_markup("<b>" + esc(text) + "</b>");
    l->set_xalign(0.0f);
    l->set_margin_top(6);
    return l;
}

Gtk::Box* row(int spacing = 8) {
    return Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, spacing);
}

const std::vector<model::When>& when_order() {
    static const std::vector<model::When> v = {model::When::Daily, model::When::Weekly, model::When::Every,
                                               model::When::FileChanged, model::When::Login, model::When::Calendar};
    return v;
}

std::string every_words(int m) {
    if (m % 60 == 0) return m == 60 ? "hour" : std::to_string(m / 60) + " hours";
    return std::to_string(m) + " minutes";
}

std::string tilde(const std::string& p, const std::string& home) {
    if (!home.empty() && p.rfind(home, 0) == 0) return "~" + p.substr(home.size());
    return p;
}

std::string untilde(const std::string& p, const std::string& home) {
    if (p == "~") return home;
    if (p.rfind("~/", 0) == 0) return home + p.substr(1);
    return p;
}

}  // namespace

TriggersPage::TriggersPage(std::string_view name, const model::Inventory* inv, bool dark)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_systemd(std::make_unique<Systemd>()),
      m_list("shell.triggers.list"),
      m_empty("shell.triggers.empty"),
      m_new("shell.triggers.new", "New trigger"),
      m_right_scroll("shell.triggers.right_scroll"),
      m_right("shell.triggers.right", Gtk::Orientation::VERTICAL, 8),
      m_name("shell.triggers.name"),
      m_source("shell.triggers.source"),
      m_script("shell.triggers.script"),
      m_take("shell.triggers.take", "Take the Script page's script"),
      m_when_stack("shell.triggers.when_stack"),
      m_time("shell.triggers.time"),
      m_calendar("shell.triggers.calendar"),
      m_path("shell.triggers.path"),
      m_workdir("shell.triggers.workdir"),
      m_error("shell.triggers.error"),
      m_units("shell.triggers.units"),
      m_install("shell.triggers.install", "Install"),
      m_run("shell.triggers.run", "Run now"),
      m_remove("shell.triggers.remove", "Remove"),
      m_status("shell.triggers.status"),
      m_state("shell.triggers.state"),
      m_journal("shell.triggers.journal"),
      m_note("shell.triggers.note") {
    // ── the list ──
    auto left = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    left->set_margin(12);
    left->set_size_request(270, -1);
    left->append(*heading("Your triggers"));
    m_list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_list.add_css_class("navigation-sidebar");
    m_list.signal_row_selected().connect([this](Gtk::ListBoxRow* r) {
        if (m_painting || !r) return;
        const int i = r->get_index();
        if (i < 0 || static_cast<std::size_t>(i) >= m_triggers.size()) return;
        const std::string id = m_triggers[static_cast<std::size_t>(i)].id;
        Glib::signal_idle().connect_once([this, id, alive = m_alive] { if (*alive) select(id); });
    });
    auto ls = Gtk::make_managed<Gtk::ScrolledWindow>();
    ls->set_child(m_list);
    ls->set_vexpand(true);
    ls->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    left->append(*ls);
    m_empty.set_wrap(true);
    m_empty.set_xalign(0.0f);
    m_empty.add_css_class("dim");
    m_empty.set_text("A trigger runs a script on its own: on a timer, when a file changes, or when you log in. "
                     "Open a script on the Script page, then press New trigger.");
    left->append(m_empty);
    m_new.add_css_class("suggested-action");
    m_new.add_css_class("act");
    m_new.set_tooltip_text("A new trigger for the script on the Script page");
    m_new.signal_clicked().connect([this] { new_from_script(); });
    left->append(m_new);
    append(*left);

    // ── the trigger ──
    m_right.set_margin(16);
    m_name.set_placeholder_text("Name it: what does it do?");
    m_name.add_css_class("title-3");
    m_name.signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
    m_right.append(m_name);

    m_right.append(*heading("Runs this script"));
    m_source.set_xalign(0.0f);
    m_source.set_wrap(true);
    m_source.add_css_class("dim");
    m_right.append(m_source);
    m_script.set_editable(false);
    m_script.set_monospace(true);
    m_script.set_cursor_visible(false);
    m_script.set_top_margin(8);
    m_script.set_bottom_margin(8);
    m_script.set_left_margin(10);
    m_script.set_right_margin(10);
    m_script.add_css_class("detail");
    m_colour = std::make_unique<ScriptView>("shell.triggers.legend", m_script, inv, dark);
    m_right.append(m_script);
    m_take.add_css_class("ghost");
    m_take.set_halign(Gtk::Align::START);
    m_take.set_tooltip_text("Replace this trigger's script with the one on the Script page now");
    m_take.signal_clicked().connect([this] {
        if (!script_source) return;
        const auto [title, text] = script_source();
        if (text.find_first_not_of(" \t\r\n") == std::string::npos) { m_status.set_text("The Script page is empty."); return; }
        m_draft.script = text;
        m_source.set_text("From “" + title + "” on the Script page. Installing copies it: later edits there do not change this trigger.");
        load_fields();
        repaint();
    });
    m_right.append(m_take);

    // When
    m_right.append(*heading("When"));
    std::vector<Glib::ustring> whens;
    for (const auto w : when_order()) whens.push_back(model::when_label(w));
    m_when = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(whens));
    m_when->set_halign(Gtk::Align::START);
    m_when->property_selected().signal_changed().connect([this] {
        if (m_painting) return;
        read_fields();
        load_fields();   // the right fields for the kind
        repaint();
    });
    m_right.append(*m_when);

    // the fields for each kind
    {
        auto every = row();
        every->append(*Gtk::make_managed<Gtk::Label>("every"));
        std::vector<Glib::ustring> ev;
        for (const int m : model::every_choices()) ev.push_back(every_words(m));
        m_every = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(ev));
        m_every->property_selected().signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
        every->append(*m_every);
        m_when_stack.add(*every, "every");

        auto at = row();
        std::vector<Glib::ustring> days;
        for (const auto& d : model::weekdays()) days.push_back(d);
        m_weekday = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(days));
        m_weekday->property_selected().signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
        at->append(*m_weekday);
        at->append(*Gtk::make_managed<Gtk::Label>("at"));
        m_time.set_max_length(5);
        m_time.set_width_chars(6);
        m_time.set_tooltip_text("24-hour clock: 09:00, 18:30");
        m_time.signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
        at->append(m_time);
        m_when_stack.add(*at, "time");

        auto cal = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 4);
        m_calendar.set_placeholder_text("Mon..Fri 08:30");
        m_calendar.set_hexpand(true);
        m_calendar.signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
        cal->append(m_calendar);
        auto hint = Gtk::make_managed<Gtk::Label>();
        hint->set_xalign(0.0f);
        hint->set_wrap(true);
        hint->add_css_class("dim");
        hint->set_markup("systemd's calendar words: <tt>Mon..Fri 08:30</tt> (weekdays), <tt>*-*-01 03:00</tt> "
                         "(the first of each month), <tt>Sat,Sun 10:00</tt>. Try one in a terminal: "
                         "<tt>systemd-analyze calendar 'Mon..Fri 08:30'</tt>.");
        cal->append(*hint);
        m_when_stack.add(*cal, "calendar");

        auto file = row();
        m_path.set_placeholder_text("~/Downloads");
        m_path.set_hexpand(true);
        m_path.signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
        file->append(m_path);
        auto pf = Gtk::make_managed<Gtk::Button>("File…");
        auto pd = Gtk::make_managed<Gtk::Button>("Folder…");
        for (auto* b : {pf, pd}) b->add_css_class("ghost");
        pf->signal_clicked().connect([this] { choose_path(false, &m_path); });
        pd->signal_clicked().connect([this] { choose_path(true, &m_path); });
        file->append(*pf);
        file->append(*pd);
        m_when_stack.add(*file, "file");

        auto login = Gtk::make_managed<Gtk::Label>();
        login->set_xalign(0.0f);
        login->set_wrap(true);
        login->add_css_class("dim");
        login->set_text("Once each time you log in, from your next login on. Run now tries it today.");
        m_when_stack.add(*login, "login");
    }
    m_when_stack.set_hhomogeneous(false);
    m_when_stack.set_vhomogeneous(false);
    m_right.append(m_when_stack);
    m_persistent = Gtk::make_managed<Gtk::CheckButton>("If the computer was off at that time, run it once when it is back");
    m_persistent->signal_toggled().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
    m_right.append(*m_persistent);

    m_right.append(*heading("Runs in the folder"));
    auto wd = row();
    m_workdir.set_hexpand(true);
    m_workdir.set_placeholder_text("~ (your home)");
    m_workdir.signal_changed().connect([this] { if (!m_painting) { read_fields(); repaint(); } });
    wd->append(m_workdir);
    auto wdb = Gtk::make_managed<Gtk::Button>("Choose…");
    wdb->add_css_class("ghost");
    wdb->signal_clicked().connect([this] { choose_path(true, &m_workdir); });
    wd->append(*wdb);
    m_right.append(*wd);

    m_error.set_xalign(0.0f);
    m_error.set_wrap(true);
    m_error.add_css_class("error");
    m_error.add_css_class("stop");
    m_right.append(m_error);

    // actions
    auto acts = row();
    m_install.add_css_class("suggested-action");
    m_install.add_css_class("act");
    m_install.set_tooltip_text("Write the files below and turn the trigger on (systemctl --user enable)");
    m_install.signal_clicked().connect([this] { install(); });
    m_run.add_css_class("ghost");
    m_run.set_tooltip_text("Start it once now, the way the trigger would (systemctl --user start)");
    m_run.signal_clicked().connect([this] { run_now(); });
    m_remove.add_css_class("destructive-action");
    m_remove.add_css_class("stop");
    m_remove.set_tooltip_text("Turn it off and delete its files (Mage asks first)");
    m_remove.signal_clicked().connect([this] { remove(); });
    acts->append(m_install);
    acts->append(m_run);
    acts->append(m_remove);
    m_status.set_xalign(0.0f);
    m_status.set_hexpand(true);
    m_status.set_wrap(true);
    m_status.add_css_class("dim");
    acts->append(m_status);
    m_right.append(*acts);

    m_state.set_xalign(0.0f);
    m_state.set_wrap(true);
    m_right.append(m_state);

    m_right.append(*heading("What Mage writes"));
    m_units.set_xalign(0.0f);
    m_units.set_wrap(true);
    m_units.set_selectable(true);
    m_units.set_focusable(false);
    m_units.add_css_class("detail");
    m_right.append(m_units);

    m_right.append(*heading("Last runs (from the journal)"));
    m_journal.set_xalign(0.0f);
    m_journal.set_wrap(true);
    m_journal.set_selectable(true);
    m_journal.set_focusable(false);
    m_journal.add_css_class("detail");
    m_right.append(m_journal);

    m_note.set_xalign(0.0f);
    m_note.set_wrap(true);
    m_note.add_css_class("dim");
    m_note.set_markup("Triggers run as you, with no window: anything the script prints goes to the "
                      "<a href=\"concept:timers\">journal</a>, and a <tt>read</tt> gets nothing. They run while "
                      "you are logged in; <tt>loginctl enable-linger</tt> lets them run when you are not. "
                      "<tt>sudo</tt> cannot ask for a password here.");
    m_note.signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
        return true;
    }, false);
    m_right.append(m_note);

    m_right_scroll.set_child(m_right);
    m_right_scroll.set_hexpand(true);
    m_right_scroll.set_vexpand(true);
    m_right_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    append(m_right_scroll);
    m_right.set_visible(false);
}

TriggersPage::~TriggersPage() {
    *m_alive = false;
    m_systemd.reset();
}

void TriggersPage::set_paths(std::string triggers_file, std::string scripts_dir, std::string units_dir,
                             std::string home) {
    m_file = std::move(triggers_file);
    m_scripts_dir = std::move(scripts_dir);
    m_units_dir = std::move(units_dir);
    m_home = std::move(home);
    m_triggers = model::load_triggers(m_file);
    rebuild_list();
    if (!m_triggers.empty()) select(m_triggers.front().id);
}

model::Trigger* TriggersPage::find(const std::string& id) {
    for (auto& t : m_triggers)
        if (t.id == id) return &t;
    return nullptr;
}

void TriggersPage::rebuild_list() {
    m_painting = true;
    while (auto* r = m_list.get_row_at_index(0)) m_list.remove(*r);
    for (const auto& t : m_triggers) {
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_xalign(0.0f);
        l->set_margin(4);
        l->set_ellipsize(Pango::EllipsizeMode::END);
        l->set_markup(std::string("<span foreground=\"") + (t.installed ? "#2ec27e" : "#8b949e") + "\">●</span> <b>" +
                      esc(t.name) + "</b>\n<small><span alpha=\"60%\">" + esc(model::describe(t, m_home)) +
                      (t.installed ? "" : " · not installed") + "</span></small>");
        m_list.append(*l);
    }
    for (std::size_t i = 0; i < m_triggers.size(); ++i)
        if (m_triggers[i].id == m_sel)
            if (auto* r = m_list.get_row_at_index(static_cast<int>(i))) m_list.select_row(*r);
    m_empty.set_visible(m_triggers.empty());
    m_painting = false;
}

void TriggersPage::select(const std::string& id) {
    const auto* t = find(id);
    if (!t) return;
    m_sel = id;
    m_draft = *t;
    m_source.set_text(t->installed ? "Installed: this is the copy that runs." : "Not installed yet.");
    m_right.set_visible(true);
    load_fields();
    repaint();
    rebuild_list();
    refresh_status();
}

void TriggersPage::new_from_script() {
    std::string title, text;
    if (script_source) std::tie(title, text) = script_source();
    new_from(title, text);
}

void TriggersPage::new_from(const std::string& title, const std::string& text) {
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        m_right.set_visible(false);
        m_empty.set_visible(true);
        m_empty.set_text("There is no script on the Script page yet. Open or write one there, then press New trigger.");
        return;
    }
    m_sel.clear();
    m_draft = {};
    std::string base = title;
    if (const auto dot = base.rfind('.'); dot != std::string::npos && dot > 0) base.resize(dot);   // backup.sh -> backup
    if (base.empty() || base == "Untitled") base = "My trigger";
    m_draft.name = base;
    m_draft.id = model::unique_id(model::slug(base), m_triggers);
    m_draft.script = text;
    m_draft.when = model::When::Daily;
    m_source.set_text("From “" + title + "”. Installing copies the script: later edits to " + title + " do not "
                      "change this trigger.");
    m_list.unselect_all();
    m_empty.set_visible(false);
    m_right.set_visible(true);
    m_state.set_text("");
    m_journal.set_text("Nothing yet: it has not run.");
    m_status.set_text("");
    load_fields();
    repaint();
    m_name.grab_focus();
}

void TriggersPage::load_fields() {
    m_painting = true;
    m_name.set_text(m_draft.name);
    m_script.get_buffer()->set_text(m_draft.script);
    m_colour->recolor();
    const auto& wo = when_order();
    for (std::size_t i = 0; i < wo.size(); ++i)
        if (wo[i] == m_draft.when) m_when->set_selected(static_cast<guint>(i));
    const auto& ev = model::every_choices();
    for (std::size_t i = 0; i < ev.size(); ++i)
        if (ev[i] == m_draft.every_minutes) m_every->set_selected(static_cast<guint>(i));
    const auto& wd = model::weekdays();
    for (std::size_t i = 0; i < wd.size(); ++i)
        if (wd[i] == m_draft.weekday) m_weekday->set_selected(static_cast<guint>(i));
    m_time.set_text(m_draft.time);
    m_calendar.set_text(m_draft.calendar);
    m_path.set_text(tilde(m_draft.path, m_home));
    m_workdir.set_text(tilde(m_draft.workdir, m_home));
    m_persistent->set_active(m_draft.persistent);
    switch (m_draft.when) {
        case model::When::Every:       m_when_stack.set_visible_child("every"); break;
        case model::When::Daily:
        case model::When::Weekly:      m_when_stack.set_visible_child("time"); break;
        case model::When::Calendar:    m_when_stack.set_visible_child("calendar"); break;
        case model::When::FileChanged: m_when_stack.set_visible_child("file"); break;
        case model::When::Login:       m_when_stack.set_visible_child("login"); break;
    }
    m_weekday->set_visible(m_draft.when == model::When::Weekly);
    const bool timer = m_draft.when != model::When::FileChanged && m_draft.when != model::When::Login;
    m_persistent->set_visible(timer);
    m_painting = false;
}

void TriggersPage::read_fields() {
    m_draft.name = m_name.get_text();
    if (m_sel.empty()) m_draft.id = model::unique_id(model::slug(m_draft.name), m_triggers);   // fixed once saved
    const auto sel = m_when->get_selected();
    if (sel < when_order().size()) m_draft.when = when_order()[sel];
    const auto e = m_every->get_selected();
    if (e < model::every_choices().size()) m_draft.every_minutes = model::every_choices()[e];
    const auto d = m_weekday->get_selected();
    if (d < model::weekdays().size()) m_draft.weekday = model::weekdays()[d];
    m_draft.time = m_time.get_text();
    m_draft.calendar = m_calendar.get_text();
    m_draft.path = untilde(m_path.get_text(), m_home);
    m_draft.workdir = untilde(m_workdir.get_text(), m_home);
    m_draft.persistent = m_persistent->get_active();
}

void TriggersPage::repaint() {
    const std::string bad = model::check_trigger(m_draft);
    m_error.set_text(bad);
    m_error.set_visible(!bad.empty());
    const auto* saved = find(m_sel);
    const bool installed = saved && saved->installed;
    m_install.set_label(installed ? "Update" : "Install");
    m_install.set_sensitive(bad.empty() && !m_busy);
    m_run.set_sensitive(installed && !m_busy);
    m_remove.set_sensitive(saved && !m_busy);

    const auto u = model::units(m_draft, model::script_file(m_draft, m_scripts_dir), m_home);
    std::string m = "<small>" + esc(tilde(m_units_dir, m_home)) + "/<b>" + esc(u.service_name) + "</b></small>\n<tt>" +
                    esc(u.service_text) + "</tt>";
    if (!u.trigger_name.empty())
        m += "\n<small>" + esc(tilde(m_units_dir, m_home)) + "/<b>" + esc(u.trigger_name) + "</b></small>\n<tt>" +
             esc(u.trigger_text) + "</tt>";
    m += "\n<small>and the script, copied to " + esc(tilde(model::script_file(m_draft, m_scripts_dir), m_home)) + "</small>";
    m_units.set_markup(m);
}

void TriggersPage::save() {
    if (!m_file.empty() && !model::save_triggers(m_file, m_triggers))
        if (auto lg = log::get(log::Area::Run)) lg->warn("triggers: could not save '{}'", m_file);
}

void TriggersPage::set_busy(bool busy, const std::string& status) {
    m_busy = busy;
    m_status.set_text(status);
    repaint();
}

void TriggersPage::install() {
    read_fields();
    if (!model::check_trigger(m_draft).empty() || m_busy) return;
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    const model::LexParser lp;
    const auto ds = model::dangers(m_draft.script, lp.parse(m_draft.script));
    const auto go = [this] {
        // Keep it first, so a failed install is still there to fix.
        std::string old_unit;   // an installed trigger whose kind changed: its old timer / path
        if (auto* t = find(m_sel)) {
            const bool was = t->installed;
            if (was && model::enable_unit(*t) != model::enable_unit(m_draft)) old_unit = model::enable_unit(*t);
            *t = m_draft;
            t->installed = was;
        } else {
            m_draft.created = std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch()).count();
            m_triggers.push_back(m_draft);
            m_sel = m_draft.id;
        }
        save();
        rebuild_list();
        set_busy(true, "Installing…");
        if (!old_unit.empty())   // off before its file goes (queued: runs first)
            m_systemd->systemctl({"disable", "--now", old_unit}, [](const Systemd::Result&) {});
        const std::string id = m_sel;
        m_systemd->after([this, id, alive = m_alive] {
            if (!*alive) return;
            std::string why;
            if (!model::write_trigger_files(m_draft, m_scripts_dir, m_units_dir, m_home, why)) {
                set_busy(false, "Not installed: " + why);
                return;
            }
            install_units(id);
        });
    };
    if (ds.empty() || !win) { go(); return; }
    std::string detail;
    for (const auto& d : ds) detail += "• " + d.what + ": " + d.why + ".\n";
    detail += "\nA trigger runs it with nobody watching, again and again.";
    auto dialog = Gtk::AlertDialog::create("This script can do damage. Install it as a trigger anyway?");
    dialog->set_detail(detail);
    dialog->set_buttons({"Cancel", "Install anyway"});
    dialog->set_cancel_button(0);
    dialog->set_default_button(0);
    dialog->choose(*win, [dialog, go](const Glib::RefPtr<Gio::AsyncResult>& r) {
        int a = 0;
        try { a = dialog->choose_finish(r); } catch (const Glib::Error&) { a = 0; }
        if (a == 1) go();
    });
}

void TriggersPage::install_units(const std::string& id) {
        m_systemd->install(m_draft, [this, id, alive = m_alive](bool ok, const std::string& why2) {
            if (!*alive) return;
            if (auto* t = find(id)) t->installed = ok || t->installed;
            if (ok && on_installed) on_installed(id);
            save();
            rebuild_list();
            set_busy(false, ok ? "Installed: it runs " + model::describe(m_draft, m_home) + "."
                               : "The files are written, but " + why2);
            refresh_status();
        });
}

void TriggersPage::remove() {
    auto* t = find(m_sel);
    if (!t || m_busy) return;
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    const model::Trigger victim = *t;
    auto dialog = Gtk::AlertDialog::create("Remove the trigger “" + victim.name + "”?");
    dialog->set_detail("Mage turns it off and deletes its unit files and its copy of the script. "
                       "The script on the Script page, if you saved it, stays.");
    dialog->set_buttons({"Cancel", "Remove"});
    dialog->set_cancel_button(0);
    dialog->set_default_button(0);
    dialog->choose(*win, [this, dialog, victim, alive = m_alive](const Glib::RefPtr<Gio::AsyncResult>& r) {
        int a = 0;
        try { a = dialog->choose_finish(r); } catch (const Glib::Error&) { a = 0; }
        if (a != 1 || !*alive) return;
        const auto forget = [this, victim] {
            std::erase_if(m_triggers, [&](const model::Trigger& x) { return x.id == victim.id; });
            save();
            m_sel.clear();
            m_right.set_visible(false);
            rebuild_list();
            set_busy(false, "");
            if (!m_triggers.empty()) select(m_triggers.front().id);
        };
        if (!victim.installed) {   // systemd never had it: just the files
            std::string why;
            if (!model::remove_trigger_files(victim, m_scripts_dir, m_units_dir, why)) {
                set_busy(false, "Not removed: " + why);
                return;
            }
            forget();
            return;
        }
        set_busy(true, "Removing…");
        m_systemd->remove(victim,
            [this, victim](std::string& why) {
                return model::remove_trigger_files(victim, m_scripts_dir, m_units_dir, why);
            },
            [this, forget, alive](bool ok, const std::string& why) {
                if (!*alive) return;
                if (!ok) { set_busy(false, "Not removed: " + why); return; }
                forget();
            });
    });
}

void TriggersPage::run_now() {
    auto* t = find(m_sel);
    if (!t || m_busy) return;
    set_busy(true, "Starting…");
    m_systemd->run_now(*t, [this, alive = m_alive](bool ok, const std::string& why) {
        if (!*alive) return;
        set_busy(false, ok ? "Started. Its output lands in the journal below." : "Not started: " + why);
        // a short script is done in a moment; look again
        Glib::signal_timeout().connect_once([this, alive] { if (*alive) refresh_status(); }, 1500);
    });
}

void TriggersPage::refresh_status() {
    const auto* t = find(m_sel);
    if (!t) return;
    const std::string id = t->id;
    m_systemd->status(*t, [this, id, alive = m_alive](const Systemd::Status& s) {
        if (!*alive || id != m_sel) return;
        std::string m;
        if (!s.known) {
            m = "<span alpha=\"70%\">systemd does not know this trigger (not installed here).</span>";
        } else {
            const bool on = s.active == "active" || s.active == "activating";
            m = std::string("<span foreground=\"") + (on ? "#2ec27e" : "#8b949e") + "\">●</span> " +
                (on ? "On" : esc(s.active.empty() ? "Off" : "State: " + s.active));
            if (!s.next.empty()) m += "  ·  next run " + esc(s.next);
            if (!s.last.empty()) m += "  ·  last ran " + esc(s.last);
            if (!s.result.empty() && s.result != "success")
                m += "  ·  <span foreground=\"#ff7b72\">last run: " + esc(s.result) +
                     (s.exit_status.empty() || s.exit_status == "0" ? "" : " (exit " + esc(s.exit_status) + ")") + "</span>";
            else if (s.result == "success" && !s.last.empty())
                m += "  ·  last run worked";
        }
        m_state.set_markup(m);
        std::string j = s.journal;
        if (j.find_first_not_of(" \n") == std::string::npos || j.find("-- No entries --") != std::string::npos)
            j = "Nothing yet: it has not run.";
        if (j.size() > 8000) j = "…" + j.substr(j.size() - 8000);
        m_journal.set_markup("<tt>" + esc(j) + "</tt>");
    });
}

void TriggersPage::choose_path(bool folder, Gtk::Entry* entry) {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title(folder ? "Choose a folder" : "Choose a file");
    dialog->set_initial_folder(Gio::File::create_for_path(m_home.empty() ? "/" : m_home));
    auto done = [this, dialog, folder, entry](const Glib::RefPtr<Gio::AsyncResult>& r) {
        try {
            auto f = folder ? dialog->select_folder_finish(r) : dialog->open_finish(r);
            if (f) entry->set_text(tilde(f->get_path(), m_home));
        } catch (const Glib::Error&) {
            // dismissed
        }
    };
    if (folder) dialog->select_folder(*win, done);
    else        dialog->open(*win, done);
}

}  // namespace mage
