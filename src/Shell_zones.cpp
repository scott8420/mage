#include "Shell.hpp"
#include "Log.hpp"
#include "Look.hpp"
#include "core/Look.hpp"
#include <ctime>
#include <filesystem>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <cstdlib>
#include <glibmm/miscutils.h>
#include <gtkmm/image.h>
#include <gtkmm/listboxrow.h>
#include <giomm/resource.h>

#include <gtkmm/headerbar.h>
#include <gtkmm/label.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>
#include <gtkmm/eventcontrollerfocus.h>

// Shell_zones.cpp -- ZONES. Construction of the named regions: the window frame
// and header, the sidebar+stack body, the pattern pages, and the menu model.

namespace mage {

void Shell::build_shell() {  // zone: window + sidebar + stack
    set_title("Mage");   // s002: update_title() owns it from here (core::window_title)
    set_default_size(1180, 720);   // s002: the Inventory page is three columns

    auto header = Gtk::make_managed<Gtk::HeaderBar>();

    // Brand logo at the start: a frameless button whose icon is a symbolic
    // resource resolved from the compiled-in bundle (App registers it), so this
    // one button exercises the resource pipeline. Click opens the About window
    // (the dialog-lifetime exemplar).
    m_logo_button.set_icon_name("mage-logo-symbolic");
    m_logo_button.set_has_frame(false);
    m_logo_button.set_tooltip_text("About Mage");
    m_logo_button.set_action_name("win.about");
    header->pack_start(m_logo_button);
    // s018b (Scott): the navigator folds away for more room, and comes back.
    m_nav_toggle.set_icon_name("sidebar-show-symbolic");
    m_nav_toggle.set_active(true);
    m_nav_toggle.set_tooltip_text("Show or hide the navigator");
    m_nav_toggle.signal_toggled().connect([this] {
        const bool on = m_nav_toggle.get_active();
        m_nav_pane.set_visible(on && look::enabled());
        m_sidebar.set_visible(on && !look::enabled());
    });
    header->pack_start(m_nav_toggle);

    m_menu_button.set_icon_name("open-menu-symbolic");
    m_menu_button.set_menu_model(build_menu());
    header->pack_end(m_menu_button);
    set_titlebar(*header);

    m_stack.set_hexpand(true);
    m_stack.set_vexpand(true);
    m_stack.set_transition_type(Gtk::StackTransitionType::CROSSFADE);

    build_drawers();          // the stack becomes the overlay's base
    if (look::enabled()) {
        // s002b -- the look: .look on the window hangs every look.css rule
        // off it; the sidebar is built from data (build_nav); the tint
        // follows the page (sync_nav).
        add_css_class("look");
        build_nav();
        m_body.append(m_nav_pane);
        m_stack.property_visible_child_name().signal_changed().connect([this] { sync_nav(); });
    } else {
        // The plain shell: StackSidebar drives the Stack, a row per titled page.
        m_sidebar.set_stack(m_stack);
        m_sidebar.set_size_request(160, -1);
        m_body.append(m_sidebar);
    }
    m_body.append(m_overlay);
    set_child(m_body);
}

// ─────────────────────────────────────────────────────────────────────────────
// The edge drawers. The content (here the stack) is the overlay's BASE; the
// drawer parts float on top, so opening one never reshuffles what is under it.
// Left teaches (hints, rules), right reports (stats, scores) -- the games'
// convention. Only one opens at a time; core::Drawers owns that rule and
// apply_drawers paints it. Stacking order, bottom -> top: scrim, tabs,
// revealers -- an open drawer covers its own tab, and the scrim catches a
// click anywhere else.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_drawers() {  // zone: overlay + two edge drawers, tabs, scrim
    m_overlay.set_child(m_stack);
    m_overlay.set_hexpand(true);
    m_overlay.set_vexpand(true);

    // Left: the hints drawer. A real app replaces the panel's contents; the
    // revealer, the tab, the scrim and the keys stay as they are.
    m_left_panel.add_css_class("background");   // opaque, from the theme
    m_left_panel.add_css_class("drawer-panel");
    m_left_panel.add_css_class("left");
    m_left_panel.set_size_request(260, -1);
    {
        auto title = Gtk::make_managed<Gtk::Label>("Hints");
        title->set_xalign(0.0f);
        title->add_css_class("title-4");
        auto body = Gtk::make_managed<Gtk::Label>();
        body->set_wrap(true);
        body->set_xalign(0.0f);
        body->set_yalign(0.0f);
        body->set_vexpand(true);
        body->set_markup(
            "Hidden until you want it. Open with the left edge tab, <b>F9</b>, or "
            "the menu; close with <b>Esc</b>, a click outside, or the same key.\n\n"
            "In a game this is where the rules and the live hints live.");
        m_left_panel.append(*title);
        m_left_panel.append(*body);
    }
    m_left_drawer.set_child(m_left_panel);
    m_left_drawer.set_transition_type(Gtk::RevealerTransitionType::SLIDE_RIGHT);
    m_left_drawer.set_transition_duration(240);
    m_left_drawer.set_halign(Gtk::Align::START);
    m_left_drawer.set_valign(Gtk::Align::FILL);
    m_left_drawer.set_reveal_child(false);

