#pragma once
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
// FlowPage -- the flow editor (docs/flow-editor.md). s013 (F2) drew the
// pipeline as a stack; s014 (F3) makes it a CANVAS (Scott: "flowing like a
// mindmap"): tiles placed anywhere, folded to a title and one line, opened to
// show their insides; the person drags wires from an output dot to an input
// dot, and dropping a wire on empty canvas offers the boxes that fit there.
//
//   boxes      | [title of the flow]        New  Open…  Save  Save as…
//   (palette)  | ┌ 1 Read a file      cat ┐  ↑ ↓ ✕
//   Start with |  File [server.log    ][…]
//   Then       | └────────────────────────┘
//   End with   |      ↓ |
//              | ┌ 2 Keep lines ...  grep ┐
//              | ...
//              | problems, in words
//              | Teach / Just do it
//              | The script Mage writes (coloured by owner)
//              | [Preview]  [Open as script]
//
// A renderer over model::Flow. Every edit is a pure model::stack_* / set_value
// call run through the page's journal (core::Journal over model::FlowStore),
// so each is one undo step; typing in a field merges like typing. Preview runs
// the flow's pipeline through Data flow (PipeView) in the sandbox and paints
// each stage's output on the box it belongs to.
#include "widgets/Widgets.hpp"
#include <gtkmm/searchentry.h>
#include "core/Undo.hpp"
#include "model/Flow.hpp"
#include "model/Inventory.hpp"
#include "model/Concept.hpp"
#include "TeachBar.hpp"
#include "Runner.hpp"

#include <gtkmm/drawingarea.h>
#include <gtkmm/fixed.h>
#include <gtkmm/overlay.h>
#include <gtkmm/revealer.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Gtk { class Entry; class Label; class ListBoxRow; class Widget; class GestureDrag; }
namespace Cairo { class Context; }

namespace mage {

class ScriptView;
class PipeView;

class FlowPage : public widgets::Box {
public:
    FlowPage(std::string_view name, const model::Inventory* inv, bool dark);
    ~FlowPage() override;

    void set_library(const model::NodeLibrary* lib);   // kept by pointer
    void set_box_problems(const std::string& text);    // s022: your box files that did not load
    void set_examples(std::vector<model::Flow> examples);   // F5: the Examples menu
    // F6: a flow made elsewhere (a script's pipeline, a recipe); asks to save
    // the current one first. `note` shows under the diagram.
    void open_from(model::Flow f, const std::string& note);
    void set_sandbox(const std::string& dir) { m_sandbox = dir; }
    void refresh_needs();   // after a rescan: Install buttons may go

    // ── the journal, for the window's Undo / Redo while this page shows ──
    bool        can_undo() const { return m_journal.can_undo(); }
    bool        can_redo() const { return m_journal.can_redo(); }
    std::string undo_label() const { return m_journal.undo_label(); }
    std::string redo_label() const { return m_journal.redo_label(); }
    void        undo();
    void        redo();
    std::function<void()> on_journal;   // Undo / Redo changed: re-label the menu

    // ── the document ──
    bool dirty() const;
    // "Save changes?" when dirty, then `then` (also used by the window's close).
    void confirm_discard(std::function<void()> then);

    std::function<void(const std::string& tool, const std::string& package)> on_install;
    std::function<void(const std::string& script)> on_open_script;
    // s021: a run of the whole flow ended (the journal keeps it): its title,
    // the readable script, the .mageflow JSON, and how it ended.
    std::function<void(const std::string& title, const std::string& script, const std::string& flow,
                       int exit_code, bool signaled, int signal, bool sandbox)> on_ran;
    std::function<void(const std::string& id)>     on_concept;

    // s007 teaching: Teach / Just do it for the flow page ("flow").
    std::function<bool(const std::string& task)>            teaching;
    std::function<void(const std::string& task, bool teach)> on_teach;
    void set_mastery(const model::Mastery* m) { m_mastery = m; }
    void sync_teaching();

    // For the selftest-free smoke path and tests: the flow as it stands.
    const model::Flow& flow() const { return m_store.flow; }

private:
    using Journal = core::Journal<model::FlowStore>;

