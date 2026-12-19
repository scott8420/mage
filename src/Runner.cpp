#include "Runner.hpp"
#include "Log.hpp"

#include <giomm/cancellable.h>
#include <giomm/inputstream.h>
#include <giomm/outputstream.h>
#include <giomm/subprocess.h>
#include <giomm/subprocesslauncher.h>
#include <glibmm/main.h>

#include <chrono>
#include <csignal>
#include <unistd.h>

namespace mage {

struct BashRunner::Job {
    Glib::RefPtr<Gio::Subprocess>  proc;
    Glib::RefPtr<Gio::Cancellable> cancel = Gio::Cancellable::create();
    Runner::Out  out;
    Runner::Done done;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    int    open_pipes = 2;
    bool   exited = false;
    bool   finished = false;
    bool   stopped = false;
    pid_t  pgid = 0;
    sigc::connection kill_timer;
    RunEnd end;

    void maybe_finish() {
        if (finished || !exited || open_pipes > 0) return;
        finished = true;
        kill_timer.disconnect();
        end.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - t0).count();
        end.stopped = stopped;
        auto d = std::move(done);
        out = nullptr;
        if (d) d(end);
    }
};

namespace {

void pump(std::shared_ptr<BashRunner::Job> job, Glib::RefPtr<Gio::InputStream> in, bool is_err) {
    BashRunner::Job* j = job.get();
    in->read_bytes_async(16 * 1024, [job, in, is_err](Glib::RefPtr<Gio::AsyncResult>& res) {
        Glib::RefPtr<Glib::Bytes> bytes;
        try {
            bytes = in->read_bytes_finish(res);
        } catch (const Glib::Error&) {
            bytes.reset();   // cancelled or broken: treat as the end
        }
        gsize n = 0;
        const char* data = bytes ? static_cast<const char*>(bytes->get_data(n)) : nullptr;
        if (!bytes || n == 0) {
            --job->open_pipes;
            job->maybe_finish();
            return;
        }
        if (job->out) job->out(std::string(data, n), is_err);
        pump(job, in, is_err);
    }, j->cancel);
}

}  // namespace

BashRunner::BashRunner() = default;

BashRunner::~BashRunner() {
    // Closing the window mid-run: end the run's whole process group and let
    // nothing call back into a panel that is going away.
    if (m_job && !m_job->finished) {
        m_job->done = nullptr;
        m_job->out = nullptr;
        if (m_job->pgid > 0) ::kill(-m_job->pgid, SIGKILL);
        m_job->cancel->cancel();
    }
}

bool BashRunner::busy() const { return m_job && !m_job->finished; }

bool BashRunner::start(const std::vector<std::string>& argv, const std::string& cwd, Out out, Done done) {
    if (busy()) return false;
    auto job = std::make_shared<Job>();
    job->out = std::move(out);
    job->done = std::move(done);
    m_job = job;
    try {
        auto launcher = Gio::SubprocessLauncher::create(Gio::Subprocess::Flags::STDIN_PIPE |
                                                        Gio::Subprocess::Flags::STDOUT_PIPE |
                                                        Gio::Subprocess::Flags::STDERR_PIPE);
        if (!cwd.empty()) launcher->set_cwd(cwd);
        // Its own process group, so Stop reaches everything the script starts.
        launcher->set_child_setup([] { ::setpgid(0, 0); });
        job->proc = launcher->spawn(argv);
    } catch (const Glib::Error& e) {
        job->finished = true;
        RunEnd end;
        end.failed = e.what();
        end.exit_code = 127;
        auto d = std::move(job->done);
        Glib::signal_idle().connect_once([d, end] { if (d) d(end); });
        return true;
    }
    job->t0 = std::chrono::steady_clock::now();
    const std::string id = job->proc->get_identifier();
    job->pgid = id.empty() ? 0 : static_cast<pid_t>(std::stol(id));
    if (auto lg = log::get(log::Area::Run)) lg->info("run: started pid {} in '{}'", id, cwd);

    if (auto in = job->proc->get_stdin_pipe()) in->close();   // no input: reads see end-of-file
    pump(job, job->proc->get_stdout_pipe(), false);
    pump(job, job->proc->get_stderr_pipe(), true);
    job->proc->wait_async([job](Glib::RefPtr<Gio::AsyncResult>& res) {
        try {
            job->proc->wait_finish(res);
        } catch (const Glib::Error&) {
            return;   // cancelled: the runner is going away
        }
        job->exited = true;
        if (job->proc->get_if_signaled()) {
            job->end.signaled = true;
            job->end.signal = job->proc->get_term_sig();
        } else if (job->proc->get_if_exited()) {
            job->end.exit_code = job->proc->get_exit_status();
        }
        // The script is gone. Anything it left running in the background goes
        // with it (a run is one thing that starts and ends), and if that
        // still holds the pipes open half a second later, stop reading.
        if (job->pgid > 0) ::kill(-job->pgid, SIGTERM);
        if (job->open_pipes > 0)
            Glib::signal_timeout().connect_once([job] {
                if (!job->finished) job->cancel->cancel();
            }, 500);
        job->maybe_finish();
    }, job->cancel);
    return true;
}

void BashRunner::pause(bool hold) {
    if (!busy() || m_job->pgid <= 0) return;
    if (auto lg = log::get(log::Area::Run)) lg->info("run: {} group {}", hold ? "SIGSTOP" : "SIGCONT", m_job->pgid);
    ::kill(-m_job->pgid, hold ? SIGSTOP : SIGCONT);
}

void BashRunner::stop() {
    if (!busy() || !m_job->pgid) return;
    auto job = m_job;
    job->stopped = true;
    if (auto lg = log::get(log::Area::Run)) lg->info("run: stop -> SIGTERM to group {}", job->pgid);
    ::kill(-job->pgid, SIGTERM);
    ::kill(-job->pgid, SIGCONT);   // a held (paused) run acts on SIGTERM only once it goes on
    job->kill_timer = Glib::signal_timeout().connect([job] {
        if (!job->finished) {
            if (auto lg = log::get(log::Area::Run)) lg->info("run: still there -> SIGKILL to group {}", job->pgid);
            ::kill(-job->pgid, SIGKILL);
        }
        return false;
    }, 2000);
}

}  // namespace mage
