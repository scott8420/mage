// mage_selftest -- the headless core harness.
//
// A seed is only trustworthy if its paradigms are EXERCISED, not just described
// (CANON: "a claim in the doc isn't a fact until a consumer exercises it"). This
// runs the GTK-free core with no display, so a future you can trust the pump and
// the mapping before wiring any widget on top:
//   * Recents  -- move-to-front + trim + the JSON round-trip with stale-prune;
//   * TextMap  -- forward(selection) -> inverse(map_range) round-trips byte-exact
//                 across single-line / multi-line / cross-paragraph / UTF-8, and
//                 chrome lines are never landed on.
//
//   cmake --build build --target mage_selftest && ./build/mage_selftest

#include <cmath>
#include <functional>
#include "core/Document.hpp"
#include "core/Drawers.hpp"
#include "core/About.hpp"
#include "core/Look.hpp"
#include "core/Recents.hpp"
#include "core/Shortcuts.hpp"
#include "core/Stones.hpp"
#include "core/Undo.hpp"
#include "core/TextMap.hpp"
#include "core/TileText.hpp"
#include "model/Catalog.hpp"
#include "model/Distro.hpp"
#include "model/Inventory.hpp"
#include "model/Script.hpp"
#include "model/Recipe.hpp"
#include "model/Run.hpp"
#include "model/Plan.hpp"
#include "model/Concept.hpp"
#include "model/Trigger.hpp"
#include "model/Track.hpp"
#include "model/Flow.hpp"
#include "model/FlowCpp.hpp"
#include "model/Logbook.hpp"
#include "model/Tutor.hpp"
#include "../third_party/json.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>   // getpid (s005)
#include <optional>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace core = mage::core;

namespace {
int g_pass = 0, g_fail = 0;
void check(const std::string& name, bool ok, const std::string& detail = "") {
    if (ok) { ++g_pass; std::cout << "  PASS  " << name; }
    else    { ++g_fail; std::cout << "  FAIL  " << name; }
    if (!detail.empty()) std::cout << "  (" << detail << ")";
    std::cout << "\n";
}

// The FORWARD mapping, mirroring what a viewer's selection() would do: a
// (al,ac)-(cl,cc) mark -> V byte endpoints -> codepoint range + quote. Returns
// the byte endpoints too, so the round-trip through map_range can be exact.
struct Fwd { int cp_start, cp_end, bstart, bend; std::string quote, V; };
Fwd forward(const std::vector<core::FlatLine>& flat, int al, int ac, int cl, int cc) {
    std::vector<int> off;
    std::string V = core::visible_text(flat, off);
    int bstart = off[static_cast<std::size_t>(al)] +
                 std::min(ac, static_cast<int>(flat[static_cast<std::size_t>(al)].text.size()));
    int bend   = off[static_cast<std::size_t>(cl)] +
                 std::min(cc, static_cast<int>(flat[static_cast<std::size_t>(cl)].text.size()));
    std::string quote = V.substr(static_cast<std::size_t>(bstart),
                                 static_cast<std::size_t>(bend - bstart));
    int cps = core::utf8_length(V.substr(0, static_cast<std::size_t>(bstart)));
    int cpe = cps + core::utf8_length(quote);
    return {cps, cpe, bstart, bend, quote, V};
}

// Assert map_range inverts forward(): endpoints mapped back through byte_off
// reproduce the forward byte endpoints and reconstruct the same quote.
void roundtrip(const std::vector<core::FlatLine>& flat,
               int al, int ac, int cl, int cc, const std::string& what) {
    Fwd f = forward(flat, al, ac, cl, cc);
    std::vector<int> off;
    (void)core::visible_text(flat, off);
    core::LineCol s, e;
    const bool ok = core::map_range(flat, f.cp_start, f.cp_end, s, e);
    check("textmap: " + what + " maps", ok);
    if (!ok) return;
    const int rb0 = off[static_cast<std::size_t>(s.line)] + s.col;
    const int rb1 = off[static_cast<std::size_t>(e.line)] + e.col;
    check("textmap: " + what + " round-trips byte-exact",
          rb0 == f.bstart && rb1 == f.bend,
          std::to_string(rb0) + "," + std::to_string(rb1) +
          " vs " + std::to_string(f.bstart) + "," + std::to_string(f.bend));
    check("textmap: " + what + " reconstructs quote",
          f.V.substr(static_cast<std::size_t>(rb0),
                     static_cast<std::size_t>(rb1 - rb0)) == f.quote);
}
}  // namespace

