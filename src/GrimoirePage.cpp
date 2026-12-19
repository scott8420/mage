#include "GrimoirePage.hpp"
#include "ScriptView.hpp"
#include "Log.hpp"

#include <gtkmm/checkbutton.h>
#include <gtkmm/entry.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/searchentry.h>
#include <gtkmm/image.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/separator.h>
#include <gtkmm/window.h>
#include <giomm/file.h>
#include <glibmm/markup.h>

#include <cctype>

namespace mage {

namespace {
std::string esc(const std::string& s) { return Glib::Markup::escape_text(s); }

Gtk::Label* text_label(const std::string& markup, const char* css = nullptr) {
    auto l = Gtk::make_managed<Gtk::Label>();
    l->set_markup(markup);
    l->set_xalign(0.0f);
    l->set_wrap(true);
    if (css) l->add_css_class(css);
    return l;
}
}  // namespace

GrimoirePage::GrimoirePage(std::string_view name, const model::Inventory* inv, bool dark)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 0),
      m_inv(inv),
      m_ask("shell.grimoire.ask"),
      m_plan("shell.grimoire.plan", "Plan it"),
      m_plan_status("shell.grimoire.plan_status"),
      m_plan_info("shell.grimoire.plan_info"),
      m_keep("shell.grimoire.keep", "Keep as my recipe"),
      m_list("shell.grimoire.list"),
      m_right_scroll("shell.grimoire.right_scroll"),
      m_right("shell.grimoire.right", Gtk::Orientation::VERTICAL, 10),
      m_title("shell.grimoire.title"),
      m_intent("shell.grimoire.intent"),
      m_needs("shell.grimoire.needs", Gtk::Orientation::HORIZONTAL, 8),
      m_form("shell.grimoire.form", Gtk::Orientation::VERTICAL, 6),
      m_error("shell.grimoire.error"),
      m_preview("shell.grimoire.preview"),
      m_teach_bar("shell.grimoire.teach"),
      m_explain("shell.grimoire.explain"),
      m_open("shell.grimoire.open", "Open as script"),
      m_open_flow("shell.grimoire.open_flow", "Open as flow") {
    set_hexpand(true);
    set_vexpand(true);

    // ── the recipes ──
    auto left = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    left->set_margin(12);
    left->set_size_request(260, -1);
    // s006: describe a task in plain words; Claude plans it, Mage writes it.
    left->append(*text_label("<b>Describe a task</b>"));
    m_ask.set_placeholder_text("e.g. count the errors in a log, by hour");
    m_ask.set_tooltip_text("Say what you want done, in plain words. Claude plans it from the apps in the "
                           "catalog; Mage writes the bash and shows you every piece before anything runs.");
    m_ask.signal_activate().connect([this] { m_plan.activate(); });
    left->append(m_ask);
    m_plan.add_css_class("suggested-action");
    m_plan.add_css_class("act");
    m_plan.signal_clicked().connect([this] {
        const std::string ask = m_ask.get_text();
        if (ask.find_first_not_of(" \t") == std::string::npos) {
            set_planning(false, "Type what you want done first.");
            return;
        }
        if (on_plan) on_plan(ask);
    });
    left->append(m_plan);
    m_plan_status.set_xalign(0.0f);
    m_plan_status.set_wrap(true);
    m_plan_status.add_css_class("dim");
    m_plan_status.set_visible(false);
    left->append(m_plan_status);
    left->append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::HORIZONTAL));

    left->append(*text_label("<b>Recipes</b>"));
    m_list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    m_list.add_css_class("navigation-sidebar");
    // s010b: each category is a heading that opens and closes its recipes
    // (click it, or Enter on it); the search box looks through all of them.
    m_find = Gtk::make_managed<Gtk::SearchEntry>();
    m_find->set_placeholder_text("Find a recipe");
    m_find->signal_search_changed().connect([this] {
        std::string f = m_find->get_text();
        for (auto& c : f) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        m_filter = f;
        apply_list();
    });
    left->append(*m_find);
    m_list.signal_row_activated().connect([this](Gtk::ListBoxRow* row) {
        if (!row) return;
        const auto i = static_cast<std::size_t>(row->get_index());
        if (i >= m_rows.size() || !m_rows[i].header) return;
        const auto& cat = m_rows[i].category;
        if (!m_open_cats.erase(cat)) m_open_cats.insert(cat);
        apply_list();
    });
    m_list.signal_row_selected().connect([this](Gtk::ListBoxRow* row) {
        if (m_painting || !row || !m_g) return;
        const auto i = static_cast<std::size_t>(row->get_index());
        if (i < m_rows.size() && !m_rows[i].header && m_rows[i].recipe < m_g->recipes.size())
            show_recipe(&m_g->recipes[m_rows[i].recipe]);
    });
    auto list_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    list_scroll->set_child(m_list);
    list_scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    list_scroll->set_vexpand(true);
    left->append(*list_scroll);
    append(*left);
    append(*Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL));

    // ── the chosen recipe ──
    m_right.set_margin(16);
    m_title.set_xalign(0.0f);
    m_title.add_css_class("hero-title");
    m_title.add_css_class("title-2");
    m_right.append(m_title);
    m_intent.set_xalign(0.0f);
    m_intent.set_wrap(true);
    m_intent.add_css_class("hero-sub");
    m_right.append(m_intent);
    m_right.append(m_needs);
    // s007: Teach / Just do it for this recipe, and the ideas it uses.
    m_teach_bar.on_mode = [this](bool teach) {
        if (on_teach && m_recipe) on_teach(task(), teach);
        m_revealed = false;
        sync_teaching();
    };
    m_teach_bar.on_explain = [this] { m_revealed = true; sync_teaching(); };
    m_teach_bar.on_concept = [this](const std::string& id) { if (on_concept) on_concept(id); };
    m_right.append(m_teach_bar);
    // s006: for a planned recipe, Claude's word on it and what to watch for.
    m_plan_info.set_xalign(0.0f);
    m_plan_info.set_wrap(true);
    m_plan_info.add_css_class("detail");
    m_plan_info.set_visible(false);
    m_right.append(m_plan_info);

    m_right.append(*text_label("<b>Inputs</b>"));
    m_right.append(m_form);
    m_error.set_xalign(0.0f);
    m_error.set_wrap(true);
    m_error.add_css_class("error");
    m_error.add_css_class("stop");
    m_right.append(m_error);

    m_right.append(*text_label("<b>The script Mage writes</b>"));
    m_preview.set_editable(false);
    m_preview.set_monospace(true);
    m_preview.set_cursor_visible(false);
    m_preview.set_top_margin(8);
    m_preview.set_bottom_margin(8);
    m_preview.set_left_margin(10);
    m_preview.set_right_margin(10);
    m_preview.add_css_class("detail");
    m_colour = std::make_unique<ScriptView>("shell.grimoire.legend", m_preview, m_inv, dark);
    m_colour->teaching = [this] { return explaining(); };
    m_colour->known = [this](const std::string& id) { return m_mastery && m_mastery->known(id); };
    m_right.append(m_preview);

    m_explain_head = text_label("<b>Piece by piece</b>");
    m_right.append(*m_explain_head);
    m_explain.set_xalign(0.0f);
    m_explain.set_wrap(true);
    m_explain.set_selectable(true);
    m_explain.set_focusable(false);
    m_explain.signal_activate_link().connect([this](const Glib::ustring& uri) {
        if (uri == "mage:show-known") { m_show_known = !m_show_known; sync_teaching(); }
        return true;
    }, false);
    m_right.append(m_explain);

    m_open.add_css_class("suggested-action");
    m_open.add_css_class("act");
    m_open.set_halign(Gtk::Align::START);
    m_open.set_tooltip_text("Put this script on the Script page, to edit and save");
    m_open.signal_clicked().connect([this] {
        if (!m_script.empty() && on_open_script) on_open_script(m_script);
    });
    m_open_flow.add_css_class("ghost");
    m_open_flow.set_tooltip_text("Put this pipeline on the Flow page as boxes, to see and change it as a diagram");
    m_open_flow.signal_clicked().connect([this] {
        if (!m_script.empty() && on_open_flow) on_open_flow(m_script, m_recipe ? m_recipe->title : std::string());
    });
    m_keep.add_css_class("ghost");
    m_keep.signal_clicked().connect([this] {
        if (!m_recipe) return;
        const std::string id = m_recipe->id;
        if (m_recipe->category == "planned" && on_keep) on_keep(id);
        else if (m_recipe->category == "mine" && on_forget) on_forget(id);
    });
    auto actions = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    actions->append(m_open);
    actions->append(m_open_flow);
    actions->append(m_keep);
    m_right.append(*actions);

    m_right_scroll.set_child(m_right);
    m_right_scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    m_right_scroll.set_hexpand(true);
    append(m_right_scroll);
}

