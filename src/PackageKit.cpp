#include "PackageKit.hpp"
#include "Log.hpp"

#include <giomm/dbusproxy.h>
#include <glibmm/miscutils.h>
#include <glibmm/variant.h>

#include <cstdint>
#include <vector>

// PackageKit.cpp -- the PackageKit conversation (see PackageKit.hpp). The enum
// values are PackageKit's own (pk-enum.h); filters and transaction flags are
// bitfields of 1 << enum.

namespace mage {

namespace {
constexpr const char* kBus   = "org.freedesktop.PackageKit";
constexpr const char* kPath  = "/org/freedesktop/PackageKit";
constexpr const char* kIface = "org.freedesktop.PackageKit";
constexpr const char* kTrans = "org.freedesktop.PackageKit.Transaction";

constexpr std::uint64_t bit(int e) { return std::uint64_t{1} << e; }
// PK_FILTER_ENUM_NOT_INSTALLED = 3, NEWEST = 16, ARCH = 18
constexpr std::uint64_t kResolveFilter = bit(3) | bit(16) | bit(18);
// PK_TRANSACTION_FLAG_ENUM_ONLY_TRUSTED = 1
constexpr std::uint64_t kInstallFlags = bit(1);
// PK_EXIT_ENUM_SUCCESS = 1, CANCELLED = 3
constexpr std::uint32_t kExitSuccess = 1, kExitCancelled = 3;

std::shared_ptr<spdlog::logger> lg() { return log::get(log::Area::Inventory); }
}  // namespace

// One install, start to finish. Shared so the D-Bus callbacks keep it alive
// however long polkit and the package manager take.
struct PackageKitInstaller::Run : std::enable_shared_from_this<Run> {
    std::string package;
    Done        done;
    bool        finished = false;
    Glib::RefPtr<Gio::DBus::Proxy> trans;   // the transaction in progress
    std::string package_id;                  // from Resolve
    std::string error;                       // from ErrorCode

    void fail(const std::string& why) {
        if (finished) return;
        auto keep = shared_from_this();   // done() may drop the installer's reference
        finished = true;
        if (auto l = lg()) l->warn("install {}: {}", package, why);
        trans.reset();
        done(false, why);
    }
    void succeed(const std::string& said) {
        if (finished) return;
        auto keep = shared_from_this();
        finished = true;
        if (auto l = lg()) l->info("install {}: {}", package, said);
        trans.reset();
        done(true, said);
    }

    // CreateTransaction, a proxy on it, SetHints -- then `then`.
    void transaction(std::function<void()> then) {
        auto self = shared_from_this();
        Glib::RefPtr<Gio::DBus::Proxy> pk;
        try {
            pk = Gio::DBus::Proxy::create_for_bus_sync(
                Gio::DBus::BusType::SYSTEM, kBus, kPath, kIface, {},
                Gio::DBus::ProxyFlags::DO_NOT_LOAD_PROPERTIES);
        } catch (const Glib::Error& e) {
            fail("Could not reach PackageKit on the system bus: " + std::string(e.what()));
            return;
        }
        pk->call("CreateTransaction",
            [self, pk, then](const Glib::RefPtr<Gio::AsyncResult>& r) {
                std::string path;
                try {
                    auto out = pk->call_finish(r);
                    Glib::Variant<Glib::DBusObjectPathString> v;
                    out.get_child(v, 0);
                    path = v.get();
                } catch (const Glib::Error& e) {
                    self->fail("PackageKit is not available (" + std::string(e.what()) +
                               "). Is the packagekit package installed?");
                    return;
                }
                if (auto l = lg()) l->debug("transaction {}", path);
                try {
                    self->trans = Gio::DBus::Proxy::create_for_bus_sync(
                        Gio::DBus::BusType::SYSTEM, kBus, path, kTrans, {},
                        Gio::DBus::ProxyFlags::DO_NOT_LOAD_PROPERTIES);
                } catch (const Glib::Error& e) {
                    self->fail("Could not open the PackageKit transaction: " + std::string(e.what()));
                    return;
                }
                self->trans->signal_signal().connect(
                    [w = std::weak_ptr<Run>(self)](const Glib::ustring&, const Glib::ustring& sig,
                                                   const Glib::VariantContainerBase& p) {
                        if (auto s = w.lock()) s->on_signal(sig, p);
                    });
                std::vector<Glib::ustring> hints{"interactive=true", "background=false"};
                auto args = Glib::VariantContainerBase::create_tuple(
                    Glib::Variant<std::vector<Glib::ustring>>::create(hints));
                self->trans->call("SetHints",
                    [self, then](const Glib::RefPtr<Gio::AsyncResult>& r2) {
                        try { self->trans->call_finish(r2); }
                        catch (const Glib::Error& e) {   // old PackageKit: carry on without hints
                            if (auto l = lg()) l->debug("SetHints: {}", e.what());
                        }
                        then();
                    },
                    args);
            });
    }