int main() {
    std::cout << "mage_selftest -- recents pump + textmap mapping\n";

    // ── Undo -- the one door, two pictures, gestures, merging (s046) ──────────
    {
        std::cout << "\n-- undo --\n";
        using core::Stones;
        using core::Stone;
        using Clock = core::StoneJournal::Clock;
        using SnapMap = std::vector<std::pair<std::string, Stone>>;
        const auto snap = [](const Stones& s) {
            SnapMap out;
            for (const auto& id : s.ids()) out.emplace_back(id, *s.get(id));
            return out;
        };
        const auto names = [](const Stones& s) {
            std::string out;
            for (const auto& id : s.ids()) out += s.get(id)->name + ",";
            return out;
        };
        // A fixture: three stones, LOADED (not a user choice -- not undoable).
        struct Fix {
            Stones s;
            core::StoneJournal j{s};
            std::vector<std::string> sel;
            Fix() {
                s.set_door([this] { return j.open(); });
                j.set_selection_source([this] { return sel; });
                Stones::Loading load(s);
                for (const char* n : {"Ruby", "Jade", "Onyx"}) {
                    const auto id = s.fresh_id();
                    s.put(id, Stone{n, 3, s.pos_after({})});
                }
            }
        };

        // THE GATE. Every verb the page offers, from a fresh fixture: nothing
        // written with the door shut; at least one step; undoing them all puts
        // the model back exactly; redoing them all reproduces the result.
        for (const auto& v : core::stones::verbs()) {
            Fix f;
            const auto first = f.s.ids().front();
            const auto before = snap(f.s);
            v.run(f.j, f.s, first);
            const auto after = snap(f.s);
            const auto steps = f.j.size();
            check("gate/" + v.name + ": through the one door", f.s.strays() == 0,
                  std::to_string(f.s.strays()) + " stray write(s)");
            check("gate/" + v.name + ": is a step", steps > 0 && !(after == before));
            for (std::size_t i = 0; i < steps; ++i) f.j.undo();
            check("gate/" + v.name + ": undo puts it back exactly", snap(f.s) == before);
            for (std::size_t i = 0; i < steps; ++i) f.j.redo();
            check("gate/" + v.name + ": redo reproduces it", snap(f.s) == after);
        }
        {   // ...and the gate bites: a write around the door is counted.
            Fix f;
            const auto id = f.s.ids().front();
            f.s.put(id, Stone{"sneaky", 3, 0.5});
            check("gate: a write around the door is a stray", f.s.strays() == 1);
        }

        {   // Delete comes back whole, in its place, under its id, selected.
            Fix f;
            const auto ids = f.s.ids();
            f.sel = {ids[1]};
            core::stones::remove(f.j, f.s, ids[1]);
            f.sel = {ids[2]};      // the UI selects the neighbour...
            f.j.reselect(f.sel);   // ...and tells the step
            check("delete: gone", names(f.s) == "Ruby,Onyx,", names(f.s));
            check("delete: the label names it", f.j.undo_label() == "Delete “Jade”", f.j.undo_label());
            const auto r = f.j.undo();
            check("delete: undo -- back in its place", names(f.s) == "Ruby,Jade,Onyx,", names(f.s));
            check("delete: undo -- the same id", f.s.ids()[1] == ids[1]);
            check("delete: undo hands back its selection", r.selection == std::vector<std::string>{ids[1]});
            const auto r2 = f.j.redo();
            check("delete: redo -- gone again, the neighbour selected",
                  names(f.s) == "Ruby,Onyx," && r2.selection == std::vector<std::string>{ids[2]});
        }

        {   // Created records: undo removes, redo brings back the same id.
            Fix f;
            const auto first = f.s.ids()[0];
            const auto made = core::stones::add(f.j, f.s, "Opal", first);
            check("add: just after the one given", names(f.s) == "Ruby,Opal,Jade,Onyx,", names(f.s));
            f.j.undo();
            check("add: undone", !f.s.get(made));
            f.j.redo();
            check("add: redone, same id, same place", f.s.get(made) && names(f.s) == "Ruby,Opal,Jade,Onyx,");
        }

        {   // A no-op is not a step.
            Fix f;
            const auto id = f.s.ids()[0];
            core::stones::rename(f.j, f.s, id, "Ruby");
            core::stones::remove(f.j, f.s, "nope");
            core::stones::move_up(f.j, f.s, id);   // already first
            check("no-op: nothing kept", f.j.size() == 0 && !f.j.can_undo());
        }

        {   // Merging: arrows on the slider fold into one step inside the window.
            Fix f;
            const auto id = f.s.ids()[0];
            const auto t0 = Clock::now();
            core::stones::resize(f.j, f.s, id, 4);
            f.j.run("Size", {id}, [&] { auto v = *f.s.get(id); v.size = 5; f.s.put(id, v); }, "size:" + id,
                    t0 + std::chrono::milliseconds(400));
            f.j.run("Size", {id}, [&] { auto v = *f.s.get(id); v.size = 6; f.s.put(id, v); }, "size:" + id,
                    t0 + std::chrono::milliseconds(800));
            check("merge: three presses, one step", f.j.size() == 1, std::to_string(f.j.size()));
            f.j.run("Size", {id}, [&] { auto v = *f.s.get(id); v.size = 7; f.s.put(id, v); }, "size:" + id,
                    t0 + std::chrono::seconds(10));
            check("merge: after the window, a new step", f.j.size() == 2);
            f.j.undo();
            f.j.undo();
            check("merge: two undos, back to the start", f.s.get(id)->size == 3);
            // Another stone's key never merges into this one's step.
            Fix g;
            const auto a = g.s.ids()[0], b = g.s.ids()[1];
            core::stones::resize(g.j, g.s, a, 5);
            core::stones::resize(g.j, g.s, b, 5);
            check("merge: a different key is a different step", g.j.size() == 2);
            // Nor into a step that was undone.
            core::stones::resize(g.j, g.s, b, 6);
            g.j.undo();
            core::stones::resize(g.j, g.s, b, 7);
            check("merge: never into an undone step", g.j.size() == 2 && g.j.can_undo() && !g.j.can_redo());
            // Back to where it started inside the window: the step goes away.
            Fix h;
            const auto c = h.s.ids()[0];
            core::stones::resize(h.j, h.s, c, 4);
            core::stones::resize(h.j, h.s, c, 3);
            check("merge: there and back again is no step", h.j.size() == 0);
        }

        {   // A gesture is one step, however many writes the drag made.
            Fix f;
            const auto id = f.s.ids()[0];
            core::stones::drag_begin(f.j, f.s, id);
            for (int n = 4; n <= 9; ++n) core::stones::drag_to(f.j, f.s, id, n);
            check("gesture: open while dragging", f.j.in_gesture() && f.j.size() == 0);
            core::stones::drag_end(f.j);
            check("gesture: a six-write drag is one step", f.j.size() == 1 && f.s.get(id)->size == 9);
            f.j.undo();
            check("gesture: one undo, back to the start", f.s.get(id)->size == 3);
            // Escape mid-drag: back, and nothing kept.
            core::stones::drag_begin(f.j, f.s, id);
            core::stones::drag_to(f.j, f.s, id, 7);
            f.j.cancel();
            check("gesture: cancel puts it back and keeps nothing",
                  f.s.get(id)->size == 3 && !f.j.in_gesture() && f.j.can_redo());
            // Ctrl+Z mid-drag: the drag becomes a step, then is undone.
            core::stones::drag_begin(f.j, f.s, id);
            core::stones::drag_to(f.j, f.s, id, 2);
            f.j.undo();
            check("gesture: undo mid-drag closes the drag, then undoes it",
                  !f.j.in_gesture() && f.s.get(id)->size == 3 && f.j.can_redo());
            check("gesture: no stray writes", f.s.strays() == 0);
        }

        {   // A new step forgets the redo branch; Move keeps both stones in one step.
            Fix f;
            const auto ids = f.s.ids();
            core::stones::move_down(f.j, f.s, ids[0]);
            check("move: one step for both stones", f.j.size() == 1 && names(f.s) == "Jade,Ruby,Onyx,", names(f.s));
            f.j.undo();
            check("move: undone", names(f.s) == "Ruby,Jade,Onyx,");
            core::stones::rename(f.j, f.s, ids[2], "Coal");
            check("redo branch: a new step forgets it", !f.j.can_redo() && f.j.size() == 1);
        }

        {   // The cap: the oldest step falls off; the newest still undoes.
            Fix f;
            const auto id = f.s.ids()[0];
            for (std::size_t i = 0; i < core::StoneJournal::kMax + 20; ++i)
                core::stones::rename(f.j, f.s, id, "n" + std::to_string(i));
            check("cap: kMax steps kept", f.j.size() == core::StoneJournal::kMax);
            f.j.undo();
            check("cap: the newest still undoes", f.s.get(id)->name == "n" + std::to_string(core::StoneJournal::kMax + 18));
        }

        {   // on_change: the UI hears every journal change (labels, greying).
            Fix f;
            int heard = 0;
            f.j.set_on_change([&] { ++heard; });
            core::stones::rename(f.j, f.s, f.s.ids()[0], "X");
            f.j.undo();
            f.j.redo();
            f.j.clear();
            check("on_change: step, undo, redo, clear -- four", heard == 4, std::to_string(heard));
        }
    }

    // ── Drawers: at most one open, the scrim iff one is open ─────────────────
    {
        std::cout << "[drawers]\n";
        using Side = core::Drawers::Side;
        core::Drawers d;
        check("drawers: start closed, no scrim", d.open() == Side::None && !d.scrim());
        check("drawers: close when closed changes nothing", !d.close());
        check("drawers: toggle left opens it", d.toggle(Side::Left) && d.is_open(Side::Left) && d.scrim());
        check("drawers: toggle right closes left, opens right",
              d.toggle(Side::Right) && d.is_open(Side::Right) && !d.is_open(Side::Left));
        check("drawers: show the open one changes nothing", !d.show(Side::Right));
        check("drawers: toggle the open one closes it", d.toggle(Side::Right) && !d.scrim());
        d.show(Side::Left);
        check("drawers: close closes whichever is open", d.close() && d.open() == Side::None);
        check("drawers: None is never 'open'", !d.is_open(Side::None));
        // The keys the drawers advertise are wired: both toggles in the registry.
        int wired = 0;
        for (const auto& r : core::shortcut_registry())
            if (r.action == "win.toggle-left-drawer" || r.action == "win.toggle-right-drawer") ++wired;
        check("drawers: both toggles have a registered key", wired == 2);
    }

    std::cout << "-----------------------------------------------\n";

    // -- Recents: list ops + JSON round-trip with prune -----------------------
    {
        std::vector<std::string> l;
        core::recents_add(l, "/a");
        core::recents_add(l, "/b");
        core::recents_add(l, "/c");
        check("recents: newest first", l.size() == 3 && l.front() == "/c");
        core::recents_add(l, "/a");
        check("recents: re-add moves to front (no dup)",
              l.size() == 3 && l.front() == "/a");
        core::recents_add(l, "/x/");
        check("recents: trailing slash normalised",
              std::find(l.begin(), l.end(), "/x") != l.end() &&
              std::find(l.begin(), l.end(), "/x/") == l.end());
        std::vector<std::string> cap;
        for (int i = 0; i < 20; ++i)
            core::recents_add(cap, "/p" + std::to_string(i), 8);
        check("recents: trim to max (8)", cap.size() == 8 && cap.front() == "/p19");

        const std::string base =
            (std::filesystem::temp_directory_path() / "mage_selftest_recents").string();
        std::error_code ec;
        std::filesystem::remove_all(base, ec);
        const std::string live = base + "/live";
        std::filesystem::create_directories(live, ec);
        const std::string file = base + "/recent.json";

        std::vector<std::string> to_save = {live, base + "/GONE"};
        check("recents: save ok", core::save_recents(file, to_save));
        auto loaded = core::load_recents(file);
        check("recents: load prunes the missing path",
              loaded.size() == 1 && loaded.front() == live);
        check("recents: missing file -> empty",
              core::load_recents(base + "/nope.json").empty());
    }

    // -- s002: the document-lifecycle stone ------------------------------------
    std::cout << "\n-- document lifecycle (s002) --\n";
    {
        // The shared naming rule (menu, Recent page, welcome page).
        const auto lab = core::recents_labels({"/home/s/notes.txt", "/home/s/work/notes.txt", "/home/s/plan.txt"});
        check("recents labels: unique names stay bare", lab.size() == 3 && lab[2] == "plan.txt", lab.size() == 3 ? lab[2] : "");
        check("recents labels: a clash gets its parent folder",
              lab[0] == "notes.txt  (s)" && lab[1] == "notes.txt  (work)", lab[0] + " | " + lab[1]);
        check("recents labels: trailing slash still names it",
              core::recents_labels({"/x/Proj/"}).front() == "Proj");
        check("recents labels: no entries, no labels", core::recents_labels({}).empty());

        core::DocState d;
        check("title: closed -> just the app", core::window_title("Mage", d) == "Mage");
        d.open = true;
        check("title: untitled", core::window_title("Mage", d) == "Untitled \u2014 Mage", core::window_title("Mage", d));
        d.path = "/home/s/notes.txt";
        check("title: the file's stem", core::window_title("Mage", d) == "notes \u2014 Mage", core::window_title("Mage", d));
        d.dirty = true;
        check("title: a dot while unsaved", core::window_title("Mage", d) == "\u2022 notes \u2014 Mage", core::window_title("Mage", d));
        d.path = "/home/s/.bashrc";
        check("title: a dotfile is named, not blank", core::doc_display_name(d) == ".bashrc", core::doc_display_name(d));

        check("utf8: ascii + accents + emoji", core::valid_utf8("plain caf\u00e9 \U0001F600"));
        check("utf8: a lone continuation byte is refused", !core::valid_utf8(std::string("a\x80" "b")));
        check("utf8: an overlong NUL is refused", !core::valid_utf8(std::string("\xC0\x80")));
        check("utf8: a surrogate is refused", !core::valid_utf8(std::string("\xED\xA0\x80")));
        check("utf8: a cut-off sequence is refused", !core::valid_utf8(std::string("ok\xE2\x82")));

        const auto base = std::filesystem::temp_directory_path() / "mage_selftest_doc";
        std::error_code ec;
        std::filesystem::remove_all(base, ec);
        std::filesystem::create_directories(base, ec);
        const std::string f = (base / "a.txt").string();
        const std::string body = "line one\nl\u00EFne two\n";
        std::string why, back;
        check("doc io: write", core::write_text_file(f, body, why), why);
        check("doc io: no .tmp left behind", !std::filesystem::exists(f + ".tmp"));
        check("doc io: read round-trips byte-exact", core::read_text_file(f, back, why) && back == body, why);
        check("doc io: overwrite replaces", core::write_text_file(f, "x", why) && core::read_text_file(f, back, why) && back == "x");
        check("doc io: a missing file says so", !core::read_text_file((base / "nope.txt").string(), back, why) && !why.empty(), why);
        check("doc io: a folder is refused", !core::read_text_file(base.string(), back, why), why);
        { std::ofstream bin(base / "b.bin", std::ios::binary); bin << std::string("\xFF\xFE\x00\x01", 4); }
        check("doc io: binary is refused, not shown", !core::read_text_file((base / "b.bin").string(), back, why), why);
        check("doc io: an unwritable folder fails cleanly",
              !core::write_text_file((base / "no_such_dir" / "c.txt").string(), "x", why), why);
        std::filesystem::remove_all(base, ec);

        // The commands that need a document: Close is one, and each with a key
        // is a wired registry row, so greying it greys the key too.
        const auto& da = core::doc_actions();
        check("doc actions: close is a document command",
              std::find(da.begin(), da.end(), "close") != da.end());
        int keyed = 0;
        for (const auto& r : core::shortcut_registry())
            for (const auto& a : da)
                if (r.action == "win." + a && !r.accels.empty()) ++keyed;
        check("doc actions: save, save-as, close and check, run, stop all have keys", keyed == 6, std::to_string(keyed));
        bool ctrl_w = false;
        for (const auto& r : core::shortcut_registry())
            if (r.action == "win.close") ctrl_w = std::find(r.accels.begin(), r.accels.end(), "<Ctrl>w") != r.accels.end();
        check("doc actions: Close is Ctrl+W", ctrl_w);
    }

    // -- TextMap: forward/inverse round-trip ----------------------------------
    {
        // A scene as a viewer flattens it:
        //   0 "The Cellar"     title  (non-prose)
        //   1 ""               gap    (non-prose)
        //   2 "She opened the" prose, para_start   <- para 1, wrap 1
        //   3 "old iron door." prose               <- para 1, wrap 2
        //   4 "Caf\u00e9 dust." prose, para_start  <- para 2 (UTF-8: é)
        std::vector<core::FlatLine> flat = {
            {"The Cellar",     false, false},
            {"",               false, false},
            {"She opened the", true,  true },
            {"old iron door.", true,  false},
            {"Caf\xC3\xA9 dust.", true, true },
        };
        roundtrip(flat, 2, 0, 2, 14, "single line");
        roundtrip(flat, 2, 4, 3, 8,  "multi-line (soft wrap)");
        roundtrip(flat, 2, 0, 4, 10, "cross-paragraph");
        roundtrip(flat, 4, 0, 4, 6,  "UTF-8 span (accented)");

        // Chrome is never landed on: a range covering all prose starts on line 2.
        std::vector<int> off;
        (void)core::visible_text(flat, off);
        core::LineCol s, e;
        core::map_range(flat, 0, 3, s, e);
        check("textmap: start snaps to prose, never chrome", s.line == 2);

        // Degenerate / empty inputs fail cleanly.
        check("textmap: empty range rejected", !core::map_range(flat, 5, 5, s, e));
        std::vector<core::FlatLine> no_prose = {{"Title", false, false}};
        check("textmap: no prose -> false", !core::map_range(no_prose, 0, 3, s, e));
    }
    // -- Shortcuts: the registry paradigm, exercised ---------------------------
    // A seed's claim isn't a fact until a consumer exercises it. The registry's
    // whole promise is that a key and its advertised row can't drift, because
    // both read one list -- so the guard that matters is pure and lives here:
    // no two chords may collide. (App wires from this same list; ShortcutsDialog
    // renders from it.)
    {
        namespace sc = mage::core;

        check("shortcuts: format_accel renders modifiers + key",
              sc::format_accel("<Ctrl><Shift>n") == "Ctrl+Shift+N",
              sc::format_accel("<Ctrl><Shift>n"));
        check("shortcuts: format_accel maps a named key to its glyph",
              sc::format_accel("<Ctrl>question") == "Ctrl+?",
              sc::format_accel("<Ctrl>question"));

        {
            sc::ShortcutSpec derived; derived.accels = {"<Ctrl>question", "<Ctrl>slash"};
            check("shortcuts: display_keys derives + joins accels",
                  derived.display_keys() == "Ctrl+?  /  Ctrl+/",
                  derived.display_keys());
            sc::ShortcutSpec doc; doc.keys = "Click a recent";
            check("shortcuts: display_keys prefers an explicit key string",
                  doc.display_keys() == "Click a recent");
        }

        check("shortcuts: registry is populated",
              !sc::shortcut_registry().empty(),
              std::to_string(sc::shortcut_registry().size()) + " specs");
        check("shortcuts: registry is accel-collision-free",
              sc::find_accel_collisions().empty(),
              sc::find_accel_collisions().empty()
                  ? "clean" : sc::find_accel_collisions().front());

        // Sections authored A-Z + contiguous: the dialog walks linearly and
        // starts a heading on change, so a stray out-of-order row would split a
        // section into two headings.
        {
            std::vector<std::string> secs;
            for (const auto& r : sc::shortcut_registry())
                if (secs.empty() || secs.back() != r.section) secs.push_back(r.section);
            std::vector<std::string> sorted = secs;
            std::sort(sorted.begin(), sorted.end());
            check("shortcuts: sections are contiguous and A-Z ordered", secs == sorted);
        }

        // The doc-only half of the paradigm: a gesture row documents without
        // binding (no accels), but must still show keys.
        {
            bool ok = true, saw_doc_only = false;
            for (const auto& r : sc::shortcut_registry())
                if (r.action.empty()) {
                    saw_doc_only = true;
                    if (!r.accels.empty() || r.keys.empty()) ok = false;
                }
            check("shortcuts: a doc-only row binds nothing but still displays keys",
                  ok && saw_doc_only);
        }
    }


    // ── The quick-settings-tile stone: the app side of what the tile sends ──
    // The SAME cases tools/test_extension_lib.mjs runs against lib.js, so the
    // shell's cleaning and the app's can't drift apart unnoticed.
    {
        namespace tile = core::tile;
        using W = tile::Where;
        check("tile: CRLF -> LF, trailing blanks off, ends trimmed",
              tile::cleaned("  One.  \r\nTwo. \t\r\n") == "One.\nTwo.");
        check("tile: blank runs squeezed to one blank line",
              tile::cleaned("A.\n\n\n\nB.") == "A.\n\nB.");
        check("tile: blanks inside a line are kept",
              tile::cleaned("a  b\tc") == "a  b\tc");
        check("tile: lone CR is a line break",
              tile::cleaned("a\rb") == "a\nb");
        {
            auto r = tile::request("   ", W::Line);
            check("tile: empty line -> nothing, no error", r.text.empty() && r.error.empty());
        }
        check("tile: empty clipboard / selection -> its own error",
              tile::request("", W::Clipboard).error == "The clipboard has no text." &&
              tile::request("\n", W::Selection).error == "Nothing is selected.");
        check("tile: text -> cleaned text",
              tile::request(" The ball was thrown by Sam. ").text == "The ball was thrown by Sam.");
        {
            auto over = tile::request(std::string(tile::kMaxChars + 1, 'x'));
            check("tile: too long -> error, nothing taken", over.text.empty() && !over.error.empty());
            check("tile: exactly the cap is fine",
                  tile::request(std::string(tile::kMaxChars, 'x')).text.size() == tile::kMaxChars);
        }
        check("tile: the cap counts characters, not bytes",
              tile::codepoints("\xc3\xa9t\xc3\xa9") == 3);   // "été"
    }


    // ── Catalog + inventory (s002, milestone 1) ───────────────────────────────
    {
        std::cout << "\n-- catalog --\n";
        namespace m = mage::model;
        std::string err;

        // The REAL catalog: the bytes the gresource embeds.
        std::ifstream in(MAGE_CATALOG_FILE);
        std::stringstream ss;
        ss << in.rdbuf();
        const auto real = m::parse_catalog(ss.str(), err);
        check("catalog: the shipped catalog.json parses and validates", real.has_value(), err);
        if (real) {
            check("catalog: at least 40 tools", real->tools.size() >= 40,
                  std::to_string(real->tools.size()));
            bool every_cat_used = true;
            for (const auto& c : real->categories) {
                bool used = false;
                for (const auto& t : real->tools) used |= t.category == c.id;
                every_cat_used &= used;
            }
            check("catalog: every category has a tool", every_cat_used);
            bool every_pkg = true;
            for (const auto& t : real->tools)
                for (const char* d : {"fedora", "ubuntu", "arch"}) {
                    m::Distro dd{d, d == std::string("ubuntu") ? std::vector<std::string>{"debian"}
                                                               : std::vector<std::string>{}, ""};
                    every_pkg &= m::package_for(t, dd).has_value();
                }
            check("catalog: every tool names a package on Fedora, Ubuntu and Arch", every_pkg);
        }

        const auto bad = [&](const std::string& json, const std::string& want, const std::string& what) {
            std::string e;
            const auto c = m::parse_catalog(json, e);
            check("catalog: rejects " + what, !c && e.find(want) != std::string::npos, e);
        };
        bad("{ not json", "not valid JSON", "broken JSON");
        bad(R"({"version":2,"categories":[],"tools":[]})", "version 2", "an unknown version");
        bad(R"({"version":1,"categories":[{"id":"t"}],"tools":[
              {"name":"a","category":"t","summary":"s"},{"name":"a","category":"t","summary":"s"}]})",
            "listed twice", "a duplicate tool");
        bad(R"({"version":1,"categories":[{"id":"t"}],"tools":[{"name":"a","category":"x","summary":"s"}]})",
            "unknown category", "an unknown category");
        bad(R"({"version":1,"categories":[{"id":"t"}],"tools":[{"name":"a","category":"t"}]})",
            "no summary", "a tool with no summary");

        std::cout << "\n-- distro --\n";
        const auto fed = m::parse_os_release(
            "NAME=\"Fedora Linux\"\nID=fedora\n# a comment\n\nPRETTY_NAME=\"Fedora Linux 41 (Workstation Edition)\"\n");
        check("distro: Fedora's id and pretty name",
              fed.id == "fedora" && fed.id_like.empty() && fed.pretty == "Fedora Linux 41 (Workstation Edition)");
        const auto rocky = m::parse_os_release("ID=\"rocky\"\nID_LIKE=\"rhel centos fedora\"\n");
        check("distro: ID_LIKE splits into a list, tried after ID",
              rocky.keys() == std::vector<std::string>{"rocky", "rhel", "centos", "fedora"});
        check("distro: single quotes and no os-release at all",
              m::parse_os_release("ID='arch'").id == "arch" && m::parse_os_release("").name() == "this system");

        std::cout << "\n-- inventory --\n";
        // A fixture catalog with one tool for each way a lookup can go.
        const auto fix = m::parse_catalog(R"({"version":1,
            "categories":[{"id":"t","label":"Text"},{"id":"f","label":"Files"}],
            "tools":[
              {"name":"grep","category":"t","summary":"s"},
              {"name":"bat","category":"t","summary":"s","commands":["bat","batcat"]},
              {"name":"fd","category":"f","summary":"s","commands":["fd","fdfind"],
               "packages":{"fedora":"fd-find","debian":"fd-find"}},
              {"name":"odd","category":"f","summary":"s","packages":{"debian":null}},
              {"name":"nopkg","category":"f","summary":"s","package":""}
            ]})", err);
        check("inventory: the fixture catalog parses", fix.has_value(), err);
        if (fix) {
            const m::Distro ubuntu{"ubuntu", {"debian"}, "Ubuntu 24.04"};
            check("distro: the install command fits the family (dnf, apt, pacman; none when unknown)",
                  m::Distro{"fedora", {}, ""}.install_command({"gcc-c++", "cmake"}) == "sudo dnf install gcc-c++ cmake" &&
                      ubuntu.install_command({"g++"}) == "sudo apt install g++" &&
                      m::Distro{"manjaro", {"arch"}, ""}.install_command({"cmake"}) == "sudo pacman -S cmake" &&
                      m::Distro{"rocky", {"rhel", "centos", "fedora"}, ""}.install_command({"x"}) == "sudo dnf install x" &&
                      m::Distro{"plan9", {}, ""}.install_command({"x"}).empty() && ubuntu.install_command({}).empty());
            check("distro: a toolbox, a Flatpak and a container are told apart",
                  m::install_place([](const char* p) { return std::string(p) == "/run/.toolboxenv" || std::string(p) == "/run/.containerenv"; }) == "toolbox" &&
                      m::install_place([](const char* p) { return std::string(p) == "/.flatpak-info"; }) == "flatpak" &&
                      m::install_place([](const char* p) { return std::string(p) == "/.dockerenv"; }) == "container" &&
                      m::install_place([](const char*) { return false; }).empty());
            const m::Distro fedora{"fedora", {}, ""};
            const std::map<std::string, std::string> exes{
                {"grep", "/usr/bin/grep"}, {"batcat", "/usr/bin/batcat"}, {"zzz", "/usr/local/bin/zzz"},
                {"aaa", "/usr/bin/aaa"}};
            const auto inv = m::build_inventory(*fix, exes, ubuntu);
            const auto st = [&](const char* n) {
                const auto* e = inv.find(n);
                return e ? e->state : m::State::Uncatalogued;
            };
            check("inventory: installed + catalogued is Ready", st("grep") == m::State::Ready);
            const auto* bat = inv.find("bat");
            check("inventory: a tool found under its other command name is Ready (batcat)",
                  bat && bat->state == m::State::Ready && bat->command == "batcat" &&
                  bat->path == "/usr/bin/batcat");
            const auto* fd = inv.find("fd");
            check("inventory: catalogued, not installed is Missing, with the distro's package",
                  fd && fd->state == m::State::Missing && fd->package == "fd-find");
            check("inventory: ID_LIKE finds the package (ubuntu -> debian)",
                  fd && fd->package == "fd-find");
            check("inventory: null for this distro is Unavailable", st("odd") == m::State::Unavailable);
            check("inventory: no package anywhere is Unavailable", st("nopkg") == m::State::Unavailable);
            check("inventory: a catalogued tool's other command is not Uncatalogued",
                  inv.find("batcat") == nullptr);
            check("inventory: on $PATH, not catalogued is Uncatalogued", st("zzz") == m::State::Uncatalogued &&
                  inv.find("zzz") && inv.find("zzz")->category.empty());
            check("inventory: catalog order, then uncatalogued A-Z",
                  inv.entries.size() == 7 && inv.entries[0].name == "grep" &&
                  inv.entries[5].name == "aaa" && inv.entries[6].name == "zzz");
            const auto c = inv.counts();
            check("inventory: counts", c.ready == 2 && c.missing == 1 && c.unavailable == 2 &&
                  c.uncatalogued == 2 && c.catalogued() == 5);
            check("inventory: counts per category",
                  inv.counts("t").ready == 2 && inv.counts("f").missing == 1);
            const auto onfed = m::build_inventory(*fix, exes, fedora);
            check("inventory: same catalog, other distro: odd falls back to its default package",
                  onfed.find("odd")->state == m::State::Missing && onfed.find("odd")->package == "odd");
            auto more = exes;
            more["odd"] = "/opt/odd/bin/odd";
            check("inventory: installed beats not-offered (built from source)",
                  m::build_inventory(*fix, more, ubuntu).find("odd")->state == m::State::Ready);
        }

        // scan_path: the real probe's half that touches disk, on a temp tree.
        namespace fs = std::filesystem;
        const auto base = fs::temp_directory_path() / "mage_selftest_path";
        fs::remove_all(base);
        fs::create_directories(base / "a");
        fs::create_directories(base / "b");
        fs::create_directories(base / "a" / "adir");
        const auto touch = [](const fs::path& p, bool exec) {
            std::ofstream(p) << "#!/bin/sh\n";
            fs::permissions(p, exec ? fs::perms::owner_all : fs::perms::owner_read | fs::perms::owner_write);
        };
        touch(base / "a" / "tool", true);
        touch(base / "a" / "plain", false);
        touch(base / "b" / "tool", true);
        touch(base / "b" / "other", true);
        fs::create_symlink(base / "b" / "other", base / "a" / "link");
        const auto found = m::scan_path((base / "a").string() + ":" + (base / "nope").string() + ":" +
                                        (base / "b").string());
        check("scan: executables found, PATH order wins",
              found.contains("tool") && found.at("tool") == (base / "a" / "tool").string() &&
              found.contains("other"));
        check("scan: not executable, folders and missing PATH dirs are skipped",
              !found.contains("plain") && !found.contains("adir"));
        check("scan: a symlink to an executable counts", found.contains("link"));
        fs::remove_all(base);
    }


    // ── The look (s002b: wired in) ────────────────────────────────────────────
    {
        std::cout << "\n-- look --\n";
        namespace lk = mage::core::look;
        const auto problems = lk::lint(lk::mage_nav());
        check("look: Mage's sidebar lints clean", problems.empty(),
              problems.empty() ? "" : problems.front());
        std::ifstream in(MAGE_LOOK_CSS);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string css = ss.str();
        check("look: look.css is there", !css.empty());
        auto have = lk::css_tints(css);
        auto want = lk::tints();
        std::sort(have.begin(), have.end());
        std::sort(want.begin(), want.end());
        check("look: every tint has a window rule in look.css, and none extra", have == want);
        check("look: no double hyphen inside a look.css comment",
              !lk::css_comment_has_double_hyphen(css));
        lk::PageStates ps;
        check("look: page states start -> running -> results -> start",
              ps.begin() && !ps.begin() && ps.finish() && !ps.stop() && ps.reset());
    }


    // ── The script view (s003, milestone 2) ───────────────────────────────────
    {
        std::cout << "\n-- script --\n";
        namespace m = mage::model;
        using O = m::Owner;
        const m::LexParser lp;
        // The owner of the run that starts where `needle` first appears
        // (after `skip` bytes), or Comment+1 sentinel when no run starts there.
        const auto own = [&](const std::string& src, const std::string& needle, std::size_t skip = 0) {
            const auto runs = lp.parse(src);
            const auto at = src.find(needle, skip);
            for (const auto& r : runs)
                if (r.begin == at) return std::optional<m::Run>(r);
            return std::optional<m::Run>();
        };
        const auto is = [&](const std::string& src, const std::string& needle, O o, std::size_t skip = 0) {
            const auto r = own(src, needle, skip);
            return r && r->owner == o;
        };
        const std::string p1 = "grep -i 'err[0-9]' log.txt | sort -r > out.txt 2>&1";
        check("script: an external app, its flag, its regex, its argument",
              is(p1, "grep", O::External) && is(p1, "-i", O::Flag) &&
              is(p1, "'err", O::MiniLang) && own(p1, "'err")->lang == "regex" &&
              is(p1, "log.txt", O::Argument) && own(p1, "log.txt")->cmd == "grep");
        check("script: pipe, redirect and 2>&1 are plumbing; the next command is an app",
              is(p1, "|", O::Plumbing) && is(p1, "sort", O::External) && is(p1, ">", O::Plumbing) &&
              is(p1, "2>&1", O::Plumbing) && is(p1, "out.txt", O::Argument));
        const std::string p2 = "if [[ -f $f ]]; then echo \"got $f\"; fi";
        check("script: keywords, [[ ]] and a builtin",
              is(p2, "if", O::Keyword) && is(p2, "[[", O::Keyword) && is(p2, "]]", O::Keyword) &&
              is(p2, "then", O::Keyword) && is(p2, "echo", O::Builtin) && is(p2, "fi", O::Keyword));
        check("script: variables, inside quotes too",
              is(p2, "$f", O::Variable) && is(p2, "$f", O::Variable, p2.find("got")));
        check("script: double-quoted text is a quote", is(p2, "\"got", O::Quote));
        const std::string p3 = "sed -e 's/a/b/' x | awk -F: '{print $1}' /etc/passwd";
        check("script: sed -e takes a sed program; awk's program after -F",
              is(p3, "'s/a/b/'", O::MiniLang) && own(p3, "'s/a/b/'")->lang == "sed" &&
              is(p3, "x", O::Argument) && is(p3, "'{print", O::MiniLang) &&
              own(p3, "'{print")->lang == "awk" && is(p3, "/etc/passwd", O::Argument));
        const std::string p4 = "n=$(wc -l < \"$f\")  # count\nshow() { echo hi; }\nshow";
        check("script: an assignment, $( ) with a command inside, a comment",
              is(p4, "n=", O::Variable) && is(p4, "$(", O::Plumbing) && is(p4, "wc", O::External) &&
              is(p4, "<", O::Plumbing) && is(p4, "# count", O::Comment));
        check("script: a function defined here, and called",
              is(p4, "show", O::Function) && is(p4, "show", O::Function, p4.rfind("show")));
        const std::string p5 = "for x in a b; do echo $x; done\ncase $1 in\n  -h|--help) usage ;;\nesac";
        check("script: for VAR in LIST; case PATTERN)",
              is(p5, "x", O::Variable) && is(p5, "in", O::Keyword) && is(p5, "a", O::Argument) &&
              is(p5, "do", O::Keyword) && is(p5, "done", O::Keyword) &&
              is(p5, "-h", O::Argument) && is(p5, "usage", O::External) && is(p5, "esac", O::Keyword));
        const std::string p6 = "cat <<EOF\nhello $USER | not a pipe\nEOF\necho after";
        check("script: a here-document's body is text, and code resumes after it",
              is(p6, "hello", O::Quote) && is(p6, "echo", O::Builtin));
        check("script: [[ =~ ]] takes a regex",
              is("[[ $a =~ ^x+$ ]]", "^x", O::MiniLang));
        // Nothing breaks on garbage: unterminated quotes, stray operators.
        bool sane = true;
        for (const std::string g : {"echo 'open", "echo \"$(", "| | ;; ))", "${", "$((", "`", "a\\", ""}) {
            const auto runs = lp.parse(g);
            std::size_t last = 0;
            for (const auto& r : runs) { sane &= r.begin >= last && r.end > r.begin && r.end <= g.size(); last = r.end; }
        }
        check("script: broken input still gives ordered, in-bounds runs", sane);
        const auto sample = lp.parse(m::sample_script());
        bool every = true;
        for (int o = 0; o < m::kOwnerCount; ++o) {
            bool seen = false;
            for (const auto& r : sample) seen |= static_cast<int>(r.owner) == o;
            every &= seen;
        }
        check("script: the sample shows every owner", every);
        const auto ex = m::explain(*own(p1, "|"), p1, nullptr);
        check("script: hover text names the owner and explains the pipe",
              ex.find("Plumbing") == 0 && ex.find("stdout") != std::string::npos);
    }


    // ── Recipes (s004, milestone 3) ──────────────────────────────────────────
    {
        std::cout << "\n-- recipes --\n";
        namespace m = mage::model;
        namespace fs = std::filesystem;
        std::string err;
        const auto slurp = [](const char* f) { std::ifstream in(f); std::stringstream ss; ss << in.rdbuf(); return ss.str(); };
        const auto g = m::parse_grimoire(slurp(MAGE_RECIPES_FILE), err);
        check("recipes: the shipped recipes.json parses and validates", g.has_value(), err);
        const auto cat = m::parse_catalog(slurp(MAGE_CATALOG_FILE), err);
        if (g && cat) {
            {
                // s010: the list is grouped, Claude's and mine first, each group once.
                m::Grimoire gg = *g;
                m::Recipe mine = gg.recipes.back(); mine.id = "zz-mine"; mine.category = "mine";
                gg.recipes.push_back(mine);
                const auto order = m::list_order(gg);
                bool grouped = order.size() == gg.recipes.size() && gg.recipes[order[0]].category == "mine";
                std::set<std::string> closed;
                std::string prev;
                for (const auto i : order) {
                    const auto& c = gg.recipes[i].category;
                    if (c != prev) { if (closed.count(c)) grouped = false; closed.insert(prev); prev = c; }
                }
                bool titled = true;
                for (const auto& r : g->recipes)
                    if (m::category_rank(r.category) >= 8) titled = false;
                check("recipes: the list is grouped by category, my recipes first, every category known",
                      grouped && titled && m::category_title("text") == "Text" &&
                      m::category_title("planned") == "Planned by Claude");
            }
            check("recipes: at least 30 (s010)", g->recipes.size() >= 30, std::to_string(g->recipes.size()));
            bool tools_known = true;
            std::string unknown;
            for (const auto& r : g->recipes)
                for (const auto& t : r.tools)
                    if (!cat->tool(t)) { tools_known = false; unknown = r.id + ": " + t; }
            check("recipes: every tool a recipe needs is in the catalog", tools_known, unknown);

            // Every recipe assembles from awkward inputs and bash -n accepts it.
            const auto base = fs::temp_directory_path() / "mage_selftest_recipes";
            fs::remove_all(base);
            fs::create_directories(base);
            bool all_ok = true;
            std::string bad;
            for (const auto& r : g->recipes) {
                auto v = m::defaults(r);
                for (const auto& p : r.params) {
                    if (p.kind == m::ParamKind::Number) continue;
                    if (p.kind == m::ParamKind::Bool) { v[p.id] = "true"; continue; }
                    v[p.id] = "it's \"odd\" $(touch PWNED) `x` & *.txt";
                }
                std::string e;
                const auto script = m::assemble(r, v, e);
                if (!script) { all_ok = false; bad = r.id + ": " + e; continue; }
                const auto f = base / (r.id + ".sh");
                std::ofstream(f) << *script;
                if (std::system(("bash -n '" + f.string() + "' 2>/dev/null").c_str()) != 0) { all_ok = false; bad = r.id; }
            }
            check("recipes: every one assembles from hostile inputs, and bash -n accepts it", all_ok, bad);

            // s007: the pipe visualizer's prefix scripts are valid bash too.
            {
                bool prefixes_ok = true;
                std::size_t piped = 0;
                std::string pbad;
                for (const auto& r : g->recipes) {
                    std::string e;
                    const auto script = m::assemble(r, m::defaults(r), e);
                    if (!script) continue;
                    const auto runs = m::LexParser().parse(*script);
                    const auto ps = m::pipelines(*script, runs);
                    if (!ps.empty()) ++piped;
                    for (const auto& pl : ps)
                        for (std::size_t k = 0; k < pl.stages.size(); ++k) {
                            const auto f = base / (r.id + "_p" + std::to_string(k) + ".sh");
                            std::ofstream(f) << m::pipe_prefix(*script, runs, pl, k);
                            if (std::system(("bash -n '" + f.string() + "' 2>/dev/null").c_str()) != 0) {
                                prefixes_ok = false;
                                pbad = r.id + " stage " + std::to_string(k);
                            }
                        }
                }
                check("concepts: every recipe pipeline's prefixes pass bash -n", prefixes_ok, pbad);
                check("concepts: some recipes have a pipeline to show", piped >= 2, std::to_string(piped));
            }

            // s009: every track step points at things that exist.
            {
                std::set<std::string> rids;
                for (const auto& r : g->recipes) rids.insert(r.id);
                const auto lint = m::lint_tracks(rids);
                check("tracks: three tracks, every step's concept and recipe exist, quizzes answered in the script",
                      lint.empty() && m::tracks().size() >= 3, lint.empty() ? "" : lint.front());
            }

            // Run two for real, in a temp folder, with a hostile file name.
            const auto run = [&](const std::string& id, m::Values v) {
                std::string e;
                const auto script = m::assemble(*g->find(id), v, e);
                if (!script) return std::string("ASSEMBLE: ") + e;
                std::ofstream(base / "run.sh") << *script;
                const std::string cmd = "cd '" + base.string() + "' && bash run.sh 2>&1";
                std::string out;
                if (FILE* p = popen(cmd.c_str(), "r")) {
                    char buf[256];
                    while (fgets(buf, sizeof buf, p)) out += buf;
                    pclose(p);
                }
                return out;
            };
            const std::string odd = "my 'odd' file $(touch PWNED).txt";
            std::ofstream(base / odd) << "alpha one\nbeta it's $(x)\nALPHA two\n";
            const auto kept = run("keep-lines", {{"file", odd}, {"pattern", "alpha"}, {"ignore_case", "true"}});
            check("recipes: keep-lines runs on a hostile file name, nothing injected",
                  kept == "alpha one\nALPHA two\n" && !fs::exists(base / "PWNED"), kept);
            const auto kept2 = run("keep-lines", {{"file", odd}, {"pattern", "it's $(x)"}});
            check("recipes: a pattern with quotes and $( ) is passed as text",
                  kept2 == "beta it's $(x)\n" && !fs::exists(base / "PWNED"), kept2);
            std::ofstream(base / "s.txt") << "a.b/c aXb/c\n";
            const auto rep = run("replace-text", {{"file", "s.txt"}, {"find", "a.b/c"}, {"with", "x&y\\z"}});
            check("recipes: replace-text takes find and with literally (. / & \\)",
                  rep == "x&y\\z aXb/c\n", rep);
            std::ofstream(base / "c.csv") << "a,1\nb,2\nc,39\n";
            check("recipes: pull-column with a separator",
                  run("pull-column", {{"file", "c.csv"}, {"column", "1"}, {"separator", ","}}) == "a\nb\nc\n");
            check("recipes: sum-column",
                  run("sum-column", {{"file", "c.csv"}, {"column", "2"}, {"separator", ","}}) == "42\n");

            // s010: the new recipes, for real, on awkward names.
            {
                const auto del = run("delete-lines", {{"file", odd}, {"word", "beta"}});
                check("recipes: delete-lines on a hostile name", del == "alpha one\nALPHA two\n" && !fs::exists(base / "PWNED"), del);
                std::ofstream(base / "a list.txt") << "x\ny\nz\n";
                std::ofstream(base / "b list.txt") << "y\n";
                const auto only = run("only-in-first", {{"file", "a list.txt"}, {"other", "b list.txt"}});
                check("recipes: only-in-first", only == "x\nz\n", only);
                std::ofstream(base / "v.csv") << "b,1\na,2\nb,3\n";
                const auto vals = run("column-values", {{"file", "v.csv"}, {"column", "1"}, {"separator", ","}});
                check("recipes: column-values", vals == "a\nb\n", vals);
                const auto diffed = run("compare-files", {{"old", "a list.txt"}, {"new", "b list.txt"}});
                check("recipes: compare-files shows - and + lines", diffed.find("-x\n") != std::string::npos &&
                                                                     diffed.find("a list.txt") != std::string::npos, diffed);
                const auto wc = run("count-words", {{"file", odd}});
                check("recipes: count-words", wc.find(" 3 ") != std::string::npos || wc.rfind("3 ", 0) == 0, wc);

                const auto pics = base / "my pics";
                fs::create_directories(pics);
                std::ofstream(pics / "a 'b' $(x).jpeg") << "1";
                std::ofstream(pics / "c.jpeg") << "2";
                std::ofstream(pics / "d.png") << "3";
                run("rename-many", {{"folder", "my pics"}, {"from", "jpeg"}, {"to", "jpg"}, {"prefix", "trip "}});
                check("recipes: rename-many changes the ending and adds the prefix, nothing else",
                      fs::exists(pics / "trip a 'b' $(x).jpg") && fs::exists(pics / "trip c.jpg") &&
                      fs::exists(pics / "d.png") && !fs::exists(pics / "c.jpeg") && !fs::exists(base / "PWNED"));

                const auto recent = run("changed-recently", {{"folder", "my pics"}, {"days", "2"}});
                check("recipes: changed-recently lists new files", recent.find("trip c.jpg") != std::string::npos, recent);

                const auto dup = base / "dup dir";
                fs::create_directories(dup);
                std::ofstream(dup / "one") << "same";
                std::ofstream(dup / "two") << "same";
                std::ofstream(dup / "three") << "other";
                const auto dups = run("duplicates", {{"folder", "dup dir"}});
                check("recipes: duplicates finds the pair and only the pair",
                      dups.find("/one") != std::string::npos && dups.find("/two") != std::string::npos &&
                      dups.find("three") == std::string::npos, dups);

                fs::create_directories(base / "e" / "with" / "empty");
                fs::create_directories(base / "e" / "full");
                std::ofstream(base / "e" / "full" / "f") << "x";
                run("delete-empty-folders", {{"folder", "e"}});
                check("recipes: delete-empty-folders removes empty ones (and those left empty), keeps the rest",
                      !fs::exists(base / "e" / "with") && fs::exists(base / "e" / "full" / "f"));

                std::system(("cd '" + base.string() + "' && tar -czf 'pack $(x).tar.gz' 'dup dir'").c_str());
                const auto un = run("extract-archive", {{"archive", "pack $(x).tar.gz"}, {"into", "out 'dir'"}});
                check("recipes: extract-archive unpacks a .tar.gz into a new folder",
                      fs::exists(base / "out 'dir'" / "dup dir" / "one") && !fs::exists(base / "PWNED"), un);
                const auto unk = run("extract-archive", {{"archive", "a list.txt"}, {"into", "o"}});
                check("recipes: extract-archive says so for a file it does not know",
                      unk.find("does not know") != std::string::npos, unk);
            }
            fs::remove_all(base);
        }
        // Quoting and validation, directly.
        check("recipes: shell_quote leaves safe words, quotes the rest",
              m::shell_quote("a/b-c.txt") == "a/b-c.txt" && m::shell_quote("a b") == "'a b'" &&
              m::shell_quote("it's") == "'it'\\''s'" && m::shell_quote("") == "''");
        const auto mini = m::parse_grimoire(R"({"version":1,"recipes":[{"id":"r","title":"T",
            "params":[{"id":"f","kind":"file"},{"id":"n","kind":"number","default":"3"},{"id":"i","kind":"bool"}],
            "template":"head {{i?-q}} -n {{n|int}} {{f}}"}]})", err);
        check("recipes: a small grimoire parses", mini.has_value(), err);
        if (mini) {
            const auto& r = mini->recipes[0];
            std::string e;
            check("recipes: a missing input is refused, by name",
                  !m::assemble(r, {}, e) && e.find("f") != std::string::npos);
            check("recipes: a number that is not one is refused", !m::assemble(r, {{"f", "x"}, {"n", "3;rm"}}, e));
            const auto out = m::assemble(r, {{"f", "-rf"}}, e);
            check("recipes: a dropped flag leaves one space; a path starting with - gets ./",
                  out && out->find("head -n 3 ./-rf\n") != std::string::npos, out ? *out : e);
            const auto on = m::assemble(r, {{"f", "x"}, {"i", "true"}}, e);
            check("recipes: a set bool adds its flag", on && on->find("head -q -n 3 x\n") != std::string::npos);
        }
        {
            std::string e;
            check("recipes: a template naming an unknown input is refused",
                  !m::parse_grimoire(R"({"version":1,"recipes":[{"id":"r","title":"T","template":"x {{nope}}"}]})", e) &&
                  e.find("nope") != std::string::npos);
        }
    }

    // -- Run (s005, milestone 4): guardrails, exit words, history, sandbox ------
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        const m::LexParser lp;
        const auto whats = [&](const std::string& sc) {
            std::string out;
            for (const auto& d : m::dangers(sc, lp.parse(sc))) out += (out.empty() ? "" : "|") + d.what;
            return out;
        };
        check("run: rm -rf is a guardrail, named with its flags", whats("rm -rf build\n") == "rm -rf", whats("rm -rf build\n"));
        check("run: rm --recursive counts as -r", whats("rm --recursive d\n") == "rm -r");
        check("run: plain rm still is one", whats("rm notes.txt\n") == "rm");
        check("run: /bin/rm is rm", whats("/bin/rm x\n") == "rm");
        check("run: sudo, and what it runs", whats("sudo rm -rf /\n") == "sudo|rm -rf", whats("sudo rm -rf /\n"));
        check("run: dd, mkfs.ext4, shred", whats("dd if=a of=b\nmkfs.ext4 /dev/x\nshred f\n") == "dd|mkfs.ext4|shred");
        check("run: chmod -R yes, chmod alone no", whats("chmod -R 777 .\nchmod +x a.sh\n") == "chmod -R");
        check("run: a download piped into a shell", whats("curl -fsSL https://x.example | bash\n") == "curl | bash",
              whats("curl -fsSL https://x.example | bash\n"));
        check("run: ... even through sudo", whats("wget -qO- u | sudo sh\n") == "wget | sh|sudo",
              whats("wget -qO- u | sudo sh\n"));
        check("run: find -delete", whats("find . -name '*.o' -delete\n") == "find -delete");
        check("run: writing onto a disk device, but not /dev/null",
              whats("echo x > /dev/sda\necho y > /dev/null\n") == "> /dev/sda");
        check("run: inside $( ) and if counts", whats("x=$(rm a)\nif true; then rm -r d; fi\n") == "rm|rm -r");
        check("run: words in quotes and comments never trip it",
              whats("echo 'rm -rf /'  # sudo rm -rf\necho \"dd shred\"\ngrep rm notes.txt\n").empty(),
              whats("echo 'rm -rf /'  # sudo rm -rf\necho \"dd shred\"\ngrep rm notes.txt\n"));
        check("run: the sample script is guardrail-free", whats(m::sample_script()).empty(), whats(m::sample_script()));
        {
            const std::string sc = "ls\nrm -rf x\n";
            const auto d = m::dangers(sc, lp.parse(sc));
            check("run: a guardrail spans its command word", d.size() == 1 && sc.substr(d[0].begin, d[0].end - d[0].begin) == "rm");
        }
