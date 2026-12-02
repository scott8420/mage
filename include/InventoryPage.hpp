#pragma once
// InventoryPage -- s002, milestone 1: the catalog crossed with this machine.
//
//   categories | tools (state badge, summary) | detail (flags, package, Install)
//
// A renderer over model::Inventory and nothing else: it never scans $PATH or
// reads the catalog itself, so the fixture-vs-real swap (CANON: fixture data
// through the real seam) cannot change this file. Like WelcomePage, it owns no
// rules: Rescan and Install are callbacks the Shell wires to its own verbs.
#include "widgets/Widgets.hpp"
#include "model/Inventory.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class InventoryPage : public widgets::Box {
public:
    explicit InventoryPage(std::string_view name);

    // Repaint from `inv` (kept by pointer; the Shell owns it). The selected
    // category and tool survive a rescan when they still exist.
    void set_inventory(const model::Inventory* inv);

    // One line under the header: "Installing fd-find...", "Installed fd-find."
    // `busy` greys Install and Rescan while something runs.
    void set_status(const std::string& text, bool busy);

    std::function<void()> on_rescan;
    std::function<void(const std::string& tool, const std::string& package)> on_install;

    // The special category rows (catalog ids never start with a space).
    static constexpr const char* kAll   = " all";
    static constexpr const char* kOther = " uncatalogued";

private:
    void rebuild_categories();
    void rebuild_tools();
    void show_detail(const model::Entry* e);
    std::string whatis(const std::string& command) const;   // man's one-liner, or ""

    const model::Inventory* m_inv = nullptr;
    std::string m_cat = kAll;        // the selected category id
    std::string m_sel;               // the selected entry's name
    std::vector<std::string> m_cat_ids;      // parallel to m_cats' rows
    std::vector<const model::Entry*> m_rows; // parallel to m_tools' rows
    bool m_painting = false;
    bool m_busy = false;

    widgets::Box     m_cat_column;
    widgets::ListBox m_cats;
    widgets::Box     m_middle;
    widgets::Label   m_summary;      // distro + counts
    widgets::Label   m_status;       // the last install / rescan said
    widgets::Entry   m_search;
    widgets::ScrolledWindow m_tools_scroll;
    widgets::ListBox m_tools;
    widgets::Button  m_rescan;
    widgets::ScrolledWindow m_detail_scroll;
    widgets::Box     m_detail;
    widgets::Label   m_d_name;
    widgets::Label   m_d_state;
    widgets::Label   m_d_summary;
    widgets::Label   m_d_facts;      // category, command / package
    widgets::Label   m_d_flags;
    widgets::Button  m_install;
    widgets::Button  m_manual;
};

}  // namespace mage
