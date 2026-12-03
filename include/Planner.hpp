#pragma once
#include <functional>
#include <memory>
#include <string>

// ─────────────────────────────────────────────────────────────────────────────
// Planner -- asking Claude for a plan (s006, milestone 5).
//
// The seam: the Recipes page hands over a request body (model::plan_request_body)
// and gets back an HTTP status and body (model::read_plan_response reads it).
// ApiPlanner is the real one: one POST to the Messages API over libsoup 3,
// on the main loop, never blocking the window. MAGE_API_URL overrides the
// endpoint (the s006 tests point it at a local fake).
//
// Keyring: the API key lives in the desktop's keyring (libsecret: GNOME
// Keyring / KWallet), never in a file. ANTHROPIC_API_KEY in the environment
// is used when the keyring holds none.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage {

class Planner {
public:
    // status 0 = no answer at all (network); body then says why.
    using Done = std::function<void(int status, const std::string& body)>;
    virtual ~Planner() = default;
    virtual bool send(const std::string& body, const std::string& api_key, bool fallbacks, Done done) = 0;
    virtual void cancel() = 0;
    virtual bool busy() const = 0;
};

class ApiPlanner : public Planner {
public:
    ApiPlanner();
    ~ApiPlanner() override;
    bool send(const std::string& body, const std::string& api_key, bool fallbacks, Done done) override;
    void cancel() override;
    bool busy() const override;

    struct Call;   // one request in flight (Planner.cpp)
private:
    void* m_session = nullptr;   // SoupSession*
    std::shared_ptr<Call> m_call;
};

namespace keyring {
// ok + key ("" = none stored); !ok + why when there is no keyring to ask.
void lookup(std::function<void(bool ok, const std::string& key, const std::string& why)> done);
void store(const std::string& key, std::function<void(bool ok, const std::string& why)> done);
void clear(std::function<void(bool ok, const std::string& why)> done);
}  // namespace keyring

}  // namespace mage