#ifdef MAGE_RECIPES_FILE
        {
            std::ifstream f(MAGE_RECIPES_FILE);
            std::stringstream ss; ss << f.rdbuf();
            std::string e;
            const auto g = m::parse_grimoire(ss.str(), e);
            bool clean = g.has_value();
            std::string bad;
            if (g)
                for (const auto& r : g->recipes) {
                    m::Values v = m::defaults(r);
                    for (const auto& p : r.params) if (!v.count(p.id) || v[p.id].empty()) v[p.id] = p.kind == m::ParamKind::Number ? "1" : "x";
                    // s010: two recipes delete or stop things on purpose; Mage asks first.
                    const std::map<std::string, std::string> meant = {
                        {"delete-empty-folders", "find -delete"}, {"stop-process", "pkill"}};
                    const auto sc = m::assemble(r, v, e);
                    if (!sc) continue;
                    const auto it = meant.find(r.id);
                    const std::string want = it == meant.end() ? "" : it->second;
                    if (whats(*sc) != want) { clean = false; bad = r.id + ": " + whats(*sc); }
                }
            check("run: no recipe trips a guardrail, but the two that must (and they do)", clean, bad);
        }
#endif
        check("run: exit words", m::exit_words(0, false, 0) == "Success (0)" &&
                                 m::exit_words(127, false, 0) == "Command not found (127)" &&
                                 m::exit_words(130, false, 0) == "Stopped by Ctrl+C (SIGINT) (130)" &&
                                 m::exit_words(0, true, 9) == "Killed (SIGKILL)" &&
                                 m::exit_words(7, false, 0) == "Failed (7)", m::exit_words(130, false, 0));

        // History: newest first, capped; output capped from the front; the pump round-trips.
        std::vector<m::RunRecord> h;
        for (int i = 0; i < 25; ++i) {
            m::RunRecord r;
            r.when = 1000 + i; r.title = "t" + std::to_string(i); r.exit_code = i; r.where = "/tmp/a b";
            r.sandbox = i % 2; r.check_only = i % 3 == 0; r.signaled = i == 24; r.signal = i == 24 ? 15 : 0; r.ms = i * 10;
            r.output = i == 24 ? std::string(m::kMaxOutput + 500, 'x') + "THE END\n" : "out " + std::to_string(i) + "\n";
            m::history_add(h, std::move(r));
        }
        check("run: history is newest first and capped", h.size() == m::kMaxHistory && h.front().title == "t24" &&
                                                         h.back().title == "t5");
        check("run: a long output keeps its tail", h.front().output.size() < m::kMaxOutput + 100 &&
                                                   h.front().output.find("THE END") != std::string::npos);
        const fs::path dir = fs::temp_directory_path() / ("mage-selftest-run-" + std::to_string(::getpid()));
        fs::remove_all(dir);
        const std::string file = (dir / "sub" / "history.json").string();
        h[1].output = std::string("bad utf8 \xff\xfe here\n");
        check("run: history saves (making its folder)", m::save_history(file, h));
        const auto back = m::load_history(file);
        bool same = back.size() == h.size();
        for (std::size_t i = 0; same && i < h.size(); ++i)
            same = back[i].when == h[i].when && back[i].title == h[i].title && back[i].where == h[i].where &&
                   back[i].sandbox == h[i].sandbox && back[i].check_only == h[i].check_only &&
                   back[i].exit_code == h[i].exit_code && back[i].signaled == h[i].signaled &&
                   back[i].signal == h[i].signal && back[i].ms == h[i].ms && (i == 1 || back[i].output == h[i].output);
        check("run: history round-trips every field", same);
        check("run: output that is not UTF-8 still saves", back.size() > 1 && back[1].output.find("here") != std::string::npos);
        std::ofstream(file) << "{ not json";
        check("run: a broken history file loads as empty", m::load_history(file).empty());
        check("run: a missing history file loads as empty", m::load_history((dir / "none.json").string()).empty());

        // The sandbox: made fresh, refuses a folder it did not make, and a script really runs in it.
        std::string why;
        const fs::path sb = dir / "sandbox";
        check("run: the sandbox is made", m::make_sandbox(sb.string(), why), why);
        check("run: it holds the sample files", fs::exists(sb / "notes.txt") && fs::exists(sb / "data.csv") &&
                                                fs::exists(sb / "server.log") && fs::exists(sb / "words.txt") &&
                                                fs::is_directory(sb / "photos"));
        std::ofstream(sb / "left-over.txt") << "from the last run\n";
        check("run: making it again empties it", m::make_sandbox(sb.string(), why) && !fs::exists(sb / "left-over.txt"), why);
        fs::create_directories(dir / "mine");
        std::ofstream(dir / "mine" / "precious.txt") << "keep me\n";
        check("run: a folder Mage did not make is left alone",
              !m::make_sandbox((dir / "mine").string(), why) && fs::exists(dir / "mine" / "precious.txt"));
        check("run: / is refused", !m::make_sandbox("/", why));
        {
            std::string out;
            const std::string cmd = "cd '" + sb.string() + "' && bash -c 'grep -c TODO notes.txt; cut -d, -f2 data.csv | tail -n 1' 2>&1";
            if (FILE* p = popen(cmd.c_str(), "r")) {
                char b[256];
                while (fgets(b, sizeof b, p)) out += b;
                pclose(p);
            }
            check("run: a script runs in the sandbox, on its sample files", out == "2\nBoston\n", out);
        }
        fs::remove_all(dir);
    }

    // -- Plan (s006, milestone 5): Claude plans, Mage writes ---------------------
#ifdef MAGE_CATALOG_FILE
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        std::ifstream cf(MAGE_CATALOG_FILE);
        std::stringstream css; css << cf.rdbuf();
        std::string err;
        const auto cat = m::parse_catalog(css.str(), err);
        check("plan: the catalog loads for the planner", cat.has_value(), err);
        if (cat) {
            // A plan as the API would send it: grep | cut | sort | uniq.
            const auto part = [](const std::string& text, const std::string& input = "", const std::string& f = "") {
                return "{\"text\":\"" + text + "\",\"input\":\"" + input + "\",\"filter\":\"" + f + "\"}";
            };
            const auto arg = [](const std::string& parts, const std::string& only_if = "") {
                return "{\"parts\":[" + parts + "],\"only_if\":\"" + only_if + "\"}";
            };
            const auto plan = [&](const std::string& inputs, const std::string& steps, const std::string& save_to = "") {
                return "{\"possible\":true,\"why_not\":\"\",\"title\":\"Count errors by hour\",\"intent\":\"i\","
                       "\"inputs\":[" + inputs + "],\"steps\":[" + steps + "],\"save_to\":\"" + save_to +
                       "\",\"explain\":\"how\"}";
            };
            const std::string in_log = R"({"id":"log","kind":"file","label":"Log file","optional":false,"default":"","help":""})";
            const std::string in_word = R"({"id":"word","kind":"text","label":"Word","optional":false,"default":"ERROR","help":""})";
            const std::string in_ic = R"({"id":"ic","kind":"bool","label":"Ignore case","optional":true,"default":"","help":""})";
            const std::string in_col = R"({"id":"col","kind":"number","label":"Column","optional":false,"default":"1","help":""})";
            const std::string in_out = R"({"id":"out","kind":"save","label":"Save to","optional":false,"default":"","help":""})";
            const std::string grep_step = "{\"command\":\"grep\",\"what\":\"keep\",\"args\":[" + arg(part("-i"), "ic") + "," +
                                          arg(part("--")) + "," + arg(part("", "word")) + "," + arg(part("", "log")) + "]}";
            const std::string good = plan(in_log + "," + in_word + "," + in_ic,
                grep_step + R"(,{"command":"cut","what":"hour","args":[)" + arg(part("-c")) + "," + arg(part("12-13")) +
                R"(]},{"command":"sort","what":"","args":[]},{"command":"uniq","what":"","args":[)" + arg(part("-c")) + "]}");
            const auto r = m::plan_to_recipe(good, *cat);
            check("plan: a good plan becomes a recipe", r.recipe.has_value(), r.error);
            if (r.recipe) {
                check("plan: Mage writes the pipeline", r.recipe->tmpl == "grep {{ic?-i}} -- {{word}} {{log}} | cut -c 12-13 | sort | uniq -c",
                      r.recipe->tmpl);
                check("plan: its tools are the catalog's, once each",
                      r.recipe->tools == std::vector<std::string>{"grep", "cut", "sort", "uniq"});
                check("plan: it is marked planned, and explained", r.recipe->category == "planned" && r.explain == "how");
                // Run it for real on a hostile file name.
                const fs::path base = fs::temp_directory_path() / ("mage-selftest-plan-" + std::to_string(::getpid()));
                fs::remove_all(base);
                fs::create_directories(base);
                const std::string hostile = "my 'odd' log $(touch PWNED).txt";
                std::ofstream(base / hostile) << "2026-12-01 09:00:01 ERROR a\n2026-12-01 09:10:00 INFO b\n"
                                                 "2026-12-01 09:20:00 error c\n2026-12-01 10:00:00 ERROR d\n";
                const auto script = m::assemble(*r.recipe, {{"log", hostile}, {"ic", "true"}}, err);
                std::string out;
                if (script) {
                    std::ofstream(base / "run.sh") << *script;
                    if (FILE* pp = popen(("cd '" + base.string() + "' && bash run.sh 2>&1").c_str(), "r")) {
                        char b[256];
                        while (fgets(b, sizeof b, pp)) out += b;
                        pclose(pp);
                    }
                }
                check("plan: the planned script runs right on a hostile file name, nothing injected",
                      out == "      2 09\n      1 10\n" && !fs::exists(base / "PWNED"), out);
                fs::remove_all(base);
            }
            {
                const auto awk = m::plan_to_recipe(plan(in_log + "," + in_col + "," + in_out,
                    R"({"command":"awk","what":"col","args":[)" + arg(part("{print $") + "," + part("", "col", "int") + "," + part("}")) +
                    "," + arg(part("", "log")) + "]}", "out"), *cat);
                check("plan: parts make one word; save_to writes the file",
                      awk.recipe && awk.recipe->tmpl == "awk '{print $'{{col|int}}'}' {{log}} > {{out}}",
                      awk.recipe ? awk.recipe->tmpl : awk.error);
            }
            const auto refused = [&](const std::string& p) { return !m::plan_to_recipe(p, *cat).recipe; };
            check("plan: a command outside the catalog is refused",
                  refused(plan(in_log, R"({"command":"python3","what":"","args":[)" + arg(part("", "log")) + "]}")));
            check("plan: an input it never asks for is refused",
                  refused(plan(in_log, R"({"command":"head","what":"","args":[)" + arg(part("", "nope")) + "," + arg(part("", "log")) + "]}")));
            check("plan: a check box used as text is refused",
                  refused(plan(in_log + "," + in_ic, R"({"command":"head","what":"","args":[)" + arg(part("", "ic")) + "," +
                               arg(part("", "log")) + "]}")));
            check("plan: a literal with {{ in it is refused",
                  refused(plan(in_log, R"({"command":"head","what":"","args":[)" + arg(part("{{log}}")) + "," + arg(part("", "log")) + "]}")));
            check("plan: an input asked for but never used is refused",
                  refused(plan(in_log + "," + in_word, R"({"command":"head","what":"","args":[)" + arg(part("", "log")) + "]}")));
            check("plan: save_to must be a file to write",
                  refused(plan(in_log, R"({"command":"head","what":"","args":[)" + arg(part("", "log")) + "]}", "log")));
            check("plan: a bad input id is refused",
                  refused(plan(R"({"id":"Bad Id","kind":"file","label":"x","optional":false,"default":"","help":""})",
                               R"({"command":"head","what":"","args":[]})")));
            {
                const auto no = m::plan_to_recipe(R"({"possible":false,"why_not":"That needs root.","title":"","intent":"",
                    "inputs":[],"steps":[],"save_to":"","explain":""})", *cat);
                check("plan: possible=false says why", !no.recipe && no.error == "That needs root.", no.error);
            }
            {
                const auto rm = m::plan_to_recipe(plan(in_log, R"({"command":"rm","what":"","args":[)" + arg(part("", "log")) + "]}"), *cat);
                check("plan: a guardrail in a plan is named in its notes",
                      rm.recipe && !rm.notes.empty() && rm.notes[0].find("rm") != std::string::npos);
            }
            // The request.
            {
                const std::string body = m::plan_request_body("count the errors", *cat, nullptr, "claude-opus-5-5");
                const bool shape = body.find("\"model\":\"claude-opus-5-5\"") != std::string::npos &&
                                   body.find("\"json_schema\"") != std::string::npos &&
                                   body.find("\"fallbacks\":\"default\"") != std::string::npos &&
                                   body.find("count the errors") != std::string::npos &&
                                   body.find("ffmpeg") != std::string::npos;
                check("plan: the request names the model, the schema, the fallback, the catalog and the ask", shape);
                const std::string haiku = m::plan_request_body("x", *cat, nullptr, "claude-haiku-5-5");
                check("plan: Haiku asks for no fallback", haiku.find("fallbacks") == std::string::npos &&
                                                          !m::plan_uses_fallbacks("claude-haiku-5-5") &&
                                                          m::plan_uses_fallbacks("claude-sonnet-5-5"));
                check("plan: the schema says every field is required",
                      m::plan_schema().find("\"additionalProperties\":false") != std::string::npos &&
                      m::plan_schema().find("\"only_if\"") != std::string::npos);
            }
            // The answer.
            {
                std::string escaped;
                for (char c : good) { if (c == '"' || c == '\\') escaped += '\\'; escaped += c; }
                const std::string ok = "{\"model\":\"claude-opus-5-5\",\"stop_reason\":\"end_turn\",\"content\":["
                                       "{\"type\":\"thinking\",\"thinking\":\"\"},{\"type\":\"text\",\"text\":\"" + escaped +
                                       "\"}],\"usage\":{\"input_tokens\":2412,\"output_tokens\":655}}";
                const auto a = m::read_plan_response(200, ok, *cat);
                check("plan: a 200 answer gives the recipe, the model and the tokens",
                      a.recipe && a.model == "claude-opus-5-5" && a.tokens_in == 2412 && a.tokens_out == 655, a.error);
                check("plan: 401 says the key was not accepted",
                      m::read_plan_response(401, R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})", *cat)
                          .error.find("API key was not accepted") != std::string::npos);
                check("plan: no answer at all says so", m::read_plan_response(0, "", *cat).error.find("reach") != std::string::npos);
                check("plan: a refusal says Claude declined",
                      m::read_plan_response(200, R"({"stop_reason":"refusal","content":[]})", *cat).error.find("declined") != std::string::npos);
                check("plan: a cut-off answer says so",
                      m::read_plan_response(200, R"({"stop_reason":"max_tokens","content":[]})", *cat).error.find("cut off") != std::string::npos);
                check("plan: garbage is not a plan", !m::read_plan_response(200, "<html>", *cat).recipe);
            }
            // Keeping plans, and the model setting.
            {
                const fs::path dir = fs::temp_directory_path() / ("mage-selftest-mine-" + std::to_string(::getpid()));
                fs::remove_all(dir);
                const auto r2 = m::plan_to_recipe(good, *cat);
                std::vector<m::Recipe> mine;
                if (r2.recipe) { mine.push_back(*r2.recipe); mine.back().category = "mine"; }
                const std::string file = (dir / "grimoire" / "mine.json").string();
                check("plan: my recipes save", m::save_user_recipes(file, mine));
                const auto back = m::load_user_recipes(file);
                check("plan: my recipes load back the same", back.size() == 1 && back[0].tmpl == mine[0].tmpl &&
                                                            back[0].params.size() == mine[0].params.size() &&
                                                            back[0].category == "mine" && back[0].id == mine[0].id);
                std::ofstream(file) << "nope";
                check("plan: a broken recipes file loads as none", m::load_user_recipes(file).empty());
                const std::string sf = (dir / "planner.json").string();
                check("plan: no setting -> the default model", m::load_plan_model(sf) == m::kDefaultPlanModel);
                m::save_plan_model(sf, "claude-sonnet-5-5");
                check("plan: the model setting round-trips", m::load_plan_model(sf) == "claude-sonnet-5-5");
                m::save_plan_model(sf, "gpt-nope");
                check("plan: an unknown model falls back to the default", m::load_plan_model(sf) == m::kDefaultPlanModel);
                fs::remove_all(dir);
            }
        }
    }
