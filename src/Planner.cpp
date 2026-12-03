#include "Planner.hpp"
#include "Log.hpp"

#include <libsecret/secret.h>
#include <libsoup/soup.h>

#include <cstdlib>

namespace mage {

struct ApiPlanner::Call {
    SoupMessage*  msg = nullptr;
    GCancellable* cancel = g_cancellable_new();
    Planner::Done done;
    bool          finished = false;
    ~Call() {
        if (msg) g_object_unref(msg);
        g_object_unref(cancel);
    }
};

namespace {
struct Pending { std::shared_ptr<ApiPlanner::Call> call; };

void on_sent(GObject* src, GAsyncResult* res, gpointer data) {
    std::unique_ptr<Pending> p(static_cast<Pending*>(data));
    auto& call = *p->call;
    GError* err = nullptr;
    GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
    call.finished = true;
    int status = 0;
    std::string body;
    if (err) {
        const bool cancelled = g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        body = err->message;
        g_error_free(err);
        if (cancelled) return;   // the window is going away or Cancel was pressed
    } else {
        status = static_cast<int>(soup_message_get_status(call.msg));
        gsize n = 0;
        const auto* d = static_cast<const char*>(g_bytes_get_data(bytes, &n));
        body.assign(d ? d : "", n);
        g_bytes_unref(bytes);
    }
    if (auto lg = log::get(log::Area::Run)) lg->info("planner: HTTP {} ({} bytes)", status, body.size());
    auto done = std::move(call.done);
    if (done) done(status, body);
}
}  // namespace

ApiPlanner::ApiPlanner() {
    auto* s = soup_session_new();
    soup_session_set_timeout(s, 240);   // a plan can take a while to think through
    soup_session_set_user_agent(s, "Mage/0.1 (bash script builder)");
    m_session = s;
}

ApiPlanner::~ApiPlanner() {
    if (m_call && !m_call->finished) {
        m_call->done = nullptr;
        g_cancellable_cancel(m_call->cancel);
    }
    g_object_unref(static_cast<SoupSession*>(m_session));
}

bool ApiPlanner::busy() const { return m_call && !m_call->finished; }

void ApiPlanner::cancel() {
    if (!busy()) return;
    m_call->done = nullptr;
    g_cancellable_cancel(m_call->cancel);
    m_call->finished = true;
}

bool ApiPlanner::send(const std::string& body, const std::string& api_key, bool fallbacks, Done done) {
    if (busy()) return false;
    const char* env_url = std::getenv("MAGE_API_URL");
    const std::string url = env_url && *env_url ? env_url : "https://api.anthropic.com/v1/messages";
    auto call = std::make_shared<Call>();
    call->msg = soup_message_new("POST", url.c_str());
    if (!call->msg) return false;
    call->done = std::move(done);
    auto* h = soup_message_get_request_headers(call->msg);
    soup_message_headers_append(h, "x-api-key", api_key.c_str());
    soup_message_headers_append(h, "anthropic-version", "2026-10-21");
    if (fallbacks) soup_message_headers_append(h, "anthropic-beta", "server-side-fallback-2026-07-01");
    GBytes* b = g_bytes_new(body.data(), body.size());
    soup_message_set_request_body_from_bytes(call->msg, "application/json", b);
    g_bytes_unref(b);
    m_call = call;
    if (auto lg = log::get(log::Area::Run)) lg->info("planner: POST {} ({} bytes)", url, body.size());
    soup_session_send_and_read_async(static_cast<SoupSession*>(m_session), call->msg, G_PRIORITY_DEFAULT,
                                     call->cancel, on_sent, new Pending{call});
    return true;
}

// ── the keyring ─────────────────────────────────────────────────────────────
namespace keyring {
namespace {
const SecretSchema* schema() {
    static const SecretSchema s = [] {
        SecretSchema x{};
        x.name = "io.github.scott8420.Mage.ApiKey";
        x.flags = SECRET_SCHEMA_NONE;
        x.attributes[0] = {"service", SECRET_SCHEMA_ATTRIBUTE_STRING};
        return x;
    }();
    return &s;
}
constexpr const char* kService = "anthropic-api";

template <class F> struct Box { F f; };
}  // namespace

void lookup(std::function<void(bool, const std::string&, const std::string&)> done) {
    using Fn = decltype(done);
    secret_password_lookup(schema(), nullptr, [](GObject*, GAsyncResult* res, gpointer data) {
        std::unique_ptr<Box<Fn>> box(static_cast<Box<Fn>*>(data));
        GError* err = nullptr;
        gchar* pw = secret_password_lookup_finish(res, &err);
        if (err) {
            const std::string why = err->message;
            g_error_free(err);
            box->f(false, "", why);
            return;
        }
        const std::string key = pw ? pw : "";
        if (pw) secret_password_free(pw);
        box->f(true, key, "");
    }, new Box<Fn>{std::move(done)}, "service", kService, nullptr);
}

void store(const std::string& key, std::function<void(bool, const std::string&)> done) {
    using Fn = decltype(done);
    secret_password_store(schema(), SECRET_COLLECTION_DEFAULT, "Mage: Anthropic API key", key.c_str(), nullptr,
        [](GObject*, GAsyncResult* res, gpointer data) {
            std::unique_ptr<Box<Fn>> box(static_cast<Box<Fn>*>(data));
            GError* err = nullptr;
            const bool ok = secret_password_store_finish(res, &err);
            std::string why;
            if (err) { why = err->message; g_error_free(err); }
            box->f(ok, why);
        }, new Box<Fn>{std::move(done)}, "service", kService, nullptr);
}

void clear(std::function<void(bool, const std::string&)> done) {
    using Fn = decltype(done);
    secret_password_clear(schema(), nullptr, [](GObject*, GAsyncResult* res, gpointer data) {
        std::unique_ptr<Box<Fn>> box(static_cast<Box<Fn>*>(data));
        GError* err = nullptr;
        secret_password_clear_finish(res, &err);
        std::string why;
        if (err) { why = err->message; g_error_free(err); }
        box->f(why.empty(), why);
    }, new Box<Fn>{std::move(done)}, "service", kService, nullptr);
}
}  // namespace keyring

}  // namespace mage