GrimoirePage::~GrimoirePage() = default;

void GrimoirePage::set_grimoire(const model::Grimoire* g) {
    m_g = g;
    rebuild_list();
}

void GrimoirePage::rebuild_list() {
    m_painting = true;
    while (auto* row = m_list.get_row_at_index(0)) m_list.remove(*row);
    m_painting = false;
    m_rows.clear();
    if (!m_g || m_g->recipes.empty()) { show_recipe(nullptr); return; }
    const auto order = model::list_order(*m_g);
    // First time: open the group of the first recipe; later, keep what was open
    // and open the group of whatever is new (a plan, a kept recipe).
    if (!m_opened_once) { m_open_cats.insert(m_g->recipes[order.front()].category); m_opened_once = true; }
    for (const auto c : {"planned", "mine"})
        for (const auto& r : m_g->recipes) if (r.category == c) m_open_cats.insert(c);

    std::string cat = "\x01";
    for (const auto i : order) {
        const auto& r = m_g->recipes[i];
        if (r.category != cat) {
            cat = r.category;
            auto head = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
            head->set_margin_top(m_rows.empty() ? 2 : 8);
            head->set_margin_bottom(2);
            auto arrow = Gtk::make_managed<Gtk::Image>();
            head->append(*arrow);
            auto title = Gtk::make_managed<Gtk::Label>(model::category_title(cat));
            title->set_xalign(0.0f);
            title->add_css_class("heading");
            head->append(*title);
            auto count = Gtk::make_managed<Gtk::Label>();
            count->add_css_class("dim-label");
            count->add_css_class("caption");
            count->set_hexpand(true);
            count->set_xalign(1.0f);
            head->append(*count);
            auto row = Gtk::make_managed<Gtk::ListBoxRow>();
            row->set_child(*head);
            row->set_selectable(false);
            row->set_activatable(true);
            row->set_tooltip_text("Open or close " + model::category_title(cat));
            m_list.append(*row);
            m_rows.push_back({true, cat, 0, row, arrow, count});
        }
        auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
        box->set_margin_top(4);
        box->set_margin_bottom(4);
        box->set_margin_start(20);
        box->append(*text_label("<b>" + esc(r.title) + "</b>"));
        std::string tools;
        for (const auto& t : r.tools) tools += (tools.empty() ? "" : " \u00b7 ") + t;
        auto sub = Gtk::make_managed<Gtk::Label>(r.category == "planned" ? "not kept yet" : tools);
        sub->set_xalign(0.0f);
        sub->set_ellipsize(Pango::EllipsizeMode::END);
        sub->add_css_class("dim-label");
        sub->add_css_class("caption");
        box->append(*sub);
        auto row = Gtk::make_managed<Gtk::ListBoxRow>();
        row->set_child(*box);
        row->set_activatable(false);
        m_list.append(*row);
        m_rows.push_back({false, cat, i, row, nullptr, nullptr});
    }
    apply_list();
    for (const auto& lr : m_rows)
        if (!lr.header && lr.row->get_visible()) { m_list.select_row(*lr.row); break; }   // -> show_recipe
}