#endif

    // -- Concepts (s007): the teaching layer's model ------------------------------
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        const auto& all = m::concepts();
        bool whole = all.size() >= 15;
        std::set<std::string> ids;
        std::string why;
        for (const auto& c : all) {
            if (!ids.insert(c.id).second) { whole = false; why = "duplicate " + c.id; }
            if (c.title.empty() || c.line.empty() || c.lesson.size() < 200) { whole = false; why = c.id + " is thin"; }
        }
        for (const auto& c : all)
            for (const auto& s2 : c.see)
                if (!m::find_concept(s2) || s2 == c.id) { whole = false; why = c.id + " -> " + s2; }
        check("concepts: 15+ concepts, each with a lesson, links that resolve", whole, why);

        const auto& sample = m::sample_script();
        const auto runs = m::LexParser().parse(sample);
        const auto used = m::concepts_in(sample, runs);
        const auto uses = [&](const char* id) { return std::find(used.begin(), used.end(), id) != used.end(); };
        check("concepts: the sample script teaches pipes, redirection, quoting, globbing, loops, functions",
              uses("pipes") && uses("redirection") && uses("quoting") && uses("globbing") && uses("loops") &&
              uses("functions") && uses("variables") && uses("regex"));
        bool every_owner_teaches = true;
        for (const auto& r : runs)
            if (r.owner != m::Owner::Comment && r.owner != m::Owner::Argument && m::concepts_for(r, sample).empty())
                { every_owner_teaches = false; why = sample.substr(r.begin, r.end - r.begin); }
        check("concepts: every piece of the sample but plain arguments links to a concept", every_owner_teaches, why);
        // in teaching order, each once
        bool ordered = true;
        std::size_t last = 0;
        for (const auto& id : used) {
            std::size_t at = 0;
            while (at < all.size() && all[at].id != id) ++at;
            if (at < last) ordered = false;
            last = at;
        }
        check("concepts: a script's concepts come in teaching order", ordered);

        const auto e127 = m::concepts_for_end(127, false, "bash: line 1: nope: command not found\n");
        check("concepts: exit 127 teaches commands first", !e127.empty() && e127[0] == "commands");
        const auto sig = m::concepts_for_end(143, true, "");
        check("concepts: a signal teaches signals", !sig.empty() && sig[0] == "signals");
        const auto perm = m::concepts_for_end(1, false, "rm: cannot remove 'x': Permission denied\n");
        check("concepts: Permission denied teaches permissions",
              std::find(perm.begin(), perm.end(), "permissions") != perm.end());
        check("concepts: a clean run with no stderr teaches nothing", m::concepts_for_end(0, false, "").empty());

        // pipelines
        const auto ps = m::pipelines(sample, runs);
        check("pipes: the sample has one top-level pipeline of 7 stages (the loop is stage 1)",
              ps.size() == 1 && ps[0].stages.size() == 7);
        const std::string q = "x=1; printf 'b\\na\\nb\\n' | sort |\n  uniq -c \\\n | sort -rn > out.txt\n"
                              "echo 'a|b' | cut -d'|' -f1 && ls | head\n"
                              "while read l; do echo \"$l\" | rev; done < f\n"
                              "y=$(ls | wc -l)\n";
        const auto qr = m::LexParser().parse(q);
        const auto qp = m::pipelines(q, qr);
        const auto stage = [&](std::size_t p, std::size_t k) {
            return p < qp.size() && k < qp[p].stages.size()
                       ? q.substr(qp[p].stages[k].begin, qp[p].stages[k].end - qp[p].stages[k].begin) : std::string("?");
        };
        check("pipes: continued lines, quoted |, && and nested pipelines split right",
              qp.size() == 3 && qp[0].stages.size() == 4 && stage(0, 2) == "uniq -c" &&
              stage(0, 3) == "sort -rn > out.txt" && stage(1, 1) == "cut -d'|' -f1" && stage(2, 0) == "ls",
              std::to_string(qp.size()) + " [" + stage(0, 2) + "] [" + stage(0, 3) + "] [" + stage(1, 1) + "]");
        check("pipes: pipeline_at finds the one under the cursor",
              m::pipeline_at(qp, q.find("cut")) == &qp[1] && m::pipeline_at(qp, 0) == &qp[0]);
        const auto pre = m::pipe_preamble(q, qr, qp[1]);
        check("pipes: the preamble keeps assignments, drops programs and file writes",
              pre == "x=1\n", pre);

        // Real runs of each prefix: the data between the stages.
        const auto sh = [](const std::string& script) {
            const auto f = fs::temp_directory_path() / "mage_selftest_pipe.sh";
            std::ofstream(f) << script;
            std::string out;
            if (FILE* p = popen(("cd '" + fs::temp_directory_path().string() + "' && bash '" + f.string() + "' 2>&1").c_str(), "r")) {
                char buf[256];
                while (fgets(buf, sizeof buf, p)) out += buf;
                pclose(p);
            }
            fs::remove(f);
            return out;
        };
        const std::string t = "printf 'b\\na\\nb\\n' | sort | uniq -c | sort -rn\n";
        const auto tr = m::LexParser().parse(t);
        const auto tp = m::pipelines(t, tr);
        bool flows = tp.size() == 1 && tp[0].stages.size() == 4;
        std::string got;
        if (flows) {
            got = sh(m::pipe_prefix(t, tr, tp[0], 0)) + "|" + sh(m::pipe_prefix(t, tr, tp[0], 1)) + "|" +
                  sh(m::pipe_prefix(t, tr, tp[0], 3));
            flows = got == "b\na\nb\n|a\nb\nb\n|      2 b\n      1 a\n";
        }
        check("pipes: each prefix shows the data after that stage (real bash)", flows, got);

        const auto smp = m::sample_of("one\ntwo\nthree\n" + std::string(100, 'x') + "\n", 2, 10);
        check("pipes: a sample keeps the first lines, counts them all, cuts long ones",
              smp.lines.size() == 2 && smp.total_lines == 4 && smp.cut && m::sample_of("a\nb", 5).total_lines == 2 &&
              m::sample_of("\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9", 1, 5).lines[0] == "\u00e9\u00e9\u2026");

        // Mastery
        m::Mastery ms;
        check("mastery: a new concept is not known", !ms.known("pipes") && m::progress_words(ms, "pipes") == "new");
        ms.ran_clean({"pipes", "pipes-not-a-concept"});
        ms.ran_clean({"pipes"});
        ms.ran_clean({"pipes"});
        check("mastery: used three times but never read is not known", !ms.known("pipes"));
        ms.saw("pipes");
        check("mastery: read + three clean runs = known", ms.known("pipes"));
        check("mastery: made-up ids are ignored", ms.concepts.count("pipes-not-a-concept") == 0);
        ms.say("quoting", 1);
        ms.say("pipes", -1);
        check("mastery: \"I know this\" and \"keep explaining\" win", ms.known("quoting") && !ms.known("pipes"));
        ms.set_teach("recipe:keep-lines", false);
        ms.set_teach("file:/tmp/a.sh", false);
        ms.set_teach("file:/tmp/a.sh", true);
        check("mastery: Teach / Just do it is per task",
              !ms.teach("recipe:keep-lines") && ms.teach("file:/tmp/a.sh") && ms.teach("recipe:other"));
        const auto mf = (fs::temp_directory_path() / "mage_selftest_mastery" / "mastery.json").string();
        fs::remove_all(fs::path(mf).parent_path());
        check("mastery: a missing file is a fresh start", m::load_mastery(mf).concepts.empty());
        m::save_mastery(mf, ms);
        const auto back = m::load_mastery(mf);
        check("mastery: round-trips", back.known("quoting") && !back.known("pipes") &&
                                      back.concepts.at("pipes").used == 3 && !back.teach("recipe:keep-lines"));
        std::ofstream(mf) << "{\"concepts\": {\"pipes\": {\"used\": \"lots\", \"said\": 9}}, \"just_do_it\": [1]}";
        const auto odd = m::load_mastery(mf);
        check("mastery: odd values load as safe ones", odd.concepts.count("pipes") && odd.concepts.at("pipes").used == 0 &&
                                                       odd.concepts.at("pipes").said == 1 && odd.just_do_it.empty());
        fs::remove_all(fs::path(mf).parent_path());
    }

    // -- Triggers (s008): systemd user units from a trigger ------------------------
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        check("triggers: slug", m::slug("Back up my Photos!") == "back-up-my-photos" && m::slug("¡!") == "trigger" &&
                                m::slug("  a  b ") == "a-b");
        m::Trigger t;
        t.name = "Back up photos";
        t.id = m::slug(t.name);
        t.script = "echo hi\n";
        check("triggers: a daily one is fine as it is", m::check_trigger(t).empty(), m::check_trigger(t));
        auto bad = t; bad.time = "25:00";
        auto bad2 = t; bad2.when = m::When::Every; bad2.every_minutes = 7;
        auto bad3 = t; bad3.when = m::When::FileChanged; bad3.path = "Photos";
        auto bad4 = t; bad4.script = "  \n";
        auto bad5 = t; bad5.name = "two\nlines";
        auto bad6 = t; bad6.workdir = "relative/dir";
        auto bad7 = t; bad7.when = m::When::Weekly; bad7.weekday = "Funday";
        check("triggers: bad times, intervals, paths, scripts, names and folders are refused in words",
              !m::check_trigger(bad).empty() && !m::check_trigger(bad2).empty() && !m::check_trigger(bad3).empty() &&
              !m::check_trigger(bad4).empty() && !m::check_trigger(bad5).empty() && !m::check_trigger(bad6).empty() &&
              !m::check_trigger(bad7).empty());
        check("triggers: systemd quoting", m::systemd_quote("a \"b\" $x 5% c\\d") == "\"a \\\"b\\\" $$x 5%% c\\\\d\"",
              m::systemd_quote("a \"b\" $x 5% c\\d"));

        // Every kind, with a hostile name and paths, through systemd-analyze.
        const auto dir = fs::temp_directory_path() / "mage_selftest_units";
        fs::remove_all(dir);
        fs::create_directories(dir / "a dir 100% $HOME");
        const std::string odd = (dir / "a dir 100% $HOME").string();
        const std::string script_file = odd + "/my \"script\" \\ 50%.sh";
        std::ofstream(script_file) << "echo hi\n";
        const bool have_analyze = std::system("systemd-analyze --version >/dev/null 2>&1") == 0;
        bool all_ok = true, cal_ok = true;
        std::string why;
        int n = 0;
        std::vector<m::Trigger> kinds;
        for (const auto w : {m::When::Every, m::When::Daily, m::When::Weekly, m::When::Calendar,
                             m::When::FileChanged, m::When::Login}) {
            m::Trigger k = t;
            k.when = w;
            k.name = "Odd \"name\" 100% $USER";
            k.id = "odd-" + std::to_string(++n);
            k.every_minutes = 15;
            k.weekday = "Fri";
            k.time = "18:30";
            k.calendar = "Mon..Fri *-*-* 08:30:00";
            k.path = odd;
            k.workdir = odd;
            if (!m::check_trigger(k).empty()) { all_ok = false; why = m::check_trigger(k); }
            kinds.push_back(k);
            const auto u = m::units(k, script_file, "/home/someone");
            if (u.service_name != m::service_unit(k) || (w != m::When::Login) == u.trigger_name.empty()) {
                all_ok = false; why = "names for " + k.id;
            }
            std::ofstream(dir / u.service_name) << u.service_text;
            std::string files = "'" + (dir / u.service_name).string() + "'";
            if (!u.trigger_name.empty()) {
                std::ofstream(dir / u.trigger_name) << u.trigger_text;
                files += " '" + (dir / u.trigger_name).string() + "'";
            }
            if (have_analyze) {
                if (std::system(("systemd-analyze verify " + files + " >/dev/null 2>&1").c_str()) != 0) {
                    all_ok = false; why = "verify " + k.id;
                }
                const auto cal = m::on_calendar(k);
                if (!cal.empty() &&
                    std::system(("systemd-analyze calendar '" + cal + "' >/dev/null 2>&1").c_str()) != 0) {
                    cal_ok = false; why = cal;
                }
            }
        }
        check(std::string("triggers: every kind's units pass systemd-analyze verify") +
                  (have_analyze ? "" : " (not installed: skipped)"), all_ok, why);
        bool every_ok = cal_ok;
        if (have_analyze)
            for (const int mins : m::every_choices()) {
                m::Trigger e = t; e.when = m::When::Every; e.every_minutes = mins;
                if (std::system(("systemd-analyze calendar '" + m::on_calendar(e) + "' >/dev/null 2>&1").c_str()) != 0)
                    { every_ok = false; why = m::on_calendar(e); }
            }
        check("triggers: every calendar Mage writes is one systemd accepts", every_ok, why);
        check("triggers: in words",
              m::describe(kinds[0]) == "every 15 minutes" && m::describe(kinds[2]) == "every Friday at 18:30" &&
              m::describe(kinds[5]) == "when you log in" &&
              m::describe([&] { auto x = t; x.when = m::When::FileChanged; x.path = "/home/s/Photos"; return x; }(), "/home/s") ==
                  "when ~/Photos changes" &&
              m::describe([&] { auto x = t; x.when = m::When::Every; x.every_minutes = 120; return x; }()) == "every 2 hours");
        check("triggers: at login, the service itself is enabled; else the timer / path",
              m::enable_unit(kinds[5]) == "mage-odd-6.service" && m::enable_unit(kinds[4]) == "mage-odd-5.path" &&
              m::enable_unit(kinds[0]) == "mage-odd-1.timer");

        const auto tf = (dir / "triggers.json").string();
        check("triggers: none saved is none", m::load_triggers(tf).empty());
        kinds[3].installed = true;
        m::save_triggers(tf, kinds);
        const auto back = m::load_triggers(tf);
        check("triggers: round-trip", back.size() == kinds.size() && back[3].installed && back[3].calendar == kinds[3].calendar &&
                                      back[4].path == odd && back[0].every_minutes == 15 && back[5].when == m::When::Login);
        std::ofstream(tf) << "{\"triggers\": [{\"id\": \"../../etc\", \"when\": \"daily\"}, {\"id\": \"ok\", \"when\": \"nope\"}, 3]}";
        check("triggers: odd entries are dropped (an id that is not a slug never names a unit)", m::load_triggers(tf).empty());
        check("triggers: unique ids", m::unique_id("odd-1", kinds) == "odd-1-2" && m::unique_id("new", kinds) == "new" &&
                                      m::unique_id("odd-1", kinds, "odd-1") == "odd-1");
        const auto sh = m::parse_show("ActiveState=active\nNextElapseUSecRealtime=Thu 2026-12-03 09:00:00 UTC\nResult=\n");
        check("triggers: systemctl show parses", sh.at("ActiveState") == "active" && sh.at("Result").empty() &&
                                                 m::when_words("n/a").empty() && !m::when_words(sh.at("NextElapseUSecRealtime")).empty());
        // Installing writes the script copy and the units; never someone else's unit.
        {
            const auto sd = (dir / "scripts").string(), ud = (dir / "units").string();
            std::string w;
            m::Trigger f = kinds[4];   // file changed: a .path
            const bool wrote = m::write_trigger_files(f, sd, ud, "/home/someone", w);
            check("triggers: install writes the script (0700) and both units",
                  wrote && fs::exists(dir / "units" / "mage-odd-5.service") && fs::exists(dir / "units" / "mage-odd-5.path") &&
                  (fs::status(m::script_file(f, sd)).permissions() & fs::perms::others_read) == fs::perms::none, w);
            f.when = m::When::Daily;
            m::write_trigger_files(f, sd, ud, "/home/someone", w);
            check("triggers: a changed kind drops the stale unit",
                  fs::exists(dir / "units" / "mage-odd-5.timer") && !fs::exists(dir / "units" / "mage-odd-5.path"));
            std::ofstream(dir / "units" / "mage-mine.service") << "[Unit]\nDescription=not Mage's\n";
            m::Trigger mine = t; mine.id = "mine";
            check("triggers: a unit Mage did not write is never overwritten",
                  !m::write_trigger_files(mine, sd, ud, "/home/someone", w) && !w.empty());
            check("triggers: remove takes Mage's files away",
                  m::remove_trigger_files(f, sd, ud, w) && !fs::exists(dir / "units" / "mage-odd-5.timer") &&
                  !fs::exists(dir / "units" / "mage-odd-5.service") && !fs::exists(m::script_file(f, sd)));
        }
        fs::remove_all(dir);
    }

    // -- Lesson tracks (s009) -------------------------------------------------------
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        // Every Script and Trigger step runs cleanly in a fresh sandbox, like Try it.
        const auto box = (fs::temp_directory_path() / "mage_selftest_tracks").string();
        fs::remove_all(box);
        bool all_ok = true;
        std::string why;
        for (const auto& t : m::tracks())
            for (const auto& st : t.steps) {
                if (st.kind != m::StepKind::Script) continue;
                std::string w;
                if (!m::make_sandbox(box, w)) { all_ok = false; why = w; break; }
                std::ofstream(fs::path(box) / ".step.sh") << st.target;
                const int rc = std::system(("cd '" + box + "' && bash .step.sh >/dev/null 2>&1").c_str());
                if (rc != 0) { all_ok = false; why = m::step_key(t, st); }
            }
        check("tracks: every script step runs cleanly in the sandbox (real bash)", all_ok, why);
        fs::remove_all(box);
        {
            const auto& trig = m::tracks().back().steps.back();
            check("tracks: the backup track ends with a trigger", trig.kind == m::StepKind::Trigger);
            const auto f = fs::temp_directory_path() / "mage_selftest_trig.sh";
            std::ofstream(f) << trig.target;
            check("tracks: the trigger step's script is valid bash",
                  std::system(("bash -n '" + f.string() + "' 2>/dev/null").c_str()) == 0);
            fs::remove(f);
        }

        const m::Quiz q{"?", {"-i", "--ignore-case", "wc -l"}, "hint"};
        check("tracks: quiz answers -- trimmed, quotes and extra blanks forgiven, case kept",
              m::quiz_right(q, " -i ") && m::quiz_right(q, "'-i'") && m::quiz_right(q, "wc   -l") &&
              !m::quiz_right(q, "-I") && !m::quiz_right(q, "") && !m::quiz_right(q, "i"));

        const auto* text = m::find_track("text");
        m::Mastery ms;
        check("tracks: a fresh start -- nothing done, the first step next",
              text && m::steps_done(*text, ms) == 0 && m::next_step(*text, ms) == &text->steps[0]);
        ms.saw("streams");
        check("tracks: reading the lesson finishes a concept step", m::steps_done(*text, ms) == 1 &&
                                                                     m::next_step(*text, ms) == &text->steps[1]);
        const auto& casey = text->steps[2];
        check("tracks: a question is asked while its idea is new", m::step_asks(casey, ms));
        ms.say(casey.idea, 1);
        check("tracks: ... and skipped once the idea is known", !m::step_asks(casey, ms));
        for (const auto& st : text->steps) ms.steps.insert(m::step_key(*text, st));
        check("tracks: all marked = finished", m::next_step(*text, ms) == nullptr &&
                                               m::steps_done(*text, ms) == text->steps.size());
        const auto mf = (fs::temp_directory_path() / "mage_selftest_tracks_m" / "mastery.json").string();
        m::save_mastery(mf, ms);
        check("tracks: steps done are kept with the mastery", m::load_mastery(mf).steps == ms.steps);
        fs::remove_all(fs::path(mf).parent_path());
    }

    // -- Flow (s012, F1 on the flow branch): the graph model --------------------
