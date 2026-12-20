#pragma once
#include "widgets/Widgets.hpp"
#include "core/Stones.hpp"   // s046: the undo stone's demo model + journal
#include "core/Drawers.hpp"  // the edge-drawer stone: which one is open
#include "core/Document.hpp" // s002: the document-lifecycle stone
#include "WelcomePage.hpp"
#include "InventoryPage.hpp"   // s002: milestone 1, the catalog x this machine
#include "PackageKit.hpp"
#include "ScriptView.hpp"   // s003: the editor coloured by owner
#include "RunPanel.hpp"     // s005: Check / Run under the editor
#include "Planner.hpp"      // s006: asking Claude for a plan
#include "model/Plan.hpp"
#include "model/Concept.hpp"   // s007: the teaching layer
#include "ConceptsPage.hpp"
#include "TeachBar.hpp"
#include "TriggersPage.hpp"   // s008: triggers
#include "TracksPage.hpp"     // s009: lesson tracks
#include "JournalPage.hpp"    // s021: history as a journal
#include "model/Logbook.hpp"
#include "model/Tutor.hpp"
#include "FlowPage.hpp"       // s013: the flow editor (F2, a stack)
#include "model/Flow.hpp"
#include "GrimoirePage.hpp"  // s004: recipes + wizard
#include "model/Recipe.hpp"
#include "model/Catalog.hpp"
#include "model/Inventory.hpp"

#include <gtkmm/applicationwindow.h>
#include <giomm/menu.h>
#include <giomm/simpleaction.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// Shell -- the app window, AND the split-class exemplar.
//
// This class is split across multiple TUs by CATEGORY OF CODE, not by feature
// (CANON: "vocabulary first, file layout second" + "the header is the index").
// The split costs ~nothing while the parts are small; retrofitting it after a
// class grows to thousands of lines is a multi-session migration, so the
// structure is installed on day one. The header below IS the index -- every
// method carries a trailing `// category: ...` tag naming the file its body
// lives in. Read the tag, open that file.
//
// Vocabulary
// ----------
//   Zones    -- construction of named regions: the window frame, header,
//               sidebar+stack, the pattern pages, the menu model.
//               File: src/Shell_zones.cpp
//   Bindings -- what's wired to what: Gio actions, the recents action group,
//               accelerators.  File: src/Shell_bindings.cpp
//   Handlers -- slot bodies (on_*): what a user action actually does.
//               File: src/Shell_handlers.cpp
//   Helpers  -- reusable sync/orchestration called from zones/bindings/handlers.
//               File: src/Shell_helpers.cpp
//   Glue     -- what stays in Shell.cpp: the ctor + build_ui() (the ordered
//               construct -> name/register -> bind pass).
//
// Finding things
// --------------
//   "Where is the window built?"        -> Shell_zones.cpp    (build_shell)
//   "Where are actions registered?"     -> Shell_bindings.cpp (bind_actions)
//   "What does 'Dump registry' do?"     -> Shell_handlers.cpp (on_dump_registry)
//   "Where does the recents list sync?" -> Shell_helpers.cpp  (note_recent / rebuild_*)
//   "Where are the drawers built?"     -> Shell_zones.cpp    (build_drawers)
//   "What opens / closes a drawer?"    -> Shell_handlers.cpp (on_toggle_*_drawer)
//                                          + Shell_helpers.cpp (apply_drawers)
//   "What does File > Close do?"       -> Shell_handlers.cpp (on_close)
//                                          + Shell_helpers.cpp (confirm_discard / set_closed)
//   "Where is the welcome page built?" -> Shell_zones.cpp    (build_document_page)
//                                          + WelcomePage.cpp
//   "Where is the Inventory page built?" -> Shell_zones.cpp  (build_inventory_page)
//                                          + InventoryPage.cpp (the renderer)
//   "What does Rescan / Install do?"   -> Shell_helpers.cpp  (rescan_inventory)
//                                          + Shell_handlers.cpp (on_install_tool)
//   "Where does Ctrl+Z go?"             -> Shell_bindings.cpp (the window's undo keys)
//                                          + Shell_handlers.cpp (on_undo / on_redo)
// ─────────────────────────────────────────────────────────────────────────────
namespace mage {

class AboutWindow;
class ShortcutsDialog;

class Shell : public Gtk::ApplicationWindow {
public:
    Shell();
    ~Shell() override;