    // Each transaction's signals. Finished moves to the next step.
    std::function<void(std::uint32_t exit)> on_finished;
    void on_signal(const Glib::ustring& sig, const Glib::VariantContainerBase& p) {
        try {
            if (sig == "Package") {
                Glib::Variant<Glib::ustring> id;
                p.get_child(id, 1);
                if (auto l = lg()) l->debug("package {}", id.get().raw());
                if (package_id.empty()) package_id = id.get();
            } else if (sig == "ErrorCode") {
                Glib::Variant<Glib::ustring> details;
                p.get_child(details, 1);
                error = details.get();
                if (auto l = lg()) l->debug("error {}", error);
            } else if (sig == "Finished") {
                Glib::Variant<guint32> exit;
                p.get_child(exit, 0);
                if (auto l = lg()) l->debug("finished, exit {}", exit.get());
                if (on_finished) on_finished(exit.get());
            }
        } catch (const std::exception& e) {
            fail(std::string("Unexpected reply from PackageKit: ") + e.what());
        }
    }

    void call_step(const char* method, const Glib::VariantContainerBase& args) {
        auto self = shared_from_this();
        trans->call(method,
            [self, method](const Glib::RefPtr<Gio::AsyncResult>& r) {
                if (!self->trans) return;
                try { self->trans->call_finish(r); }
                catch (const Glib::Error& e) {
                    self->fail(std::string(method) + " failed: " + e.what());
                }
            },
            args);
    }

    void start() {
        auto self = shared_from_this();
        if (auto l = lg()) l->info("install {}: resolving", package);
        transaction([self] {
            // Raw pointer, not self: the Run owns this function, and a
            // captured shared_ptr would keep the Run alive forever.
            self->on_finished = [s = self.get()](std::uint32_t exit) {
                if (exit != kExitSuccess) {
                    s->fail(s->error.empty() ? "PackageKit could not look up " + s->package
                                             : s->error);
                    return;
                }
                if (s->package_id.empty()) {
                    s->fail("No installable package called \"" + s->package +
                            "\" was found. It may already be installed, or be called "
                            "something else on this system.");
                    return;
                }
                s->install();
            };
            self->call_step("Resolve", Glib::VariantContainerBase::create_tuple({
                Glib::Variant<guint64>::create(kResolveFilter),
                Glib::Variant<std::vector<Glib::ustring>>::create({self->package})}));
        });
    }

    void install() {
        auto self = shared_from_this();
        if (auto l = lg()) l->info("install {}: installing {}", package, package_id);
        error.clear();
        transaction([self] {
            self->on_finished = [s = self.get()](std::uint32_t exit) {
                if (exit == kExitSuccess)        s->succeed("Installed " + s->package + ".");
                else if (exit == kExitCancelled) s->fail("The install was cancelled.");
                else s->fail(s->error.empty() ? "The install did not finish." : s->error);
            };
            self->call_step("InstallPackages", Glib::VariantContainerBase::create_tuple({
                Glib::Variant<guint64>::create(kInstallFlags),
                Glib::Variant<std::vector<Glib::ustring>>::create({self->package_id})}));
        });
    }
};

PackageKitInstaller::PackageKitInstaller() = default;
PackageKitInstaller::~PackageKitInstaller() = default;

bool PackageKitInstaller::busy() const { return m_run && !m_run->finished; }

void PackageKitInstaller::install(const std::string& package, Done done) {
    if (busy()) {
        done(false, "Another install is still running.");
        return;
    }
    m_run = std::make_shared<Run>();
    m_run->package = package;
    m_run->done    = std::move(done);
    m_run->start();
}

}  // namespace mage