#if defined(MAGE_NODES_FILE) && defined(MAGE_CATALOG_FILE)
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        std::cout << "\n-- flow --\n";
        const auto slurp = [](const char* f) { std::ifstream in(f); std::stringstream ss; ss << in.rdbuf(); return ss.str(); };
        std::string err;
        const auto cat = m::parse_catalog(slurp(MAGE_CATALOG_FILE), err);
        const auto lib = m::parse_node_library(slurp(MAGE_NODES_FILE), cat ? &*cat : nullptr, err);
        check("flow: the shipped nodes.json parses, every tool in the catalog", cat && lib, err);
        if (cat && lib) {
            std::set<std::string> tools;
            for (const auto& d : lib->defs) tools.insert(d.tool);
            bool all = true;
            std::string missing;
            for (const char* t : {"cat", "find", "grep", "sed", "awk", "cut", "sort", "uniq", "head", "tail", "wc", "tr"})
                if (!tools.contains(t)) { all = false; missing += std::string(t) + " "; }
            check("flow: the text tools and the sources each have a box", all, missing);
            bool concepts = true;
            for (const auto& d : lib->defs)
                if (!d.concept_id.empty() && !m::find_concept(d.concept_id)) { concepts = false; missing = d.id; }
            check("flow: every box's concept exists", concepts, missing);

            // The library refuses what it should.
            const auto refuses = [&](const std::string& node, const std::string& want) {
                std::string e;
                const auto l = m::parse_node_library(R"({"version":1,"nodes":[)" + node + "]}", &*cat, e);
                check("flow: nodes.json rejects " + want, !l && e.find(want) != std::string::npos, e);
            };
            refuses(R"({"id":"a","title":"A","tool":"grep","kind":"middle","in":"text","out":"text","template":"grep x"})", "kind must be");
            refuses(R"({"id":"a","title":"A","tool":"cat","kind":"source","in":"text","out":"text","template":"cat"})", "a source has an out and no in");
            refuses(R"({"id":"a","title":"A","tool":"nope","kind":"filter","in":"text","out":"text","template":"nope"})", "not in the catalog");
            refuses(R"({"id":"a","title":"A","tool":"grep","kind":"filter","in":"text","out":"text","template":"grep {{x}}"})", "unknown input");
            refuses(R"({"id":"a","title":"A","tool":"grep","kind":"filter","in":"text","out":"text","join":"redirect","template":"> x"})", "only a sink");

            // Every box, alone after a source, from hostile inputs: compiles, bash -n accepts it.
            const auto base = fs::temp_directory_path() / "mage_selftest_flow";
            fs::remove_all(base);
            fs::create_directories(base);
            const std::string hostile = "it's \"odd\" $(touch PWNED) `x` & *.txt";
            bool every = true;
            std::string bad;
            for (const auto& d : lib->defs) {
                if (d.raw) continue;   // its value is bash by design (F6, tested below)
                m::Values v;
                for (const auto& p : d.params)
                    v[p.id] = p.kind == m::ParamKind::Number ? "3" : p.kind == m::ParamKind::Bool ? "true" : hostile;
                if (d.id == "files-of-type") v["types"] = "mp4 .MKV *.txt";   // types are letters only (tested below)
                std::vector<std::pair<std::string, m::Values>> boxes;
                const bool looped = d.kind == m::NodeKind::Step || d.kind == m::NodeKind::Test;
                if (d.kind == m::NodeKind::Each || looped || (d.kind != m::NodeKind::Source && d.in == m::WireKind::Files))
                    boxes.push_back({"files-of-type", {{"folder", hostile}}});
                else if (d.kind != m::NodeKind::Source) boxes.push_back({"read-file", {{"file", hostile}}});
                if (looped) boxes.push_back({"for-each-file", {}});
                boxes.push_back({d.id, v});
                std::string e;
                const auto script = m::flow_script(m::make_chain(*lib, "t", boxes), *lib, e);
                if (!script) { every = false; bad = d.id + ": " + e; continue; }
                const auto f = base / (d.id + ".sh");
                std::ofstream(f) << *script;
                if (std::system(("bash -n '" + f.string() + "' 2>/dev/null").c_str()) != 0) { every = false; bad = d.id; }
            }
            check("flow: every box compiles from hostile inputs, and bash -n accepts it", every, bad);

            // s022: the new boxes do what their titles say -- run for real where the program is here.
            {
                const auto have = [](const std::string& cmd) {
                    return std::system(("command -v '" + cmd + "' >/dev/null 2>&1").c_str()) == 0;
                };
                const auto cmd_of = [&](const m::NodeDef& d) {
                    if (d.tool.empty()) return std::string("bash");
                    if (const auto* t = cat->tool(d.tool); t && !t->commands.empty()) return t->commands.front();
                    return d.tool;
                };
                const auto rd = base / "runs";
                fs::create_directories(rd);
                int ran = 0, skipped = 0;
                std::string wrong;
                struct Case { const char* box; m::Values v; std::string in, want; bool contains = false; };
                const std::vector<Case> cases = {
                    {"number-lines", {}, "a\nb\n", "     1\ta\n     2\tb\n"},
                    {"reverse-lines", {}, "a\nb\nc\n", "c\nb\na\n"},
                    {"wrap-lines", {{"width", "5"}}, "aaa bbb ccc\n", "aaa \nbbb \nccc\n"},
                    {"squeeze-spaces", {}, "a   b\n", "a b\n"},
                    {"trim-spaces", {}, "  a b \t\n", "a b\n"},
                    {"upper-case", {}, "abC\n", "ABC\n"},
                    {"lower-case", {}, "AbC\n", "abc\n"},
                    {"drop-blank-lines", {}, "a\n\n  \nb\n", "a\nb\n"},
                    {"lines-between", {{"from", "B"}, {"to", "E"}}, "x\nB\ny\nE\nz\n", "B\ny\nE\n"},
                    {"pull-out-matches", {{"pattern", "[0-9]+"}}, "a12b3\n", "12\n3\n"},
                    {"line-up-columns", {{"separator", ","}}, "a,bb\nccc,d\n", "a    bb\nccc  d\n"},
                    {"join-lines", {{"separator", ","}}, "a\nb\n", "a,b\n"},
                    {"count-words", {}, "a b\nc\n", "3\n"},
                    {"count-characters", {}, "ab\n", "3\n"},
                    {"one-word-per-line", {}, "a b\nc\n", "a\nb\nc\n"},
                    {"word-counts", {}, "b a b\n", "      2 b\n      1 a\n"},
                    {"unique-in-order", {}, "b\na\nb\n", "b\na\n"},
                    {"longer-than", {{"chars", "2"}}, "a\nabc\n", "abc\n"},
                    {"sum-column", {{"column", "2"}, {"separator", ","}}, "x,2\ny,3\n", "5\n"},
                    {"average-column", {{"column", "2"}, {"separator", ","}}, "x,2\ny,3\n", "2.5\n"},
                    {"add-before", {{"text", "> /&\\"}}, "a\n", "> /&\\a\n"},
                    {"add-after", {{"text", ";"}}, "a\n", "a;\n"},
                    {"tabs-to-spaces", {{"width", "4"}}, "a\tb\n", "a   b\n"},
                    {"windows-line-ends", {}, "a\r\nb\r\n", "a\nb\n"},
                    {"change-encoding", {{"from", "latin1"}, {"to", "utf-8"}}, "\xe9\n", "\xc3\xa9\n"},
                    {"base64-encode", {}, "hi\n", "aGkK\n"},
                    {"base64-decode", {}, "aGkK\n", "hi\n"},
                    {"checksum-text", {}, "hi\n", "98ea6e4f216f2fb4b69fff9b3a44842c38686ca685f3f55dc48c5d3fb1107be4  -\n"},
                    {"human-sizes", {{"column", "1"}}, "2048\n", "2.0K\n"},
                    {"random-lines", {{"count", "1"}}, "only\n", "only\n"},
                    {"json-pretty", {}, "{\"a\":1}", "{\n  \"a\": 1\n}\n"},
                    {"json-field", {{"path", ".a"}}, "{\"a\":\"x y\"}", "x y\n"},
                    {"json-each", {}, "[1,{\"b\":2}]", "1\n{\"b\":2}\n"},
                    {"csv-columns", {{"fields", "b"}}, "a,b\n1,2\n", "b\n2\n"},
                    {"csv-sort", {{"field", "a"}, {"how", "-nr"}}, "a\n1\n3\n2\n", "a\n3\n2\n1\n"},
                    {"csv-where", {{"condition", "$a > 1"}}, "a\n1\n3\n", "a\n3\n"},
                    {"csv-to-json", {}, "a\n1\n", "\"a\": 1", true},
                    {"json-to-csv", {}, "[{\"a\":1},{\"a\":2}]", "a\n1\n2\n"},
                    {"csv-stats", {{"field", "a"}}, "a\n1\n3\n", "a_mean", true},
                    {"xml-pretty", {}, "<r><t>hi</t></r>", "  <t>hi</t>\n", true},
                    {"xml-pick", {{"path", "//t/text()"}}, "<r><t>hi</t></r>", "hi", true},
                };
                for (const auto& c : cases) {
                    const auto* d = lib->find(c.box);
                    if (!d) { wrong += std::string(c.box) + ": no such box\n"; continue; }
                    if (!have(cmd_of(*d))) { ++skipped; continue; }
                    std::ofstream(rd / "in.txt", std::ios::binary) << c.in;
                    std::string e;
                    const auto sc = m::flow_script(m::make_chain(*lib, "t", {{"read-file", {{"file", "in.txt"}}}, {c.box, c.v}}), *lib, e);
                    if (!sc) { wrong += std::string(c.box) + ": " + e + "\n"; continue; }
                    std::ofstream(rd / "t.sh") << *sc;
                    std::string out;
                    if (FILE* pp = popen(("cd '" + rd.string() + "' && LC_ALL=C.UTF-8 bash t.sh 2>&1").c_str(), "r")) {
                        char buf[512];
                        for (std::size_t n; (n = fread(buf, 1, sizeof buf, pp)) > 0;) out.append(buf, n);
                        pclose(pp);
                    }
                    ++ran;
                    if (c.contains ? out.find(c.want) == std::string::npos : out != c.want)
                        wrong += std::string(c.box) + ": got [" + out + "] want [" + c.want + "]\n";
                }
                check("flow (s022): " + std::to_string(ran) + " new text and data boxes give what they say (" +
                          std::to_string(skipped) + " skipped: program not here)",
                      wrong.empty() && ran >= 20, wrong);

                // Boxes that work on files: a folder of two files, the box after Files of a type
                // (and For each, for the per-file ones); then look at what it did.
                struct FileCase {
                    const char* box; m::Values v;
                    std::function<std::string(const fs::path&, const std::string&)> judge;   // "" = fine
                };
                const auto exists = [](const fs::path& p) { return fs::exists(p) ? std::string() : p.filename().string() + " is not there"; };
                const std::vector<FileCase> fcases = {
                    {"lower-case-name", {}, [&](const fs::path& d, const std::string&) { return exists(d / "in" / "photo one.txt"); }},
                    {"underscores-for-spaces", {}, [&](const fs::path& d, const std::string&) { return exists(d / "in" / "Photo_One.TXT"); }},
                    {"add-to-name", {{"prefix", "old-"}}, [&](const fs::path& d, const std::string&) { return exists(d / "in" / "old-b.txt"); }},
                    {"date-in-name", {}, [&](const fs::path& d, const std::string&) {
                         for (const auto& f : fs::directory_iterator(d / "in")) if (f.path().filename().string().ends_with("-b.txt")) return std::string();
                         return std::string("no dated name"); }},
                    {"gzip-it", {}, [&](const fs::path& d, const std::string&) { return exists(d / "in" / "b.txt.gz") + exists(d / "in" / "b.txt"); }},
                    {"xz-it", {}, [&](const fs::path& d, const std::string&) { return exists(d / "in" / "b.txt.xz"); }},
                    {"zstd-it", {}, [&](const fs::path& d, const std::string&) { return exists(d / "in" / "b.txt.zst"); }},
                    {"what-kind", {}, [&](const fs::path&, const std::string& o) { return o.find("text") != std::string::npos ? "" : "no kind: " + o; }},
                    {"checksum-file", {}, [&](const fs::path&, const std::string& o) {
                         return o.find("edeaaff3f1774ad2888673770c6d64097e391bc362d7d6fb34982ddf0efd18cb") != std::string::npos ? "" : o; }},
                    {"count-words-in", {}, [&](const fs::path&, const std::string& o) { return o.find("1 ./in/b.txt") != std::string::npos ? "" : o; }},
                    {"make-runnable", {}, [&](const fs::path& d, const std::string&) {
                         return (fs::status(d / "in" / "b.txt").permissions() & fs::perms::owner_exec) != fs::perms::none ? "" : "not runnable"; }},
                    {"count-files", {}, [&](const fs::path&, const std::string& o) { return o == "2\n" ? "" : o; }},
                    {"only-first-files", {{"count", "1"}}, [&](const fs::path&, const std::string& o) {
                         return std::count(o.begin(), o.end(), '\n') == 1 ? "" : o; }},
                    {"zip-the-files", {{"archive", "all.zip"}}, [&](const fs::path& d, const std::string&) { return exists(d / "all.zip"); }},
                    {"tar-the-files", {{"archive", "all.tar.gz"}}, [&](const fs::path& d, const std::string&) { return exists(d / "all.tar.gz"); }},
                    {"add-to-zip", {{"archive", "one.zip"}}, [&](const fs::path& d, const std::string&) { return exists(d / "one.zip"); }},
                };
                int fran = 0;
                std::string fwrong;
                for (const auto& c : fcases) {
                    const auto* d = lib->find(c.box);
                    if (!d) { fwrong += std::string(c.box) + ": no such box\n"; continue; }
                    if (!have(cmd_of(*d))) continue;
                    const auto wd = rd / c.box;
                    fs::remove_all(wd);
                    fs::create_directories(wd / "in");
                    std::ofstream(wd / "in" / "Photo One.TXT") << "a picture\n";
                    std::ofstream(wd / "in" / "b.txt") << "abc\n";
                    std::vector<std::pair<std::string, m::Values>> chain{{"files-of-type", {{"folder", "./in"}, {"types", "txt"}}}};
                    if (d->kind == m::NodeKind::Step || d->kind == m::NodeKind::Test) chain.push_back({"for-each-file", {}});
                    chain.push_back({c.box, c.v});
                    std::string e;
                    const auto sc = m::flow_script(m::make_chain(*lib, "t", chain), *lib, e);
                    if (!sc) { fwrong += std::string(c.box) + ": " + e + "\n"; continue; }
                    std::ofstream(wd / "t.sh") << *sc;
                    std::string out;
                    if (FILE* pp = popen(("cd '" + wd.string() + "' && bash t.sh 2>&1 | sort").c_str(), "r")) {
                        char buf[512];
                        for (std::size_t n; (n = fread(buf, 1, sizeof buf, pp)) > 0;) out.append(buf, n);
                        pclose(pp);
                    }
                    ++fran;
                    if (const std::string why = c.judge(wd, out); !why.empty()) fwrong += std::string(c.box) + ": " + why + "\n";
                }
                check("flow (s022): " + std::to_string(fran) + " new file boxes do what they say (rename, compress, pack, count)",
                      fwrong.empty() && fran >= 10, fwrong);

                // Groups, search, your own boxes.
                bool grouped = true;
                std::map<std::string, int> per;
                for (const auto& d : lib->defs) {
                    bool known = false;
                    for (const auto& [g, t] : m::box_groups()) known |= g == d.group;
                    grouped &= known;
                    if (!d.raw) ++per[d.group];
                }
                check("flow (s022): every box is in a known group, every group has boxes",
                      grouped && per.size() == m::box_groups().size() && lib->find("resize-image")->group == "images" &&
                          lib->find("keep-lines")->group == "text" && lib->find("for-each-file")->group == "files");
                check("flow (s022): find a box by words in its title, program or group",
                      m::find_boxes(*lib, "").size() == lib->defs.size() - 2 && !m::find_boxes(*lib, "pdf").empty() &&
                          m::find_boxes(*lib, "zip pack").size() >= 1 && m::find_boxes(*lib, "nothing-like-this").empty() &&
                          m::find_boxes(*lib, "PICTURES").size() >= 10);
                std::string ue;
                const auto mine = m::parse_node_library(R"({"version":1,"nodes":[
                    {"id":"shout","title":"Shout it","tool":"tr","kind":"filter","in":"text","out":"text","template":"tr a-z A-Z"},
                    {"id":"keep-lines","title":"Mine too","tool":"grep","kind":"filter","in":"text","out":"text","template":"grep x"}]})", &*cat, ue);
                m::NodeLibrary merged = *lib;
                std::vector<std::string> skipped_ids;
                if (mine) m::merge_node_library(merged, *mine, skipped_ids);
                check("flow (s022): your own boxes join the library; one that is already a box is skipped",
                      mine && merged.defs.size() == lib->defs.size() + 1 && merged.find("shout") && merged.find("shout")->group == "text" &&
                          skipped_ids == std::vector<std::string>{"keep-lines"}, ue);
                std::string ge;
                check("flow (s022): an unknown group is refused",
                      !m::parse_node_library(R"({"version":1,"nodes":[{"id":"a","title":"A","tool":"tr","kind":"filter","in":"text","out":"text","group":"nope","template":"tr a b"}]})", &*cat, ge) &&
                          ge.find("unknown group") != std::string::npos, ge);
            }

            // The bash a chain writes, and the recipe under it.
            const auto warn = m::make_chain(*lib, "Warnings, counted",
                {{"read-file", {{"file", "server.log"}}}, {"keep-lines", {{"pattern", "WARN"}}}, {"count-lines", {}}});
            std::string e;
            const auto ws = m::flow_script(warn, *lib, e);
            check("flow: a chain writes one pipeline", ws && *ws == "#!/usr/bin/env bash\n# Warnings, counted\ncat -- server.log | grep -- WARN | wc -l\n",
                  ws ? *ws : e);
            const auto wr = m::flow_to_recipe(warn, *lib);
            check("flow: the recipe's fields are namespaced and numbered",
                  wr.recipe && wr.recipe->id == "flow-warnings-counted" && wr.recipe->category == "flows" &&
                  wr.recipe->params.size() == 3 && wr.recipe->params[1].id == "n2.pattern" &&
                  wr.recipe->params[1].label == "2. Keep lines with a pattern: Pattern" &&
                  wr.recipe->params[1].def == "WARN" &&
                  wr.recipe->tools == std::vector<std::string>{"cat", "grep", "wc"},
                  wr.recipe ? wr.recipe->params[1].label : wr.error);
            check("flow: the recipe says what it does",
                  wr.recipe && wr.recipe->intent == "Read a file, then keep lines with a pattern, then count lines.",
                  wr.recipe ? wr.recipe->intent : "");
            const auto saved = m::make_chain(*lib, "s", {{"read-file", {{"file", "a"}}}, {"save-file", {{"file", "-b"}}}});
            const auto ss = m::flow_script(saved, *lib, e);
            check("flow: a save box redirects, and a name starting with - stays a name",
                  ss && ss->find("cat -- a > ./-b\n") != std::string::npos, ss ? *ss : e);
            std::string e2;
            check("flow: a box left empty is asked for, by its numbered label",
                  !m::flow_script(m::make_chain(*lib, "x", {{"read-file", {}}}), *lib, e2) &&
                  e2.find("1. Read a file: File") != std::string::npos, e2);

            // Checked, in words.
            const auto first_blocking = [&](const m::Flow& f) {
                for (const auto& p : m::check_flow(f, *lib)) if (p.blocking) return p.words;
                return std::string();
            };
            const auto says = [&](const std::string& name, const m::Flow& f, const std::string& want) {
                const auto w = first_blocking(f);
                check("flow: check -- " + name, w.find(want) != std::string::npos, w);
            };
            says("empty", m::Flow{}, "The flow is empty");
            says("starts with a filter", m::make_chain(*lib, "x", {{"keep-lines", {{"pattern", "a"}}}}), "starts with a source");
            says("a box after a sink",
                 m::make_chain(*lib, "x", {{"read-file", {{"file", "a"}}}, {"save-file", {{"file", "o"}}}, {"count-lines", {}}}),
                 "nothing can come after it");
            says("a source in the middle",
                 m::make_chain(*lib, "x", {{"read-file", {{"file", "a"}}}, {"list-files", {}}}), "it can only come first");
            says("a bad number", m::make_chain(*lib, "x", {{"read-file", {{"file", "a"}}}, {"first-lines", {{"count", "1; rm"}}}}),
                 "must be a whole number");
            {
                auto f = m::make_chain(*lib, "x", {{"read-file", {{"file", "a"}}}, {"count-lines", {}}});
                auto circle = f;
                circle.nodes[0].def = "count-lines";
                circle.wires.push_back({"n2", "n1", m::WireKind::Text});
                says("a circle", circle, "round in a circle");
                auto two = m::make_chain(*lib, "x", {{"read-file", {{"file", "a"}}}, {"read-file", {{"file", "b"}}}, {"count-lines", {}}});
                two.wires = {{"n1", "n3", m::WireKind::Text}, {"n2", "n3", m::WireKind::Text}};
                says("two wires in", two, "two wires coming in");
                auto loose = f;
                loose.wires.clear();
                says("a box not wired in", loose, "Not every box is wired");
                auto unknown = f;
                unknown.nodes[1].def = "frobnicate";
                says("an unknown box", unknown, "Mage does not know");
                auto files = f;
                files.wires[0].kind = m::WireKind::Files;
                says("the wrong wire kind", files, "wrong kind of data");
                auto nowhere = f;
                nowhere.wires.push_back({"n2", "n9", m::WireKind::Text});
                says("a wire to nowhere", nowhere, "not there");
                const auto empty = m::check_flow(m::make_chain(*lib, "x", {{"read-file", {}}}), *lib);
                check("flow: check -- an empty field is not blocking, and names the box",
                      empty.size() == 1 && !empty[0].blocking && empty[0].node == "n1" &&
                      empty[0].words.find("Read a file") != std::string::npos, empty.empty() ? "" : empty[0].words);
                check("flow: check -- a good chain has nothing to say", m::check_flow(f, *lib).empty());
            }

            // The stack: pure edits, the wires always one chain.
            {
                auto f = m::make_chain(*lib, "x", {{"read-file", {{"file", "a"}}}, {"count-lines", {}}});
                std::string id;
                auto g = m::stack_insert(f, *lib, 1, "sort-lines", &id);
                check("flow: stack insert -- in place, new id, wired through",
                      id == "n3" && m::chain_order(g) == std::vector<std::string>{"n1", "n3", "n2"} && g.wires.size() == 2 &&
                      g.find("n3")->values.at("numeric") == "false");
                check("flow: stack edits leave the old flow alone", m::chain_order(f) == std::vector<std::string>{"n1", "n2"});
                auto h = m::stack_move(g, *lib, "n2", 1);
                check("flow: stack move", m::chain_order(h) == std::vector<std::string>{"n1", "n2", "n3"});
                auto k = m::stack_remove(h, *lib, "n2");
                check("flow: stack remove rewires the gap", m::chain_order(k) == std::vector<std::string>{"n1", "n3"} &&
                                                            k.wires.size() == 1 && m::check_flow(k, *lib).empty());
                check("flow: stack ids are never reused while the box lives",
                      [&] { std::string n; m::stack_append(k, *lib, "count-lines", &n); return n == "n2"; }() &&
                      [&] { std::string n; m::stack_append(h, *lib, "count-lines", &n); return n == "n4"; }());
            }

            // JSON round-trip.
            {
                auto f = m::make_chain(*lib, "Round \"trip\" é", {{"read-file", {{"file", hostile}}}, {"keep-lines", {{"pattern", "a"}}}});
                f.nodes[1].note = "only the a's";
                std::string pe;
                const auto back = m::parse_flow(m::encode_flow(f), pe);
                check("flow: JSON round-trip is exact", back && *back == f, pe);
                check("flow: parse refuses non-JSON", !m::parse_flow("{", pe) && pe.find("not a flow file") != std::string::npos, pe);
                check("flow: parse refuses version 2", !m::parse_flow(R"({"version":2,"nodes":[]})", pe), pe);
                check("flow: parse refuses a field that is not text",
                      !m::parse_flow(R"({"version":1,"nodes":[{"id":"n1","def":"read-file","values":{"file":3}}]})", pe), pe);
            }

            // Real runs, on a hostile file name: nothing injected.
            {
                const auto run = [&](const m::Flow& f) {
                    std::string e3;
                    const auto script = m::flow_script(f, *lib, e3);
                    if (!script) return "COMPILE: " + e3;
                    std::ofstream(base / "run.sh") << *script;
                    std::string out;
                    if (FILE* p = popen(("cd '" + base.string() + "' && bash run.sh 2>&1").c_str(), "r")) {
                        char buf[256];
                        while (fgets(buf, sizeof buf, p)) out += buf;
                        pclose(p);
                    }
                    return out;
                };
                const std::string odd = "my 'odd' file $(touch PWNED).txt";
                std::ofstream(base / odd) << "alpha one\nbeta it's $(x)\nALPHA two\n";
                const auto shout = run(m::make_chain(*lib, "x", {{"read-file", {{"file", odd}}},
                    {"keep-lines", {{"pattern", "alpha"}, {"ignore_case", "true"}}}, {"swap-characters", {}}}));
                check("flow: run -- read, keep, shout, on a hostile name",
                      shout == "ALPHA ONE\nALPHA TWO\n" && !fs::exists(base / "PWNED"), shout);
                const auto lit = run(m::make_chain(*lib, "x", {{"read-file", {{"file", odd}}},
                    {"keep-lines", {{"pattern", "it's $(x)"}}}, {"replace-text", {{"find", "$(x)"}, {"with", "a&b/c"}}}}));
                check("flow: run -- quotes, $( ), & and / pass as text", lit == "beta it's a&b/c\n" && !fs::exists(base / "PWNED"), lit);
                std::ofstream(base / "d.csv") << "ann,Boston\nbob,Austin\ncy,Boston\ndee,Austin\neve,Boston\n";
                const auto top = run(m::make_chain(*lib, "x", {{"read-file", {{"file", "d.csv"}}},
                    {"pick-column", {{"column", "2"}, {"separator", ","}}}, {"sort-lines", {}},
                    {"squash-repeats", {{"count", "true"}}}, {"sort-lines", {{"numeric", "true"}, {"reverse", "true"}}},
                    {"first-lines", {{"count", "1"}}}}));
                check("flow: run -- a six-box chain counts the top city", top == "      3 Boston\n", top);
                const auto cut = run(m::make_chain(*lib, "x", {{"read-file", {{"file", "d.csv"}}},
                    {"cut-fields", {{"separator", ","}, {"fields", "1"}}}, {"last-lines", {{"count", "2"}}},
                    {"save-file", {{"file", "out list.txt"}}}}));
                std::ifstream saved_in(base / "out list.txt");
                std::stringstream sb; sb << saved_in.rdbuf();
                check("flow: run -- cut, tail, save to a file", cut.empty() && sb.str() == "dee\neve\n", cut + sb.str());
                run(m::make_chain(*lib, "x", {{"read-file", {{"file", "d.csv"}}}, {"first-lines", {{"count", "1"}}},
                    {"append-file", {{"file", "out list.txt"}}}}));
                std::ifstream again(base / "out list.txt");
                std::stringstream ab; ab << again.rdbuf();
                check("flow: run -- add to the end of a file", ab.str() == "dee\neve\nann,Boston\n", ab.str());
                fs::create_directories(base / "tree" / "sub dir");
                std::ofstream(base / "tree" / "sub dir" / "a b.txt") << "x";
                std::ofstream(base / "tree" / "c.log") << "y";
                const auto listed = run(m::make_chain(*lib, "x", {{"list-files", {{"folder", "tree"}, {"pattern", "*.txt"}}},
                    {"count-lines", {}}}));
                check("flow: run -- list files by pattern (the * is find's, not the shell's)", listed == "1\n", listed);
                std::ofstream(base / "crlf.txt") << "a1\r\nb2\r\n";
                const auto clean = run(m::make_chain(*lib, "x", {{"read-file", {{"file", "crlf.txt"}}}, {"delete-characters", {}},
                    {"drop-lines", {{"pattern", "B"}, {"ignore_case", "true"}}}}));
                check("flow: run -- strip Windows line ends, drop a line", clean == "a1\n", clean);
            }
            // s013 (F2): what the page reads from the model.
            {
                const auto f = m::make_chain(*lib, "Two\nlines", {{"read-file", {{"file", "server.log"}}},
                    {"keep-lines", {{"pattern", "WARN"}, {"ignore_case", "true"}}}, {"count-lines", {}},
                    {"save-file", {{"file", "n.txt"}}}});
                std::string e4;
                const auto sc = m::flow_script(f, *lib, e4);
                check("flow page: a title with a newline stays one comment line",
                      sc && sc->find("# Two lines\ncat") != std::string::npos, sc ? *sc : e4);
                check("flow page: box_line is the bash one box stands for",
                      m::box_line(f.nodes[1], *lib->find("keep-lines")) == "grep -i -- WARN",
                      m::box_line(f.nodes[1], *lib->find("keep-lines")));
                const auto blank = m::make_chain(*lib, "x", {{"read-file", {}}, {"first-lines", {{"count", "x"}}}});
                check("flow page: box_line shows an empty field as its NAME, a bad number as the default",
                      m::box_line(blank.nodes[0], *lib->find("read-file")) == "cat -- FILE" &&
                      m::box_line(blank.nodes[1], *lib->find("first-lines")) == "head -n 10",
                      m::box_line(blank.nodes[0], *lib->find("read-file")));
                check("flow page: preview stages -- a save box shares the stage before it",
                      m::preview_stages(f, *lib) == std::vector<std::size_t>{0, 1, 2, 2});

                // Undo over the whole flow: core::Journal + model::FlowStore.
                m::FlowStore store;
                core::Journal<m::FlowStore> j(store);
                const auto put = [&](const std::string& label, const m::Flow& next, const std::string& key = {}) {
                    return j.run(label, {"flow"}, [&] { store.put("flow", next); }, key);
                };
                put("Add", m::stack_append(store.flow, *lib, "read-file"));
                put("Add", m::stack_append(store.flow, *lib, "count-lines"));
                const auto t0 = std::chrono::steady_clock::now();
                j.run("Change", {"flow"}, [&] { store.put("flow", m::set_value(store.flow, "n1", "file", "a")); }, "f:n1.file", t0);
                j.run("Change", {"flow"}, [&] { store.put("flow", m::set_value(store.flow, "n1", "file", "ab")); }, "f:n1.file",
                      t0 + std::chrono::milliseconds(300));
                check("flow page: undo -- typing in a field is one step", j.size() == 3, std::to_string(j.size()));
                j.undo();
                check("flow page: undo -- the field goes back whole", store.flow.find("n1")->values.at("file").empty());
                j.undo();
                check("flow page: undo -- the added box goes", store.flow.nodes.size() == 1 && store.flow.wires.empty());
                j.redo();
                j.redo();
                check("flow page: redo -- box and field come back", store.flow.nodes.size() == 2 &&
                      store.flow.find("n1")->values.at("file") == "ab" && m::check_flow(store.flow, *lib).empty());
                check("flow page: a no-op edit is not a step", !put("Same", store.flow) && j.size() == 3);
            }
            // s014 (F3): the canvas edits.
            {
                std::string a, b, c, why;
                m::Flow f;
                f = m::add_node(f, *lib, "read-file", 40, 40, &a);
                f = m::add_node(f, *lib, "count-lines", 600, 40, &c);
                check("canvas: added boxes sit where they were dropped, unwired",
                      f.find(c)->x == 600 && f.wires.empty() && f.find(a)->values.count("file"));
                f = m::connect(f, *lib, a, c);
                check("canvas: connect wires a chain", m::chain_order(f) == std::vector<std::string>{a, c});
                f = m::insert_after(f, *lib, a, "sort-lines", 300, 40, &b);
                check("canvas: insert after a wired box goes in between",
                      m::chain_order(f) == std::vector<std::string>{a, b, c} && f.wires.size() == 2);
                check("canvas: a source takes no wire in",
                      m::connect(f, *lib, c, a, &why) == f && why.find("source") != std::string::npos, why);
                check("canvas: no circles", !m::can_connect(f, *lib, c, b, &why) && why.find("circle") != std::string::npos, why);
                check("canvas: not to itself", !m::can_connect(f, *lib, b, b, &why));
                std::string s;
                auto g = m::add_node(f, *lib, "save-file", 900, 40, &s);
                check("canvas: a sink gives nothing out", !m::can_connect(g, *lib, s, b, &why) && why.find("end of a chain") != std::string::npos, why);
                g = m::connect(g, *lib, c, s);
                std::string t;
                g = m::add_node(g, *lib, "first-lines", 300, 300, &t);
                g = m::connect(g, *lib, a, t);
                check("canvas: a new wire out of a text box adds a branch (F7)", m::chain_order(g).empty() &&
                      std::count_if(g.wires.begin(), g.wires.end(), [&](const m::Wire& w) { return w.from == a; }) == 2);
                const auto healed = m::remove_node(f, *lib, b);
                check("canvas: removing a middle box heals the chain", m::chain_order(healed) == std::vector<std::string>{a, c});
                const auto cut = m::disconnect(f, a, b);
                check("canvas: disconnect", cut.wires.size() == 1 && m::chain_order(cut).empty());
                const auto moved = m::move_node(f, b, 123, -5);
                check("canvas: move (never off the top or left)", moved.find(b)->x == 123 && moved.find(b)->y == 0);
                const auto opened = m::set_open(f, b, true);
                std::string pe;
                const auto back = m::parse_flow(m::encode_flow(opened), pe);
                {
                    const auto room = m::make_room(f, a, 110);
                    check("canvas: opening a tile moves its right-hand neighbours aside",
                          room.find(b)->x == f.find(b)->x + 110 && room.find(c)->x == f.find(c)->x + 110 &&
                          m::make_room(room, a, 110) == room);
                }
                check("canvas: open / closed is saved with the flow", back && back->find(b)->open && *back == opened, pe);
                check("canvas: fits -- sources for nothing, filters and sinks for text",
                      [&] {
                          // s022: as many as the library has of each, whatever its size
                          std::size_t src = 0, text = 0, files = 0, file = 0;
                          for (const auto& d : lib->defs) {
                              if (d.raw) continue;
                              if (!d.in) ++src;
                              else if (d.in == m::WireKind::Text) ++text;
                              else if (d.in == m::WireKind::Files) ++files;
                              else ++file;
                          }
                          return src >= 3 && m::fits_after(*lib, std::nullopt).size() == src &&
                                 m::fits_after(*lib, m::WireKind::Text).size() == text &&
                                 m::fits_after(*lib, m::WireKind::Files).size() == files &&
                                 m::fits_after(*lib, m::WireKind::File).size() == file;
                      }());
                const auto stack = m::make_chain(*lib, "x", {{"read-file", {}}, {"count-lines", {}}});
                const auto laid = m::auto_layout(stack);
                check("canvas: a stack (F2 file) is laid out left to right",
                      m::needs_layout(stack) && !m::needs_layout(laid) && laid.nodes[1].x > laid.nodes[0].x &&
                      laid.wires == stack.wires);
            }

            // -- F4 (s015): files of a type, For each, If ----------------------------
            {
                // The exts filter: types in, a find expression out; nothing in, nothing out.
                m::Recipe r;
                r.id = "x"; r.title = "x"; r.tmpl = "find . -type f {{t|exts}} | wc -l";
                r.params.push_back({"t", "Types", m::ParamKind::Text, "", "", true});
                std::string e;
                const auto three = m::assemble(r, {{"t", "mp4 .MKV, *.txt"}}, e);
                const auto none = m::assemble(r, {{"t", ""}}, e);
                check("loops: exts writes find's -iname list",
                      three && three->find(R"(find . -type f \( -iname '*.mp4' -o -iname '*.MKV' -o -iname '*.txt' \) | wc -l)") != std::string::npos,
                      three ? *three : e);
                check("loops: exts with no types adds nothing (and no stray space)",
                      none && none->find("find . -type f | wc -l") != std::string::npos, none ? *none : e);
                check("loops: exts refuses a type that is not letters", !m::assemble(r, {{"t", "mp4;rm"}}, e) && !e.empty(), e);

                // Scott's shape: folder in -> files of a type -> for each -> if mp4 (yes: copy, no: say name).
                const auto dir = base / "loop";
                fs::create_directories(dir / "in" / "deeper");
                for (const char* n : {"a.mp4", "odd name $(x).mp4", "b.mkv", "c.txt", "deeper/d.mp4"}) std::ofstream(dir / "in" / n) << "x\n";
                const std::string out_dir = (dir / "out it's").string();
                m::Flow f;
                f.title = "Pull the mp4s";
                std::string n1, n2, n3, n4, n5;
                f = m::add_node(f, *lib, "files-of-type", 0, 0, &n1);
                f = m::set_value(f, n1, "folder", (dir / "in").string());
                f = m::set_value(f, n1, "types", "mp4 mkv");
                f = m::insert_after(f, *lib, n1, "for-each-file", 0, 0, &n2);
                f = m::insert_after(f, *lib, n2, "if-ends-with", 0, 0, &n3);
                f = m::set_value(f, n3, "ending", "mp4");
                f = m::insert_after(f, *lib, n3, "copy-to-folder", 0, 0, &n4);   // the yes side first
                f = m::set_value(f, n4, "folder", out_dir);
                f = m::insert_after(f, *lib, n3, "say-name", 0, 0, &n5);         // then the no side
                const auto order = m::walk_order(f);
                check("loops: an If's yes side is wired first, then its no side",
                      f.wires.size() == 4 && order == std::vector<std::string>{n1, n2, n3, n4, n5} &&
                      std::any_of(f.wires.begin(), f.wires.end(), [&](const m::Wire& w) { return w.from == n3 && w.to == n4 && w.port == "yes"; }) &&
                      std::any_of(f.wires.begin(), f.wires.end(), [&](const m::Wire& w) { return w.from == n3 && w.to == n5 && w.port == "no"; }));
                const auto script = m::flow_script(f, *lib, e);
                const std::string want_tail =
                    " -type f \\( -iname '*.mp4' -o -iname '*.mkv' \\) |\n"
                    "while IFS= read -r file; do\n"
                    "    if [[ \"$file\" == *.mp4 ]]; then\n"
                    "        mkdir -p -- ";
                check("loops: For each writes a readable while loop, If writes if / then / else / fi",
                      script && script->find(want_tail) != std::string::npos &&
                      script->find("    else\n        printf '%s\\n' \"$file\"\n    fi\ndone\n") != std::string::npos &&
                      script->find("'\\''") != std::string::npos,
                      script ? *script : e);
                if (script) {
                    const auto sh = base / "loop.sh";
                    std::ofstream(sh) << *script;
                    check("loops: bash -n accepts the loop", std::system(("bash -n '" + sh.string() + "'").c_str()) == 0);
                    std::string out;
                    if (FILE* pp = popen(("bash '" + sh.string() + "' 2>&1").c_str(), "r")) {
                        char buf[256];
                        while (fgets(buf, sizeof buf, pp)) out += buf;
                        pclose(pp);
                    }
                    check("loops: it really runs -- mp4s copied (odd names too), the rest named, txt left out",
                          fs::exists(fs::path(out_dir) / "a.mp4") && fs::exists(fs::path(out_dir) / "odd name $(x).mp4") &&
                              fs::exists(fs::path(out_dir) / "d.mp4") && !fs::exists(fs::path(out_dir) / "b.mkv") &&
                              out.find("b.mkv") != std::string::npos && out.find("c.txt") == std::string::npos &&
                              !fs::exists(dir / "in" / "x") && !fs::exists("x"),
                          out);
                }
                std::string why;
                check("loops: an If is wired from its yes or its no side",
                      !m::can_connect(f, *lib, n3, n4, &why) && why.find("yes side") != std::string::npos, why);
                check("loops: only an If has sides", !m::can_connect(f, *lib, n4, n5, &why, "yes") && why.find("one way out") != std::string::npos, why);
                std::string r1;
                const auto txt = m::add_node(f, *lib, "read-file", 0, 0, &r1);
                check("loops: text cannot go into a per-file box",
                      !m::can_connect(txt, *lib, r1, n4, &why) && why.find("one file at a time") != std::string::npos, why);
                check("loops: a per-file box cannot go outside a loop",
                      !m::can_connect(txt, *lib, n4, r1, &why), why);
                check("loops: the pipeline part stops at For each",
                      m::pipeline_part(f, *lib) == std::vector<std::string>{n1} && m::preview_stages(f, *lib).size() == 1);

                std::string pe;
                const auto back = m::parse_flow(m::encode_flow(f), pe);
                check("loops: the yes / no sides are saved", back && *back == f, pe);

                const auto laid = m::auto_layout(f);
                check("loops: laid out, the no side sits a row below the yes side",
                      laid.find(n4)->y == laid.find(n3)->y && laid.find(n5)->y > laid.find(n4)->y &&
                      laid.find(n4)->x == laid.find(n5)->x && laid.find(n3)->x > laid.find(n2)->x);
                const auto roomy = m::make_room(m::set_open(laid, n4, true), n4, 110);
                check("loops: opening the yes box moves the no box below it out of the way",
                      roomy.find(n5)->y >= roomy.find(n4)->y + m::kOpenTall && roomy.find(n3)->y == laid.find(n3)->y);
                const auto tidy = m::auto_layout(m::set_open(laid, n4, true));
                const auto tidy2 = m::auto_layout(m::set_open(laid, n4, true), [&](const std::string& id) { return id == n4 ? 420.0 : -1.0; });
                check("loops: Tidy up leaves room under an open box (s021)",
                      tidy.find(n5)->y >= tidy.find(n4)->y + m::kOpenTall && tidy2.find(n5)->y >= tidy2.find(n4)->y + 420 &&
                          m::auto_layout(laid).find(n5)->y == laid.find(n5)->y &&
                          m::auto_layout(laid, {}, [&](const std::string& id) { return id == n3 ? 420.0 : -1.0; }).find(n4)->x >=
                              laid.find(n3)->x + 460);

                // Taking boxes away: an empty side becomes ":", an empty loop too; both are only notes.
                const auto no_yes = m::remove_node(f, *lib, n4);
                const auto s2 = m::flow_script(no_yes, *lib, e);
                check("loops: an empty yes side writes ':' (bash needs a command there)",
                      s2 && s2->find("then\n        :\n    else\n") != std::string::npos, s2 ? *s2 : e);
                auto bare = m::remove_node(m::remove_node(no_yes, *lib, n5), *lib, n3);
                const auto s3 = m::flow_script(bare, *lib, e);
                bool noted = false;
                for (const auto& pr : m::check_flow(bare, *lib))
                    if (!pr.blocking && pr.words.find("nothing after it") != std::string::npos) noted = true;
                check("loops: an empty For each still writes a loop, and says it is empty",
                      s3 && s3->find("do\n    :\ndone") != std::string::npos && noted, s3 ? *s3 : e);

                // Inserting on the no side goes between the If and what was there.
                std::string n6;
                const auto ins = m::insert_after(f, *lib, n3, "show-size", 0, 0, &n6, "no");
                check("loops: a box put on the no side goes in between",
                      std::any_of(ins.wires.begin(), ins.wires.end(), [&](const m::Wire& w) { return w.from == n3 && w.to == n6 && w.port == "no"; }) &&
                      std::any_of(ins.wires.begin(), ins.wires.end(), [&](const m::Wire& w) { return w.from == n6 && w.to == n5 && w.port.empty(); }));

                // The shape, before the fields are filled: CAPITALS, and the loop already there.
                const auto blank = m::set_value(f, n4, "folder", "");
                const auto shape = m::flow_shape(blank, *lib);
                check("loops: the shape shows the loop with empty fields in CAPITALS",
                      shape.find("cp -- \"$file\" FOLDER/") != std::string::npos && shape.find("done") != std::string::npos, shape);
            }

            // -- F5 (s016): media boxes and the example flows ------------------------
            {
                const auto run_sh = [&](const std::string& script, const fs::path& cwd) {
                    const auto sh = base / "media.sh";
                    std::ofstream(sh) << script;
                    std::string out;
                    if (FILE* pp = popen(("cd '" + cwd.string() + "' && bash '" + sh.string() + "' 2>&1").c_str(), "r")) {
                        char buf[256];
                        while (fgets(buf, sizeof buf, pp)) out += buf;
                        pclose(pp);
                    }
                    return out;
                };
                // A media box of several lines is indented line by line inside the loop.
                const auto f = m::make_chain(*lib, "x", {{"files-of-type", {{"types", "mp4"}}}, {"for-each-file", {}},
                                                         {"extract-audio", {{"folder", "audio"}}}});
                std::string e;
                const auto sc = m::flow_script(f, *lib, e);
                check("media: a box of several lines is indented inside the loop",
                      sc && sc->find("\n    name=${file##*/}\n    codec=$(ffprobe") != std::string::npos &&
                          sc->find("\n    case $codec in\n        aac) ending=m4a ;;") != std::string::npos &&
                          sc->find("\n    esac\n    mkdir -p -- audio && ffmpeg") != std::string::npos,
                      sc ? *sc : e);

                const bool have_ffmpeg = std::system("command -v ffmpeg >/dev/null 2>&1 && command -v ffprobe >/dev/null 2>&1") == 0;
                if (!have_ffmpeg) {
                    check("media: ffmpeg is not installed here; the real runs are skipped", true);
                } else {
                    const auto media = base / "media";
                    fs::create_directories(media / "in");
                    const std::string mk = "cd '" + (media / "in").string() + "' && "
                        "ffmpeg -v error -f lavfi -i testsrc=size=160x120:rate=10 -f lavfi -i sine=frequency=440 -t 2 -c:v libx264 -c:a aac 'odd $(x) name.mp4' && "
                        "ffmpeg -v error -f lavfi -i testsrc=size=160x120:rate=10 -f lavfi -i sine -t 2 -c:v libx264 -c:a libopus b.mkv && "
                        "ffmpeg -v error -f lavfi -i testsrc=size=160x120:rate=10 -t 2 -c:v libx264 silent.mp4";
                    check("media: sample videos made", std::system(mk.c_str()) == 0);

                    // Scott's flow: folder in -> mp4 / mkv -> if it has sound, pull it out; else say its name.
                    m::Flow g;
                    g.title = "Pull the audio";
                    std::string a1, a2, a3, a4, a5;
                    g = m::add_node(g, *lib, "files-of-type", 0, 0, &a1);
                    g = m::set_value(g, a1, "folder", "in");
                    g = m::set_value(g, a1, "types", "mp4 mkv");
                    g = m::insert_after(g, *lib, a1, "for-each-file", 0, 0, &a2);
                    g = m::insert_after(g, *lib, a2, "if-has-audio", 0, 0, &a3);
                    g = m::insert_after(g, *lib, a3, "extract-audio", 0, 0, &a4);
                    g = m::set_value(g, a4, "folder", "audio out");
                    g = m::insert_after(g, *lib, a3, "say-name", 0, 0, &a5);
                    const auto s1 = m::flow_script(g, *lib, e);
                    const std::string out = s1 ? run_sh(*s1, media) : e;
                    check("media: audio pulled out as it is -- aac -> .m4a, opus -> .opus; the silent one named",
                          fs::exists(media / "audio out" / "odd $(x) name.m4a") && fs::exists(media / "audio out" / "b.opus") &&
                              !fs::exists(media / "audio out" / "silent.mka") && out.find("silent.mp4") != std::string::npos &&
                              !fs::exists(media / "x"),
                          out);
                    const std::string again = s1 ? run_sh(*s1, media) : e;
                    check("media: a second run never writes over what is there (-n)",
                          again.find("already exists") != std::string::npos || again.find("silent.mp4") != std::string::npos, again);

                    // The other ffmpeg boxes, one run each.
                    const auto one = [&](const std::string& def, const m::Values& v) {
                        const auto c = m::make_chain(*lib, "x", {{"files-of-type", {{"folder", "in"}, {"types", "mp4"}}},
                                                                 {"for-each-file", {}}, {def, v}});
                        const auto sc2 = m::flow_script(c, *lib, e);
                        return sc2 ? run_sh(*sc2, media) : e;
                    };
                    std::string o = one("convert-audio", {{"to", "wav"}, {"folder", "wav"}});
                    check("media: Turn its sound into wav", fs::exists(media / "wav" / "odd $(x) name.wav") && fs::exists(media / "wav" / "silent.wav") == false, o);
                    o = one("resize-video", {{"height", "60"}, {"folder", "small"}});
                    std::string h;
                    if (FILE* pp = popen(("ffprobe -v error -select_streams v -show_entries stream=height -of csv=p=0 '" +
                                          (media / "small" / "silent.mp4").string() + "'").c_str(), "r")) {
                        char buf[64];
                        while (fgets(buf, sizeof buf, pp)) h += buf;
                        pclose(pp);
                    }
                    check("media: Make the video smaller -- 120 high becomes 60", h == "60\n", h + o);
                    o = one("cut-clip", {{"start", "0"}, {"seconds", "1"}, {"folder", "clips"}});
                    check("media: Keep a part of it", fs::exists(media / "clips" / "silent.mp4"), o);
                    o = one("convert-video", {{"to", "mkv"}, {"folder", "mkv"}});
                    check("media: Turn it into another video kind", fs::exists(media / "mkv" / "silent.mkv"), o);
                    o = one("media-info", {});
                    check("media: Show its media info names the streams",
                          o.find("codec_type=video") != std::string::npos && o.find("codec_type=audio") != std::string::npos, o);
                }

                // The examples: every one parses, uses known boxes, has no blocking problem, and compiles.
#if defined(MAGE_FLOW_EXAMPLES_FILE)
                std::ifstream ein(MAGE_FLOW_EXAMPLES_FILE);
                std::stringstream ess;
                ess << ein.rdbuf();
                const auto ex = m::parse_flow_examples(ess.str(), e);
                bool all = ex && ex->size() >= 4;
                std::string which = e;
                if (ex)
                    for (const auto& x : *ex) {
                        for (const auto& pr : m::check_flow(x, *lib))
                            if (pr.blocking) { all = false; which = x.title + ": " + pr.words; }
                        std::string e2;
                        const auto sx = m::flow_script(x, *lib, e2);
                        const auto f2 = base / "example.sh";
                        if (sx) std::ofstream(f2) << *sx;
                        if (!sx || std::system(("bash -n '" + f2.string() + "' 2>/dev/null").c_str()) != 0) { all = false; which = x.title + ": " + e2; }
                        if (!m::needs_layout(x)) { all = false; which = x.title + " has positions; examples are laid out on open"; }
                    }
                check("media: the example flows parse, check out and compile", all, which);
                const bool has_scotts = ex && std::any_of(ex->begin(), ex->end(), [&](const m::Flow& x) {
                    return std::any_of(x.nodes.begin(), x.nodes.end(), [](const m::Node& n) { return n.def == "extract-audio"; });
                });
                check("media: the examples include pulling the audio out of videos", has_scotts);
#endif
            }

            // -- F6 (s017): a pipeline on the Script page as a flow ------------------
            {
                const auto defs_of = [](const m::Flow& f) {
                    std::vector<std::string> out;
                    for (const auto& id : m::walk_order(f)) out.push_back(f.find(id)->def);
                    return out;
                };
                const auto val = [](const m::Flow& f, const std::string& def, const std::string& pid) {
                    for (const auto& n : f.nodes)
                        if (n.def == def) { const auto it = n.values.find(pid); return it == n.values.end() ? std::string("?") : it->second; }
                    return std::string("-");
                };
                auto r = m::flow_from_script("#!/bin/bash\nx=1\ncat server.log | grep -i WARN | cut -d, -f1 | sort -rn | uniq -c > out.txt\n", 20, *lib, "From the script");
                check("from script: every stage a box, fields filled, the > a Save box",
                      r.flow && r.own == 0 &&
                          defs_of(*r.flow) == std::vector<std::string>{"read-file", "keep-lines", "cut-fields", "sort-lines", "squash-repeats", "save-file"} &&
                          val(*r.flow, "read-file", "file") == "server.log" && val(*r.flow, "keep-lines", "pattern") == "WARN" &&
                          val(*r.flow, "keep-lines", "ignore_case") == "true" && val(*r.flow, "cut-fields", "separator") == "," &&
                          val(*r.flow, "cut-fields", "fields") == "1" && val(*r.flow, "sort-lines", "numeric") == "true" &&
                          val(*r.flow, "sort-lines", "reverse") == "true" && val(*r.flow, "squash-repeats", "count") == "true" &&
                          val(*r.flow, "save-file", "file") == "out.txt",
                      r.error);
                std::string e;
                const auto back = r.flow ? m::flow_script(*r.flow, *lib, e) : std::nullopt;
                check("from script: and it writes the same pipeline back",
                      back && back->find("cat -- server.log | grep -i -- WARN | cut -d , -f 1 | sort -n -r | uniq -c > out.txt") != std::string::npos,
                      back ? *back : e);

                r = m::flow_from_script("sed 's/a\\.b/x y/g' notes.txt | awk '{print $2}' | head -n 3\n", 0, *lib, "t");
                check("from script: a source Mage has no box for becomes Your own command; sed and awk patterns read back",
                      r.flow && r.own == 1 && defs_of(*r.flow) == std::vector<std::string>{"own-source", "pick-column", "first-lines"} &&
                          val(*r.flow, "own-source", "command") == "sed 's/a\\.b/x y/g' notes.txt" && val(*r.flow, "pick-column", "column") == "2" &&
                          val(*r.flow, "first-lines", "count") == "3",
                      r.error);
                r = m::flow_from_script("cat notes.txt | sed 's/a\\.b/x y/g' | grep \"$USER\" | tr a-z A-Z\n", 0, *lib, "t");
                check("from script: a $variable stays a command as written (a field would make it literal)",
                      r.flow && defs_of(*r.flow) == std::vector<std::string>{"read-file", "replace-text", "own-filter", "swap-characters"} &&
                          val(*r.flow, "replace-text", "find") == "a.b" && val(*r.flow, "replace-text", "with") == "x y" &&
                          val(*r.flow, "own-filter", "command") == "grep \"$USER\"",
                      r.error);
                if (r.flow) {
                    const auto sc = m::flow_script(*r.flow, *lib, e);
                    check("from script: your own command is written back as it was",
                          sc && sc->find("| grep \"$USER\" |") != std::string::npos, sc ? *sc : e);
                }
                r = m::flow_from_script("cat a.txt | sed 's/[[:punct:]]//g' | sed 's/x/[&]/g' | sed 's/ok//g'\n", 0, *lib, "t");
                check("from script: a sed that uses regex stays as written; a literal one with an empty replacement is a box",
                      r.flow && defs_of(*r.flow) == std::vector<std::string>{"read-file", "own-filter", "own-filter", "replace-text"} &&
                          val(*r.flow, "replace-text", "with").empty(),
                      r.error);
                r = m::flow_from_script("echo hi\nls -l\n", 0, *lib, "t");
                check("from script: no pipeline -> it says so", !r.flow && r.error.find("pipeline") != std::string::npos, r.error);
                // A recipe's script (what Open as flow on the Recipes page hands over).
                r = m::flow_from_script("#!/usr/bin/env bash\n# Count\ncat -- 'my file.txt' | wc -l\n", 0, *lib, "Count");
                check("from script: a quoted file name comes back unquoted in its field",
                      r.flow && val(*r.flow, "read-file", "file") == "my file.txt" && defs_of(*r.flow).back() == "count-lines", r.error);
            }

            // -- F7 (s018): branches (tee) and the run script ------------------------
            {
                // read words.txt -> keep "a" -> count  (main line)
                //                \-> save all.txt      (a branch, drawn second)
                //                \-> first 2 lines     (a branch, drawn third)
                m::Flow f;
                f.title = "Branches";
                std::string r1, k1, c1, s1, h1;
                f = m::add_node(f, *lib, "read-file", 0, 0, &r1);
                f = m::set_value(f, r1, "file", "words.txt");
                f = m::insert_after(f, *lib, r1, "keep-lines", 0, 0, &k1);
                f = m::set_value(f, k1, "pattern", "a");
                f = m::insert_after(f, *lib, k1, "count-lines", 0, 0, &c1);
                f = m::add_branch(f, *lib, r1, "save-file", 0, 0, &s1);
                f = m::set_value(f, s1, "file", "all.txt");
                f = m::add_branch(f, *lib, r1, "first-lines", 0, 0, &h1);
                f = m::set_value(f, h1, "count", "2");
                bool blocking = false;
                for (const auto& pr : m::check_flow(f, *lib)) blocking = blocking || pr.blocking;
                std::string e;
                const auto sc = m::flow_script(f, *lib, e);
                check("branch: a text box feeds three boxes; the script tees to the branches",
                      !blocking && sc && sc->find("exec 3>&1   # fd 3 is the screen: branches print there\ncat -- words.txt | tee -p >(cat > all.txt) >(head -n 2 >&3) | grep -- a | wc -l") != std::string::npos,
                      sc ? *sc : e);
                if (sc) {
                    const auto d = base / "branch";
                    fs::create_directories(d);
                    std::ofstream(d / "words.txt") << "apple\nbanana\ncherry\nfig\n";
                    std::ofstream(d / "b.sh") << *sc;
                    std::string out;
                    if (FILE* pp = popen(("cd '" + d.string() + "' && bash b.sh 2>&1; sleep 0.2").c_str(), "r")) {
                        char buf[256];
                        while (fgets(buf, sizeof buf, pp)) out += buf;
                        pclose(pp);
                    }
                    std::ifstream all(d / "all.txt");
                    std::stringstream as;
                    as << all.rdbuf();
                    check("branch: it runs -- every branch gets every line",
                          as.str() == "apple\nbanana\ncherry\nfig\n" && out.find("2\n") != std::string::npos &&
                              out.find("apple") != std::string::npos && out.find("banana") != std::string::npos,
                          out);
                }
                const auto laid = m::auto_layout(f);
                check("branch: laid out, each branch on a row of its own",
                      laid.find(k1)->y == laid.find(r1)->y && laid.find(s1)->y > laid.find(k1)->y && laid.find(h1)->y > laid.find(s1)->y);
                // A file wire still has one wire out: a new one replaces it.
                std::string fa, fb, fc;
                auto g = m::add_node({}, *lib, "files-of-type", 0, 0, &fa);
                g = m::insert_after(g, *lib, fa, "for-each-file", 0, 0, &fb);
                g = m::add_node(g, *lib, "for-each-file", 0, 0, &fc);
                g = m::connect(g, *lib, fa, fc);
                check("branch: a list of files does not branch (the new wire replaces)",
                      std::count_if(g.wires.begin(), g.wires.end(), [&](const m::Wire& w) { return w.from == fa; }) == 1);
                const auto healed = m::remove_node(f, *lib, k1);
                check("branch: removing the main line's box wires its next box on", m::flow_script(healed, *lib, e).has_value() &&
                      std::any_of(healed.wires.begin(), healed.wires.end(), [&](const m::Wire& w) { return w.from == r1 && w.to == c1; }));
                std::string pe;
                const auto back = m::parse_flow(m::encode_flow(f), pe);
                check("branch: saved and read back the same", back && *back == f, pe);

                // The run script: the same bash, plus progress lines on stderr inside a loop.
                const auto lf = m::make_chain(*lib, "x", {{"files-of-type", {{"types", "txt"}}}, {"for-each-file", {}},
                                                          {"count-lines-in", {}}});
                const auto rs = m::flow_run_script(lf, *lib, e);
                const auto ps = m::flow_script(lf, *lib, e);
                check("run: the run script marks each file and each box on stderr; the shown one does not",
                      rs && ps && rs->find("printf '\\036file %s\\n' \"$file\" >&2") != std::string::npos &&
                          rs->find("printf '\\036box %s\\n' n3 >&2") != std::string::npos && ps->find("\\036") == std::string::npos,
                      rs ? *rs : e);

                // -- F8 (s019): a flow built into a C++ program ----------------------
                {
                    const auto cpp = m::flow_to_cpp(f, *lib, e);
                    check("tool: a flow becomes main.cpp with each box's bash line over its function",
                          cpp && cpp->main_cpp.find("//   bash:\n//     grep -- a") != std::string::npos &&
                              cpp->main_cpp.find("mt::keep_lines(in, opt.pattern, opt.ignore_case, false)") != std::string::npos &&
                              cpp->cmake.find("CMAKE_CXX_STANDARD 23") != std::string::npos && cpp->name == "branches" &&
                              std::find(cpp->options.begin(), cpp->options.end(), "--pattern TEXT") != cpp->options.end(),
                          cpp ? cpp->main_cpp : e);
                    std::string bad;
                    check("tool: a flow that is not finished makes no program",
                          !m::flow_to_cpp(m::make_chain(*lib, "x", {{"keep-lines", {}}}), *lib, bad) && !bad.empty());
                    const auto run_out = [](const std::string& cmd) {
                        std::string out;
                        if (FILE* pp = popen((cmd + " 2>&1").c_str(), "r")) {
                            char buf[512];
                            while (fgets(buf, sizeof buf, pp)) out += buf;
                            pclose(pp);
                        }
                        return out;
                    };
#if defined(MAGE_TOOL_HPP)
                    const bool have_gxx = run_out("command -v g++").find("g++") != std::string::npos;
                    const bool have_cmake = run_out("command -v cmake").find("cmake") != std::string::npos;
                    if (!have_gxx) {
                        std::cout << "  SKIP  tool: no g++ here, the built tools are not tried\n";
                    } else {
                        const auto d = base / "tool";
                        fs::create_directories(d / "logs" / "old");
                        std::ofstream(d / "words.txt") << "pear\napple\nbanana\napple\ncherry\nfig\ngrape\navocado\n";
                        std::ofstream(d / "data.csv") << "name,qty,city\nann,3,oslo\nbob,12,rome\ncy,7,oslo\nnodelim\n";
                        std::ofstream(d / "logs" / "a.log") << "ok\nWARN one\nwarn two\n";
                        std::ofstream(d / "logs" / "b.log") << "all good\n";
                        std::ofstream(d / "logs" / "old" / "c.LOG") << "WARN old\n";
                        std::ofstream(d / "logs" / "notes.txt") << "WARN not a log\n";
                        std::string slurped;
                        {
                            std::ifstream h(MAGE_TOOL_HPP);
                            std::stringstream hs;
                            hs << h.rdbuf();
                            slurped = hs.str();
                        }
                        // Build the flow's program (cmake for the first, g++ for speed after), run it and
                        // its script in the same folder, and compare what they print.
                        int n = 0;
                        const auto same = [&](const std::string& what, const m::Flow& fl, const std::string& args,
                                              const std::string& script_flow_args_note, bool use_cmake) {
                            std::string err;
                            const auto t = m::flow_to_cpp(fl, *lib, err);
                            const auto sh = m::flow_script(fl, *lib, err);
                            if (!t || !sh) { check("tool: " + what, false, err); return std::string(); }
                            const auto pd = base / ("proj" + std::to_string(++n));
                            fs::create_directories(pd);
                            std::ofstream(pd / "main.cpp") << t->main_cpp;
                            std::ofstream(pd / "mage_tool.hpp") << slurped;
                            std::ofstream(pd / "CMakeLists.txt") << t->cmake;
                            std::ofstream(d / ("flow" + std::to_string(n) + ".sh")) << *sh;
                            std::string bin = (pd / t->name).string(), log;
                            if (use_cmake && have_cmake) {
                                log = run_out("cmake -S '" + pd.string() + "' -B '" + (pd / "build").string() +
                                              "' >/dev/null && cmake --build '" + (pd / "build").string() + "'");
                                bin = (pd / "build" / t->name).string();
                            } else {
                                log = run_out("g++ -std=c++23 -O0 -Wall -Wextra -Werror -o '" + bin + "' '" +
                                              (pd / "main.cpp").string() + "' -pthread");
                            }
                            if (!fs::exists(bin)) { check("tool: " + what + " -- it builds", false, log + "\n" + t->main_cpp); return std::string(); }
                            const std::string a = run_out("cd '" + d.string() + "' && bash flow" + std::to_string(n) + ".sh");
                            const std::string b = run_out("cd '" + d.string() + "' && '" + bin + "' " + args);
                            check("tool: " + what, a == b && !a.empty(), "bash:\n" + a + "tool:\n" + b + script_flow_args_note);
                            return bin;
                        };
                        // Text: grep, sort -r -u, head, tr, a branch saved to a file, uniq -c.
                        auto t1 = m::make_chain(*lib, "Fruit words", {{"read-file", {{"file", "words.txt"}}},
                                                                     {"keep-lines", {{"pattern", "a"}}},
                                                                     {"sort-lines", {{"reverse", "true"}, {"unique", "true"}}},
                                                                     {"first-lines", {{"count", "3"}}},
                                                                     {"swap-characters", {{"from", "a-z"}, {"to", "A-Z"}}}});
                        std::string sv;
                        t1 = m::add_branch(t1, *lib, t1.nodes[0].id, "save-file", 0, 0, &sv);
                        t1 = m::set_value(t1, sv, "file", "copy.txt");
                        const auto bin1 = same("grep, sort, head and tr in C++ print what the script prints (built with cmake)", t1, "", "", true);
                        if (!bin1.empty()) {
                            std::ifstream cp(d / "copy.txt");
                            std::stringstream cs;
                            cs << cp.rdbuf();
                            check("tool: the branch saved its copy", cs.str() == "pear\napple\nbanana\napple\ncherry\nfig\ngrape\navocado\n", cs.str());
                            const std::string o = run_out("cd '" + d.string() + "' && '" + bin1 + "' --pattern=e --no-reverse --count 2");
                            check("tool: options change the fields (--pattern=e --no-reverse --count 2)", o == "APPLE\nCHERRY\n", o);
                            const std::string h = run_out("'" + bin1 + "' --help");
                            check("tool: --help lists the options", h.find("--pattern TEXT") != std::string::npos &&
                                  h.find("--reverse, --no-reverse") != std::string::npos && h.find("2. Keep lines with a pattern: Pattern (now: a)") != std::string::npos, h);
                            const std::string u = run_out("'" + bin1 + "' --nope; echo \"status $?\"");
                            check("tool: an unknown option is refused", u.find("status 2") != std::string::npos, u);
                        }
                        // cut, awk, sed, uniq -c, wc, and a box run by the real program (own filter).
                        const auto t2 = m::make_chain(*lib, "Cities", {{"read-file", {{"file", "data.csv"}}},
                                                                      {"cut-fields", {{"separator", ","}, {"fields", "1,3"}}},
                                                                      {"replace-text", {{"find", "oslo"}, {"with", "Oslo [NO]"}}},
                                                                      {"own-filter", {{"command", "rev"}}},
                                                                      {"sort-lines", {}},
                                                                      {"squash-repeats", {{"count", "true"}}}});
                        same("cut, sed, uniq -c in C++ and rev by bash print what the script prints", t2, "", "", false);
                        {
                            std::string e2;
                            const auto media = m::make_chain(*lib, "Audio", {{"files-of-type", {{"types", "mp4"}}}, {"for-each-file", {}},
                                                                             {"extract-audio", {}}});
                            const auto tm = m::flow_to_cpp(media, *lib, e2, "sudo dnf install gcc-c++ cmake ffmpeg-free");
                            check("tool: a media box goes through libav (else ffmpeg); the README says how to install it here",
                                  tm && tm->libraries == std::vector<std::string>{"libav"} && tm->by_program.empty() &&
                                      tm->readme.find("sudo dnf install gcc-c++ cmake ffmpeg-free") != std::string::npos &&
                                      tm->readme.find("and the ffmpeg program when it does not") != std::string::npos &&
                                      tm->main_cpp.find("through libav when the build finds it, else the ffmpeg program") != std::string::npos &&
                                      tm->cmake.find("pkg_check_modules(LIBAV IMPORTED_TARGET") != std::string::npos,
                                  tm ? tm->readme : e2);
                        }
                        const auto t3 = m::make_chain(*lib, "Columns", {{"read-file", {{"file", "data.csv"}}},
                                                                       {"pick-column", {{"column", "2"}, {"separator", ","}}},
                                                                       {"drop-lines", {{"pattern", "^[a-z]"}}},
                                                                       {"sort-lines", {{"numeric", "true"}}},
                                                                       {"count-lines", {}}});
                        same("awk -F, grep -v, sort -n and wc -l in C++ print what the script prints", t3, "", "", false);
                        // Files: find by type, a loop, an If with both sides, grep -c, wc -l, copy.
                        auto t4 = m::make_chain(*lib, "Logs", {{"files-of-type", {{"folder", "logs"}, {"types", "log"}}},
                                                              {"for-each-file", {}},
                                                              {"if-has-pattern", {{"pattern", "warn"}, {"ignore_case", "true"}}}});
                        std::string yes, cpy, no;
                        const std::string test = t4.nodes[2].id;
                        t4 = m::insert_after(t4, *lib, test, "count-matches-in", 0, 0, &yes, "yes");
                        t4 = m::set_value(t4, yes, "pattern", "warn");
                        t4 = m::set_value(t4, yes, "ignore_case", "true");
                        t4 = m::insert_after(t4, *lib, yes, "copy-to-folder", 0, 0, &cpy);
                        t4 = m::set_value(t4, cpy, "folder", "flagged");
                        t4 = m::insert_after(t4, *lib, test, "count-lines-in", 0, 0, &no, "no");
                        const auto bin4 = same("a loop with an If: find, grep -c, wc -l and cp in C++ print what the script prints", t4, "", "", false);
                        if (!bin4.empty())
                            check("tool: the loop copied the files with warnings", fs::exists(d / "flagged" / "a.log") &&
                                  fs::exists(d / "flagged" / "c.LOG") && !fs::exists(d / "flagged" / "b.log"));

                        // s020: the media and image boxes, through libav / Magick++ (cmake finds them)
                        // and through the ffmpeg / convert programs (g++ alone). The script and both
                        // programs run on their own copy of the same files; what they print and the
                        // files they make must match.
                        const bool have_ff = run_out("command -v ffmpeg").find("ffmpeg") != std::string::npos;
                        const bool have_im = run_out("command -v magick || command -v convert").find("/") != std::string::npos;
                        if (!have_ff || !have_im || !have_cmake) {
                            std::cout << "  SKIP  tool: no ffmpeg, ImageMagick or cmake here, the media tools are not tried\n";
                        } else {
                            const auto md = base / "media-src";
                            fs::create_directories(md / "videos");
                            run_out("cd '" + md.string() + "' && ffmpeg -nostdin -loglevel error -f lavfi -i testsrc=size=320x240:rate=25:duration=3 "
                                    "-f lavfi -i sine=frequency=440:duration=3 -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest videos/talk.mp4 && "
                                    "ffmpeg -nostdin -loglevel error -f lavfi -i testsrc=size=320x240:rate=25:duration=2 -c:v libx264 -pix_fmt yuv420p videos/quiet.mp4 && "
                                    "convert -size 200x100 xc:red videos/red.png && convert -size 50x40 xc:blue videos/blue.png");
                            fs::create_directories(base / "shim");
                            std::ofstream(base / "shim" / "magick") << "#!/bin/sh\nexec convert \"$@\"\n";
                            fs::permissions(base / "shim" / "magick", fs::perms::owner_all);
                            const bool libs_here = run_out("pkg-config --exists libavformat libavcodec libavfilter libavutil Magick++ && echo yes").find("yes") != std::string::npos;
                            const auto files_in = [&](const fs::path& p) {
                                return run_out("cd '" + p.string() + "' && find . -type f ! -name '*.sh' | sort");
                            };
                            const auto media_same = [&](const std::string& what, const m::Flow& fl, const std::function<void(const fs::path&)>& more) {
                                std::string err;
                                const auto t = m::flow_to_cpp(fl, *lib, err);
                                const auto sh = m::flow_script(fl, *lib, err);
                                if (!t || !sh) { check("tool: " + what, false, err); return; }
                                const auto pd = base / ("proj" + std::to_string(++n));
                                fs::create_directories(pd);
                                std::ofstream(pd / "main.cpp") << t->main_cpp;
                                std::ofstream(pd / "mage_tool.hpp") << slurped;
                                std::ofstream(pd / "CMakeLists.txt") << t->cmake;
                                // with the libraries (cmake), and with the programs (g++, no defines)
                                const std::string cm = run_out("cmake -S '" + pd.string() + "' -B '" + (pd / "build").string() +
                                                               "' -DMAGE_NEED_LIBS=" + (libs_here ? "ON" : "OFF") +
                                                               " && cmake --build '" + (pd / "build").string() + "'");
                                const std::string bin_lib = (pd / "build" / t->name).string();
                                const std::string bin_cli = (pd / (t->name + "-cli")).string();
                                const std::string gl = run_out("g++ -std=c++23 -O0 -Wall -Wextra -Werror -o '" + bin_cli + "' '" +
                                                               (pd / "main.cpp").string() + "' -pthread");
                                if (!fs::exists(bin_lib) || !fs::exists(bin_cli)) {
                                    check("tool: " + what + " -- it builds", false, cm + "\n" + gl);
                                    return;
                                }
                                if (libs_here)
                                    check("tool: " + what + " -- cmake linked the libraries",
                                          cm.find("libav found") != std::string::npos || cm.find("Magick++ found") != std::string::npos, cm);
                                std::string outs[3], made[3];
                                // IM6 has no magick program: the script gets a stand-in that calls convert
                                const std::string shim = run_out("command -v magick").find("/") != std::string::npos
                                                             ? std::string()
                                                             : "PATH='" + (base / "shim").string() + "':$PATH ";
                                const std::string runs[3] = {shim + "bash ../flow.sh", "'" + bin_lib + "'", "'" + bin_cli + "'"};
                                for (int k = 0; k < 3; ++k) {
                                    const auto wd = pd / ("run" + std::to_string(k));
                                    fs::create_directories(wd);
                                    fs::copy(md, wd, fs::copy_options::recursive);
                                    std::ofstream(pd / "flow.sh") << *sh;
                                    outs[k] = run_out("cd '" + wd.string() + "' && " + runs[k] + " 2>/dev/null; true");
                                    made[k] = files_in(wd);
                                    if (more) more(wd);
                                }
                                check("tool: " + what + " -- libav / Magick++ and the programs print what the script prints",
                                      outs[0] == outs[1] && outs[0] == outs[2],
                                      "bash:\n" + outs[0] + "lib:\n" + outs[1] + "programs:\n" + outs[2]);
                                check("tool: " + what + " -- and make the same files",
                                      made[0] == made[1] && made[0] == made[2],
                                      "bash:\n" + made[0] + "lib:\n" + made[1] + "programs:\n" + made[2]);
                            };
                            const auto probe = [&](const fs::path& f, const std::string& what) {
                                return run_out("ffprobe -v error " + what + " -of csv=p=0 '" + f.string() + "'");
                            };
                            // ffprobe-like facts of each video
                            media_same("media info", m::make_chain(*lib, "Facts", {{"files-of-type", {{"folder", "videos"}, {"types", "mp4"}}},
                                                                                  {"for-each-file", {}}, {"media-info", {}}}), nullptr);
                            // an If on audio: the sound goes out, the silent one is cut short
                            {
                                auto fa = m::make_chain(*lib, "Sound", {{"files-of-type", {{"folder", "videos"}, {"types", "mp4"}}},
                                                                       {"for-each-file", {}}, {"if-has-audio", {}}});
                                std::string ya, na;
                                const std::string test = fa.nodes[2].id;
                                fa = m::insert_after(fa, *lib, test, "extract-audio", 0, 0, &ya, "yes");
                                fa = m::insert_after(fa, *lib, test, "cut-clip", 0, 0, &na, "no");
                                fa = m::set_value(fa, na, "seconds", "1");
                                media_same("if has audio: extract the audio, else cut a clip", fa, [&](const fs::path& wd) {
                                    const std::string c = probe(wd / "audio" / "talk.m4a", "-show_entries stream=codec_name");
                                    check("tool: the audio came out as aac (" + wd.filename().string() + ")", c == "aac\n", c);
                                    const std::string l = probe(wd / "clips" / "quiet.mp4", "-show_entries format=duration");
                                    check("tool: the clip is about a second long (" + wd.filename().string() + ")",
                                          !l.empty() && std::abs(std::stod(l) - 1.0) < 0.2, l);
                                });
                            }
                            // converts and resizes
                            {
                                auto fv = m::make_chain(*lib, "Conv", {{"files-of-type", {{"folder", "videos"}, {"types", "mp4"}}},
                                                                      {"for-each-file", {}}, {"resize-video", {{"height", "120"}}}});
                                media_same("resize video to 120 high", fv, [&](const fs::path& wd) {
                                    const std::string s2 = probe(wd / "smaller" / "talk.mp4", "-select_streams v:0 -show_entries stream=width,height");
                                    check("tool: the video is 160x120 (" + wd.filename().string() + ")", s2 == "160,120\n", s2);
                                });
                                auto fc = m::make_chain(*lib, "Conv", {{"files-of-type", {{"folder", "videos"}, {"types", "mp4"}}},
                                                                      {"for-each-file", {}}, {"convert-video", {{"to", "mkv"}}}});
                                media_same("convert video to mkv", fc, [&](const fs::path& wd) {
                                    const std::string s2 = probe(wd / "converted" / "talk.mkv", "-show_entries stream=codec_type");
                                    check("tool: the mkv has video and audio (" + wd.filename().string() + ")",
                                          s2.find("video") != std::string::npos && s2.find("audio") != std::string::npos, s2);
                                });
                                auto fm = m::make_chain(*lib, "Conv", {{"files-of-type", {{"folder", "videos"}, {"types", "mp4"}}},
                                                                      {"for-each-file", {}}, {"convert-audio", {{"to", "mp3"}}}});
                                media_same("convert audio to mp3", fm, [&](const fs::path& wd) {
                                    const std::string s2 = probe(wd / "audio" / "talk.mp3", "-show_entries stream=codec_name");
                                    check("tool: the mp3 is mp3 (" + wd.filename().string() + ")", s2 == "mp3\n", s2);
                                });
                            }
                            {
                                auto fi = m::make_chain(*lib, "Pics", {{"files-of-type", {{"folder", "videos"}, {"types", "png"}}},
                                                                      {"for-each-file", {}}, {"resize-image", {{"size", "100x100>"}}}});
                                media_same("resize images (only the big one shrinks)", fi, [&](const fs::path& wd) {
                                    const std::string a = run_out("identify -format '%wx%h ' '" + (wd / "small" / "red.png").string() + "' '" +
                                                                  (wd / "small" / "blue.png").string() + "'");
                                    check("tool: red is 100x50 and blue stays 50x40 (" + wd.filename().string() + ")", a == "100x50 50x40 ", a);
                                });
                                auto fj = m::make_chain(*lib, "Pics", {{"files-of-type", {{"folder", "videos"}, {"types", "png"}}},
                                                                      {"for-each-file", {}}, {"convert-image", {{"to", "jpg"}}}});
                                media_same("convert images to jpg", fj, [&](const fs::path& wd) {
                                    const std::string a = run_out("identify -format '%m ' '" + (wd / "converted" / "red.jpg").string() + "'");
                                    check("tool: red.jpg is a JPEG (" + wd.filename().string() + ")", a == "JPEG ", a);
                                });
                            }
                        }
                    }
#endif
                }
            }
            fs::remove_all(base);
        }
    }