    // Right: the report drawer. It refreshes each time it opens
    // (refresh_right_drawer) -- the report is read on demand, not kept live.
    m_right_panel.add_css_class("background");
    m_right_panel.add_css_class("drawer-panel");
    m_right_panel.add_css_class("right");
    m_right_panel.set_size_request(260, -1);
    {
        auto title = Gtk::make_managed<Gtk::Label>("Report");
        title->set_xalign(0.0f);
        title->add_css_class("title-4");
        m_right_report.set_wrap(true);
        m_right_report.set_xalign(0.0f);
        m_right_report.set_yalign(0.0f);
        m_right_report.set_vexpand(true);
        m_right_panel.append(*title);
        m_right_panel.append(m_right_report);
    }
    m_right_drawer.set_child(m_right_panel);
    m_right_drawer.set_transition_type(Gtk::RevealerTransitionType::SLIDE_LEFT);
    m_right_drawer.set_transition_duration(240);
    m_right_drawer.set_halign(Gtk::Align::END);
    m_right_drawer.set_valign(Gtk::Align::FILL);
    m_right_drawer.set_reveal_child(false);

    // The scrim: transparent, full size, shown only while a drawer is open.
    m_scrim.add_css_class("drawer-scrim");
    m_scrim.set_hexpand(true);
    m_scrim.set_vexpand(true);
    m_scrim.set_visible(false);
    {
        auto click = Gtk::GestureClick::create();
        click->signal_released().connect([this](int, double, double) { on_close_drawers(); });
        m_scrim.add_controller(click);
    }

    // The tabs: plain buttons; their invisible-until-hover look is pure CSS.
    m_left_tab.set_label("\u203A");    // ›
    m_left_tab.add_css_class("drawer-tab");
    m_left_tab.set_halign(Gtk::Align::START);
    m_left_tab.set_valign(Gtk::Align::CENTER);
    m_left_tab.set_tooltip_text("Hints (F9)");
    m_left_tab.set_action_name("win.toggle-left-drawer");

    m_right_tab.set_label("\u2039");   // ‹
    m_right_tab.add_css_class("drawer-tab-right");
    m_right_tab.set_halign(Gtk::Align::END);
    m_right_tab.set_valign(Gtk::Align::CENTER);
    m_right_tab.set_tooltip_text("Report (Shift+F9)");
    m_right_tab.set_action_name("win.toggle-right-drawer");

    m_overlay.add_overlay(m_scrim);
    m_overlay.add_overlay(m_left_tab);
    m_overlay.add_overlay(m_right_tab);
    m_overlay.add_overlay(m_left_drawer);
    m_overlay.add_overlay(m_right_drawer);
}

