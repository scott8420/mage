#include "Shell.hpp"
#include "core/TileText.hpp"
#include "core/Recents.hpp"
#include "Log.hpp"

#include <gtkmm/label.h>
#include <gtkmm/editable.h>
#include <gtkmm/textview.h>
#include <glibmm/main.h>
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
    rebuild_recents_page();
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

void Shell::rebuild_recents_page() {  // helper: repaint the live list page
    // Clear existing rows.
    while (auto* row = m_recents_list.get_row_at_index(0))
        m_recents_list.remove(*row);

    if (m_recents.empty()) {
        auto* empty = Gtk::make_managed<Gtk::Label>("(nothing remembered yet)");
        empty->set_xalign(0.0f);
        empty->set_margin(12);
        m_recents_list.append(*empty);
        return;
    }
    for (const auto& p : m_recents) {
        auto* lbl = Gtk::make_managed<Gtk::Label>(p);
        lbl->set_xalign(0.0f);
        lbl->set_margin(8);
        lbl->set_selectable(true);
        m_recents_list.append(*lbl);
    }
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

// One repaint per idle, AFTER the writes that caused it. A verb can write
// several records (a move writes two); repainting per write would rebuild the
// list mid-verb, and a row rebuilt under a live click or a focused row is torn
// down (jot s045: "open UI after the rebuild you caused").
void Shell::queue_stones_repaint() {  // helper
    if (m_repaint_queued) return;
    m_repaint_queued = true;
    Glib::signal_idle().connect_once([this]() {
        m_repaint_queued = false;
        repaint_stones();
    });
}

// The list and the detail fields, from the model. Setting a field here is not a
// user choice: m_painting keeps the field's own signal from writing it back.
void Shell::repaint_stones() {  // helper
    m_painting = true;
    while (auto* c = m_stone_list.get_first_child()) m_stone_list.remove(*c);
    Gtk::ListBoxRow* chosen = nullptr;
    for (const auto& id : m_stones.ids()) {
        const auto v = m_stones.get(id);
        auto row = Gtk::make_managed<Gtk::ListBoxRow>();
        row->set_name(id);   // the row carries its stone's id
        auto label = Gtk::make_managed<Gtk::Label>(
            v->name + "   ·   size " + std::to_string(v->size));
        label->set_xalign(0.0f);
        label->set_margin(6);
        row->set_child(*label);
        m_stone_list.append(*row);
        if (id == m_sel) chosen = row;
    }
    if (chosen) m_stone_list.select_row(*chosen);
    else        m_stone_list.unselect_all();

    const auto v = m_sel.empty() ? std::nullopt : m_stones.get(m_sel);
    m_stone_name.set_sensitive(v.has_value());
    m_stone_size.set_sensitive(v.has_value());
    // Never overwrite a field the user is typing in.
    if (!m_stone_name.has_focus() || !v) m_stone_name.set_text(v ? v->name : std::string{});
    if (!m_journal.in_gesture()) m_stone_size.set_value(v ? v->size : 1);
    m_painting = false;

    if (m_keys_to_list) {
        m_keys_to_list = false;
        if (chosen) chosen->grab_focus();
        else        m_stone_list.grab_focus();
    }
}

// Select a stone (and, with `keys`, give its row the keyboard) once the
// repaint the last write queued has run.
void Shell::select_stone(const std::string& id, bool keys) {  // helper
    m_sel = id;
    m_keys_to_list = m_keys_to_list || keys;
    queue_stones_repaint();
}

// Undo / Redo say what they would do, and grey when there is nothing: the
// actions (so buttons and menu items follow), the button tooltips, and the
// menu's labels -- "Undo Delete “Jade”" names the step before you take it.
void Shell::update_undo_ui() {  // helper
    if (m_act_undo) m_act_undo->set_enabled(m_journal.can_undo());
    if (m_act_redo) m_act_redo->set_enabled(m_journal.can_redo());
    const std::string u = m_journal.undo_label(), r = m_journal.redo_label();
    m_undo_button.set_tooltip_text(u.empty() ? "Nothing to undo" : "Undo " + u + "  (Ctrl+Z)");
    m_redo_button.set_tooltip_text(r.empty() ? "Nothing to redo" : "Redo " + r + "  (Ctrl+Shift+Z)");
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
    const auto n = m_stones.ids().size();
    m_right_report.set_markup(
        "Read each time it opens, not kept live.\n\n"
        "Stones on the Undo page: <b>" + std::to_string(n) + "</b>\n"
        "Recent folders: <b>" + std::to_string(m_recents.size()) + "</b>\n\n"
        "In a game this is the scorecard and the stats.");
}

// The quick-settings-tile stone: the one place arriving text is judged. Cleaned
// and capped by core::tile (the C++ twin of the tile's lib.js), listed newest
// first, the page shown, the window raised. `where` is core::tile::Where.
void Shell::take_text(const std::string& raw, int where) {  // helper: clean, cap, list, show
    const auto req = core::tile::request(raw, static_cast<core::tile::Where>(where));
    m_stack.set_visible_child("tile");
    if (!req.error.empty()) {
        m_tile_said.set_text(req.error);
        if (auto lg = log::get(log::Area::Shell)) lg->info("tile: refused -- {}", req.error);
    } else if (!req.text.empty()) {
        auto row = Gtk::make_managed<Gtk::Label>(req.text);
        row->set_xalign(0.0f);
        row->set_wrap(true);
        row->set_selectable(true);
        row->set_margin(6);
        m_tile_list.prepend(*row);
        m_tile_said.set_text("Arrived: " + std::to_string(core::tile::codepoints(req.text)) +
                             " character(s).");
        if (auto lg = log::get(log::Area::Shell))
            lg->info("tile: took {} char(s)", core::tile::codepoints(req.text));
    }
    present();
}



// ─────────────────────────────────────────────────────────────────────────────

// s002 -- the inventory scan. HostProbe reads $PATH and /etc/os-release; the
// model does the rest; the page repaints. Cheap enough (one readdir per PATH
// entry) to run on the main loop at startup and after each install.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::rescan_inventory() {  // helper: $PATH + distro -> m_inventory -> the page
    m_inventory = model::build_inventory(m_catalog, model::HostProbe{});
    m_inventory_page.set_inventory(&m_inventory);
    if (auto lg = log::get(log::Area::Inventory)) {
        const auto c = m_inventory.counts();
        lg->info("scan on {}: {} ready, {} missing, {} unavailable, {} uncatalogued",
                 m_inventory.distro.name(), c.ready, c.missing, c.unavailable, c.uncatalogued);
    }
}

}  // namespace mage
