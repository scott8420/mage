#include "Systemd.hpp"
#include "Log.hpp"
#include "Runner.hpp"

#include <glibmm/main.h>
#include <glibmm/miscutils.h>

#include <cstdlib>

namespace mage {

namespace {

std::string program(const char* env, const char* fallback) {
    if (const char* p = std::getenv(env); p && *p) return p;
    return fallback;
}

std::string first_line(const std::string& s) {
    const auto start = s.find_first_not_of(" \n\t");
    if (start == std::string::npos) return "";
    return s.substr(start, s.find('\n', start) - start);
}

// What a failed systemctl said, in words a person can act on.
std::string why_of(const Systemd::Result& r, const std::string& what) {
    if (!r.failed.empty()) return "could not run systemctl: " + r.failed;
    std::string e = first_line(r.err);
    if (e.find("Failed to connect to bus") != std::string::npos ||
        e.find("No such file or directory") != std::string::npos && e.find("bus") != std::string::npos)
        return what + ": your user's systemd is not reachable (" + e + ")";
    return what + (e.empty() ? " failed (exit " + std::to_string(r.code) + ")" : ": " + e);
}

}  // namespace

Systemd::Systemd() : m_runner(std::make_unique<BashRunner>()) {}

Systemd::~Systemd() {
    *m_alive = false;
    m_queue.clear();
    m_runner.reset();
}

void Systemd::systemctl(std::vector<std::string> args, Done done) {
    args.insert(args.begin(), {program("MAGE_SYSTEMCTL", "systemctl"), "--user"});
    push(std::move(args), std::move(done));
}

void Systemd::journalctl(std::vector<std::string> args, Done done) {
    args.insert(args.begin(), {program("MAGE_JOURNALCTL", "journalctl"), "--user"});
    push(std::move(args), std::move(done));
}

void Systemd::after(std::function<void()> then) {
    push({}, [then](const Result&) { if (then) then(); });
}

void Systemd::push(std::vector<std::string> argv, Done done) {
    m_queue.push_back({std::move(argv), std::move(done)});
    if (!m_running) next();
}

void Systemd::next() {
    if (m_queue.empty()) { m_running = false; return; }
    m_running = true;
    m_cur = {};
    const auto argv = m_queue.front().argv;
    if (argv.empty()) {   // after(): a marker, not a command
        auto job = std::move(m_queue.front());
        m_queue.pop_front();
        auto alive = m_alive;
        Glib::signal_idle().connect_once([this, alive, job] {
            if (!*alive) return;
            if (job.done) job.done(Result{});
            if (*alive) next();
        });
        return;
    }
    if (auto lg = log::get(log::Area::Run)) {
        std::string line;
        for (const auto& a : argv) line += (line.empty() ? "" : " ") + a;
        lg->info("systemd: {}", line);
    }
    auto alive = m_alive;
    const bool started = m_runner->start(argv, Glib::get_home_dir(),
        [this, alive](const std::string& chunk, bool is_err) {
            if (!*alive) return;
            (is_err ? m_cur.err : m_cur.out) += chunk;
        },
        [this, alive](const RunEnd& end) {
            if (!*alive) return;
            m_cur.code = end.signaled ? 128 + end.signal : end.exit_code;
            m_cur.failed = end.failed;
            auto job = std::move(m_queue.front());
            m_queue.pop_front();
            const Result r = m_cur;
            if (job.done) job.done(r);
            if (!*alive) return;
            // Not from inside the runner's own callback: it is still busy.
            Glib::signal_idle().connect_once([this, alive] { if (*alive) next(); });
        });
    if (!started) {
        auto job = std::move(m_queue.front());
        m_queue.pop_front();
        Result r;
        r.failed = "busy";
        if (job.done) job.done(r);
        Glib::signal_idle().connect_once([this, alive] { if (*alive) next(); });
    }
}

void Systemd::install(const model::Trigger& t, Step done) {
    const std::string unit = model::enable_unit(t);
    const bool login = t.when == model::When::Login;
    systemctl({"daemon-reload"}, [this, unit, login, done](const Result& r) {
        if (!r.ok()) { done(false, why_of(r, "reloading systemd")); return; }
        std::vector<std::string> args = {"enable"};
        if (!login) args.push_back("--now");   // at login: from the next login on
        args.push_back(unit);
        systemctl(args, [unit, done](const Result& r2) {
            if (!r2.ok()) { done(false, why_of(r2, "turning on " + unit)); return; }
            done(true, "");
        });
    });
}

void Systemd::remove(const model::Trigger& t, std::function<bool(std::string&)> between, Step done) {
    const std::string unit = model::enable_unit(t);
    systemctl({"disable", "--now", unit}, [this, between, done](const Result& r) {
        // A unit systemd never heard of is already off: carry on.
        const bool gone = r.ok() || r.err.find("not loaded") != std::string::npos ||
                          r.err.find("does not exist") != std::string::npos ||
                          r.err.find("No such file") != std::string::npos;
        if (!gone) { done(false, why_of(r, "turning it off")); return; }
        std::string why;
        if (between && !between(why)) { done(false, why); return; }
        systemctl({"daemon-reload"}, [done](const Result& r2) {
            if (!r2.ok()) { done(false, why_of(r2, "reloading systemd")); return; }
            done(true, "");
        });
    });
}

void Systemd::run_now(const model::Trigger& t, Step done) {
    // --no-block: a long script must not hold the queue; status shows the end.
    systemctl({"start", "--no-block", model::service_unit(t)}, [done](const Result& r) {
        if (!r.ok()) { done(false, why_of(r, "starting it")); return; }
        done(true, "");
    });
}

void Systemd::status(const model::Trigger& t, std::function<void(const Status&)> done) {
    auto st = std::make_shared<Status>();
    const std::string trig = model::trigger_unit(t);
    const std::string svc = model::service_unit(t);
    systemctl({"show", "-p", "LoadState,ActiveState,Result,ExecMainStatus", svc},
              [this, st, trig, svc, done](const Result& r) {
        const auto m = model::parse_show(r.out);
        const auto get = [&](const char* k) { const auto it = m.find(k); return it == m.end() ? std::string() : it->second; };
        st->known = r.ok() && get("LoadState") == "loaded";
        st->active = get("ActiveState");
        st->result = get("Result");
        st->exit_status = get("ExecMainStatus");
        const auto after = [this, st, svc, done] {
            journalctl({"-u", svc, "-n", "30", "--no-pager", "-o", "short"}, [st, done](const Result& j) {
                st->journal = j.ok() ? j.out : first_line(j.err);
                done(*st);
            });
        };
        if (trig.empty()) { after(); return; }
        systemctl({"show", "-p", "ActiveState,NextElapseUSecRealtime,LastTriggerUSec", trig},
                  [st, after](const Result& r2) {
            const auto m2 = model::parse_show(r2.out);
            const auto get2 = [&](const char* k) { const auto it = m2.find(k); return it == m2.end() ? std::string() : it->second; };
            if (r2.ok()) {
                st->active = get2("ActiveState");
                st->next = model::when_words(get2("NextElapseUSecRealtime"));
                st->last = model::when_words(get2("LastTriggerUSec"));
            }
            after();
        });
    });
}

}  // namespace mage
