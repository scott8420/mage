#include "Shell.hpp"
#include "core/TileText.hpp"

#include <memory>
#include <glibmm/main.h>
#include "AboutWindow.hpp"
#include "ShortcutsDialog.hpp"
#include "Log.hpp"
#include "Registry.hpp"
#include "core/Recents.hpp"

#include <gtkmm/filedialog.h>
#include <giomm/asyncresult.h>
#include <giomm/file.h>

#include <filesystem>

// Shell_handlers.cpp -- HANDLERS. Slot bodies: what a user action actually does.
// Each is small and single-concern; orchestration it shares lives in helpers.

namespace mage {

// ─────────────────────────────────────────────────────────────────────────────
// s002 -- the document-lifecycle stone. Every verb that would replace or drop
// the document goes through confirm_discard first; every way of getting a
// document ends in open_document / save_to, which end the welcome page.
// Opening, saving and closing are not undo steps (they are not edits).
// ─────────────────────────────────────────────────────────────────────────────
void Shell::on_new() {  // handler: a new, untitled script (s003: it starts with the sample)
    confirm_discard([this] {
        m_doc = core::DocState{true, "", false};
        auto buf = m_doc_view.get_buffer();
        buf->begin_irreversible_action();   // a new document is not an undo step
        buf->set_text(model::sample_script());   // s003: something to hover and explore
        buf->place_cursor(buf->begin());
        buf->end_irreversible_action();
        buf->set_modified(false);
        set_closed(false);
        m_stack.set_visible_child("document");   // s005: from any page, like Open does
        m_doc_view.grab_focus();
        if (auto lg = log::get(log::Area::Io)) lg->info("new document");
    });
}

void Shell::on_open() {  // handler: pick a file -> open it
    confirm_discard([this] {
        auto dialog = Gtk::FileDialog::create();
        dialog->set_title("Open a document");
        dialog->set_modal(true);
        dialog->open(*this, [this, dialog](const Glib::RefPtr<Gio::AsyncResult>& result) {
            try {
                auto file = dialog->open_finish(result);
                if (file && !file->get_path().empty()) open_document(file->get_path());
            } catch (const Glib::Error& e) {
                if (auto lg = log::get(log::Area::Io)) lg->info("open: dialog dismissed ({})", e.what());
            }
        });
    });
}

void Shell::on_save() {  // handler: to its file, or Save As if it has none
    if (!m_doc.open) return;
    if (m_doc.path.empty()) { save_as_then([] {}); return; }
    save_to(m_doc.path);
}

void Shell::on_save_as() {  // handler
    if (m_doc.open) save_as_then([] {});
}

// File > Close (Ctrl+W). "Save changes?" first, then no document: the welcome
// page. The window stays (one window, ever); Quit is still Ctrl+Q.
void Shell::on_close() {  // handler
    if (!m_doc.open) return;
    confirm_discard([this] {
        m_doc = core::DocState{};
        auto buf = m_doc_view.get_buffer();
        buf->begin_irreversible_action();
        buf->set_text(model::sample_script());   // s003: something to hover and explore
        buf->place_cursor(buf->begin());
        buf->end_irreversible_action();
        buf->set_modified(false);
        set_closed(true);
        if (auto lg = log::get(log::Area::Io)) lg->info("closed the document");
    });
}

// The window's X and win.quit (which calls close()) both arrive here.
bool Shell::on_close_request() {  // handler
    if (m_quitting || !(m_doc.open && m_doc.dirty)) return false;   // false: let it close
    confirm_discard([this] { m_quitting = true; close(); });
    return true;                                                     // true: not yet
}

void Shell::on_recent_open(const std::string& path) {  // handler: open a recent
    if (path.empty()) return;
    // Gone (or a folder left from before s002, when this list held folders):
    // pruned with a sentence, from the menu or the welcome page alike.
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || std::filesystem::is_directory(path, ec)) {
        const bool gone = !std::filesystem::exists(path, ec);
        core::recents_remove(m_recents, path);
        core::save_recents(m_recents_file, m_recents);
        rebuild_recents_menu();
        if (auto lg = log::get(log::Area::Recents))
            lg->warn("open '{}': {} -- pruned", path, gone ? "gone" : "a folder");
        show_error("\u201C" + std::filesystem::path(path).filename().string() + "\u201D " +
                       (gone ? "is not there any more" : "is a folder"),
                   "It has been taken off the recent list.");
        return;
    }
    if (auto lg = log::get(log::Area::Recents)) lg->info("open '{}'", path);
    if (m_doc.open && m_doc.path == path) { m_stack.set_visible_child("document"); return; }
    confirm_discard([this, path] { open_document(path); });
}

void Shell::on_recent_clear() {  // handler: empty the recents list
    m_recents.clear();
    core::save_recents(m_recents_file, m_recents);
    rebuild_recents_menu();
}