    void build_ui();                             // category: glue


private:
    // ── zones ──────────────────────────────────────────────────────────────
    void build_shell();                          // category: zone: window + sidebar + stack
    void build_pages();                          // category: zone: the pattern pages
    Glib::RefPtr<Gio::Menu> build_menu();        // category: zone: hamburger model
    void build_drawers();                        // category: zone: overlay + two edge drawers, tabs, scrim
    void build_nav();                            // category: zone: s002b -- the look's sidebar, from core::look::mage_nav()

    // ── bindings ───────────────────────────────────────────────────────────
    void bind_actions();                         // category: bindings: actions + recents group

    // ── handlers ───────────────────────────────────────────────────────────
    // s002 -- the document-lifecycle stone. Nothing that would lose unsaved
    // work happens without "Save changes?" first (confirm_discard).
    void on_new();                               // category: handler: an empty, untitled document
    void on_open();                              // category: handler: pick a file -> open it
    void on_save();                              // category: handler: to its file, or Save As if it has none
    void on_save_as();                           // category: handler: pick a name -> save there
    void on_close();                             // category: handler: "Save changes?", then the welcome page
    bool on_close_request() override;            // category: handler: the window's X / Quit -- unsaved? ask
    void on_recent_open(const std::string& p);   // category: handler: open a recent (parameterised)
    void on_recent_clear();                      // category: handler: empty the recents list
    void on_dump_registry();                     // category: handler: print the live widget tree
    void on_about();                             // category: handler: open the About window (dialog-lifetime exemplar)
    void on_shortcuts();   // handler: open the keyboard reference (renders from core::shortcut_registry)
    // s046 -- the undo stone. Every verb on the Undo page goes through the
    // journal (core/Undo.hpp); nothing on it writes the model any other way.
    void on_undo();                              // category: handler: Ctrl+Z / menu / button
    void on_redo();                              // category: handler: Ctrl+Shift+Z, Ctrl+Y / menu / button
    // The edge-drawer stone. core::Drawers decides; apply_drawers paints.
    void on_toggle_left_drawer();                // category: handler: tab / F9 / menu
    void on_toggle_right_drawer();               // category: handler: tab / Shift+F9 / menu
    void on_close_drawers();                     // category: handler: scrim click / Esc
    // s002 -- milestone 1. Install goes to PackageKit; not a journal verb.
    void on_install_tool(const std::string& tool, const std::string& package);   // category: handler
    void on_open_script(const std::string& text, std::function<void()> then = {});   // category: handler: s004 -- a recipe's script -> a new, unsaved Script
    void on_run(const std::string& what);        // category: handler: s005 -- F7 check, F5 sandbox, Shift+F5 stop, menu
    void on_plan(const std::string& ask);        // category: handler: s006 -- Describe it -> Claude's plan -> a recipe
    void on_keep_recipe(const std::string& id);  // category: handler: s006 -- a planned recipe becomes one of mine
    void on_forget_recipe(const std::string& id);   // category: handler: s006 -- remove one of mine (asks)
    void on_api_key(const std::string& note);    // category: handler: s006 -- the API key + model window
    void save_my_recipes();                      // category: helper: s006 -- the "mine" recipes to disk
    void on_nav(const std::string& id);          // category: handler: s002b -- a sidebar row -> its page + tint
    void sync_nav();                             // category: helper: the page showing -> the row selected + the window tint

