#include "ScriptView.hpp"
#include "model/Concept.hpp"
#include "Log.hpp"
#include "model/Inventory.hpp"

#include <gtkmm/flowbox.h>
#include <gtkmm/label.h>
#include <gtkmm/tooltip.h>
#include <glibmm/main.h>

namespace mage {

namespace {
// One colour per owner, in model::Owner order. Two palettes: the look is dark
// always; the plain shell is usually light.
constexpr std::array<const char*, model::kOwnerCount> kDark = {
    "#ff7b72",   // Keyword   coral
    "#d2a8ff",   // Builtin   lilac
    "#f778ba",   // Function  pink
    "#79c0ff",   // External  blue
    "#a5d6ff",   // Flag      pale blue (the app's family)
    "#c9d1d9",   // Argument  near white
    "#ffa657",   // Plumbing  orange
    "#7ee787",   // Variable  green
    "#e3b341",   // Quote     amber
    "#f2cc60",   // MiniLang  gold
    "#8b949e",   // Comment   grey
};
constexpr std::array<const char*, model::kOwnerCount> kLight = {
    "#cf222e", "#8250df", "#bf3989", "#0550ae", "#0a69da", "#24292f",
    "#bc4c00", "#116329", "#7d4e00", "#953800", "#6e7781",
};
}  // namespace

ScriptView::ScriptView(std::string_view name, Gtk::TextView& view, const model::Inventory* inv, bool dark)
    : m_view(view), m_inv(inv), m_dark(dark),
      m_parser(std::make_unique<model::LexParser>()),
      m_legend(name, Gtk::Orientation::VERTICAL, 4) {
    auto buf = m_view.get_buffer();
    const auto& pal = m_dark ? kDark : kLight;
    for (int o = 0; o < model::kOwnerCount; ++o) {
        auto tag = buf->create_tag(std::string("owner-") + std::to_string(o));
        tag->property_foreground() = pal[static_cast<std::size_t>(o)];
        if (static_cast<model::Owner>(o) == model::Owner::Keyword ||
            static_cast<model::Owner>(o) == model::Owner::External)
            tag->property_weight() = 700;   // the two a reader scans for
        if (static_cast<model::Owner>(o) == model::Owner::Comment) tag->property_style() = Pango::Style::ITALIC;
        m_tags[static_cast<std::size_t>(o)] = tag;
    }
    // s005: a guardrail -- rm, dd, sudo, a download piped into a shell -- gets
    // a red wavy underline over its own colour.
    m_danger_tag = buf->create_tag("danger");
    m_danger_tag->property_underline() = Pango::Underline::ERROR;
    m_danger_tag->property_underline_rgba() = Gdk::RGBA(m_dark ? "#ff6b6b" : "#e01b24");
    buf->signal_changed().connect([this] { queue_recolor(); });

    m_view.set_has_tooltip(true);
    m_view.signal_query_tooltip().connect(sigc::mem_fun(*this, &ScriptView::on_query_tooltip), true);

    // The legend: one chip per owner. A chip spotlights its owner (the rest
    // dim); pressing it again, or another one, moves or clears the spotlight.
    m_legend.set_margin_start(12);
    m_legend.set_margin_end(12);
    m_legend.set_margin_top(8);
    auto hint = Gtk::make_managed<Gtk::Label>(
        "Coloured by who reads each piece. Hover a piece to see who; click a colour to spotlight it.");
    hint->set_xalign(0.0f);
    hint->set_wrap(true);
    hint->add_css_class("dim-label");
    hint->add_css_class("dim");
    m_legend.append(*hint);
    auto flow = Gtk::make_managed<Gtk::FlowBox>();
    flow->set_selection_mode(Gtk::SelectionMode::NONE);
    flow->set_max_children_per_line(12);
    flow->set_column_spacing(4);
    flow->set_row_spacing(4);
    flow->set_homogeneous(false);
    for (int o = 0; o < model::kOwnerCount; ++o) {
        auto chip = Gtk::make_managed<Gtk::ToggleButton>();
        auto l = Gtk::make_managed<Gtk::Label>();
        l->set_markup(std::string("<span foreground=\"") + pal[static_cast<std::size_t>(o)] +
                      "\">●</span>  " + model::owner_name(static_cast<model::Owner>(o)));
        chip->set_child(*l);
        chip->set_tooltip_text(model::owner_line(static_cast<model::Owner>(o)));
        chip->add_css_class("ghost");
        chip->add_css_class("small");
        chip->add_css_class("mode");
        chip->signal_toggled().connect([this, o, chip] {
            if (m_chip_painting) return;
            m_spot = chip->get_active() ? o : (m_spot == o ? -1 : m_spot);
            apply_spotlight();
        });
        m_chips[static_cast<std::size_t>(o)] = chip;
        flow->append(*chip);
    }
    m_legend.append(*flow);
}

void ScriptView::queue_recolor() {
    if (m_queued) return;
    m_queued = true;
    Glib::signal_idle().connect_once([this] {
        m_queued = false;
        recolor();
    });
}

void ScriptView::recolor() {
    auto buf = m_view.get_buffer();
    const bool was_modified = buf->get_modified();   // colouring is not an edit
    m_text = buf->get_text(true);
    m_runs = m_parser->parse(m_text);

    // Byte <-> char offsets: TextBuffer counts characters, the parser bytes.
    std::vector<int> char_of_byte(m_text.size() + 1, 0);
    m_byte_of_char.clear();
    int chars = 0;
    for (std::size_t b = 0; b < m_text.size(); ++b) {
        if ((static_cast<unsigned char>(m_text[b]) & 0xC0) != 0x80) {
            m_byte_of_char.push_back(static_cast<int>(b));
            char_of_byte[b] = chars++;
        } else {
            char_of_byte[b] = chars - 1;
        }
    }
    char_of_byte[m_text.size()] = chars;
    m_byte_of_char.push_back(static_cast<int>(m_text.size()));

    buf->remove_all_tags(buf->begin(), buf->end());
    for (const auto& r : m_runs) {
        auto a = buf->get_iter_at_offset(char_of_byte[r.begin]);
        auto b = buf->get_iter_at_offset(char_of_byte[r.end]);
        buf->apply_tag(m_tags[static_cast<std::size_t>(r.owner)], a, b);
    }
    m_dangers = model::dangers(m_text, m_runs);
    for (const auto& d : m_dangers)
        buf->apply_tag(m_danger_tag, buf->get_iter_at_offset(char_of_byte[d.begin]),
                       buf->get_iter_at_offset(char_of_byte[d.end]));
    if (buf->get_modified() != was_modified) buf->set_modified(was_modified);
    if (on_recolored) on_recolored();
    if (on_parsed) on_parsed();
}

std::size_t ScriptView::cursor_byte() const {
    const int ch = m_view.get_buffer()->get_insert()->get_iter().get_offset();
    if (ch < 0 || static_cast<std::size_t>(ch) >= m_byte_of_char.size()) return m_text.size();
    return static_cast<std::size_t>(m_byte_of_char[static_cast<std::size_t>(ch)]);
}

void ScriptView::apply_spotlight() {
    // The spotlit owner keeps its colour; the others fade to 30 %.
    const auto& pal = m_dark ? kDark : kLight;
    for (int o = 0; o < model::kOwnerCount; ++o) {
        Gdk::RGBA c(pal[static_cast<std::size_t>(o)]);
        if (m_spot >= 0 && o != m_spot) c.set_alpha(0.3);
        m_tags[static_cast<std::size_t>(o)]->property_foreground_rgba() = c;
    }
    m_chip_painting = true;
    for (int o = 0; o < model::kOwnerCount; ++o)
        m_chips[static_cast<std::size_t>(o)]->set_active(o == m_spot);
    m_chip_painting = false;
}

bool ScriptView::on_query_tooltip(int x, int y, bool keyboard, const Glib::RefPtr<Gtk::Tooltip>& tip) {
    Gtk::TextIter it;
    if (keyboard) {
        it = m_view.get_buffer()->get_insert()->get_iter();
    } else {
        int bx = 0, by = 0;
        m_view.window_to_buffer_coords(Gtk::TextWindowType::WIDGET, x, y, bx, by);
        if (!m_view.get_iter_at_location(it, bx, by)) return false;
    }
    const int ch = it.get_offset();
    if (ch < 0 || static_cast<std::size_t>(ch) >= m_byte_of_char.size()) return false;
    const auto at = static_cast<std::size_t>(m_byte_of_char[static_cast<std::size_t>(ch)]);
    const auto* run = model::run_at(m_runs, at);
    if (!run) return false;
    // s007: in Just do it, only a guardrail still speaks up.
    const bool teach = !teaching || teaching();
    std::string text;
    if (teach) {
        text = model::explain(*run, m_text, m_inv);
        // The ideas behind this piece, unless the person knows them already.
        for (const auto& id : model::concepts_for(*run, m_text)) {
            if (known && known(id)) continue;
            if (const auto* c = model::find_concept(id)) text += "\n\nIdea: " + c->title + " -- " + c->line;
            break;   // the most specific one; the bar above links them all
        }
    }
    for (const auto& d : m_dangers)
        if (at >= d.begin && at < d.end)
            text = "⚠ Careful: " + d.what + " " + d.why + "." + (text.empty() ? "" : "\n\n" + text);
    if (text.empty()) return false;
    tip->set_text(text);
    return true;
}

}  // namespace mage