void Shell::on_dump_registry() {  // handler: print the live widget tree
    // The debuggability payoff, on demand. Same call works from a gdb prompt.
    registry::dump();
}

void Shell::on_shortcuts() {  // handler: open the keyboard reference
    // Same lifetime stone as About: build once, re-present. The window's CONTENT
    // is not written here -- it renders by walking core::shortcut_registry(),
    // the same list bind_accelerators() wires from, so the two can't drift.
    if (!m_shortcuts) m_shortcuts = std::make_unique<ShortcutsDialog>();
    m_shortcuts->show(*this);
}

void Shell::on_about() {  // handler: open the About window (dialog-lifetime exemplar)
    // Lazily build once, then re-present. Hide-on-close singleton (CANON:
    // "Lifetime shape is design") -- the X hides it, so one instance lives for
    // the session and its named children never re-register.
    if (!m_about) m_about = std::make_unique<AboutWindow>(*this);
    m_about->present();
}

// ─────────────────────────────────────────────────────────────────────────────
// s046 -- the undo door. Every user choice is a journal step (RULES: undo
// from the first write). s002b removed the Stones demo page, so nothing
// writes yet and both stay greyed; Mage's first write (categorizing a tool)
// swaps its own store in for core::Stones and comes through here.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::on_undo() {  // handler: take the last step back
    const auto r = m_journal.undo();
    if (!r.done) return;
    m_sel = r.selection.empty() ? std::string{} : r.selection.front();
    if (auto lg = log::get(log::Area::Shell)) lg->info("undo: {}", r.label);
}

void Shell::on_redo() {  // handler: put the undone step back
    const auto r = m_journal.redo();
    if (!r.done) return;
    m_sel = r.selection.empty() ? std::string{} : r.selection.front();
    if (auto lg = log::get(log::Area::Shell)) lg->info("redo: {}", r.label);
}







// ── The edge drawers ────────────────────────────────────────────────────────
// The rule (one open at a time) is core::Drawers'; these only ask it and paint.
void Shell::on_toggle_left_drawer() {   // handler: tab / F9 / menu
    if (m_drawers.toggle(core::Drawers::Side::Left)) apply_drawers();
}

void Shell::on_toggle_right_drawer() {  // handler: tab / Shift+F9 / menu
    if (m_drawers.toggle(core::Drawers::Side::Right)) apply_drawers();
}

void Shell::on_close_drawers() {        // handler: scrim click / Esc
    if (m_drawers.close()) apply_drawers();
}




// s002 -- Install, from the Inventory page. PackageKit does the work (polkit
// asks for the password); the page shows it running, then the result, and the
// inventory rescans so the tool turns Installed if it worked.
void Shell::on_install_tool(const std::string& tool, const std::string& package) {  // handler
    if (!m_installer || m_installer->busy()) return;
    if (auto lg = log::get(log::Area::Inventory)) lg->info("install {} (package {})", tool, package);
    m_inventory_page.set_status("Installing " + package + " for " + tool +
                                "... Your system may ask for your password.", true);
    m_installer->install(package, [this, tool](bool ok, const std::string& said) {
        rescan_inventory();
        const auto* e = m_inventory.find(tool);
        std::string text = said;
        if (ok && e && e->state != model::State::Ready)
            text += " But " + tool + " is still not on $PATH -- the package may put it somewhere else.";
        m_inventory_page.set_status(text, false);
    });
}

// s004 -- "Open as script" on the Recipes page: the script becomes a new,
// untitled Script document. Unsaved on purpose (it is not on disk yet), so
// closing it asks "Save changes?". Like New, it is not an undo step.
void Shell::on_open_script(const std::string& text) {  // handler
    confirm_discard([this, text] {
        m_doc = core::DocState{true, "", false};
        auto buf = m_doc_view.get_buffer();
        buf->begin_irreversible_action();
        buf->set_text(text);
        buf->end_irreversible_action();
        buf->place_cursor(buf->begin());
        buf->set_modified(true);
        set_closed(false);
        m_stack.set_visible_child("document");
        m_doc_view.grab_focus();
        if (auto lg = log::get(log::Area::Io)) lg->info("script from a recipe ({} bytes)", text.size());
    });
}

// s005 -- milestone 4: the run panel's verbs, from the keys and the menu. They
// bring the Script page forward so the output is in view.
void Shell::on_run(const std::string& what) {  // handler
    if (!m_doc.open || !m_run) return;
    if (what == "stop") { m_run->stop(); return; }
    m_stack.set_visible_child("document");
    if (what == "check")        m_run->check();
    else if (what == "sandbox") m_run->run_sandbox();
    else if (what == "folder")  m_run->run_folder();
}

}  // namespace mage
