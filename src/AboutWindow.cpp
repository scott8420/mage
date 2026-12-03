#include "AboutWindow.hpp"
#include "widgets/Widgets.hpp"
#include "Registry.hpp"
#include "core/About.hpp"
#include "Look.hpp"

#include <gtkmm/box.h>
#include <gtkmm/enums.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/separator.h>
#include <gtkmm/stack.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/version.h>
#include <gdkmm/clipboard.h>
#include <gdkmm/display.h>
#include <glibmm/markup.h>
#include <glibmm/main.h>

#include <gtk/gtk.h>
#include <libsecret/secret.h>
#include <libsoup/soup.h>
#include <spdlog/version.h>

namespace mage {

namespace {
std::string esc(const std::string& s) { return Glib::Markup::escape_text(s); }
std::string v3(unsigned a, unsigned b, unsigned c) {
    return std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c);
}

// The version each library is running with (or was built against, where the
// library has no run-time call), keyed by core::dependencies() name.
std::string version_of(const std::string& name) {
    if (name == "GTK 4") return v3(gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version());
    if (name == "gtkmm 4") return v3(GTKMM_MAJOR_VERSION, GTKMM_MINOR_VERSION, GTKMM_MICRO_VERSION);
    if (name == "GLib, glibmm and giomm") return v3(glib_major_version, glib_minor_version, glib_micro_version);
    if (name == "libsoup 3") return v3(soup_get_major_version(), soup_get_minor_version(), soup_get_micro_version());
    if (name == "libsecret") return v3(SECRET_MAJOR_VERSION, SECRET_MINOR_VERSION, SECRET_MICRO_VERSION);
    if (name == "spdlog") return v3(SPDLOG_VER_MAJOR, SPDLOG_VER_MINOR, SPDLOG_VER_PATCH);
    return "";
}

Gtk::Label* label(const std::string& markup, const char* css = nullptr, bool center = false) {
    auto* l = Gtk::make_managed<Gtk::Label>();
    l->set_markup(markup);
    l->set_wrap(true);
    l->set_xalign(center ? 0.5f : 0.0f);
    if (center) l->set_justify(Gtk::Justification::CENTER);
    if (css) l->add_css_class(css);
    return l;
}

Gtk::Widget* credit_row(const core::Credit& c, const std::string& version) {
    std::string m = "<b>" + esc(c.name) + "</b>";
    if (!version.empty()) m += "  <span alpha=\"65%\">" + esc(version) + "</span>";
    if (!c.license.empty()) m += "  <span alpha=\"65%\">· " + esc(c.license) + "</span>";
    m += "\n" + esc(c.what);
    if (!c.url.empty()) m += "\n<a href=\"" + esc(c.url) + "\">" + esc(c.url) + "</a>";
    auto* l = label(m);
    l->set_margin_bottom(8);
    return l;
}

Gtk::Box* section(Gtk::Box& into, const std::string& heading) {
    auto* h = label("<b>" + esc(heading) + "</b>", "dim");
    h->set_margin_top(10);
    into.append(*h);
    return &into;
}
}  // namespace

