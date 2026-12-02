#pragma once
#include <functional>
#include <memory>
#include <string>

// ─────────────────────────────────────────────────────────────────────────────
// PackageKit -- installing a missing tool (s002, milestone 1).
//
// Installer is the seam: the Inventory page asks for "install package X, tell
// me how it went" and never learns how. PackageKitInstaller is the real one,
// over the system D-Bus (org.freedesktop.PackageKit), distro-neutral: dnf on
// Fedora, apt on Ubuntu/Debian, pacman on Arch (alpm backend). polkit asks for
// the password itself; Mage never sees it.
//
// The conversation, two transactions:
//   CreateTransaction -> SetHints(interactive) -> Resolve(not-installed, [name])
//       Package(info, id, summary) signals carry the package id
//   CreateTransaction -> SetHints(interactive) -> InstallPackages(only-trusted, [id])
//       Finished(exit, runtime) ends each; ErrorCode(code, details) says why not.
//
// Not a journal verb: an install changes the system, not Mage's model, and
// Ctrl+Z will not remove a package. (Flagged in HANDOFF.md as a fork.)
// ─────────────────────────────────────────────────────────────────────────────
namespace mage {

class Installer {
public:
    // ok = installed; message = what to tell the user either way.
    using Done = std::function<void(bool ok, const std::string& message)>;
    virtual ~Installer() = default;
    virtual void install(const std::string& package, Done done) = 0;
    virtual bool busy() const = 0;
};

class PackageKitInstaller : public Installer {
public:
    PackageKitInstaller();
    ~PackageKitInstaller() override;
    void install(const std::string& package, Done done) override;
    bool busy() const override;

    struct Run;   // one install in flight (PackageKit.cpp)
private:
    std::shared_ptr<Run> m_run;
};

}  // namespace mage