// ─────────────────────────────────────────────────────────────────────────────
// s002 -- the Document page: the document-lifecycle stone, exercised. A stack
// of two children: "welcome" while nothing is open (WelcomePage: New / Open /
// the recent documents) and "editor" while something is (the demo document, a
// plain text file). set_closed() flips between them. In a seeded app this
// stack IS the main content; in Mage it is one sidebar page among the others.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_document_page() {  // zone: welcome | editor
    m_welcome.on_new    = [this] { activate_action("win.new"); };
    m_welcome.on_open   = [this] { activate_action("win.open"); };
    m_welcome.on_recent = [this](const std::string& p) { on_recent_open(p); };

    m_doc_view.set_monospace(true);
    m_doc_view.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    m_doc_view.set_left_margin(12);
    m_doc_view.set_right_margin(12);
    m_doc_view.set_top_margin(12);
    m_doc_view.set_bottom_margin(12);
    // The buffer's own modified flag IS the dirty flag: typing sets it, load
    // and save clear it, and the title follows.
    m_doc_view.get_buffer()->signal_modified_changed().connect([this] {
        m_doc.dirty = m_doc.open && m_doc_view.get_buffer()->get_modified();
        update_title();
    });
    m_doc_scroll.set_child(m_doc_view);
    m_doc_scroll.set_vexpand(true);
    m_doc_scroll.set_hexpand(true);

    // s003 -- milestone 2: the editor is a script view. ScriptView colours
    // the buffer by owner after every edit, puts a legend above it and
    // explains whatever the pointer rests on (docs/script-view.md).
    m_doc_view.set_wrap_mode(Gtk::WrapMode::NONE);   // a script's lines are its structure
    m_script = std::make_unique<ScriptView>("shell.doc.legend", m_doc_view, &m_inventory, look::enabled());
    m_editor_box.append(m_script->legend());
    // s007: Teach / Just do it for this script, and the ideas it uses.
    m_doc_teach = std::make_unique<TeachBar>("shell.doc.teach");
    m_doc_teach->set_margin_start(12);
    m_doc_teach->set_margin_end(12);
    m_doc_teach->set_margin_bottom(4);
    m_doc_teach->on_mode = [this](bool teach) {
        m_mastery.set_teach(doc_task(), teach);
        m_doc_revealed.clear();
        save_mastery();
    };
    m_doc_teach->on_explain = [this] { m_doc_revealed = doc_task(); sync_doc_teaching(); };
    m_doc_teach->on_concept = [this](const std::string& id) { show_concept(id); };
    m_editor_box.append(*m_doc_teach);
    m_script->teaching = [this] { return m_mastery.teach(doc_task()) || m_doc_revealed == doc_task(); };
    m_script->known = [this](const std::string& id) { return m_mastery.known(id); };
    m_script->on_parsed = [this] { sync_doc_teaching(); };

    // s005 -- milestone 4: the run panel under the editor, on a divider the
    // reader can drag (docs/run-panel.md).
    m_run = std::make_unique<RunPanel>("shell.run", m_doc_view, *m_script);
    m_run->title = [this] { return core::doc_display_name(m_doc); };
    m_run->teaching = [this] { return m_mastery.teach(doc_task()) || m_doc_revealed == doc_task(); };
    m_run->on_concept = [this](const std::string& id) { show_concept(id); };
    m_run->on_wants_room = [this] {
        // The stage boxes need ~260 px; give them that, keep a few script lines.
        const int h = m_doc_paned.get_height();
        if (h > 0 && h - m_doc_paned.get_position() < 420) m_doc_paned.set_position(std::max(120, h - 420));
    };
    m_run->on_ran_clean = [this](const std::string& script) {
        // A clean run of a script counts once for each idea it uses.
        m_mastery.ran_clean(model::concepts_in(script, model::LexParser().parse(script)));
        // s009: the lesson-track step that sent the person here is done.
        if (!m_pending_step.empty()) { m_mastery.steps.insert(m_pending_step); m_pending_step.clear(); }
        save_mastery();
    };
    m_run->set_paths((std::filesystem::path(Glib::get_user_cache_dir()) / "mage" / "sandbox").string(),
                     (std::filesystem::path(Glib::get_user_data_dir()) / "mage" / "history.json").string());
    m_doc_paned.set_start_child(m_doc_scroll);
    m_doc_paned.set_end_child(*m_run);
    m_doc_paned.set_resize_start_child(true);
    m_doc_paned.set_resize_end_child(false);
    m_doc_paned.set_shrink_start_child(false);
    m_doc_paned.set_shrink_end_child(false);
    m_doc_paned.set_position(330);
    m_doc_paned.set_vexpand(true);
    m_editor_box.append(m_doc_paned);

    m_doc_stack.set_transition_type(Gtk::StackTransitionType::CROSSFADE);
    m_doc_stack.add(m_welcome, "welcome");
    m_doc_stack.add(m_editor_box, "editor");
    m_stack.add(m_doc_stack, "document", "Script");
}

void Shell::build_pages() {  // zone: the pattern pages
    // Page 0 (s002, milestone 1) -- the Inventory: Mage's first own surface,
    // first so Mage opens on it. The Cairn demo pages follow until they go.
    build_inventory_page();

    // s007 -- milestone 6: mastery first (the other pages read it), then the
    // Concepts page.
    build_concepts_page();
    build_tracks_page();   // s009

    // s004 -- milestone 3: the recipes, between the tools and the script.
    build_grimoire_page();

    // The Document page (the document-lifecycle stone).
    build_document_page();

    // s013 -- the flow editor: draw the pipeline, Mage writes the bash.
    build_flow_page();

    // s008 -- milestone 7: scripts that run on their own.
    build_triggers_page();

    // s021 -- history as a journal, and Claude as tutor.
    build_journal_page();

}



