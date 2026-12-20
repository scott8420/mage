#include "Shell.hpp"
#include "Look.hpp"
#include <glibmm/miscutils.h>
#include <gtkmm/alertdialog.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/passwordentry.h>
#include <gtkmm/stringlist.h>
#include <glibmm/markup.h>
#include <cstdlib>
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
    const bool flow_dirty = m_flow_page && m_flow_page->dirty();     // s013: an unsaved flow asks too
    if (m_quitting || !((m_doc.open && m_doc.dirty) || flow_dirty)) return false;   // false: let it close
    confirm_discard([this] {
        const auto quit = [this] { m_quitting = true; close(); };
        if (m_flow_page) m_flow_page->confirm_discard(quit);
        else quit();
    });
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
    if (!m_about)
        m_about = std::make_unique<AboutWindow>(*this, [this] {
            // s006b: the System tab -- what a bug report needs.
            const auto c = m_inventory.counts();
            std::string t = "Distro: " + m_inventory.distro.name() + "\n";
            t += "Look: " + std::string(look::enabled() ? "on" : "off (MAGE_LOOK=0)") + "\n";
            t += "Console apps: " + std::to_string(c.ready) + " ready, " + std::to_string(c.missing) +
                 " not installed, " + std::to_string(c.unavailable) + " not offered, " +
                 std::to_string(c.uncatalogued) + " not in the catalog\n";
            t += "Recipes: " + std::to_string(m_grimoire_data.recipes.size()) + "\n";
            t += "Planner model: " + m_plan_model + " (key: " + (m_key_source.empty() ? "none" : m_key_source) + ")\n";
            t += "Run history: " + (std::filesystem::path(Glib::get_user_data_dir()) / "mage" / "history.json").string() + "\n";
            t += "My recipes: " + m_my_recipes_file + "\n";
            t += "Sandbox: " + (std::filesystem::path(Glib::get_user_cache_dir()) / "mage" / "sandbox").string() + "\n";
            return t;
        });
    m_about->refresh();
    m_about->present();
}

// ─────────────────────────────────────────────────────────────────────────────
// s046 -- the undo door. Every user choice is a journal step (RULES: undo
// from the first write). s002b removed the Stones demo page, so nothing
// writes yet and both stay greyed; Mage's first write (categorizing a tool)
// swaps its own store in for core::Stones and comes through here.
// ─────────────────────────────────────────────────────────────────────────────
void Shell::on_undo() {  // handler: take the last step back
    if (flow_showing()) { m_flow_page->undo(); return; }   // s013
    const auto r = m_journal.undo();
    if (!r.done) return;
    m_sel = r.selection.empty() ? std::string{} : r.selection.front();
    if (auto lg = log::get(log::Area::Shell)) lg->info("undo: {}", r.label);
}

void Shell::on_redo() {  // handler: put the undone step back
    if (flow_showing()) { m_flow_page->redo(); return; }   // s013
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
void Shell::on_open_script(const std::string& text, std::function<void()> then) {  // handler
    confirm_discard([this, text, then] {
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
        if (then) then();
    });
}

// s005 -- milestone 4: the run panel's verbs, from the keys and the menu. They
// bring the Script page forward so the output is in view.
void Shell::on_open_as_flow(const std::string& text, std::size_t at, const std::string& title) {  // handler
    if (!m_flow_page) return;
    auto r = model::flow_from_script(text, at, m_nodes, title);
    if (!r.flow) {
        auto dialog = Gtk::AlertDialog::create("This cannot open as a flow");
        dialog->set_detail(r.error);
        dialog->set_modal(true);
        dialog->show(*this);
        return;
    }
    std::string note;
    if (r.own > 0)
        note = std::to_string(r.own) + (r.own == 1 ? " command became" : " commands became") +
               " <b>Your own command</b>: Mage has no box for it (or it uses a $variable or a wildcard a field "
               "would turn into plain text), so it stays as it was written.";
    if (r.preamble.find('=') != std::string::npos)
        note += std::string(note.empty() ? "" : " ") +
                "The lines the script sets up first (like <tt>name=value</tt>) are not part of the flow: "
                "a box that uses one of those $variables needs it set another way.";
    m_stack.set_visible_child("flow");
    m_flow_page->open_from(std::move(*r.flow), note);
}

void Shell::on_run(const std::string& what) {  // handler
    if (!m_doc.open || !m_run) return;
    if (what == "stop") { m_run->stop(); return; }
    m_stack.set_visible_child("document");
    if (what == "check")        m_run->check();
    else if (what == "sandbox") m_run->run_sandbox();
    else if (what == "folder")  m_run->run_folder();
}

// ─────────────────────────────────────────────────────────────────────────────
// s006 -- milestone 5: the planner. "Describe it" -> model::plan_request_body
// -> Planner (HTTP) -> model::read_plan_response -> a recipe on the Recipes
// page, category "planned". Claude chooses the steps; Mage writes the bash.
// ─────────────────────────────────────────────────────────────────────────────
namespace {
std::string esc_markup(const std::string& s) { return Glib::Markup::escape_text(s); }
std::string with_commas(long n) {
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<std::size_t>(i), ",");
    return s;
}
}  // namespace