    // Every edit goes through here: one step, then repaint.
    // `select_after`: the box chosen once it is done (kept with the step, so
    // undo hands back the one chosen before and redo this one).
    void edit(const std::string& label, const model::Flow& next, const std::string& merge_key = {},
              bool rebuild_cards = true, std::optional<std::string> select_after = std::nullopt);
    void add_box(const std::string& def);
    void repaint(bool rebuild_cards);
    void rebuild_palette();
    void rebuild_canvas();
    Gtk::Widget* build_tile(const model::Node& n, const model::NodeDef* d);
    void draw_wires(const Cairo::RefPtr<Cairo::Context>& cr, int w, int h);
    // Port geometry, from where the tiles really are (Fixed + allocation).
    bool tile_box(const std::string& id, double& x, double& y, double& w) const;
    // `port`: the way out ("" or an If's "yes" / "no") when the dot is an output.
    bool port_at(double x, double y, std::string& node, bool& is_out, std::string& port, double reach = 11) const;
    void offer_boxes(const std::string& from, const std::string& port, double x, double y);   // a wire dropped on empty canvas
    void preview_loop();   // F4: a flow with a For each previews its file list only
    void grow_canvas();
    void repaint_script();
    void repaint_cards_state();   // selection, lines on each card (no rebuild)
    void pick_path(const model::Param& p, Gtk::Entry* entry);
    void select(const std::string& id);
    void preview();
    // F7: run the whole flow here, in the sandbox or in a folder the person
    // picks (after a list of the boxes that change files there).
    void run_flow(const std::string& dir, bool sandbox);
    void run_in_folder();
    void run_end(const RunEnd& end);
    void run_text(const std::string& text, bool is_err);   // onto the output, stderr in red
    void run_err_lines(const std::string& chunk);          // stderr: progress marks or red text
    void run_buttons();
    std::vector<std::string> writing_boxes() const;        // "4. Copy to a folder", ...
    // F8 (s019): the programs this flow's boxes call that are not installed
    // here (tool -> package, "" when no package offers it). Shown as Needs.
    std::vector<std::pair<std::string, std::string>> missing_tools() const;
    void repaint_needs();
    // The command that installs these tools' packages here ("" if unknown),
    // and, in `where`, a note when Mage runs in a toolbox or container.
    std::string install_line(const std::vector<std::string>& tools, std::string* where = nullptr) const;
    bool ready_to_run();          // false (and says why) when a program is missing
    void build_tool();            // Build a tool...: ask where, write the project, cmake it
    void build_in(const std::string& parent);
    void pick_build_folder();
    // libraries (catalog names) the tool could link that are not installed for building, with their package
    std::vector<std::pair<std::string, std::string>> missing_libraries(const std::vector<std::string>& libs) const;
    void show_cpp(bool cpp);      // the script area shows the bash or the C++
    // The files the part before For each lists, run in `cwd` (nullopt: it could not run).
    std::optional<std::vector<std::string>> list_files(const std::string& cwd, std::string& errs) const;

    void do_new();
    void do_open();
    void do_save(std::function<void()> then = {});
    void do_save_as(std::function<void()> then = {});
    bool save_to(const std::string& path);
    void load(const std::string& path);
    void note_saved();
    std::string display_name() const;
    bool explaining() const;

    const model::Inventory*   m_inv = nullptr;
    const model::NodeLibrary* m_lib = nullptr;
    const model::Mastery*     m_mastery = nullptr;
    model::FlowStore          m_store;
    Journal                   m_journal{m_store};
    model::Flow               m_saved;      // as last saved / opened (dirty = differs)
    std::string               m_path;       // "" = never saved
    std::string               m_selected;   // a box id ("" = none)
    std::string               m_sandbox;
    std::string               m_script;     // the last good bash ("" = none)
    bool                      m_painting = false;
    bool                      m_revealed = false;
    std::map<std::string, std::string> m_preview_out;   // box id -> markup of its stage

    struct Card {   // one tile on the canvas
        std::string  id;
        Gtk::Widget* frame = nullptr;
        Gtk::Label*  summary = nullptr;   // folded: the bash it stands for, short
        Gtk::Label*  line = nullptr;      // open: the bash it stands for (Teach)
        Gtk::Label*  idea = nullptr;      // open: "Idea: Pipes" (Teach)
        Gtk::Label*  out = nullptr;       // the preview (open: all; folded: "8 lines")
        std::map<std::string, Gtk::Entry*> entries;   // param id -> entry (text kinds)
    };
    std::vector<Card> m_cards;

