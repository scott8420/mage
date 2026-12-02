#pragma once
#include <cstddef>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// core/Recents -- a most-recently-used list + its JSON persistence pump.
// (Mage: ported from Optik's util::Recents. The pump discipline it teaches is
// Folio's Format lesson too: the core owns its serializable shape and the UI
// never leaks in -- see docs/two-layer-seam.md.)
//
// GTK-free, headless-testable: pure list ops + encode/decode IN ONE FILE so a
// write can't skew from its read (CANON: pumps at conceptual seams). The CALLER
// resolves the on-disk path and hands it in -- the UI does the XDG resolution
// and passes a plain string, so the core stays free of GTK (data in the core,
// dir resolution + behaviour in the UI).
//
// On disk: { "paths": [ "/abs/a", "/abs/b", ... ] }, first == most recent. load
// is first-run tolerant, prunes entries whose path no longer exists, dedupes.
// Round-trip fidelity is the bar (CANON): what you save is what you load.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage::core {

inline constexpr std::size_t kMaxRecents = 8;

// Pure list ops (headless-testable). add: move-to-front + trim to `max`.
void recents_add(std::vector<std::string>& list, const std::string& path,
                 std::size_t max = kMaxRecents);
void recents_remove(std::vector<std::string>& list, const std::string& path);

// The naming rule every surface shares (the Open recent submenu, the Recent
// page, the welcome page -- s002, from Noodle s016): the file / folder name;
// two with the same name get their parent folder appended, "notes  (work)".
// One function, so the surfaces can never name the same entry differently.
std::vector<std::string> recents_labels(const std::vector<std::string>& list);

// Persistence pump -- encode + decode adjacent so they can't drift.
std::vector<std::string> load_recents(const std::string& file);
bool                     save_recents(const std::string& file,
                                      const std::vector<std::string>& list);

}  // namespace mage::core