Glib::RefPtr<Gio::Menu> Shell::build_menu() {  // zone: hamburger model
    auto menu = Gio::Menu::create();

    // s002: the document-lifecycle stone's File section. Save / Save As /
    // Close grey out while no document is open (set_closed, core::doc_actions).
    auto file = Gio::Menu::create();
    file->append("New", "win.new");
    file->append("Open\u2026", "win.open");
    m_recents_menu = Gio::Menu::create();
    file->append_submenu("Open recent", m_recents_menu);
    menu->append_section(file);
    auto keep = Gio::Menu::create();
    keep->append("Save", "win.save");
    keep->append("Save As\u2026", "win.save-as");
    keep->append("Close", "win.close");
    menu->append_section(keep);

    // s046: Undo / Redo, re-labelled live ("Undo Delete “Jade”") and greyed
    // when there is nothing to do -- update_undo_ui() owns this section.
    m_edit_menu = Gio::Menu::create();
    m_edit_menu->append("Undo", "win.undo");
    m_edit_menu->append("Redo", "win.redo");
    menu->append_section(m_edit_menu);

    auto view = Gio::Menu::create();
    view->append("Hints drawer", "win.toggle-left-drawer");
    view->append("Report drawer", "win.toggle-right-drawer");
    menu->append_section(view);

    // s005: the run panel's verbs, so their keys show in the menu too.
    auto run = Gio::Menu::create();
    run->append("Check", "win.run-check");
    run->append("Run in sandbox", "win.run-sandbox");
    run->append("Run in folder\u2026", "win.run-folder");
    run->append("Stop", "win.run-stop");
    run->append("Run it on a trigger\u2026", "win.run-trigger");   // s008
    run->append("Open as flow", "win.open-as-flow");                  // s017
    menu->append_section(run);

    // s006: the planner's settings.
    auto claude = Gio::Menu::create();
    claude->append("Claude API key\u2026", "win.api-key");
    menu->append_section(claude);

    auto diag = Gio::Menu::create();
    diag->append("Dump registry", "win.dump-registry");
    menu->append_section(diag);

    auto app = Gio::Menu::create();
    app->append("About Mage", "win.about");
    app->append("Quit", "win.quit");
    menu->append_section(app);
    return menu;
}



// ─────────────────────────────────────────────────────────────────────────────

// The Inventory page (s002, milestone 1). The catalog comes out of the
// gresource as bytes and is parsed by the model (the seam: the model never
// touches Gio). A catalog that fails to parse is a build mistake -- the
// selftest validates the same file -- but it still says so on the page
// rather than opening on an empty list.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_inventory_page() {  // zone: the Inventory page
    std::string error;
    try {
        auto bytes = Gio::Resource::lookup_data_global("/io/github/scott8420/Mage/catalog.json");
        gsize size = 0;
        const auto* data = static_cast<const char*>(bytes->get_data(size));
        if (auto cat = model::parse_catalog(std::string(data, size), error)) m_catalog = std::move(*cat);
    } catch (const Glib::Error& e) {
        error = e.what();
    }
    if (auto lg = log::get(log::Area::Inventory)) {
        if (error.empty()) lg->info("catalog: {} tools in {} categories", m_catalog.tools.size(),
                                    m_catalog.categories.size());
        else lg->error("catalog: {}", error);
    }

    m_inventory_page.on_rescan  = [this] { rescan_inventory(); };
    m_inventory_page.on_install = [this](const std::string& tool, const std::string& pkg) {
        on_install_tool(tool, pkg);
    };
    m_stack.add(m_inventory_page, "inventory", "Inventory");
    rescan_inventory();   // at startup (REQUIREMENTS: startup, after an install, on demand)
    if (!error.empty()) m_inventory_page.set_status("The catalog did not load: " + error, false);
}

