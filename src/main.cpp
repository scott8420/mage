#include "App.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace {
// s017: on an Arm board with a Panfrost / Panthor GPU (Mali), GTK's Vulkan
// renderer fails to open the device and prints a warning before falling back.
// Start with the GL renderer there instead -- unless the person chose one.
void prefer_gl_on_panfrost() {
    if (std::getenv("GSK_RENDERER")) return;
    std::error_code ec;
    for (const auto& card : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
        const auto driver = std::filesystem::read_symlink(card.path() / "device" / "driver", ec);
        if (ec) { ec.clear(); continue; }
        const std::string name = driver.filename().string();
        if (name == "panfrost" || name == "panthor") {
            setenv("GSK_RENDERER", "ngl", 0);
            return;
        }
    }
}
}  // namespace

// Thin bootstrap (CANON). Everything real is in App / Shell / the core.
int main(int argc, char** argv) {
    prefer_gl_on_panfrost();
    return mage::App::create()->run(argc, argv);
}