void Shell::on_plan(const std::string& ask) {  // handler
    if (!m_planner || m_planner->busy()) return;
    if (m_api_key.empty()) {
        m_grimoire.set_planning(false, "Mage needs your Anthropic API key to ask Claude.");
        on_api_key("To plan a task, Mage asks Claude, and that needs your Anthropic API key.");
        return;
    }
    const std::string body = model::plan_request_body(ask, m_catalog, &m_inventory, m_plan_model);
    m_grimoire.set_planning(true, "Asking Claude (" + esc_markup(m_plan_model) +
                                  ")… a plan can take half a minute.");
    if (auto lg = log::get(log::Area::Run)) lg->info("plan: asking {} ({} chars)", m_plan_model, ask.size());
    const bool sent = m_planner->send(body, m_api_key, model::plan_uses_fallbacks(m_plan_model),
        [this](int status, const std::string& answer) {
            auto res = model::read_plan_response(status, answer, m_catalog);
            if (status == 0 && !answer.empty())
                if (auto lg = log::get(log::Area::Run)) lg->warn("plan: no answer: {}", answer);
            if (!res.recipe) {
                m_grimoire.set_planning(false, "<span foreground=\"#ff7b72\">" + esc_markup(res.error) + "</span>");
                return;
            }
            model::Recipe r = std::move(*res.recipe);
            // The same plan twice is one entry.
            std::erase_if(m_grimoire_data.recipes, [&](const model::Recipe& x) { return x.id == r.id; });
            const std::string id = r.id;
            m_grimoire_data.recipes.insert(m_grimoire_data.recipes.begin(), std::move(r));

            std::string info = "<b>Claude's plan</b>";
            if (!res.model.empty() || res.tokens_in)
                info += "  <span alpha=\"60%\">" + esc_markup(res.model) + " · " + with_commas(res.tokens_in) +
                        " tokens in, " + with_commas(res.tokens_out) + " out</span>";
            if (!res.explain.empty()) info += "\n" + esc_markup(res.explain);
            for (const auto& n : res.notes) info += "\n<span foreground=\"#ff7b72\">⚠ " + esc_markup(n) + "</span>";
            info += "\n<span alpha=\"70%\">Claude chose the steps and the inputs; Mage wrote the bash and quotes "
                    "every value you type. Read it before you run it.</span>";
            m_grimoire.set_plan_info(id, info);
            m_grimoire.set_grimoire(&m_grimoire_data);
            m_grimoire.select(id);
            m_grimoire.set_planning(false, "Planned. It is at the top of the list.");
        });
    if (!sent) m_grimoire.set_planning(false, "Could not send the request.");
}

void Shell::save_my_recipes() {  // helper
    std::vector<model::Recipe> mine;
    for (const auto& r : m_grimoire_data.recipes)
        if (r.category == "mine") mine.push_back(r);
    if (!model::save_user_recipes(m_my_recipes_file, mine))
        show_error("Could not save your recipes", "Mage could not write " + m_my_recipes_file + ".");
}

void Shell::on_keep_recipe(const std::string& id) {  // handler
    for (auto& r : m_grimoire_data.recipes)
        if (r.id == id) r.category = "mine";
    save_my_recipes();
    m_grimoire.set_grimoire(&m_grimoire_data);
    m_grimoire.select(id);
}

void Shell::on_forget_recipe(const std::string& id) {  // handler
    const auto* r = m_grimoire_data.find(id);
    if (!r) return;
    auto dialog = Gtk::AlertDialog::create("Remove “" + r->title + "” from your recipes?");
    dialog->set_detail("It is deleted from " + m_my_recipes_file + ". There is no undo.");
    dialog->set_buttons({"Cancel", "Remove"});
    dialog->set_cancel_button(0);
    dialog->set_default_button(0);
    dialog->set_modal(true);
    dialog->choose(*this, [this, dialog, id](const Glib::RefPtr<Gio::AsyncResult>& result) {
        int answer = 0;
        try { answer = dialog->choose_finish(result); } catch (const Glib::Error&) { answer = 0; }
        if (answer != 1) return;
        std::erase_if(m_grimoire_data.recipes, [&](const model::Recipe& x) { return x.id == id; });
        save_my_recipes();
        m_grimoire.set_grimoire(&m_grimoire_data);
    });
}

// The API key and the model, in a small window. The key goes to the keyring
// (libsecret) and nowhere else; the model to ~/.config/mage/planner.json.
// s021 -- Claude as tutor: the script at hand (and a question) -> the tutor's
// answer in the run panel. Shares the planner's HTTP seam, key and model.
bool Shell::on_ask_tutor(const std::string& script, const std::string& question) {  // handler
    if (!m_run || !m_planner) return false;
    if (m_api_key.empty()) {
        m_run->tutor_status("Asking Claude needs your Anthropic API key: the menu, <b>Claude API key\u2026</b>", false);
        on_api_key("To explain a script, Mage asks Claude, and that needs your Anthropic API key.");
        return false;
    }
    if (m_planner->busy()) {
        m_run->tutor_status("Claude is still working on a plan; ask again when it is done.", false);
        return false;
    }
    const std::string body = model::tutor_request_body(script, question, m_catalog, &m_inventory, m_plan_model);
    if (auto lg = log::get(log::Area::Run)) lg->info("tutor: asking {} ({} chars)", m_plan_model, script.size());
    const bool sent = m_planner->send(body, m_api_key, model::plan_uses_fallbacks(m_plan_model),
        [this](int status, const std::string& answer) {
            if (m_run) m_run->tutor_answer(model::read_tutor_response(status, answer));
        });
    if (!sent) m_run->tutor_status("Could not send the question.", false);
    return sent;
}

