#include "Shell.hpp"
#include "core/TileText.hpp"
#include "core/Recents.hpp"
#include "Log.hpp"

#include <gtkmm/label.h>
#include <gtkmm/editable.h>
#include <gtkmm/textview.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>
#include <giomm/menuitem.h>
#include <glibmm/miscutils.h>
#include <glibmm/variant.h>

#include <gtkmm/alertdialog.h>
#include <gtkmm/filedialog.h>
#include <giomm/asyncresult.h>
#include <giomm/file.h>

#include <filesystem>

// Shell_helpers.cpp -- HELPERS. Reusable orchestration called from zones,
// bindings, and handlers: the recents seam (path resolution, persist, and the
// two-surface repaint).

namespace mage {

std::string Shell::recents_file() const {  // helper: XDG path (UI-side resolution)
    // The UI resolves the XDG dir (Glib here) and hands the core a plain path --
    // the core stays GTK-free (docs/two-layer-seam.md).
    return (std::filesystem::path(Glib::get_user_data_dir()) / "mage" / "recent.json")
        .string();
}

void Shell::note_recent(const std::string& path) {  // helper: push + persist + repaint
    if (path.empty()) return;
    core::recents_add(m_recents, path);
    core::save_recents(m_recents_file, m_recents);
    rebuild_recents_menu();
}

void Shell::rebuild_recents_menu() {  // helper: repaint the submenu
    if (!m_recents_menu) return;
    m_recents_menu->remove_all();

    // Display names come from core::recents_labels -- the one naming rule the
    // submenu and the welcome page share (s002), so they can't disagree.
    const auto names = core::recents_labels(m_recents);
    for (std::size_t i = 0; i < m_recents.size(); ++i) {
        auto item = Gio::MenuItem::create(names[i], "");
        item->set_action_and_target(
            "recents.open", Glib::Variant<Glib::ustring>::create(m_recents[i]));
        m_recents_menu->append_item(item);
    }

    auto clear_section = Gio::Menu::create();
    clear_section->append("Clear recent", "recents.clear");
    m_recents_menu->append_section("", clear_section);
    if (m_recents_clear) m_recents_clear->set_enabled(!m_recents.empty());
    m_welcome.set_recents(m_recents, names);   // s002: the welcome page lists the same documents
}


// ─────────────────────────────────────────────────────────────────────────────
// s002 -- the document-lifecycle stone's helpers.
// ─────────────────────────────────────────────────────────────────────────────

// Read it, show it, note it. A read that fails says why and changes nothing.
void Shell::open_document(const std::string& path) {  // helper
    std::string text, why;
    if (!core::read_text_file(path, text, why)) {
        if (auto lg = log::get(log::Area::Io)) lg->warn("open '{}': {}", path, why);
        show_error("Could not open \u201C" + std::filesystem::path(path).filename().string() + "\u201D", why);
        return;
    }
    m_doc = core::DocState{true, path, false};
    auto buf = m_doc_view.get_buffer();
    buf->begin_irreversible_action();   // loading is not an undo step
    buf->set_text(text);
    buf->end_irreversible_action();
    buf->place_cursor(buf->begin());
    buf->set_modified(false);
    note_recent(path);
    set_closed(false);
    m_stack.set_visible_child("document");   // from the menu, any page: show what was opened
    m_doc_view.grab_focus();
    if (auto lg = log::get(log::Area::Io)) lg->info("opened '{}' ({} bytes)", path, text.size());
}

bool Shell::save_to(const std::string& path) {  // helper
    std::string why;
    if (!core::write_text_file(path, m_doc_view.get_buffer()->get_text(true), why)) {
        if (auto lg = log::get(log::Area::Io)) lg->warn("save '{}': {}", path, why);
        show_error("Could not save \u201C" + std::filesystem::path(path).filename().string() + "\u201D", why);
        return false;
    }
    m_doc.path = path;
    m_doc_view.get_buffer()->set_modified(false);   // -> dirty false -> title
    note_recent(path);
    update_title();
    if (auto lg = log::get(log::Area::Io)) lg->info("saved '{}'", path);
    return true;
}

// The Save As dialog; `then` runs only if the save happened.
void Shell::save_as_then(std::function<void()> then) {  // helper
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title("Save the document as");
    dialog->set_modal(true);
    if (m_doc.path.empty()) dialog->set_initial_name("Untitled.txt");
    else dialog->set_initial_file(Gio::File::create_for_path(m_doc.path));
    dialog->save(*this, [this, dialog, then](const Glib::RefPtr<Gio::AsyncResult>& result) {
        try {
            auto file = dialog->save_finish(result);
            if (file && !file->get_path().empty() && save_to(file->get_path())) then();
        } catch (const Glib::Error& e) {
            if (auto lg = log::get(log::Area::Io)) lg->info("save as: dialog dismissed ({})", e.what());
        }
    });
}

// Unsaved changes? Ask: Cancel / Don't Save / Save. `then` runs once it is
// safe -- saved, or the user chose to lose them. Cancel (or Esc) does nothing.
void Shell::confirm_discard(std::function<void()> then) {  // helper
    if (!(m_doc.open && m_doc.dirty)) { then(); return; }
    auto dialog = Gtk::AlertDialog::create("Save changes to \u201C" + core::doc_display_name(m_doc) + "\u201D?");
    dialog->set_detail("Your changes will be lost if you don't save them.");
    dialog->set_buttons({"Cancel", "Don't Save", "Save"});
    dialog->set_cancel_button(0);
    dialog->set_default_button(2);
    dialog->set_modal(true);
    dialog->choose(*this, [this, dialog, then](const Glib::RefPtr<Gio::AsyncResult>& result) {
        int answer = 0;
        try { answer = dialog->choose_finish(result); } catch (const Glib::Error&) { answer = 0; }
        if (answer == 1) { m_doc.dirty = false; then(); return; }
        if (answer != 2) return;
        if (!m_doc.path.empty()) { if (save_to(m_doc.path)) then(); return; }
        save_as_then(then);   // never saved: Save As first; carry on only if it saved
    });
}

void Shell::show_error(const std::string& heading, const std::string& detail) {  // helper
    auto dialog = Gtk::AlertDialog::create(heading);
    dialog->set_detail(detail);
    dialog->set_modal(true);
    dialog->show(*this);
}

// No document: the welcome page takes the Document page and the commands that
// need a document (core::doc_actions) grey out -- in the menu and on their keys.
void Shell::set_closed(bool closed) {  // helper
    m_doc_stack.set_visible_child(closed ? "welcome" : "editor");
    for (const auto& name : core::doc_actions())
        if (auto a = std::dynamic_pointer_cast<Gio::SimpleAction>(lookup_action(name)))
            a->set_enabled(!closed);
    if (closed) m_welcome.focus_first();
    update_title();
}

void Shell::update_title() {  // helper
    set_title(core::window_title("Mage", m_doc));
}

// ─────────────────────────────────────────────────────────────────────────────
// s046 -- the undo stone's helpers.
// ─────────────────────────────────────────────────────────────────────────────




// Undo / Redo say what they would do, and grey when there is nothing: the
// actions (so buttons and menu items follow), the button tooltips, and the
// menu's labels -- "Undo Delete “Jade”" names the step before you take it.
bool Shell::flow_showing() const {  // helper: s013
    return m_flow_page && m_stack.get_visible_child_name() == "flow";
}

void Shell::update_undo_ui() {  // helper
    // s013: while the Flow page shows, Undo / Redo are its journal's.
    const bool flow = flow_showing();
    if (m_act_undo) m_act_undo->set_enabled(flow ? m_flow_page->can_undo() : m_journal.can_undo());
    if (m_act_redo) m_act_redo->set_enabled(flow ? m_flow_page->can_redo() : m_journal.can_redo());
    const std::string u = flow ? m_flow_page->undo_label() : m_journal.undo_label();
    const std::string r = flow ? m_flow_page->redo_label() : m_journal.redo_label();
    if (m_edit_menu) {
        m_edit_menu->remove_all();
        m_edit_menu->append(u.empty() ? "Undo" : "Undo " + u, "win.undo");
        m_edit_menu->append(r.empty() ? "Redo" : "Redo " + r, "win.redo");
    }
}

// Is the keyboard in something that types? Then Ctrl+Z is that box's own,
// whether or not it had anything to undo.
bool Shell::focus_is_text() const {  // helper
    for (const Gtk::Widget* w = get_focus(); w; w = w->get_parent())
        if (dynamic_cast<const Gtk::TextView*>(w) || dynamic_cast<const Gtk::Editable*>(w)) return true;
    return false;
}

// Paint the drawers from m_drawers -- the one place a revealer is told to
// move. A report drawer reads its data as it opens; on close the keyboard goes
// back to the content (a closed drawer must not keep it).
void Shell::apply_drawers() {  // helper: revealers + scrim from m_drawers
    using Side = core::Drawers::Side;
    if (m_drawers.is_open(Side::Right)) refresh_right_drawer();
    m_left_drawer.set_reveal_child(m_drawers.is_open(Side::Left));
    m_right_drawer.set_reveal_child(m_drawers.is_open(Side::Right));
    m_scrim.set_visible(m_drawers.scrim());
    if (!m_drawers.scrim()) m_stack.grab_focus();
    if (auto lg = log::get(log::Area::Shell))
        lg->info("drawers: {}", m_drawers.is_open(Side::Left)  ? "left open"
                              : m_drawers.is_open(Side::Right) ? "right open" : "closed");
}

void Shell::refresh_right_drawer() {  // helper: the report drawer refreshes on open
    // s002b: the report is the inventory's, read each time it opens.
    const auto c = m_inventory.counts();
    m_right_report.set_markup(
        "<b>" + Glib::Markup::escape_text(m_inventory.distro.name()) + "</b>\n\n"
        "Installed: <b>" + std::to_string(c.ready) + "</b>\n"
        "Not installed: <b>" + std::to_string(c.missing) + "</b>\n"
        "Not offered here: <b>" + std::to_string(c.unavailable) + "</b>\n"
        "Other programs on $PATH: <b>" + std::to_string(c.uncatalogued) + "</b>\n\n"
        "Recent documents: <b>" + std::to_string(m_recents.size()) + "</b>");
}




// ─────────────────────────────────────────────────────────────────────────────

// s002 -- the inventory scan. HostProbe reads $PATH and /etc/os-release; the
// model does the rest; the page repaints. Cheap enough (one readdir per PATH
// entry) to run on the main loop at startup and after each install.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::rescan_inventory() {  // helper: $PATH + distro -> m_inventory -> the page
    m_inventory = model::build_inventory(m_catalog, model::HostProbe{});
    m_inventory_page.set_inventory(&m_inventory);
    m_grimoire.refresh_needs();   // s004: a recipe's tools may have turned Installed
    if (m_flow_page) m_flow_page->refresh_needs();   // s013: the palette's Install buttons
    if (auto lg = log::get(log::Area::Inventory)) {
        const auto c = m_inventory.counts();
        lg->info("scan on {}: {} ready, {} missing, {} unavailable, {} uncatalogued",
                 m_inventory.distro.name(), c.ready, c.missing, c.unavailable, c.uncatalogued);
    }
}

}  // namespace mage
