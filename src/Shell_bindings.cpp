#include "Shell.hpp"
#include "Log.hpp"
#include "core/Recents.hpp"

#include <giomm/simpleactiongroup.h>
#include <gtkmm/eventcontrollerkey.h>
#include <glibmm/variant.h>

#include <filesystem>

// Shell_bindings.cpp -- BINDINGS. What's wired to what: the win.* actions, the
// parameterised recents action group, and (where a keystroke must survive focus)
// accelerators. No slot bodies here -- those are handlers; this file only wires.

namespace mage {

void Shell::bind_actions() {  // bindings: actions + recents group
    // Plain win.* actions -> handler bodies (Shell_handlers.cpp).
    // s002 -- the document-lifecycle stone. Keys come from core::shortcut_registry.
    add_action("new",     sigc::mem_fun(*this, &Shell::on_new));
    add_action("open",    sigc::mem_fun(*this, &Shell::on_open));
    add_action("save",    sigc::mem_fun(*this, &Shell::on_save));
    add_action("save-as", sigc::mem_fun(*this, &Shell::on_save_as));
    add_action("close",   sigc::mem_fun(*this, &Shell::on_close));
    add_action("dump-registry", sigc::mem_fun(*this, &Shell::on_dump_registry));
    add_action("about",         sigc::mem_fun(*this, &Shell::on_about));
    add_action("shortcuts",     sigc::mem_fun(*this, &Shell::on_shortcuts));
    add_action("quit",          [this]() { close(); });
    add_action("toggle-left-drawer",  sigc::mem_fun(*this, &Shell::on_toggle_left_drawer));
    add_action("toggle-right-drawer", sigc::mem_fun(*this, &Shell::on_toggle_right_drawer));
    // s005: the run panel. Greyed with the other document commands (set_closed).
    add_action("run-check",   [this] { on_run("check"); });
    add_action("run-sandbox", [this] { on_run("sandbox"); });
    add_action("run-folder",  [this] { on_run("folder"); });
    add_action("run-stop",    [this] { on_run("stop"); });
    // s006: the planner's key and model.
    add_action("api-key",     [this] { on_api_key(""); });
    add_action("run-trigger", [this] { on_new_trigger(); });   // s008
    add_action("open-as-flow", [this] {   // s017: the pipeline under the cursor, as boxes
        if (!m_doc.open) return;
        auto buf = m_doc_view.get_buffer();
        const std::size_t at = buf->get_text(buf->begin(), buf->get_insert()->get_iter(), true).bytes();
        on_open_as_flow(buf->get_text(true), at, core::doc_display_name(m_doc));
    });

    // Recents: a "recents" action group with a PARAMETERISED open verb --
    // recents.open(<path>) carries each entry's path as its target, so one
    // action serves every menu row (CANON/Curvz: the proven parameterised-action
    // shape). clear is held so rebuild_recents_menu can grey it when empty.
    auto group = Gio::SimpleActionGroup::create();
    group->add_action_with_parameter(
        "open", Glib::Variant<Glib::ustring>::variant_type(),
        [this](const Glib::VariantBase& param) {
            const std::string p =
                Glib::VariantBase::cast_dynamic<Glib::Variant<Glib::ustring>>(param).get();
            on_recent_open(p);
        });
    m_recents_clear = Gio::SimpleAction::create("clear");
    m_recents_clear->signal_activate().connect(
        [this](const Glib::VariantBase&) { on_recent_clear(); });
    group->add_action(m_recents_clear);
    insert_action_group("recents", group);

    // Now that the group exists, load the persisted list (prunes stale folders).
    m_recents = core::load_recents(m_recents_file);
    if (auto lg = log::get(log::Area::Recents))
        lg->info("loaded {} recent(s) from '{}'", m_recents.size(), m_recents_file);

    // ── s046: the undo stone ────────────────────────────────────────────────
    // Undo / Redo are held so update_undo_ui can grey them. (s002b: the
    // Stones demo page and its verbs are gone; the journal waits for Mage's
    // first write.)
    m_act_undo = add_action("undo", sigc::mem_fun(*this, &Shell::on_undo));
    m_act_redo = add_action("redo", sigc::mem_fun(*this, &Shell::on_redo));

    // The model <-> journal <-> UI wiring. The store asks the journal whether
    // the door is open (the one-door guard); the journal reads the selection
    // and tells the UI when Undo / Redo change; the store's changes repaint.
    m_stones.set_door([this] { return m_journal.open(); });
    m_journal.set_selection_source([this] {
        return m_sel.empty() ? std::vector<std::string>{} : std::vector<std::string>{m_sel};
    });
    m_journal.set_on_change([this] { update_undo_ui(); });

    // ── Ctrl+Z from ANYWHERE but a text box ─────────────────────────────────
    // NOT an accelerator: a set_accels_for_action chord fires before the
    // focused widget, so it would take Ctrl+Z away from every Entry and
    // TextView (jot s016c met that with Ctrl+Delete). Instead the WINDOW
    // hears it in the BUBBLE phase -- only keys nothing else took -- and lets
    // a text box keep its own even when it had nothing to undo. Binding undo
    // to one widget's focus is the other trap: after a menu closes, or the
    // focused row is rebuilt away, the keyboard is nowhere and Ctrl+Z is dead
    // (jot s046a: "undo a delete" did nothing). The registry carries these as
    // doc-only rows for that reason.
    auto keys = Gtk::EventControllerKey::create();
    keys->signal_key_pressed().connect(
        [this](guint keyval, guint, Gdk::ModifierType state) {
            const auto mods = state & (Gdk::ModifierType::CONTROL_MASK |
                                       Gdk::ModifierType::SHIFT_MASK |
                                       Gdk::ModifierType::ALT_MASK);
            const auto CTRL  = Gdk::ModifierType::CONTROL_MASK;
            const auto SHIFT = Gdk::ModifierType::SHIFT_MASK;
            const char* act = nullptr;
            if ((keyval == GDK_KEY_z || keyval == GDK_KEY_Z) && mods == CTRL)               act = "win.undo";
            else if ((keyval == GDK_KEY_z || keyval == GDK_KEY_Z) && mods == (CTRL | SHIFT)) act = "win.redo";
            else if ((keyval == GDK_KEY_y || keyval == GDK_KEY_Y) && mods == CTRL)          act = "win.redo";
            // Esc closes an open drawer -- and ONLY when one is open, so Esc is
            // never taken from anything else (a popover, an entry) otherwise.
            if (keyval == GDK_KEY_Escape && mods == Gdk::ModifierType{} && m_drawers.scrim()) {
                on_close_drawers();
                return true;
            }
            if (!act || focus_is_text()) return false;
            if (auto lg = log::get(log::Area::Shell)) lg->info("window key -> {}", act);
            activate_action(act);   // the FULL name: "undo" alone would do nothing
            return true;
        }, false);
    add_controller(keys);
    update_undo_ui();
}

}  // namespace mage