void Shell::on_api_key(const std::string& note) {  // handler
    m_key_window = std::make_unique<Gtk::Window>();
    auto& w = *m_key_window;
    w.set_title("Claude API key");
    w.set_transient_for(*this);
    w.set_modal(true);
    w.set_default_size(520, -1);
    w.set_name("shell.api_key");
    if (look::enabled()) { w.add_css_class("look"); w.add_css_class("tint-amber"); }   // the Recipes page's tint
    auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 10);
    box->set_margin(18);
    const auto line = [&](const std::string& markup, const char* css = nullptr) {
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_markup(markup);
        l->set_xalign(0.0f);
        l->set_wrap(true);
        if (css) l->add_css_class(css);
        box->append(*l);
        return l;
    };
    if (!note.empty()) line("<b>" + esc_markup(note) + "</b>");
    line("Mage asks Claude to plan a task from your words. That uses your own Anthropic API key, "
         "billed to your account per use (a plan costs a few cents with Opus, less with the others). Get one at "
         "<a href=\"https://console.anthropic.com/settings/keys\">console.anthropic.com</a>.");
    line(m_key_source == "keyring"       ? "A key is saved in your keyring."
         : m_key_source == "environment" ? "Using the key in ANTHROPIC_API_KEY (from the environment)."
                                         : "No key yet.", "dim");
    auto entry = Gtk::make_managed<Gtk::PasswordEntry>();
    entry->set_show_peek_icon(true);
    entry->property_placeholder_text() = m_key_source == "keyring" ? "Paste a new key to replace it" : "sk-ant-...";
    box->append(*entry);
    line("<b>Model</b>");
    std::vector<Glib::ustring> names;
    guint chosen = 0;
    for (std::size_t i = 0; i < model::plan_models().size(); ++i) {
        names.push_back(model::plan_models()[i].second);
        if (model::plan_models()[i].first == m_plan_model) chosen = static_cast<guint>(i);
    }
    auto drop = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(names));
    drop->set_selected(chosen);
    box->append(*drop);
    line("The key is kept in your desktop's keyring (GNOME Keyring or KWallet), never in a file.", "dim");
    auto status = line("", "stop");
    status->set_visible(false);

    auto buttons = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    buttons->set_halign(Gtk::Align::END);
    auto remove = Gtk::make_managed<Gtk::Button>("Remove key");
    remove->add_css_class("ghost");
    remove->set_visible(m_key_source == "keyring");
    auto cancel = Gtk::make_managed<Gtk::Button>("Cancel");
    cancel->add_css_class("ghost");
    auto save = Gtk::make_managed<Gtk::Button>("Save");
    save->add_css_class("suggested-action");
    save->add_css_class("act");
    buttons->append(*remove);
    buttons->append(*cancel);
    buttons->append(*save);
    box->append(*buttons);
    w.set_child(*box);

    cancel->signal_clicked().connect([this] { m_key_window->set_visible(false); });
    remove->signal_clicked().connect([this, status] {
        keyring::clear([this, status](bool ok, const std::string& why) {
            if (!ok) { status->set_text("Could not remove it: " + why); status->set_visible(true); return; }
            m_api_key.clear();
            m_key_source.clear();
            if (const char* env = std::getenv("ANTHROPIC_API_KEY"); env && *env) { m_api_key = env; m_key_source = "environment"; }
            m_key_window->set_visible(false);
        });
    });
    save->signal_clicked().connect([this, entry, drop, status] {
        const auto sel = drop->get_selected();
        if (sel < model::plan_models().size()) {
            m_plan_model = model::plan_models()[sel].first;
            model::save_plan_model(m_plan_settings_file, m_plan_model);
        }
        std::string key = entry->get_text();
        key.erase(0, key.find_first_not_of(" \t\r\n"));
        key.erase(key.find_last_not_of(" \t\r\n") + 1);
        if (key.empty()) { m_key_window->set_visible(false); return; }   // only the model changed
        keyring::store(key, [this, key, status](bool ok, const std::string& why) {
            if (!ok) {
                status->set_text("The keyring did not take it: " + why +
                                 ". You can set ANTHROPIC_API_KEY in your environment instead.");
                status->set_visible(true);
                return;
            }
            m_api_key = key;
            m_key_source = "keyring";
            m_key_window->set_visible(false);
            m_grimoire.set_planning(false, "Key saved. Describe a task and press Plan it.");
        });
    });
    w.present();
}

}  // namespace mage