    // ── helpers ────────────────────────────────────────────────────────────
    void note_recent(const std::string& path);   // category: helper: push onto the list + persist
    void rebuild_recents_menu();                  // category: helper: repaint the submenu
    std::string recents_file() const;             // category: helper: the XDG path (UI-side resolution)
    void build_document_page();                   // category: zone: s002 -- welcome | editor
    void open_document(const std::string& path);  // category: helper: read it, show it, note it
    bool save_to(const std::string& path);        // category: helper: write it, clean, note it
    void save_as_then(std::function<void()> then);        // category: helper: the Save As dialog, then `then`
    void confirm_discard(std::function<void()> then);     // category: helper: "Save changes?" before losing them
    void set_closed(bool closed);                 // category: helper: welcome page + greyed document commands
    void update_title();                          // category: helper: core::window_title
    void show_error(const std::string& heading, const std::string& detail);   // category: helper
    void update_undo_ui();                        // category: helper: Undo / Redo say what they would do, grey when nothing
    void apply_drawers();                         // category: helper: revealers + scrim from m_drawers
    void refresh_right_drawer();                  // category: helper: the report drawer refreshes on open
    bool focus_is_text() const;                   // category: helper: the keyboard is in a text box (its own Ctrl+Z)
    void build_inventory_page();                  // category: zone: s002 -- load the catalog, the Inventory page
    void rescan_inventory();                      // category: helper: $PATH + distro -> m_inventory -> the page
    void build_triggers_page();                   // category: zone: s008 -- the Triggers page
    void on_open_as_flow(const std::string& text, std::size_t at, const std::string& title);   // handler: s017 (F6)
    void on_new_trigger();                        // category: handler: s008 -- a trigger for the open script
    void build_tracks_page();                     // category: zone: s009 -- the Tracks page
    void build_journal_page();                    // category: zone: s021 -- the Journal page
    void journal_ran(const std::string& title, const std::string& script, const std::string& flow,
                     int exit_code, bool signaled, int signal, bool sandbox);   // helper: s021 -- a run lands in the journal
    void save_logbook();                          // category: helper: s021
    bool on_ask_tutor(const std::string& script, const std::string& question);   // handler: s021 -- Claude as tutor
    void build_concepts_page();                   // category: zone: s007 -- the Concepts page, mastery
    void show_concept(const std::string& id);     // category: handler: s007 -- a concept link anywhere
    void save_mastery();                          // category: helper: s007 -- mastery to disk, repaint
    void sync_doc_teaching();                     // category: helper: s007 -- the Script page's teach bar
    std::string doc_task() const;                 // category: helper: s007 -- "file:<path>" / "file:"
    void build_grimoire_page();                   // category: zone: s004 -- load the recipes, the Recipes page
    void build_flow_page();                       // category: zone: s013 -- load nodes.json, the Flow page
    bool flow_showing() const;                    // category: helper: s013 -- Undo / Redo belong to the Flow page

    // Titlebar: brand logo (start) + hamburger (end).
    widgets::Button     m_logo_button;   // frameless brand mark; opens About
    widgets::MenuButton m_menu_button;
    widgets::ToggleButton m_nav_toggle;   // s018b: hide / show the navigator (Scott)

    // Body: sidebar | stack (each pattern is a stack page).
    widgets::Box          m_body;      // horizontal
    widgets::StackSidebar m_sidebar;   // the plain shell (MAGE_LOOK=0)
    // s002b -- the look's sidebar: a frosted pane, the brand, a list built
    // from core::look::mage_nav(). Rows are parallel to m_nav (sections too).
    widgets::Box          m_nav_pane;
    widgets::ListBox      m_nav_list;
    std::vector<std::string> m_nav_ids;   // "" for a section row
    std::vector<std::string> m_nav_tints;
    std::string           m_tint;         // the window's current .tint-<name>
    bool                  m_nav_painting = false;
    widgets::Stack        m_stack;

    // Recents state (core data; UI holds it + resolves the path -- the seam).
    std::vector<std::string>        m_recents;
    std::string                     m_recents_file;
    Glib::RefPtr<Gio::Menu>         m_recents_menu;   // live submenu, rebuilt in place
    Glib::RefPtr<Gio::SimpleAction> m_recents_clear;  // held to toggle enabled state

    // s002 -- the document-lifecycle stone. The Document page is a stack of
    // two: the welcome page (nothing open) and the editor (the demo document,
    // a plain text file in a TextView, which keeps its own Ctrl+Z).
    core::DocState      m_doc;
    bool                m_quitting = false;    // "Save changes?" answered: really close now
    widgets::Stack      m_doc_stack;
    WelcomePage         m_welcome;
    widgets::ScrolledWindow m_doc_scroll;
    widgets::TextView   m_doc_view;
    widgets::Box        m_editor_box;   // s003: the legend over the editor
    widgets::Paned      m_doc_paned;    // s005: the editor over the run panel

