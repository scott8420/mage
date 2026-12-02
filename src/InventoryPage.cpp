#include "InventoryPage.hpp"
#include "Log.hpp"

#include <gtkmm/label.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/separator.h>
#include <gtkmm/urilauncher.h>
#include <gtkmm/window.h>
#include <glibmm/markup.h>
#include <glibmm/spawn.h>

#include <algorithm>
#include <cctype>

namespace mage {

namespace {
std::string esc(const std::string& s) { return Glib::Markup::escape_text(s); }

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The badge: the state's words in its colour. Mid-tone colours (GNOME's
// palette) so they read on a light and a dark ground alike. GTK's .success /
// .warning classes would be the theme's job, but the stock GTK theme leaves
// labels uncoloured (seen under Xvfb, s002).
std::string badge(model::State s) {
    const char* colour = "#77767b";                           // Uncatalogued: grey
    switch (s) {
        case model::State::Ready:        colour = "#2ec27e"; break;   // green
        case model::State::Missing:      colour = "#e5a50a"; break;   // amber
        case model::State::Unavailable:  colour = "#e01b24"; break;   // red
        case model::State::Uncatalogued: break;
    }
    return std::string("<span foreground=\"") + colour + "\" weight=\"bold\">" +
           model::state_label(s) + "</span>";
}

Gtk::Label* left_label(const std::string& markup) {
    auto l = Gtk::make_managed<Gtk::Label>();
    l->set_markup(markup);
    l->set_xalign(0.0f);
    l->set_wrap(true);
    return l;
}
}  // namespace

InventoryPage::InventoryPage(std::string_view name)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_cat_column("shell.inventory.cat_column", Gtk::Orientation::VERTICAL, 6),
      m_cats("shell.inventory.categories"),
      m_middle("shell.inventory.middle", Gtk::Orientation::VERTICAL, 6),
      m_summary("shell.inventory.summary"),
      m_status("shell.inventory.status"),
      m_search("shell.inventory.search"),
      m_tools_scroll("shell.inventory.tools_scroll"),
      m_tools("shell.inventory.tools"),
      m_rescan("shell.inventory.rescan", "Rescan"),
      m_detail_scroll("shell.inventory.detail_scroll"),
      m_detail("shell.inventory.detail", Gtk::Orientation::VERTICAL, 8),
      m_d_name("shell.inventory.d_name"),
      m_d_state("shell.inventory.d_state"),
      m_d_summary("shell.inventory.d_summary"),
      m_d_facts("shell.inventory.d_facts"),
      m_d_flags("shell.inventory.d_flags"),
      m_install("shell.inventory.install", "Install"),
      m_manual("shell.inventory.manual", "Open the manual") {
    set_hexpand(true);
    set_vexpand(true);

    // ── categories ──
    m_cat_column.set_margin(12);
    m_cat_column.set_size_request(210, -1);
    auto cat_title = left_label("<b>Categories</b>");
    m_cat_column.append(*cat_title);
    m_cats.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_cats.add_css_class("navigation-sidebar");
    m_cats.set_vexpand(true);
    m_cats.signal_row_selected().connect([this](Gtk::ListBoxRow* row) {
        if (m_painting || !row) return;
        const auto i = static_cast<std::size_t>(row->get_index());
        if (i < m_cat_ids.size()) m_cat = m_cat_ids[i];
        rebuild_tools();
    });
    m_cat_column.append(m_cats);
    m_rescan.set_halign(Gtk::Align::START);
    // look.css classes (s002b); with the look off they are no-ops.
    m_rescan.add_css_class("ghost");
    m_rescan.set_tooltip_text("Look at $PATH again");
    m_rescan.signal_clicked().connect([this] { if (on_rescan) on_rescan(); });
    m_cat_column.append(m_rescan);
    append(m_cat_column);
    append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    // ── tools ──
    m_middle.set_margin(12);
    m_middle.set_hexpand(true);
    auto hero = left_label("Your console apps");
    hero->add_css_class("hero-title");
    m_middle.append(*hero);
    m_summary.add_css_class("hero-sub");
    m_summary.set_xalign(0.0f);
    m_summary.set_wrap(true);
    m_middle.append(m_summary);
    m_status.set_xalign(0.0f);
    m_status.set_wrap(true);
    m_status.add_css_class("dim-label");
    m_status.set_visible(false);
    m_middle.append(m_status);
    m_search.set_placeholder_text("Filter by name or description");
    m_search.signal_changed().connect([this] { if (!m_painting) rebuild_tools(); });
    m_middle.append(m_search);
    m_tools.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_tools.add_css_class("rich-list");
    m_tools.signal_row_selected().connect([this](Gtk::ListBoxRow* row) {
        if (m_painting) return;
        const model::Entry* e = nullptr;
        if (row) {
            const auto i = static_cast<std::size_t>(row->get_index());
            if (i < m_rows.size()) e = m_rows[i];
        }
        m_sel = e ? e->name : "";
        show_detail(e);
    });
    m_tools_scroll.set_child(m_tools);
    m_tools_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    m_tools_scroll.set_vexpand(true);
    m_middle.append(m_tools_scroll);
    append(m_middle);
    append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    // ── detail ──
    m_detail.set_margin(16);
    m_detail.set_valign(Gtk::Align::START);
    m_detail.add_css_class("detail");
    for (auto* l : {&m_d_name, &m_d_state, &m_d_summary, &m_d_facts, &m_d_flags}) {
        l->set_xalign(0.0f);
        l->set_wrap(true);
        l->set_selectable(true);
        l->set_focusable(false);   // selectable, but Tab skips it
        m_detail.append(*l);
    }
    m_d_name.add_css_class("title-2");
    m_install.add_css_class("suggested-action");
    m_install.add_css_class("act");
    m_install.set_halign(Gtk::Align::START);
    m_install.signal_clicked().connect([this] {
        const auto* e = m_inv ? m_inv->find(m_sel) : nullptr;
        if (e && e->package && on_install) on_install(e->name, *e->package);
    });
    m_detail.append(m_install);
    m_manual.set_halign(Gtk::Align::START);
    m_manual.add_css_class("ghost");
    m_manual.signal_clicked().connect([this] {
        const auto* e = m_inv ? m_inv->find(m_sel) : nullptr;
        if (!e) return;
        const std::string page = e->command.empty() ? e->tool->commands.front() : e->command;
        auto launcher = Gtk::UriLauncher::create("man:" + page);
        auto* win = dynamic_cast<Gtk::Window*>(get_root());
        if (!win) return;
        launcher->launch(*win, [this, launcher, page](const Glib::RefPtr<Gio::AsyncResult>& r) {
            try { launcher->launch_finish(r); }
            catch (const Glib::Error& err) {
                set_status("Could not open the manual for " + page + " (" + err.what() +
                           "). In a terminal: man " + page, m_busy);
            }
        });
    });
    m_detail.append(m_manual);
    m_detail_scroll.set_child(m_detail);
    m_detail_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    m_detail_scroll.set_size_request(340, -1);
    append(m_detail_scroll);

    show_detail(nullptr);
}

void InventoryPage::set_inventory(const model::Inventory* inv) {
    m_inv = inv;
    rebuild_categories();
    rebuild_tools();
}

void InventoryPage::set_status(const std::string& text, bool busy) {
    m_busy = busy;
    m_status.set_text(text);
    m_status.set_visible(!text.empty());
    m_rescan.set_sensitive(!busy);
    const auto* e = m_inv ? m_inv->find(m_sel) : nullptr;
    show_detail(e);   // Install's sensitivity follows busy
}

void InventoryPage::rebuild_categories() {
    m_painting = true;
    while (auto* row = m_cats.get_row_at_index(0)) m_cats.remove(*row);
    m_cat_ids.clear();
    if (!m_inv) { m_painting = false; return; }

    const auto add = [&](const std::string& id, const std::string& label, int have, int of) {
        auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto name = Gtk::make_managed<Gtk::Label>(label);
        name->set_xalign(0.0f);
        name->set_hexpand(true);
        box->append(*name);
        auto count = Gtk::make_managed<Gtk::Label>(
            of < 0 ? std::to_string(have) : std::to_string(have) + " / " + std::to_string(of));
        count->add_css_class("dim-label");
        count->set_tooltip_text(of < 0 ? "found on $PATH" : "installed / in the catalog");
        box->append(*count);
        m_cats.append(*box);
        m_cat_ids.push_back(id);
    };

    const auto all = m_inv->counts();
    add(kAll, "All catalogued", all.ready, all.catalogued());
    // Category order and labels come from the catalog, copied into the
    // inventory (the page has no Catalog of its own).
    for (const auto& cat : m_inv->categories) {
        const auto c = m_inv->counts(cat.id);
        add(cat.id, cat.label, c.ready, c.catalogued());
    }
    add(kOther, "Not in the catalog", all.uncatalogued, -1);

    // Keep the selection; a category that vanished falls back to All.
    auto it = std::find(m_cat_ids.begin(), m_cat_ids.end(), m_cat);
    if (it == m_cat_ids.end()) { m_cat = kAll; it = m_cat_ids.begin(); }
    m_cats.select_row(*m_cats.get_row_at_index(static_cast<int>(it - m_cat_ids.begin())));

    const auto& d = m_inv->distro;
    m_summary.set_markup("<b>" + esc(d.name()) + "</b>   " + std::to_string(all.ready) +
                         " installed, " + std::to_string(all.missing) + " not installed" +
                         (all.unavailable ? ", " + std::to_string(all.unavailable) + " not offered here" : "") +
                         ", and " + std::to_string(all.uncatalogued) + " other programs on $PATH.");
    m_painting = false;
}

void InventoryPage::rebuild_tools() {
    m_painting = true;
    while (auto* row = m_tools.get_row_at_index(0)) m_tools.remove(*row);
    m_rows.clear();
    if (!m_inv) { m_painting = false; show_detail(nullptr); return; }

    const std::string needle = lower(m_search.get_text());
    Gtk::ListBoxRow* keep = nullptr;
    for (const auto& e : m_inv->entries) {
        const bool other = e.state == model::State::Uncatalogued;
        if (m_cat == kOther ? !other : (other || (m_cat != kAll && e.category != m_cat))) continue;
        const std::string summary = e.tool ? e.tool->summary : e.path;
        if (!needle.empty() && lower(e.name).find(needle) == std::string::npos &&
            lower(summary).find(needle) == std::string::npos)
            continue;

        auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
        box->set_margin_top(4);
        box->set_margin_bottom(4);
        auto top = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto name = Gtk::make_managed<Gtk::Label>();
        name->set_markup("<b>" + esc(e.name) + "</b>");
        name->set_xalign(0.0f);
        name->set_hexpand(true);
        top->append(*name);
        auto chip = Gtk::make_managed<Gtk::Label>();
        chip->set_markup(badge(e.state));
        chip->add_css_class("caption");
        top->append(*chip);
        box->append(*top);
        auto sub = Gtk::make_managed<Gtk::Label>(summary);
        sub->set_xalign(0.0f);
        sub->set_ellipsize(Pango::EllipsizeMode::END);
        sub->add_css_class("dim-label");
        box->append(*sub);
        // Greyed when it is not usable here (REQUIREMENTS: state 2 and 4).
        if (e.state == model::State::Missing || e.state == model::State::Unavailable)
            name->add_css_class("dim-label");
        m_tools.append(*box);
        m_rows.push_back(&e);
        if (e.name == m_sel) keep = m_tools.get_row_at_index(static_cast<int>(m_rows.size()) - 1);
    }
    if (!keep) keep = m_tools.get_row_at_index(0);
    if (keep) {
        m_tools.select_row(*keep);
        m_sel = m_rows[static_cast<std::size_t>(keep->get_index())]->name;
    } else {
        m_sel.clear();
    }
    m_painting = false;
    show_detail(keep ? m_rows[static_cast<std::size_t>(keep->get_index())] : nullptr);
}

std::string InventoryPage::whatis(const std::string& command) const {
    // man's one-line description. Run directly (no shell), so the name is an
    // argument and never code. Empty if whatis is missing or knows nothing.
    try {
        std::string out, err;
        int status = 0;
        Glib::spawn_sync("", std::vector<std::string>{"whatis", command}, Glib::SpawnFlags::SEARCH_PATH,
                         {}, &out, &err, &status);
        const auto nl = out.find('\n');
        const std::string first = out.substr(0, nl);
        const auto dash = first.find(" - ");
        return dash == std::string::npos ? std::string{} : first.substr(dash + 3);
    } catch (const Glib::Error&) {
        return {};
    }
}

void InventoryPage::show_detail(const model::Entry* e) {
    m_detail.set_visible(e != nullptr);
    if (!e) return;
    m_d_name.set_text(e->name);
    m_d_state.set_markup(badge(e->state));

    const auto& distro = m_inv->distro;
    std::string facts;
    if (e->tool) {
        m_d_summary.set_text(e->tool->summary);
        facts += "<b>Category</b>  " + esc(m_inv->category_label(e->category)) + "\n";
        if (e->tool->commands.size() > 1) {
            std::string cmds;
            for (const auto& c : e->tool->commands) cmds += (cmds.empty() ? "" : ", ") + c;
            facts += "<b>Commands</b>  <tt>" + esc(cmds) + "</tt>\n";
        }
    } else {
        const std::string w = whatis(e->command);
        m_d_summary.set_text(w.empty() ? "Mage's catalog does not know this one, and it has no manual "
                                         "summary." : w);
    }
    switch (e->state) {
        case model::State::Ready:
        case model::State::Uncatalogued:
            facts += "<b>Found at</b>  <tt>" + esc(e->path) + "</tt>";
            break;
        case model::State::Missing:
            facts += "<b>Package on " + esc(distro.name()) + "</b>  <tt>" + esc(*e->package) + "</tt>";
            break;
        case model::State::Unavailable:
            facts += esc(distro.name()) + " does not offer this one as a package. Installed some "
                     "other way, it shows up here after a rescan.";
            break;
    }
    m_d_facts.set_markup(facts);

    std::string flags;
    if (e->tool && !e->tool->flags.empty()) {
        flags = "<b>Common flags</b>\n";
        for (const auto& f : e->tool->flags)
            flags += "<tt>" + esc(f.flag) + "</tt>   " + esc(f.what) + "\n";
        if (!flags.empty() && flags.back() == '\n') flags.pop_back();
    }
    m_d_flags.set_markup(flags);
    m_d_flags.set_visible(!flags.empty());

    m_install.set_visible(e->state == model::State::Missing);
    m_install.set_sensitive(!m_busy);
    if (e->package) m_install.set_label("Install " + *e->package);
    m_manual.set_visible(e->state == model::State::Ready || e->state == model::State::Uncatalogued);
}

}  // namespace mage