#endif

    // -- s021: the journal (model::Logbook) -------------------------------------
    {
        namespace m = mage::model;
        namespace fs = std::filesystem;
        m::Logbook b;
        m::LogRun r;
        r.title = "Count warnings";
        r.script = "grep -c warn server.log\n";
        r.when = 1000;
        const std::string id1 = m::log_run(b, r);
        r.when = 2000; r.exit_code = 1;
        r.script = "grep -c warn server.log\n\n  ";   // trailing blanks: the same script
        const std::string id1b = m::log_run(b, r);
        check("journal: the same script twice is one entry with two runs",
              b.entries.size() == 1 && id1 == id1b && b.entries[0].runs == 2 && b.entries[0].clean == 1 &&
                  b.entries[0].first == 1000 && b.entries[0].last == 2000 && b.entries[0].last_exit == 1);
        m::LogRun r2 = r;
        r2.title = "Count errors"; r2.script = "grep -c error server.log\n"; r2.when = 3000; r2.exit_code = 0;
        const std::string id2 = m::log_run(b, r2);
        check("journal: a changed script is a new entry, newest first",
              b.entries.size() == 2 && b.entries[0].id == id2 && b.entries[1].id == id1);
        r.title = "Untitled"; r.when = 4000; r.exit_code = 0;
        m::log_run(b, r);
        check("journal: an unsaved run keeps the name it had, and moves to the top",
              b.entries[0].id == id1 && b.entries[0].title == "Count warnings" && b.entries[0].runs == 3);
        {
            m::Logbook nb;
            m::LogRun u; u.title = "Untitled"; u.script = "#!/bin/bash\n\n# Count the words in a folder.\nwc -w *\n"; u.when = 1;
            m::log_run(nb, u);
            m::LogRun v = u; v.script = "ls\n";
            m::log_run(nb, v);
            check("journal: an unsaved script is named by its first comment, else Untitled",
                  nb.entries.size() == 2 && nb.entries[1].title == "Count the words in a folder" && nb.entries[0].title == "Untitled",
                  nb.entries.empty() ? "" : nb.entries[1].title);
        }
        check("journal: an empty script is not kept", m::log_run(b, m::LogRun{}).empty() && b.entries.size() == 2);
        m::log_note(b, id2, "Errors only; warnings are the other one.");
        m::log_append(b, id2, "Asked Claude: why -c?");
        check("journal: notes, and a kept answer goes under them",
              b.find(id2)->note == "Errors only; warnings are the other one.\n\nAsked Claude: why -c?");
        check("journal: search finds words in titles, notes and scripts (all of them)",
              m::log_search(b, "").size() == 2 && m::log_search(b, "OTHER one").size() == 1 &&
                  m::log_search(b, "server.log grep").size() == 2 && m::log_search(b, "errors only").size() == 1 &&
                  m::log_search(b, "nope").empty());
        const std::string id3 = m::log_entry(b, "Never ran", "ls -l\n", 5000);
        check("journal: a tutor answer on a script that never ran makes an entry with no runs",
              !id3.empty() && b.find(id3) && b.find(id3)->runs == 0 && m::log_entry(b, "x", "ls -l\n", 6000) == id3);
        m::LogRun fr;
        fr.title = "Audio"; fr.script = "find . | while read -r f; do :; done\n"; fr.from = "flow"; fr.flow = "{\"nodes\":[]}"; fr.when = 7000;
        const std::string id4 = m::log_run(b, fr);
        check("journal: a flow run keeps the flow", b.find(id4) && b.find(id4)->from == "flow" && !b.find(id4)->flow.empty());
        const fs::path jd = fs::temp_directory_path() / ("mage-selftest-journal-" + std::to_string(::getpid()));
        fs::remove_all(jd);
        const std::string jf = (jd / "journal.json").string();
        check("journal: saves", m::save_logbook(jf, b));
        const auto back = m::load_logbook(jf);
        bool same = back.entries.size() == b.entries.size();
        for (std::size_t i = 0; same && i < b.entries.size(); ++i) {
            const auto& x = b.entries[i]; const auto& y = back.entries[i];
            same = x.id == y.id && x.title == y.title && x.script == y.script && x.runs == y.runs && x.clean == y.clean &&
                   x.note == y.note && x.from == y.from && x.flow == y.flow && x.first == y.first && x.last == y.last;
        }
        check("journal: loads back the same, in the same order", same);
        std::ofstream(jf) << "{broken";
        check("journal: a broken file loads as empty", m::load_logbook(jf).entries.empty());
        fs::remove_all(jd);
        // the cap: entries with notes are never dropped
        m::Logbook big;
        for (std::size_t i = 0; i < m::kMaxEntries + 10; ++i) {
            m::LogRun x; x.script = "echo " + std::to_string(i) + "\n"; x.when = static_cast<std::int64_t>(i);
            const auto id = m::log_run(big, x);
            if (i == 0) m::log_note(big, id, "keep me");
        }
        check("journal: capped, oldest first, but never one with a note",
              big.entries.size() == m::kMaxEntries && big.entries.back().note == "keep me" &&
                  !big.find(m::log_id("echo 1\n")));
    }

    // -- s021: Claude as tutor (model::Tutor) -------------------------------------
    {
        namespace m = mage::model;
        std::string err;
        const auto slurp = [](const char* f) { std::ifstream in(f); std::stringstream ss; ss << in.rdbuf(); return ss.str(); };
        const auto cat = m::parse_catalog(slurp(MAGE_CATALOG_FILE), err);
        if (cat) {
            const std::string script = "#!/usr/bin/env bash\ngrep -i warn server.log | sort | uniq -c\n";
            const std::string body = m::tutor_request_body(script, "Why uniq after sort?", *cat, nullptr, "claude-sonnet-5-5");
            nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
            const std::string user = j.is_object() ? j["messages"][0]["content"].get<std::string>() : "";
            check("tutor: the request carries the script, the question, the lessons, the model and the schema",
                  j.is_object() && j["model"] == "claude-sonnet-5-5" && j["fallbacks"] == "default" &&
                      j["output_config"]["format"]["type"] == "json_schema" &&
                      user.find("grep -i warn server.log | sort | uniq -c") != std::string::npos &&
                      user.find("Why uniq after sort?") != std::string::npos && user.find("- pipes: ") != std::string::npos,
                  body.substr(0, 400));
            const std::string none = m::tutor_request_body(script, "  ", *cat, nullptr, "claude-haiku-5-5");
            check("tutor: no question -> explain the script; Haiku has no fallback",
                  none.find("asked no question") != std::string::npos && none.find("fallbacks") == std::string::npos);
            const std::string huge = m::tutor_request_body(std::string(m::kMaxTutorScript + 500, 'x'), "", *cat, nullptr, "");
            check("tutor: a long script is cut, and Claude is told", huge.find("only its first part is shown") != std::string::npos &&
                  huge.find(m::kDefaultPlanModel) != std::string::npos);
            const nlohmann::json answer = {
                {"answer", "uniq only merges lines that sit next to each other, so sort puts the same lines together first."},
                {"summary", "It counts the warning lines in server.log, grouped."},
                {"pieces", {{{"piece", "grep -i warn"}, {"why", "keeps the lines with warn, any case"},
                             {"alternatives", {{{"instead", "awk 'tolower($0) ~ /warn/'"}, {"trade", "longer"}}, {{"instead", ""}, {"trade", "dropped"}}}}},
                            {{"piece", "uniq -c"}, {"why", "counts runs of the same line"}, {"alternatives", nlohmann::json::array()}}}},
                {"watch_out", {"sort order depends on the locale", ""}},
                {"concepts", {"pipes", "no-such-lesson", "pipes"}},
                {"try_next", "Add sort -rn at the end to put the most common first."}};
            const nlohmann::json resp = {{"model", "claude-sonnet-5-5"}, {"stop_reason", "end_turn"},
                                         {"content", {{{"type", "text"}, {"text", answer.dump()}}}},
                                         {"usage", {{"input_tokens", 1800}, {"output_tokens", 420}}}};
            const auto a = m::read_tutor_response(200, resp.dump());
            check("tutor: an answer reads into pieces, alternatives, watch-outs and known lessons only",
                  a.error.empty() && a.pieces.size() == 2 && a.pieces[0].alternatives.size() == 1 &&
                      a.watch_out.size() == 1 && a.concepts == std::vector<std::string>{"pipes"} &&
                      a.model == "claude-sonnet-5-5" && a.tokens_in == 1800 && a.tokens_out == 420,
                  a.error);
            {
                const std::string sc = "sort words.txt | uniq -c | sort -rn | head -n 10\n";
                const auto inv = m::build_inventory(*cat, {{"head", "/usr/bin/head"}}, m::Distro{"ubuntu", {}, ""});
                const auto runs = m::LexParser().parse(sc);
                std::string said;
                for (const auto& r : runs)
                    if (r.owner == m::Owner::Flag && sc.substr(r.begin, r.end - r.begin) == "-n") said = m::explain(r, sc, &inv);
                check("script: a flag's hover uses the value the script gives it (head -n 10: the first 10 lines)",
                      said.find("the first 10 lines") != std::string::npos, said);
            }
            const std::string t = m::tutor_text(a, "Why uniq after sort?", "Dec 20, 14:02");
            check("tutor: the answer as text for the journal",
                  t.rfind("Asked Claude, Dec 20, 14:02: Why uniq after sort?\nuniq only merges", 0) == 0 &&
                      t.find("- grep -i warn: keeps the lines") != std::string::npos &&
                      t.find("    instead: awk 'tolower($0) ~ /warn/' -- longer") != std::string::npos &&
                      t.find("Watch out:\n- sort order") != std::string::npos && t.find("Try next: Add sort -rn") != std::string::npos,
                  t);
            check("tutor: 401, a refusal, a cut-off and garbage each say so",
                  m::read_tutor_response(401, R"({"error":{"message":"invalid x-api-key"}})").error.find("API key was not accepted") != std::string::npos &&
                      m::read_tutor_response(200, R"({"stop_reason":"refusal","content":[]})").error.find("declined") != std::string::npos &&
                      m::read_tutor_response(200, R"({"stop_reason":"max_tokens","content":[]})").error.find("cut off") != std::string::npos &&
                      !m::read_tutor_response(200, "<html>").error.empty() &&
                      !m::read_tutor_response(200, R"({"content":[{"type":"text","text":"{}"}]})").error.empty());
        } else {
            check("tutor: the catalog loads", false, err);
        }
    }

    // -- About (s006b): every linked library is credited -------------------------
    {
        const auto& deps = core::dependencies();
        const auto has = [&](const std::string& n) {
            return std::any_of(deps.begin(), deps.end(), [&](const core::Credit& c) { return c.name.find(n) != std::string::npos; });
        };
        check("about: GTK, gtkmm, GLib, libsoup, libsecret, spdlog and nlohmann/json are credited",
              has("GTK") && has("gtkmm") && has("GLib") && has("libsoup") && has("libsecret") && has("spdlog") && has("nlohmann"));
        bool complete = true;
        for (const auto& c : deps) complete = complete && !c.license.empty() && c.url.rfind("https://", 0) == 0 && !c.what.empty();
        for (const auto& c : core::services()) complete = complete && !c.license.empty() && !c.what.empty();
        check("about: each credit says what it is for, its licence and where it lives", complete);
        check("about: the version is CMake's", core::app_version() != "0.0.0" && !core::app_version().empty(), core::app_version());
        const auto json_ver = std::find_if(deps.begin(), deps.end(), [](const core::Credit& c) { return c.name == "nlohmann/json"; });
        check("about: the built-in JSON library knows its own version", json_ver != deps.end() && json_ver->version.size() >= 5);
#ifdef MAGE_CMAKELISTS
        // Every pkg-config module CMake links has a credit.
        std::ifstream cm(MAGE_CMAKELISTS);
        std::stringstream cs; cs << cm.rdbuf();
        const std::string cmake = cs.str();
        bool all = true;
        std::string missing;
        for (const auto& [module, credit] : std::vector<std::pair<std::string, std::string>>{
                 {"gtkmm-4.0", "gtkmm"}, {"libsoup-3.0", "libsoup"}, {"libsecret-1", "libsecret"}, {"spdlog", "spdlog"}})
            if (cmake.find(module) != std::string::npos && !has(credit)) { all = false; missing += module + " "; }
        check("about: every library in CMakeLists.txt is credited", all, missing);
#endif
    }

    std::cout << "-----------------------------------------------\n";
    std::cout << g_pass << " pass / " << g_fail << " fail\n";
    return g_fail == 0 ? 0 : 1;
}
