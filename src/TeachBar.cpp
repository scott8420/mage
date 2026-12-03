#include "TeachBar.hpp"
#include "model/Concept.hpp"

#include <glibmm/markup.h>

namespace mage {

TeachBar::TeachBar(std::string_view name)
    : widgets::Box(name, Gtk::Orientation::HORIZONTAL, 10),
      m_switch(std::string(name) + ".switch", Gtk::Orientation::HORIZONTAL, 0),
      m_teach(std::string(name) + ".teach", "Teach"),
      m_just(std::string(name) + ".just", "Just do it"),
      m_links(std::string(name) + ".links"),
      m_explain(std::string(name) + ".explain", "Explain this") {
    add_css_class("teach-bar");
    m_switch.add_css_class("linked");
    m_teach.set_tooltip_text("Explain every piece, and link each to the idea behind it");
    m_just.set_tooltip_text("Just the script: no hovers, no explanations. \"Explain this\" stays one click away.");
    m_just.set_group(m_teach);
    m_switch.append(m_teach);
    m_switch.append(m_just);
    m_switch.set_valign(Gtk::Align::CENTER);
    append(m_switch);

    m_links.set_xalign(0.0f);
    m_links.set_wrap(true);
    m_links.set_hexpand(true);
    m_links.signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
        return true;
    }, false);
    append(m_links);

    m_explain.add_css_class("ghost");
    m_explain.set_tooltip_text("Show the explanations for this one, without switching back to Teach");
    m_explain.set_valign(Gtk::Align::CENTER);
    m_explain.signal_clicked().connect([this] { if (on_explain) on_explain(); });
    append(m_explain);

    m_teach.signal_toggled().connect([this] {
        if (m_painting || !m_teach.get_active()) return;
        if (on_mode) on_mode(true);
    });
    m_just.signal_toggled().connect([this] {
        if (m_painting || !m_just.get_active()) return;
        if (on_mode) on_mode(false);
    });
    set(true, false, {}, {});
}

void TeachBar::set(bool teach, bool revealed, const std::vector<std::string>& ids,
                   const std::function<bool(const std::string&)>& known) {
    m_painting = true;
    m_teach.set_active(teach);
    m_just.set_active(!teach);
    m_painting = false;

    const bool explain = teach || revealed;
    m_explain.set_visible(!explain);
    std::string m;
    if (explain && !ids.empty()) {
        m = "<span alpha=\"70%\">Ideas it uses:</span>  ";
        // New ideas first, the known ones after; at most kShown, then a count.
        constexpr std::size_t kShown = 7;
        std::vector<std::string> order;
        for (const auto& id : ids) if (!(known && known(id))) order.push_back(id);
        for (const auto& id : ids) if (known && known(id)) order.push_back(id);
        const std::size_t more = order.size() > kShown ? order.size() - kShown : 0;
        if (more) order.resize(kShown);
        bool first = true;
        for (const auto& id : order) {
            const auto* c = model::find_concept(id);
            if (!c) continue;
            if (!first) m += "  ·  ";
            first = false;
            const bool k = known && known(id);
            const std::string label = Glib::Markup::escape_text(c->title);
            m += "<a href=\"concept:" + id + "\" title=\"" + Glib::Markup::escape_text(c->line) + "\">" +
                 (k ? "<span alpha=\"60%\">✓ " + label + "</span>" : label) + "</a>";
        }
        if (more) m += "  <span alpha=\"60%\">and " + std::to_string(more) + " more</span>";
    } else if (!explain) {
        m = "<span alpha=\"70%\">Just the script.</span>";
    }
    m_links.set_markup(m);
    m_links.set_visible(!m.empty());
}

}  // namespace mage