// ─────────────────────────────────────────────────────────────────────────────
// s002b -- the look's sidebar (docs/the-look.md). One row per NavEntry: a
// section header (not selectable, .section-row) or an item (icon + title).
// Picking an item shows its page; the window takes its tint.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_nav() {  // zone: the look's sidebar
    const auto nav = core::look::mage_nav();
    if (const auto problems = core::look::lint(nav); !problems.empty())
        if (auto lg = log::get(log::Area::Shell))
            for (const auto& p : problems) lg->warn("nav: {}", p);

    m_nav_pane.add_css_class("sidebar-pane");
    m_nav_pane.set_size_request(200, -1);
    auto brand = Gtk::make_managed<Gtk::Label>("Mage");
    brand->add_css_class("sidebar-brand");
    brand->set_xalign(0.0f);
    m_nav_pane.append(*brand);

    m_nav_list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_nav_list.set_vexpand(true);
    for (const auto& e : nav) {
        auto row = Gtk::make_managed<Gtk::ListBoxRow>();
        if (e.section) {
            auto l = Gtk::make_managed<Gtk::Label>(e.title);
            l->add_css_class("sidebar-section");
            l->set_xalign(0.0f);
            row->set_child(*l);
            row->set_selectable(false);
            row->set_activatable(false);
            row->add_css_class("section-row");
        } else {
            auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
            auto icon = Gtk::make_managed<Gtk::Image>();
            icon->set_from_icon_name(e.icon);
            box->append(*icon);
            auto l = Gtk::make_managed<Gtk::Label>(e.title);
            l->set_xalign(0.0f);
            box->append(*l);
            row->set_child(*box);
        }
        m_nav_list.append(*row);
        m_nav_ids.push_back(e.section ? std::string{} : e.id);
        m_nav_tints.push_back(e.tint);
    }
    m_nav_list.signal_row_selected().connect([this](Gtk::ListBoxRow* row) {
        if (m_nav_painting || !row) return;
        const auto i = static_cast<std::size_t>(row->get_index());
        if (i < m_nav_ids.size() && !m_nav_ids[i].empty()) on_nav(m_nav_ids[i]);
    });
    m_nav_pane.append(m_nav_list);
}

void Shell::on_nav(const std::string& id) {  // handler: a sidebar row -> its page
    if (m_stack.get_child_by_name(id)) m_stack.set_visible_child(id);   // sync_nav follows
}

void Shell::sync_nav() {  // helper: the page showing -> the row + the tint
    const std::string page = m_stack.get_visible_child_name();
    for (std::size_t i = 0; i < m_nav_ids.size(); ++i) {
        if (m_nav_ids[i] != page) continue;
        m_nav_painting = true;
        if (auto* row = m_nav_list.get_row_at_index(static_cast<int>(i))) m_nav_list.select_row(*row);
        m_nav_painting = false;
        const std::string tint = "tint-" + m_nav_tints[i];
        if (tint != m_tint) {
            if (!m_tint.empty()) remove_css_class(m_tint);
            add_css_class(tint);
            m_tint = tint;
        }
        return;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// s004 -- the Recipes page (the Grimoire's curated spells). Same shape as the
// catalog: bytes from the gresource, parsed by the model.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_grimoire_page() {  // zone: the Recipes page
    std::string error;
    try {
        auto bytes = Gio::Resource::lookup_data_global("/io/github/scott8420/Mage/recipes.json");
        gsize size = 0;
        const auto* data = static_cast<const char*>(bytes->get_data(size));
        if (auto g = model::parse_grimoire(std::string(data, size), error)) m_grimoire_data = std::move(*g);
    } catch (const Glib::Error& e) {
        error = e.what();
    }
    if (auto lg = log::get(log::Area::Inventory)) {
        if (error.empty()) lg->info("recipes: {}", m_grimoire_data.recipes.size());
        else lg->error("recipes: {}", error);
    }
    m_grimoire.on_install = [this](const std::string& tool, const std::string& pkg) { on_install_tool(tool, pkg); };
    m_grimoire.on_open_script = [this](const std::string& text) { on_open_script(text); };
    m_grimoire.on_open_flow = [this](const std::string& text, const std::string& title) { on_open_as_flow(text, 0, title); };

    // s006 -- milestone 5: my recipes (kept plans) first, and the planner.
    const std::filesystem::path data = std::filesystem::path(Glib::get_user_data_dir()) / "mage";
    m_my_recipes_file = (data / "grimoire" / "mine.json").string();
    m_plan_settings_file = (std::filesystem::path(Glib::get_user_config_dir()) / "mage" / "planner.json").string();
    m_plan_model = model::load_plan_model(m_plan_settings_file);
    auto mine = model::load_user_recipes(m_my_recipes_file);
    for (auto& r : mine) r.category = "mine";
    std::erase_if(mine, [this](const model::Recipe& r) { return m_grimoire_data.find(r.id) != nullptr; });
    m_grimoire_data.recipes.insert(m_grimoire_data.recipes.begin(), mine.begin(), mine.end());
    m_planner = std::make_unique<ApiPlanner>();
    keyring::lookup([this](bool ok, const std::string& key, const std::string& why) {
        if (ok && !key.empty()) { m_api_key = key; m_key_source = "keyring"; return; }
        if (const char* env = std::getenv("ANTHROPIC_API_KEY"); env && *env) {
            m_api_key = env;
            m_key_source = "environment";
        }
        if (!ok)
            if (auto lg = log::get(log::Area::Run)) lg->warn("keyring: {}", why);
    });
    m_grimoire.on_plan   = [this](const std::string& ask) { on_plan(ask); };
    m_grimoire.on_keep   = [this](const std::string& id) { on_keep_recipe(id); };
    m_grimoire.on_forget = [this](const std::string& id) { on_forget_recipe(id); };
    m_grimoire.set_grimoire(&m_grimoire_data);
    // s007: Teach / Just do it per recipe, and the links to the lessons.
    m_grimoire.teaching = [this](const std::string& task) { return m_mastery.teach(task); };
    m_grimoire.on_teach = [this](const std::string& task, bool teach) {
        m_mastery.set_teach(task, teach);
        save_mastery();
    };
    m_grimoire.on_concept = [this](const std::string& id) { show_concept(id); };
    m_grimoire.set_mastery(&m_mastery);
    m_stack.add(m_grimoire, "grimoire", "Recipes");
}

// ─────────────────────────────────────────────────────────────────────────────
// s007 -- milestone 6: the teaching layer (docs/teaching-layer.md). The
// Concepts page, and the mastery every page reads: which ideas the person
// knows, and which tasks are in Just do it.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_concepts_page() {  // zone: the Concepts page
    m_mastery_file = (std::filesystem::path(Glib::get_user_data_dir()) / "mage" / "mastery.json").string();
    m_mastery = model::load_mastery(m_mastery_file);
    m_concepts = std::make_unique<ConceptsPage>("shell.concepts.page");
    m_concepts->set_mastery(&m_mastery);
    m_concepts->on_seen = [this](const std::string& id) {
        const bool before = m_mastery.concepts.count(id) && m_mastery.concepts.at(id).seen;
        m_mastery.saw(id);
        if (!before) save_mastery();
    };
    m_concepts->on_say = [this](const std::string& id, int said) {
        m_mastery.say(id, said);
        save_mastery();
    };
    m_concepts->on_try = [this](const std::string& text) { on_open_script(text); };
    m_stack.add(*m_concepts, "concepts", "Concepts");
}