    // A wire being drawn: from an output dot (or picked up off an input dot).
    struct Wiring {
        bool        on = false;
        std::string from;            // the box the wire comes out of
        std::string port;            // which way out of it ("" or an If's "yes" / "no")
        std::string lifted_to;       // picked up off this box's input ("" = new wire)
        double      x = 0, y = 0;    // the pointer, in canvas coordinates
        double      sx = 0, sy = 0;  // where the drag started
    } m_wiring;
    double m_move_x = 0, m_move_y = 0;   // a tile drag: where the tile started

    struct PaletteRow { std::string def; Gtk::ListBoxRow* row = nullptr; };
    std::vector<PaletteRow> m_palette_rows;

    widgets::Box            m_palette{"shell.flow.palette", Gtk::Orientation::VERTICAL, 2};   // s018b: a disclosure per kind
    std::set<std::string>   m_palette_open;   // s022: open groups, by id (all closed at first: the groups are the menu)
    Gtk::SearchEntry*       m_palette_search = nullptr;       // s022
    Gtk::Label*             m_box_problems = nullptr;         // s022
    widgets::Entry          m_title;
    widgets::Label          m_file;
    widgets::Button         m_new, m_open, m_save, m_save_as;
    widgets::Button         m_tidy;   // F4: lay the tiles out again (auto_layout), one undo step
    Gtk::MenuButton         m_examples_button;   // F5: flows that ship with Mage
    std::vector<model::Flow> m_examples;
    void open_flow(model::Flow f, const std::string& path);   // load() and the examples
    widgets::ScrolledWindow m_scroll;
    widgets::Box            m_main;
    Gtk::Overlay            m_canvas;
    Gtk::Fixed              m_fixed;
    Gtk::DrawingArea        m_wires;
    widgets::ScrolledWindow m_canvas_scroll;
    // "Add a box here": a small card on the canvas where a wire was dropped.
    // (Not a popover: under a drag's release a popover closed at once.)
    Gtk::Box                m_offer{Gtk::Orientation::VERTICAL, 2};
    bool                    m_offer_shown = false;
    void hide_offer();
    widgets::Label          m_empty;
    widgets::Label          m_problems;
    TeachBar                m_teach_bar;
    widgets::TextView       m_bash;
    widgets::Label          m_preview_note;
    widgets::Button         m_preview, m_open_script;
    widgets::ToggleButton   m_script_toggle{"shell.flow.script_toggle"};   // s018b: fold the script away
    Gtk::Revealer           m_script_reveal;
    std::unique_ptr<ScriptView> m_colour;
    std::unique_ptr<PipeView>   m_pipe;

    // ── F7: running inside Mage ──
    widgets::Button         m_run_sandbox, m_run_folder, m_pause, m_stop;
    widgets::Label          m_run_status;
    widgets::TextView       m_run_out;
    widgets::ScrolledWindow m_run_scroll;
    std::unique_ptr<BashRunner> m_runner;
    // ── F8: build a tool ──
    widgets::Button         m_build{"shell.flow.build", "Build a tool\u2026"};
    widgets::Box            m_needs{"shell.flow.needs", Gtk::Orientation::HORIZONTAL, 8};
    widgets::ToggleButton   m_show_bash{"shell.flow.show_bash"}, m_show_cpp{"shell.flow.show_cpp"};
    widgets::TextView       m_cpp{"shell.flow.cpp"};
    widgets::Label          m_cpp_note{"shell.flow.cpp_note"};
    std::string             m_ran_script, m_ran_flow;   // s021: the run in flight, for the journal
    bool                    m_ran_sandbox = true;
    bool                    m_building = false;   // the run in flight is a build
    std::string             m_build_dir;          // the tool's folder (while building)
    std::string             m_build_name;
    bool        m_paused = false;
    std::string m_err_buf;        // stderr not yet ended by a newline
    std::string m_run_where;      // "the sandbox" / the folder, for the status line
    std::string m_each;           // the For each box of the running flow ("" = no loop)
    int         m_run_total = -1; // files the loop will get (-1 = not known)
    int         m_run_done = 0;   // files begun
    std::string m_running_box;    // lit tile ("*" = every box: a plain pipeline runs at once)
};

}  // namespace mage