bool GrimoirePage::matches(const model::Recipe& r) const {
    if (m_filter.empty()) return true;
    std::string hay = r.title + " " + r.intent + " " + model::category_title(r.category);
    for (const auto& t : r.tools) hay += " " + t;
    for (auto& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return hay.find(m_filter) != std::string::npos;
}

void GrimoirePage::apply_list() {
    if (!m_g) return;
    const bool finding = !m_filter.empty();
    for (std::size_t h = 0; h < m_rows.size(); ++h) {
        if (!m_rows[h].header) continue;
        const bool open = finding || m_open_cats.count(m_rows[h].category);
        std::size_t total = 0, hits = 0;
        for (std::size_t k = h + 1; k < m_rows.size() && !m_rows[k].header; ++k) {
            const bool hit = matches(m_g->recipes[m_rows[k].recipe]);
            ++total;
            if (hit) ++hits;
            m_rows[k].row->set_visible(open && hit);
        }
        m_rows[h].row->set_visible(!finding || hits > 0);
        m_rows[h].arrow->set_from_icon_name(open ? "pan-down-symbolic" : "pan-end-symbolic");
        m_rows[h].count->set_text(finding ? std::to_string(hits) + " of " + std::to_string(total)
                                          : std::to_string(total));
    }
}

void GrimoirePage::show_recipe(const model::Recipe* r) {
    if (r != m_recipe) { m_revealed = false; m_show_known = false; }
    m_recipe = r;
    m_right.set_visible(r != nullptr);
    if (!r) return;
    m_title.set_text(r->title);
    m_intent.set_text(r->intent);
    const auto info = m_plan_infos.find(r->id);
    m_plan_info.set_visible(info != m_plan_infos.end());
    if (info != m_plan_infos.end()) m_plan_info.set_markup(info->second);
    m_keep.set_visible(r->category == "planned" || r->category == "mine");
    m_keep.set_label(r->category == "mine" ? "Remove from my recipes" : "Keep as my recipe");
    m_values = model::defaults(*r);
    refresh_needs();
    build_form();
    reassemble();
}

void GrimoirePage::refresh_needs() {
    while (auto* c = m_needs.get_first_child()) m_needs.remove(*c);
    if (!m_recipe) return;
    m_needs.append(*text_label("<b>Needs</b>"));
    for (const auto& t : m_recipe->tools) {
        const auto* e = m_inv ? m_inv->find(t) : nullptr;
        const bool ready = e && e->state == model::State::Ready;
        const char* colour = ready ? "#2ec27e" : (e && e->package) ? "#e5a50a" : "#e01b24";
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_markup("<span foreground=\"" + std::string(colour) + "\">●</span> " + esc(t));
        l->set_tooltip_text(e ? model::state_label(e->state) : "Not in the catalog");
        m_needs.append(*l);
        if (e && e->state == model::State::Missing && e->package) {
            auto b = Gtk::make_managed<Gtk::Button>("Install " + *e->package);
            b->add_css_class("ghost");
            b->add_css_class("small");
            const std::string tool = t, pkg = *e->package;
            b->signal_clicked().connect([this, tool, pkg] { if (on_install) on_install(tool, pkg); });
            m_needs.append(*b);
        }
    }
}

void GrimoirePage::build_form() {
    while (auto* c = m_form.get_first_child()) m_form.remove(*c);
    if (!m_recipe) return;
    auto grid = Gtk::make_managed<Gtk::Grid>();
    grid->set_row_spacing(6);
    grid->set_column_spacing(10);
    int row = 0;
    for (const auto& p : m_recipe->params) {
        auto label = Gtk::make_managed<Gtk::Label>(p.label + (p.optional || p.kind == model::ParamKind::Bool ? "" : " *"));
        label->set_xalign(1.0f);
        if (p.kind == model::ParamKind::Bool) {
            auto check = Gtk::make_managed<Gtk::CheckButton>(p.label);
            check->set_active(m_values[p.id] == "true");
            const std::string id = p.id;
            check->signal_toggled().connect([this, id, check] {
                m_values[id] = check->get_active() ? "true" : "false";
                reassemble();
            });
            grid->attach(*check, 1, row);
        } else {
            grid->attach(*label, 0, row);
            auto line = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
            auto entry = Gtk::make_managed<Gtk::Entry>();
            entry->set_hexpand(true);
            entry->set_text(m_values[p.id]);
            if (p.kind == model::ParamKind::Number) entry->set_input_purpose(Gtk::InputPurpose::DIGITS);
            const std::string id = p.id;
            entry->signal_changed().connect([this, id, entry] {
                m_values[id] = entry->get_text();
                reassemble();
            });
            line->append(*entry);
            if (p.kind == model::ParamKind::File || p.kind == model::ParamKind::Folder ||
                p.kind == model::ParamKind::Save) {
                auto pick = Gtk::make_managed<Gtk::Button>("Choose…");
                pick->add_css_class("ghost");
                pick->add_css_class("small");
                const model::Param param = p;
                pick->signal_clicked().connect([this, param, entry] { pick_path(param, entry); });
                line->append(*pick);
            }
            grid->attach(*line, 1, row);
        }
        ++row;
        if (!p.help.empty()) {
            auto help = Gtk::make_managed<Gtk::Label>(p.help);
            help->set_xalign(0.0f);
            help->set_wrap(true);
            help->add_css_class("dim-label");
            help->add_css_class("caption");
            grid->attach(*help, 1, row++);
        }
    }
    m_form.append(*grid);
}

void GrimoirePage::pick_path(const model::Param& p, Gtk::Entry* entry) {
    auto* win = dynamic_cast<Gtk::Window*>(get_root());
    if (!win) return;
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title(p.label);
    const auto done = [dialog, entry, kind = p.kind](const Glib::RefPtr<Gio::AsyncResult>& r) {
        try {
            Glib::RefPtr<Gio::File> f;
            if (kind == model::ParamKind::Folder)    f = dialog->select_folder_finish(r);
            else if (kind == model::ParamKind::Save) f = dialog->save_finish(r);
            else                                     f = dialog->open_finish(r);
            if (f) entry->set_text(f->get_path());   // -> signal_changed -> reassemble
        } catch (const Glib::Error&) {
            // dismissed: nothing to do
        }
    };
    if (p.kind == model::ParamKind::Folder)    dialog->select_folder(*win, done);
    else if (p.kind == model::ParamKind::Save) dialog->save(*win, done);
    else                                       dialog->open(*win, done);
}

void GrimoirePage::reassemble() {
    if (!m_recipe) return;
    std::string err;
    const auto script = model::assemble(*m_recipe, m_values, err);
    m_error.set_text(script ? "" : err);
    m_error.set_visible(!script);
    m_open.set_sensitive(script.has_value());
    m_open_flow.set_sensitive(script.has_value() && script->find(" | ") != std::string::npos);   // s017: a pipeline
    m_script = script.value_or("");

    // Until every input is filled, show the shape anyway: each empty input
    // as its name in capitals (FILE, PATTERN), dimmed, Open greyed.
    std::string shown = m_script;
    if (!script) {
        auto v = m_values;
        for (const auto& p : m_recipe->params) {
            std::string up;
            for (const char c : p.id) up += c == '_' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (v[p.id].empty() && !p.optional) v[p.id] = up;
            if (p.kind == model::ParamKind::Number && v[p.id].find_first_not_of("0123456789") != std::string::npos)
                v[p.id] = p.def.empty() ? "1" : p.def;
        }
        std::string e2;
        shown = model::assemble(*m_recipe, v, e2).value_or("");
    }
    m_preview.get_buffer()->set_text(shown);
    m_preview.set_opacity(script ? 1.0 : 0.6);

    m_shown = shown;
    sync_teaching();
}

// ── s007: the teaching layer ─────────────────────────────────────────────────
std::string GrimoirePage::task() const { return m_recipe ? "recipe:" + m_recipe->id : ""; }

bool GrimoirePage::explaining() const {
    return m_revealed || !teaching || !m_recipe || teaching(task());
}

void GrimoirePage::set_mastery(const model::Mastery* m) {
    m_mastery = m;
    sync_teaching();
}

void GrimoirePage::sync_teaching() {
    if (!m_recipe) return;
    const bool teach = !teaching || teaching(task());
    const model::LexParser lp;
    const auto runs = lp.parse(m_shown);
    const auto known = [this](const std::string& id) { return m_mastery && m_mastery->known(id); };
    m_teach_bar.set(teach, m_revealed, model::concepts_in(m_shown, runs), known);

    const bool show = explaining();
    m_explain_head->set_visible(show);
    m_explain.set_visible(show);
    if (!show) return;
    static const model::Mastery none;
    std::string lines;
    std::size_t folded = 0;
    for (const auto& n : model::notes(m_shown, runs, m_inv, m_mastery ? *m_mastery : none)) {
        if (n.known) ++folded;
        if (n.known && !m_show_known) continue;
        lines += "<tt><b>" + esc(n.piece) + "</b></tt>   " + esc(n.what) + "\n";
    }
    if (folded && !m_show_known)
        lines += "<span alpha=\"60%\">" + std::to_string(folded) + (folded == 1 ? " piece" : " pieces") +
                 " you know folded away. </span><a href=\"mage:show-known\">Show them</a>\n";
    else if (folded)
        lines += "<a href=\"mage:show-known\">Fold the pieces you know</a>\n";
    if (!lines.empty()) lines.pop_back();
    m_explain.set_markup(lines);
}

// ── s006: the planner's side of the page ─────────────────────────────────────
void GrimoirePage::set_planning(bool busy, const std::string& status) {
    m_plan.set_sensitive(!busy);
    m_ask.set_sensitive(!busy);
    m_plan.set_label(busy ? "Planning\u2026" : "Plan it");
    m_plan_status.set_visible(!status.empty());
    m_plan_status.set_markup(status);
}

void GrimoirePage::set_plan_info(const std::string& id, const std::string& markup) {
    m_plan_infos[id] = markup;
    if (m_recipe && m_recipe->id == id) {
        m_plan_info.set_markup(markup);
        m_plan_info.set_visible(true);
    }
}

void GrimoirePage::select(const std::string& id) {
    if (!m_g) return;
    for (const auto& lr : m_rows)
        if (!lr.header && m_g->recipes[lr.recipe].id == id) {
            m_open_cats.insert(lr.category);
            if (!lr.row->get_visible() && m_find) m_find->set_text("");   // a filter hid it
            apply_list();
            m_list.select_row(*lr.row);   // -> show_recipe
            return;
        }
}

}  // namespace mage
