cmake_minimum_required(VERSION 3.20)
project(mage VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM REQUIRED gtkmm-4.0)
# s006: the planner -- HTTP to the Claude API, and the API key in the keyring.
pkg_check_modules(SOUP REQUIRED libsoup-3.0)
pkg_check_modules(SECRET REQUIRED libsecret-1)
find_package(spdlog REQUIRED)

# ── mage_core -- the GTK-free core (the model side of the one real seam) ──────
# No gtkmm on this library's link line, BY DESIGN: a stray UI include under
# core/ fails to compile, so the seam is enforced by the build graph and the
# core stays headless-testable. (docs/two-layer-seam.md.)
add_library(mage_core STATIC
    src/core/Recents.cpp
    src/core/TextMap.cpp
    # The SHORTCUT-REGISTRY paradigm: one list, two consumers (App wires accels
    # from it, ShortcutsDialog renders from it) so a key and its advertised row
    # can't drift. GTK-free, so it lives in core and the selftest guards it
    # headless -- a pure test proves no two chords collide.
    src/core/Shortcuts.cpp
    # The UNDO paradigm (s046): core/Undo.hpp is the journal (header-only, a
    # template over the app's store); Stones is the demo model + its verbs +
    # the verb table the selftest gate walks. docs/undo.md.
    src/core/Stones.cpp
    # The QUICK-SETTINGS-TILE stone: the app side of what the tile sends --
    # cleaned and capped on arrival, the C++ twin of the tile's lib.js.
    # docs/quick-settings-tile.md.
    src/core/TileText.cpp
    # The DOCUMENT-LIFECYCLE stone (s002): open / untitled / dirty, the title,
    # which commands need a document, the demo's text read + write.
    # docs/document-lifecycle.md.
    src/core/Document.cpp
    # The LOOK stone's GTK-free half (s002b wired it in): page states, the
    # tints, the sidebar as data. docs/the-look.md.
    src/core/Look.cpp
    # s006b: what the About window says (credits, licences), as data.
    src/core/About.cpp
    # ── Mage's own model (s002+). GTK-free like core/, new code lands here. ──
    # The CATALOG + INVENTORY (milestone 1): the curated tool list parsed from
    # resources/catalog/catalog.json, crossed with $PATH and the distro through
    # the Probe seam. docs/catalog-and-inventory.md.
    src/model/Catalog.cpp
    src/model/Distro.cpp
    src/model/Inventory.cpp
    # The SCRIPT VIEW (milestone 2, s003): bash tagged by who reads each piece.
    # LexParser is Mage's own tokenizer behind the ScriptParser seam.
    src/model/Script.cpp
    # RECIPES (milestone 3, s004): the Grimoire's spells as data, and the safe
    # assembly of their bash.
    src/model/Recipe.cpp
    # The RUN PANEL's GTK-free half (milestone 4, s005): guardrails, exit
    # status in words, run history, the sandbox folder. docs/run-panel.md.
    src/model/Run.cpp
    src/model/Logbook.cpp   # s021: the journal
    src/model/Tutor.cpp     # s021: Claude as tutor
    src/model/Concept.cpp
    src/model/Trigger.cpp
    src/model/Track.cpp
    # The PLANNER's GTK-free half (milestone 5, s006): the plan's JSON schema,
    # the request, and plan -> recipe, checked. docs/claude-planner.md.
    src/model/Plan.cpp
    # The FLOW EDITOR's graph (s012, F1 on the flow branch): boxes of work as
    # data (resources/flow/nodes.json), wired into a chain, compiled to a
    # recipe. docs/flow-editor.md.
    src/model/Flow.cpp
    # F8 (s019): a flow as a C++23 program (Build a tool). docs/flow-editor.md.
    src/model/FlowCpp.cpp
)
target_include_directories(mage_core PUBLIC include)
target_compile_definitions(mage_core PRIVATE MAGE_VERSION="${PROJECT_VERSION}")
# Vendored nlohmann/json (header-only, MIT), PRIVATE -- an implementation detail
# of the pump, no consumer inherits the include (CANON: surprise-free build).
target_include_directories(mage_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# ── Headless selftest -- exercises the core with no display ────────────────────
add_executable(mage_selftest src/selftest.cpp)
target_link_libraries(mage_selftest PRIVATE mage_core)
# The selftest validates the REAL catalog -- the same bytes the gresource
# embeds -- so a bad edit to catalog.json fails here, not at startup.
target_compile_definitions(mage_selftest PRIVATE
    MAGE_CATALOG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/resources/catalog/catalog.json"
    MAGE_LOOK_CSS="${CMAKE_CURRENT_SOURCE_DIR}/resources/look.css"
    MAGE_RECIPES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/resources/recipes/recipes.json"
    MAGE_NODES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/resources/flow/nodes.json"
    MAGE_FLOW_EXAMPLES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/resources/flow/examples.json"
    MAGE_TOOL_HPP="${CMAKE_CURRENT_SOURCE_DIR}/resources/flow/mage_tool.hpp"
    MAGE_CMAKELISTS="${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt")

# ── App resources (gresource) -- the RESOURCE-PIPELINE paradigm ────────────────
# glib-compile-resources embeds resources/mage.gresource.xml into a C source;
# App::on_activate registers it and points the icon theme at the bundle so
# set_icon_name("mage-logo-symbolic") resolves out of the binary. The generated
# .c compiles as C (project enables C above) so mage_resources_get_resource()
# has C linkage, matching the extern "C" prototype in App.cpp. Adding an icon:
# drop the .svg in resources/icons/scalable/apps/, list it in the .xml, rebuild.
# (docs/resources-and-dialog-lifetime.md)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
set(MAGE_GRESOURCE_XML "${CMAKE_CURRENT_SOURCE_DIR}/resources/mage.gresource.xml")
set(MAGE_RESOURCES_C   "${CMAKE_CURRENT_BINARY_DIR}/mage-resources.c")
file(GLOB MAGE_RESOURCE_FILES
     "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/scalable/apps/*.svg"
     "${CMAKE_CURRENT_SOURCE_DIR}/data/io.github.scott8420.Mage.svg"
     "${CMAKE_CURRENT_SOURCE_DIR}/resources/catalog/*.json"
     "${CMAKE_CURRENT_SOURCE_DIR}/resources/look.css"
     "${CMAKE_CURRENT_SOURCE_DIR}/resources/recipes/*.json"
     "${CMAKE_CURRENT_SOURCE_DIR}/resources/flow/*.json"
     "${CMAKE_CURRENT_SOURCE_DIR}/resources/flow/*.hpp")
add_custom_command(
    OUTPUT  "${MAGE_RESOURCES_C}"
    COMMAND "${GLIB_COMPILE_RESOURCES}"
            --target "${MAGE_RESOURCES_C}"
            --generate-source
            --c-name mage_resources
            mage.gresource.xml
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    DEPENDS "${MAGE_GRESOURCE_XML}" ${MAGE_RESOURCE_FILES}
    COMMENT "Compiling gresource bundle (mage-resources.c)"
    VERBATIM)

# ── mage -- the GTK app ───────────────────────────────────────────────────────
# The Shell is a SPLIT CLASS across TUs by category (see the index in
# include/Shell.hpp); all parts compile into the one mage::Shell.
add_executable(mage
    ${MAGE_RESOURCES_C}
    src/main.cpp
    src/App.cpp
    # Follows the desktop's light/dark preference (GTK4 will not do it for us
    # and we do not link libadwaita). Needs no new dependency: the D-Bus and
    # GSettings calls are GIO, which gtkmm-4.0 already brings in.
    src/Appearance.cpp
    src/Shell.cpp
    src/Shell_zones.cpp
    src/Shell_bindings.cpp
    src/Shell_handlers.cpp
    src/Shell_helpers.cpp
    # s002: what the document area shows while no document is open.
    src/WelcomePage.cpp
    src/AboutWindow.cpp
    src/ShortcutsDialog.cpp
    src/Registry.cpp
    src/Log.cpp
    # s002: the Inventory page (renders a model::Inventory) and the PackageKit
    # installer behind it.
    src/InventoryPage.cpp
    # s002b: the look (Rouster's skin) -- the switch and loading look.css.
    src/Look.cpp
    # s003: the editor coloured by owner (renders model::Script).
    src/ScriptView.cpp
    # s004: the Recipes page (renders model::Grimoire, assembles via the model).
    src/GrimoirePage.cpp
    src/PackageKit.cpp
    # s005: running the script -- the Runner seam (Gio::Subprocess) and the
    # panel under the editor (renders model::Run). docs/run-panel.md.
    src/Runner.cpp
    src/RunPanel.cpp
    # s006: the planner service (Messages API over libsoup 3) and the keyring
    # (libsecret). docs/claude-planner.md.
    src/Planner.cpp
    # s007: the teaching layer -- the Concepts page, the Teach / Just do it
    # bar and the pipe visualizer. docs/teaching-layer.md.
    src/ConceptsPage.cpp
    src/TeachBar.cpp
    src/PipeView.cpp
    # s008: triggers -- the systemd seam and the Triggers page. docs/triggers.md.
    src/Systemd.cpp
    src/TriggersPage.cpp
    src/FlowPage.cpp
    # s009: lesson tracks. docs/lesson-tracks.md.
    src/TracksPage.cpp
    # s021: history as a journal (renders model::Logbook).
    src/JournalPage.cpp
)
target_include_directories(mage PRIVATE include ${GTKMM_INCLUDE_DIRS} ${SOUP_INCLUDE_DIRS} ${SECRET_INCLUDE_DIRS})
target_link_libraries(mage     PRIVATE ${GTKMM_LIBRARIES} ${SOUP_LIBRARIES} ${SECRET_LIBRARIES} mage_core spdlog::spdlog)
target_link_directories(mage   PRIVATE ${GTKMM_LIBRARY_DIRS})
target_compile_options(mage    PRIVATE ${GTKMM_CFLAGS_OTHER})