void Shell::build_tracks_page() {  // zone: the Tracks page (s009)
    m_tracks_page = std::make_unique<TracksPage>("shell.tracks.page");
    m_tracks_page->set_mastery(&m_mastery);
    m_tracks_page->on_concept = [this](const std::string& id) { show_concept(id); };
    m_tracks_page->on_try_script = [this](const std::string& key, const std::string& script) {
        m_pending_step = key;
        on_open_script(script);
    };
    m_tracks_page->on_try_recipe = [this](const std::string& key, const std::string& recipe) {
        m_pending_step = key;
        m_stack.set_visible_child("grimoire");
        m_grimoire.select(recipe);
    };
    m_tracks_page->on_try_trigger = [this](const std::string& key, const std::string& script) {
        m_pending_trigger_step = key;
        if (!m_triggers_page) return;
        m_stack.set_visible_child("triggers");
        m_triggers_page->new_from("Back up Mage's settings", script);
    };
    m_tracks_page->on_mark = [this](const std::string& key, bool done) {
        if (done) m_mastery.steps.insert(key);
        else      m_mastery.steps.erase(key);
        save_mastery();
    };
    m_stack.add(*m_tracks_page, "tracks", "Tracks");
}

void Shell::build_journal_page() {  // zone: the Journal page (s021)
    m_logbook_file = (std::filesystem::path(Glib::get_user_data_dir()) / "mage" / "journal.json").string();
    m_logbook = model::load_logbook(m_logbook_file);
    m_journal_page = std::make_unique<JournalPage>("shell.journal.page");
    m_journal_page->set_colour(&m_inventory, look::enabled());
    m_journal_page->set_logbook(&m_logbook);
    m_journal_page->on_note = [this](const std::string& id, const std::string& note) {
        if (model::log_note(m_logbook, id, note)) save_logbook();
    };
    m_journal_page->on_open_script = [this](const std::string& id) {
        if (const auto* e = m_logbook.find(id)) on_open_script(e->script);
    };
    m_journal_page->on_open_flow = [this](const std::string& id) {
        const auto* e = m_logbook.find(id);
        if (!e || !m_flow_page) return;
        std::string err;
        if (auto f = model::parse_flow(e->flow, err)) {
            m_stack.set_visible_child("flow");
            m_flow_page->open_from(*f, "From the journal: “" + e->title + "” as it last ran.");
        } else {
            show_error("This flow could not be opened", err);
        }
    };
    m_journal_page->on_ask = [this](const std::string& id) {
        if (const auto* e = m_logbook.find(id))
            on_open_script(e->script, [this] { if (m_run) m_run->ask_tutor(); });
    };
    m_journal_page->on_forget = [this](const std::string& id) {
        if (model::log_forget(m_logbook, id)) save_logbook();
    };
    m_stack.add(*m_journal_page, "journal", "Journal");

    // Every real run lands in the journal.
    if (m_run) {
        m_run->on_ran = [this](const model::RunRecord& r, const std::string& script) {
            journal_ran(r.title, script, "", r.exit_code, r.signaled, r.signal, r.sandbox);
        };
        m_run->on_ask = [this](const std::string& script, const std::string& q) { return on_ask_tutor(script, q); };
        m_run->on_cancel_ask = [this] { if (m_planner) m_planner->cancel(); };
        m_run->on_keep = [this](const std::string& script, const std::string& text) {
            const auto now = static_cast<std::int64_t>(std::time(nullptr));
            const std::string id = model::log_entry(m_logbook, core::doc_display_name(m_doc), script, now);
            const bool ok = !id.empty() && model::log_append(m_logbook, id, text);
            if (ok) save_logbook();
            m_run->tutor_kept(ok);
        };
    }
    if (m_flow_page)
        m_flow_page->on_ran = [this](const std::string& title, const std::string& script, const std::string& flow,
                                     int code, bool signaled, int signal, bool sandbox) {
            journal_ran(title, script, flow, code, signaled, signal, sandbox);
        };
}

