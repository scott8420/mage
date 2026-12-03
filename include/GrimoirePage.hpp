#pragma once
// GrimoirePage -- s004, milestone 3: the recipes and the wizard.
//
//   recipes | the chosen one: what it does, what it needs (Install for the
//             missing), its inputs, the script Mage writes from them --
//             coloured by owner -- and an explain pane, piece by piece.
//
// A renderer over model::Grimoire + model::Inventory. The assembly is
// model::assemble's; Install and "Open as script" are callbacks the Shell
// wires to its own verbs.
#include "widgets/Widgets.hpp"
#include "model/Inventory.hpp"
#include "model/Recipe.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace mage {

class ScriptView;

class GrimoirePage : public widgets::Box {
public:
    // `inv` is kept by pointer (the Shell owns it; rescans update it in place).
    GrimoirePage(std::string_view name, const model::Inventory* inv, bool dark);
    ~GrimoirePage() override;

    void set_grimoire(const model::Grimoire* g);   // kept by pointer
    void refresh_needs();   // after a rescan: tool states may have changed

    std::function<void(const std::string& tool, const std::string& package)> on_install;
    std::function<void(const std::string& script)> on_open_script;

    // s006 -- milestone 5: "Describe it". The Shell asks Claude and adds the
    // planned recipe to the grimoire (category "planned"); Keep makes it one
    // of "mine" (saved), Remove drops one of mine.
    std::function<void(const std::string& ask)> on_plan;
    std::function<void(const std::string& id)>  on_keep;
    std::function<void(const std::string& id)>  on_forget;
    void set_planning(bool busy, const std::string& status);   // status: markup
    void set_plan_info(const std::string& id, const std::string& markup);   // shown with that recipe
    void select(const std::string& id);

private:
    void rebuild_list();
    void show_recipe(const model::Recipe* r);
    void build_form();
    void reassemble();
    void pick_path(const model::Param& p, Gtk::Entry* entry);

    const model::Grimoire*  m_g = nullptr;
    const model::Inventory* m_inv = nullptr;
    const model::Recipe*    m_recipe = nullptr;
    model::Values           m_values;
    std::string             m_script;   // the last good assembly ("" = none)
    bool                    m_painting = false;

    widgets::Entry          m_ask;
    widgets::Button         m_plan;
    widgets::Label          m_plan_status;
    widgets::Label          m_plan_info;
    widgets::Button         m_keep;
    std::map<std::string, std::string> m_plan_infos;
    widgets::ListBox        m_list;
    widgets::ScrolledWindow m_right_scroll;
    widgets::Box            m_right;
    widgets::Label          m_title;
    widgets::Label          m_intent;
    widgets::Box            m_needs;
    widgets::Box            m_form;
    widgets::Label          m_error;
    widgets::TextView       m_preview;
    widgets::Label          m_explain;
    widgets::Button         m_open;
    std::unique_ptr<ScriptView> m_colour;
};

}  // namespace mage