AboutWindow::AboutWindow(Gtk::Window& parent, std::function<std::string()> system_report)
    : m_report(std::move(system_report)) {
    set_name("shell.about");
    registry::add("shell.about", this);

    set_title("About Mage");
    set_modal(true);
    set_default_size(560, 560);
    set_transient_for(parent);
    set_hide_on_close(true);   // singleton: X hides, never destructs mid-session
    if (look::enabled()) {   // wear the app's look, violet like the Script page
        add_css_class("look");
        add_css_class("tint-violet");
    }

    auto* stack = Gtk::make_managed<Gtk::Stack>();
    stack->set_transition_type(Gtk::StackTransitionType::CROSSFADE);
    auto* hb = Gtk::make_managed<Gtk::HeaderBar>();
    hb->set_show_title_buttons(true);
    auto* switcher = Gtk::make_managed<Gtk::StackSwitcher>();
    switcher->set_stack(*stack);
    hb->set_title_widget(*switcher);
    set_titlebar(*hb);

    // ── About ──
    auto* about = Gtk::make_managed<widgets::Box>(widgets::unregistered, "shell.about.page",
                                                  Gtk::Orientation::VERTICAL, 10);
    about->set_margin(28);
    about->set_valign(Gtk::Align::CENTER);
    auto* logo = Gtk::make_managed<widgets::Image>(widgets::unregistered, "shell.about.logo");
    logo->set_from_icon_name("io.github.scott8420.Mage");   // the colourful one
    logo->set_pixel_size(128);
    about->append(*logo);
    about->append(*label("<span size='xx-large' weight='bold'>Mage</span>", nullptr, true));
    about->append(*label("Version " + esc(core::app_version()), "dim", true));
    about->append(*label("<span size='large'>" + esc(core::app_tagline()) + "</span>", nullptr, true));
    auto* summary = label(esc(core::app_summary()), nullptr, true);
    summary->set_max_width_chars(56);
    summary->set_margin_top(6);
    about->append(*summary);
    about->append(*label("<a href=\"https://github.com/scott8420/mage\">github.com/scott8420/mage</a>", nullptr, true));
    about->append(*label("© 2026 Scott  ·  MIT licence  ·  no warranty", "dim", true));
    stack->add(*about, "about", "About");

    // ── Credits ──
    auto* credits = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    credits->set_margin(22);
    section(*credits, "Made by");
    for (const auto& c : core::people()) credits->append(*credit_row(c, ""));
    section(*credits, "Built with");
    for (const auto& c : core::dependencies())
        credits->append(*credit_row(c, c.version.empty() ? version_of(c.name) : c.version));
    section(*credits, "Talks to, while it runs");
    for (const auto& c : core::services()) credits->append(*credit_row(c, ""));
    credits->append(*label("Thank you to everyone who builds and maintains these.", "dim"));
    auto* credits_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    credits_scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    credits_scroll->set_child(*credits);
    stack->add(*credits_scroll, "credits", "Credits");

    // ── System ──
    auto* sys = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 10);
    sys->set_margin(22);
    sys->append(*label("What to paste into a bug report.", "dim"));
    m_system = label("");
    m_system->set_selectable(true);
    m_system->set_focusable(false);   // else the tab opens with every line selected
    m_system->add_css_class("monospace");
    m_system->set_wrap(true);
    m_system->set_valign(Gtk::Align::START);
    auto* sys_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    sys_scroll->set_child(*m_system);
    sys_scroll->set_vexpand(true);
    sys->append(*sys_scroll);
    auto* copy = Gtk::make_managed<widgets::Button>(widgets::unregistered, "shell.about.copy", "Copy");
    copy->add_css_class("suggested-action");
    copy->add_css_class("act");
    copy->set_halign(Gtk::Align::END);
    copy->signal_clicked().connect([this, copy] {
        get_display()->get_clipboard()->set_text(m_text);
        copy->set_label("Copied");
        Glib::signal_timeout().connect_once([copy] { copy->set_label("Copy"); }, 1500);
    });
    sys->append(*copy);
    stack->add(*sys, "system", "System");

    set_child(*stack);
    refresh();
}

void AboutWindow::refresh() {
    std::string t = "Mage " + core::app_version() + "\n";
    t += "GTK " + version_of("GTK 4") + ", gtkmm " + version_of("gtkmm 4") + ", GLib " +
         version_of("GLib, glibmm and giomm") + "\n";
    t += "libsoup " + version_of("libsoup 3") + ", libsecret " + version_of("libsecret") + ", spdlog " +
         version_of("spdlog") + "\n";
    if (m_report) t += m_report();
    m_text = t;
    if (m_system) m_system->set_text(t);
}

AboutWindow::~AboutWindow() {
    registry::remove(this);
}

}  // namespace mage