void Shell::journal_ran(const std::string& title, const std::string& script, const std::string& flow, int exit_code,
                        bool signaled, int signal, bool sandbox) {  // helper
    model::LogRun r;
    r.title = title;
    r.script = script;
    r.from = flow.empty() ? "script" : "flow";
    r.flow = flow;
    r.when = static_cast<std::int64_t>(std::time(nullptr));
    r.exit_code = exit_code;
    r.signaled = signaled;
    r.signal = signal;
    r.sandbox = sandbox;
    if (!model::log_run(m_logbook, r).empty()) save_logbook();
}

void Shell::save_logbook() {  // helper
    if (!m_logbook_file.empty() && !model::save_logbook(m_logbook_file, m_logbook))
        if (auto lg = log::get(log::Area::Io)) lg->warn("journal: could not save '{}'", m_logbook_file);
    if (m_journal_page) m_journal_page->refresh();
}

void Shell::show_concept(const std::string& id) {  // handler
    if (!m_concepts) return;
    m_stack.set_visible_child("concepts");
    m_concepts->show(id);
}

void Shell::save_mastery() {  // helper
    if (!m_mastery_file.empty() && !model::save_mastery(m_mastery_file, m_mastery))
        if (auto lg = log::get(log::Area::Io)) lg->warn("mastery: could not save '{}'", m_mastery_file);
    if (m_concepts) m_concepts->refresh();
    if (m_tracks_page) m_tracks_page->refresh();
    m_grimoire.sync_teaching();
    sync_doc_teaching();
    if (m_run) m_run->sync_teaching();
}

std::string Shell::doc_task() const {  // helper
    return "file:" + m_doc.path;
}

void Shell::sync_doc_teaching() {  // helper
    if (!m_doc_teach || !m_script) return;
    const std::string task = doc_task();
    const bool teach = m_mastery.teach(task);
    if (!m_doc_revealed.empty() && m_doc_revealed != task) m_doc_revealed.clear();   // another script now
    m_script->legend().set_visible(teach || m_doc_revealed == task);   // the colour key teaches too
    m_doc_teach->set(teach, m_doc_revealed == task,
                     model::concepts_in(m_script->text(), m_script->runs()),
                     [this](const std::string& id) { return m_mastery.known(id); });
    if (m_run) m_run->sync_teaching();
}

// ─────────────────────────────────────────────────────────────────────────────
// s008 -- milestone 7: triggers (docs/triggers.md). The page keeps the
// triggers and talks to the user's systemd; the Shell hands it the paths and
// the Script page's script.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::build_triggers_page() {  // zone: the Triggers page
    m_triggers_page = std::make_unique<TriggersPage>("shell.triggers.page", &m_inventory, look::enabled());
    m_triggers_page->script_source = [this]() -> std::pair<std::string, std::string> {
        if (!m_doc.open) return {"", ""};
        return {core::doc_display_name(m_doc), m_doc_view.get_buffer()->get_text(true)};
    };
    m_triggers_page->on_concept = [this](const std::string& id) { show_concept(id); };
    m_triggers_page->on_installed = [this](const std::string&) {
        if (m_pending_trigger_step.empty()) return;
        m_mastery.steps.insert(m_pending_trigger_step);   // s009: the backup track's last step
        m_pending_trigger_step.clear();
        save_mastery();
    };
    const std::filesystem::path data = std::filesystem::path(Glib::get_user_data_dir()) / "mage";
    m_triggers_page->set_paths((data / "triggers.json").string(), (data / "triggers").string(),
                               (std::filesystem::path(Glib::get_user_config_dir()) / "systemd" / "user").string(),
                               Glib::get_home_dir());
    m_stack.add(*m_triggers_page, "triggers", "Triggers");
}

