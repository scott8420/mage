#pragma once
#include <gtkmm/label.h>
#include <gtkmm/window.h>

#include <functional>
#include <string>

// ─────────────────────────────────────────────────────────────────────────────
// AboutWindow -- About Mage (s006b: a real one). Three tabs:
//
//   About    what Mage is, the version, the project link, the licence
//   Credits  who made it; every library it is built on, with the version it
//            runs with and its licence; what it talks to at run time
//   System   the facts a bug report needs (versions, distro, paths), with Copy
//
// The words and the credit list are data in core/About (the selftest checks
// every linked library is credited); this class only lays them out.
//
// Still the DIALOG-LIFETIME stone: a custom Gtk::Window (Gtk::AboutDialog is
// deprecated in GTK4), a hide-on-close singleton Shell builds once and
// re-presents. refresh() re-reads the System tab each time it opens.
// See docs/resources-and-dialog-lifetime.md.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage {


class AboutWindow : public Gtk::Window {
public:
    // `system_report`: Shell's facts (distro, inventory, paths), one per line.
    AboutWindow(Gtk::Window& parent, std::function<std::string()> system_report);
    ~AboutWindow() override;

    void refresh();   // the System tab, now

private:
    std::function<std::string()> m_report;
    std::string                  m_text;     // what Copy copies
    Gtk::Label*                  m_system = nullptr;
};

}  // namespace mage