    // s046 -- the undo stone. Declaration order matters: the store before the
    // journal that holds a reference to it.
    core::Stones       m_stones;
    core::StoneJournal m_journal{m_stones};
    std::string        m_sel;                  // the selected stone's id ("" = none)
    Glib::RefPtr<Gio::Menu>         m_edit_menu;   // Undo / Redo items, re-labelled live
    Glib::RefPtr<Gio::SimpleAction> m_act_undo, m_act_redo;

    // The edge-drawer stone. The overlay's base is the stack (not the sidebar),
    // so the drawers slide over the content and never reflow it. Stacking order
    // (bottom -> top): scrim, tabs, revealers -- an open drawer covers its tab.
    core::Drawers       m_drawers;
    widgets::Overlay    m_overlay;
    widgets::Box        m_scrim;
    widgets::Button     m_left_tab, m_right_tab;
    widgets::Revealer   m_left_drawer, m_right_drawer;
    widgets::Box        m_left_panel, m_right_panel;     // the drawer contents
    widgets::Label      m_right_report;                  // refreshed each time it opens

    // The About window: a hide-on-close singleton, built lazily on first open.
    std::unique_ptr<AboutWindow>    m_about;
    std::unique_ptr<ShortcutsDialog> m_shortcuts;   // shortcut registry's GTK consumer (same lifetime stone)

    // s002 -- milestone 1. The catalog before the inventory that points into
    // it; the page renders m_inventory by pointer.
    model::Catalog       m_catalog;
    model::Inventory     m_inventory;
    InventoryPage        m_inventory_page;
    // s004 -- milestone 3: the recipes (data) and the page that runs them.
    model::Grimoire      m_grimoire_data;
    GrimoirePage         m_grimoire;
    std::unique_ptr<Installer> m_installer;
    // s003 -- milestone 2. Colours m_doc_view by owner; after m_inventory,
    // which its hover reads.
    std::unique_ptr<ScriptView> m_script;
    // s005 -- milestone 4. Runs m_doc_view's script; after m_script, whose
    // guardrails it reads (so it is destroyed first).
    std::unique_ptr<RunPanel> m_run;
    // s006 -- milestone 5: the planner. The key comes from the keyring (or
    // ANTHROPIC_API_KEY) and is only ever held here, never written to a file.
    std::unique_ptr<Planner>  m_planner;
    std::string               m_api_key;
    std::string               m_key_source;     // "keyring", "environment" or ""
    std::string               m_plan_model;
    std::string               m_plan_settings_file, m_my_recipes_file;
    std::unique_ptr<Gtk::Window> m_key_window;
    // s007 -- milestone 6: the teaching layer. Mastery is loaded before the
    // pages that read it (build_concepts_page runs first).
    model::Mastery                m_mastery;
    std::string                   m_mastery_file;
    std::unique_ptr<ConceptsPage> m_concepts;
    std::unique_ptr<TeachBar>     m_doc_teach;
    std::string                   m_doc_revealed;   // the doc task "Explain this" was pressed for
    // s008 -- milestone 7: triggers.
    std::unique_ptr<TriggersPage> m_triggers_page;
    // s009 -- milestone 8: lesson tracks. A step's Try it leaves its key here;
    // the next clean run (or installed trigger) marks it done.
    std::unique_ptr<TracksPage>   m_tracks_page;
    std::string                   m_pending_step, m_pending_trigger_step;
    // s013 -- the flow editor (F2): the boxes (data) before the page that
    // points into them. The page keeps its own journal; Undo / Redo go to it
    // while it shows.
    model::NodeLibrary            m_nodes;
    std::unique_ptr<FlowPage>     m_flow_page;
    model::Logbook                m_logbook;        // s021
    std::string                   m_logbook_file;
    std::unique_ptr<JournalPage>  m_journal_page;
};

}  // namespace mage