void Shell::on_new_trigger() {  // handler
    if (!m_triggers_page) return;
    m_stack.set_visible_child("triggers");
    m_triggers_page->new_from_script();
}

void Shell::build_flow_page() {  // zone: the Flow page (s013, F2)
    std::string error;
    try {
        auto bytes = Gio::Resource::lookup_data_global("/io/github/scott8420/Mage/nodes.json");
        gsize size = 0;
        const auto* data = static_cast<const char*>(bytes->get_data(size));
        if (auto lib = model::parse_node_library(std::string(data, size), &m_catalog, error)) m_nodes = std::move(*lib);
    } catch (const Glib::Error& e) {
        error = e.what();
    }
    if (auto lg = log::get(log::Area::Inventory)) {
        if (error.empty()) lg->info("flow boxes: {}", m_nodes.defs.size());
        else lg->error("flow boxes: {}", error);
    }
    // s022: a person's own boxes, same format, in ~/.local/share/mage/boxes/*.json.
    std::string box_problems;
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::path(Glib::get_user_data_dir()) / "mage" / "boxes";
        std::error_code ec;
        std::vector<fs::path> files;
        for (const auto& f : fs::directory_iterator(dir, ec))
            if (f.path().extension() == ".json") files.push_back(f.path());
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            std::ifstream in(f);
            std::stringstream ss;
            ss << in.rdbuf();
            std::string e;
            auto more = model::parse_node_library(ss.str(), &m_catalog, e);
            if (!more && e.find("is not in the catalog") != std::string::npos)
                more = model::parse_node_library(ss.str(), nullptr, e);   // a program Mage does not know: no Install for it
            if (!more) { box_problems += f.filename().string() + ": " + e + "\n"; continue; }
            for (auto& d : more->defs) d.yours = true;
            std::vector<std::string> skipped;
            model::merge_node_library(m_nodes, *more, skipped);
            for (const auto& id : skipped)
                box_problems += f.filename().string() + ": \"" + id + "\" is already a box; skipped\n";
            if (auto lg = log::get(log::Area::Inventory)) lg->info("your boxes: {} from {}", more->defs.size(), f.string());
        }
        if (!box_problems.empty())
            if (auto lg = log::get(log::Area::Inventory)) lg->warn("your boxes: {}", box_problems);
    }
    m_flow_page = std::make_unique<FlowPage>("shell.flow.page", &m_inventory, look::enabled());
    m_flow_page->on_install = [this](const std::string& tool, const std::string& pkg) { on_install_tool(tool, pkg); };
    m_flow_page->on_open_script = [this](const std::string& text) { on_open_script(text); };
    m_flow_page->on_concept = [this](const std::string& id) { show_concept(id); };
    m_flow_page->on_journal = [this] { update_undo_ui(); };
    m_flow_page->teaching = [this](const std::string& task) { return m_mastery.teach(task); };
    m_flow_page->on_teach = [this](const std::string& task, bool teach) {
        m_mastery.set_teach(task, teach);
        save_mastery();
    };
    m_flow_page->set_mastery(&m_mastery);
    m_flow_page->set_sandbox((std::filesystem::path(Glib::get_user_cache_dir()) / "mage" / "sandbox").string());
    m_flow_page->set_library(&m_nodes);
    m_flow_page->set_box_problems(box_problems);
    try {   // F5: the example flows
        auto bytes = Gio::Resource::lookup_data_global("/io/github/scott8420/Mage/flow-examples.json");
        gsize size = 0;
        const auto* data = static_cast<const char*>(bytes->get_data(size));
        std::string err;
        if (auto ex = model::parse_flow_examples(std::string(data, size), err)) m_flow_page->set_examples(std::move(*ex));
        else if (auto lg = log::get(log::Area::Inventory)) lg->error("flow examples: {}", err);
    } catch (const Glib::Error& e) {
        if (auto lg = log::get(log::Area::Inventory)) lg->error("flow examples: {}", e.what());
    }
    m_stack.add(*m_flow_page, "flow", "Flow");
    // Undo / Redo say what they would do on the page that shows.
    m_stack.property_visible_child_name().signal_changed().connect([this] { update_undo_ui(); });
}

}  // namespace mage
