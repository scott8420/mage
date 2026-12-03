#pragma once
// Systemd -- s008, milestone 7: the seam between the Triggers page and your
// user's systemd. Every call is `systemctl --user ...` or `journalctl
// --user ...`: no root, nothing system-wide.
//
// Commands queue and run one after another (Runner, so a hung systemctl
// cannot freeze the window). MAGE_SYSTEMCTL / MAGE_JOURNALCTL point at other
// programs (the screenshots and tests use a fake one).
#include "model/Trigger.hpp"

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mage {

class Runner;

class Systemd {
public:
    struct Result {
        int         code = 0;
        std::string out, err;
        std::string failed;   // could not start the program at all
        bool ok() const { return failed.empty() && code == 0; }
    };
    using Done = std::function<void(const Result&)>;

    Systemd();
    ~Systemd();

    void systemctl(std::vector<std::string> args, Done done);    // systemctl --user <args>
    void journalctl(std::vector<std::string> args, Done done);   // journalctl --user <args>
    void after(std::function<void()> then);                      // once the queue so far is done

    // The steps, each ending in one callback: ok + what went wrong in words.
    using Step = std::function<void(bool ok, const std::string& why)>;
    // daemon-reload, then enable --now (at login: enable only).
    void install(const model::Trigger& t, Step done);
    // disable --now, then daemon-reload (the files go between them: `between`).
    void remove(const model::Trigger& t, std::function<bool(std::string& why)> between, Step done);
    void run_now(const model::Trigger& t, Step done);   // start the service

    struct Status {
        bool        known = false;        // systemd knows the units
        std::string active;               // the timer / path / service ActiveState
        std::string next, last;           // timer: next and last time
        std::string result;               // the service's last Result (success, exit-code ...)
        std::string exit_status;          // the service's last ExecMainStatus
        std::string journal;              // the last runs, from the journal
    };
    void status(const model::Trigger& t, std::function<void(const Status&)> done);

private:
    struct Job { std::vector<std::string> argv; Done done; };
    void push(std::vector<std::string> argv, Done done);
    void next();

    std::unique_ptr<Runner> m_runner;
    std::deque<Job>         m_queue;
    Result                  m_cur;
    bool                    m_running = false;
    std::shared_ptr<bool>   m_alive = std::make_shared<bool>(true);
};

}  // namespace mage
