#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// Runner -- running a program and streaming what it says (s005, milestone 4).
//
// The seam: the Run panel asks "run this argv in this folder, hand me its
// output as it comes, tell me how it ended" and never learns how. BashRunner
// is the real one, over Gio::Subprocess:
//
//   * stdout and stderr are two pipes, read as they fill (so the order between
//     the two is close, not exact -- a terminal shows the same thing);
//   * stdin is a pipe closed at once: a script that reads gets end-of-file
//     instead of hanging on a terminal it cannot see;
//   * the child starts its own process group, so Stop reaches what the script
//     started too (a `sleep`, a pipeline): SIGTERM to the group, then SIGKILL
//     two seconds later if anything is still there.
//
// Done fires once, after the process has ended AND both pipes are drained.
// ─────────────────────────────────────────────────────────────────────────────
namespace mage {

struct RunEnd {
    int          exit_code = 0;
    bool         signaled = false;
    int          signal = 0;
    std::int64_t ms = 0;
    bool         stopped = false;    // Stop was pressed
    std::string  failed;             // could not start at all: why
};

class Runner {
public:
    using Out  = std::function<void(const std::string& chunk, bool is_err)>;
    using Done = std::function<void(const RunEnd& end)>;
    virtual ~Runner() = default;
    // false (and nothing calls back) if a run is already going.
    virtual bool start(const std::vector<std::string>& argv, const std::string& cwd, Out out, Done done) = 0;
    virtual void stop() = 0;
    virtual bool busy() const = 0;
};

class BashRunner : public Runner {
public:
    BashRunner();
    ~BashRunner() override;
    bool start(const std::vector<std::string>& argv, const std::string& cwd, Out out, Done done) override;
    void stop() override;
    bool busy() const override;
    // F7: hold the run where it is (SIGSTOP to its group) or let it go on (SIGCONT).
    void pause(bool hold);

    struct Job;   // one run in flight (Runner.cpp)
private:
    std::shared_ptr<Job> m_job;
};

}  // namespace mage
