#include "PipeView.hpp"
#include "Runner.hpp"
#include "model/Run.hpp"

#include <glibmm/fileutils.h>
#include <glibmm/main.h>
#include <glibmm/markup.h>

#include <fstream>
#include <unistd.h>

namespace mage {

namespace {
Glib::ustring esc(const std::string& s) { return Glib::Markup::escape_text(s); }
constexpr std::size_t kKeep = 256 * 1024;   // per stream, per stage
constexpr unsigned    kLimitSeconds = 5;
}  // namespace

PipeView::PipeView(std::string_view name)
    : widgets::Box(name, Gtk::Orientation::VERTICAL, 8),
      m_runner(std::make_unique<BashRunner>()),
      m_intro(std::string(name) + ".intro"),
      m_scroll(std::string(name) + ".scroll"),
      m_row(std::string(name) + ".row", Gtk::Orientation::HORIZONTAL, 4) {
    m_intro.set_xalign(0.0f);
    m_intro.set_wrap(true);
    m_intro.signal_activate_link().connect([this](const Glib::ustring& uri) {
        const std::string u = uri;
        if (u.rfind("concept:", 0) == 0 && on_concept) on_concept(u.substr(8));
        return true;
    }, false);
    append(m_intro);
    m_row.set_margin_bottom(4);
    m_scroll.set_child(m_row);
    m_scroll.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::AUTOMATIC);
    m_scroll.set_vexpand(true);
    append(m_scroll);
    m_intro.set_markup("Put the cursor on a line with a <b>|</b> and press <b>Data flow</b>: Mage runs the "
                       "pipeline one stage at a time in the sandbox and shows what comes out of each.");
}

PipeView::~PipeView() {
    m_timer.disconnect();
    m_runner.reset();
    if (!m_tmp.empty()) ::unlink(m_tmp.c_str());
}

bool PipeView::busy() const { return m_runner->busy(); }

void PipeView::stop() {
    ++m_generation;   // the run in flight paints nothing more
    m_timer.disconnect();
    m_runner->stop();
}

void PipeView::show(const std::string& script, std::size_t at, const std::string& sandbox) {
    stop();
    m_stages.clear();
    m_next = 0;
    m_sandbox = sandbox;
    while (auto* c = m_row.get_first_child()) m_row.remove(*c);

    const model::LexParser lp;
    const auto runs = lp.parse(script);
    const auto ps = model::pipelines(script, runs);
    const auto* p = model::pipeline_at(ps, at);
    if (!p) {
        m_intro.set_markup("No pipeline in this script yet. A <a href=\"concept:pipes\">pipeline</a> is two or "
                           "more commands joined by <b>|</b>, like <tt>sort names.txt | uniq -c</tt>. "
                           "(Pipelines inside a loop or an <tt>if</tt> depend on what is around them, so "
                           "Mage only shows the ones at the top level.)");
        return;
    }
    const std::string whole = model::pipe_prefix(script, runs, *p, p->stages.size() - 1);
    const auto ds = model::dangers(whole, lp.parse(whole));
    if (!ds.empty()) {
        m_intro.set_markup("<span foreground=\"#ff7b72\"><b>⚠ Not shown.</b></span> This pipeline uses <b>" +
                           esc(ds.front().what) + "</b>, and the visualizer runs every stage on its own, "
                           "so it leaves pipelines that trip a guardrail alone.");
        return;
    }
    std::string why;
    if (!model::make_sandbox(m_sandbox, why)) {
        m_intro.set_markup("<span foreground=\"#ff7b72\">Could not make the sandbox:</span> " + esc(why));
        return;
    }
    for (std::size_t k = 0; k < p->stages.size(); ++k) {
        Stage s;
        s.text = script.substr(p->stages[k].begin, p->stages[k].end - p->stages[k].begin);
        s.script = model::pipe_prefix(script, runs, *p, k);
        m_stages.push_back(std::move(s));
    }
    m_intro.set_markup("Each box is what comes out of that stage, from a run in the sandbox cut off after it. "
                       "The arrows are the <a href=\"concept:pipes\">pipes</a>: one box's stdout is the next "
                       "one's stdin. <span foreground=\"#ff7b72\">Red</span> is stderr, which a pipe does "
                       "not carry.");
    build_boxes();
    run_next();
}

void PipeView::build_boxes() {
    for (std::size_t k = 0; k < m_stages.size(); ++k) {
        if (k) {
            auto arrow = Gtk::make_managed<Gtk::Label>();
            arrow->set_markup("<span size=\"x-large\" alpha=\"70%\">→</span>\n<small><span alpha=\"50%\">|</span></small>");
            arrow->set_justify(Gtk::Justification::CENTER);
            arrow->set_valign(Gtk::Align::START);
            arrow->set_margin_top(18);
            m_row.append(*arrow);
        }
        auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 4);
        box->add_css_class("detail");
        box->add_css_class("pipe-stage");
        box->set_valign(Gtk::Align::START);
        auto head = Gtk::make_managed<Gtk::Label>();
        head->set_xalign(0.0f);
        head->set_ellipsize(Pango::EllipsizeMode::END);
        head->set_max_width_chars(34);
        head->set_tooltip_text(m_stages[k].text);
        auto body = Gtk::make_managed<Gtk::Label>();
        body->set_xalign(0.0f);
        body->set_yalign(0.0f);
        body->set_selectable(true);
        body->set_focusable(false);
        body->set_max_width_chars(34);
        body->set_size_request(200, -1);
        box->append(*head);
        box->append(*body);
        m_row.append(*box);
        m_stages[k].head = head;
        m_stages[k].body = body;
        paint(m_stages[k]);
    }
}

void PipeView::paint(Stage& s) {
    if (!s.head || !s.body) return;
    const std::size_t n = static_cast<std::size_t>(&s - m_stages.data()) + 1;
    std::string first_line = s.text.substr(0, s.text.find('\n'));
    s.head->set_markup("<span alpha=\"60%\">" + std::to_string(n) + "</span>  <tt><b>" + esc(first_line) +
                       (first_line.size() < s.text.size() ? " …" : "") + "</b></tt>");
    if (!s.done) {
        const std::string w = "<span alpha=\"60%\"><i>" + std::string(m_next + 1 == n ? "running…" : "waiting") +
                              "</i></span>";
        s.body->set_markup(w);
        if (on_painted) on_painted(n - 1, w);
        return;
    }
    std::string m;
    const auto out = model::sample_of(s.out, 12, 34);
    if (s.out.empty()) {
        const bool to_file = s.text.find('>') != std::string::npos;
        m = std::string("<span alpha=\"60%\"><i>") + (to_file ? "no stdout: it went into a file" : "no output") +
            "</i></span>";
    } else {
        m = "<small><span alpha=\"60%\">" + std::to_string(out.total_lines) +
            (out.total_lines == 1 ? " line" : " lines") +
            (s.out.size() >= kKeep ? " (and more, not kept)" : "") + "</span></small>\n<tt>";
        for (const auto& l : out.lines) m += esc(l) + "\n";
        if (out.cut) m += "<span alpha=\"50%\">… " + std::to_string(out.total_lines - out.lines.size()) + " more</span>\n";
        m.pop_back();
        m += "</tt>";
    }
    if (!s.err.empty()) {
        const auto err = model::sample_of(s.err, 3, 34);
        m += "\n<span foreground=\"#ff7b72\"><tt>";
        for (const auto& l : err.lines) m += esc(l) + "\n";
        m.pop_back();
        m += "</tt></span>";
    }
    if (s.timed_out)
        m += "\n<span foreground=\"#ff7b72\"><small>stopped after " + std::to_string(kLimitSeconds) +
             " s: still running (waiting for input?)</small></span>";
    else if (s.failed)
        m += "\n<span foreground=\"#ff7b72\"><small>could not run</small></span>";
    else if (s.exit_code != 0)
        m += "\n<span alpha=\"60%\"><small>exit status " + std::to_string(s.exit_code) + "</small></span>";
    s.body->set_markup(m);
    if (on_painted) on_painted(n - 1, m);
}

void PipeView::run_next() {
    if (m_next >= m_stages.size()) return;
    if (m_runner->busy()) {   // the stopped run is still ending; try again shortly
        const unsigned gen = m_generation;
        Glib::signal_timeout().connect_once([this, gen] { if (gen == m_generation) run_next(); }, 50);
        return;
    }
    Stage& s = m_stages[m_next];
    paint(s);
    try {
        if (m_tmp.empty()) {
            const int fd = Glib::file_open_tmp(m_tmp, "mage-pipe-XXXXXX.sh");
            ::close(fd);
        }
        std::ofstream(m_tmp, std::ios::binary | std::ios::trunc) << s.script;
    } catch (const Glib::Error&) {
        s.done = s.failed = true;
        paint(s);
        return;
    }
    const unsigned gen = m_generation;
    const std::string prefix = m_tmp + ": ";
    const bool started = m_runner->start({"bash", m_tmp}, m_sandbox,
        [this, gen, prefix](const std::string& chunk, bool is_err) {
            if (gen != m_generation || m_next >= m_stages.size()) return;
            auto& st = m_stages[m_next];
            std::string c = chunk;
            for (std::size_t at; (at = c.find(prefix)) != std::string::npos;) c.erase(at, prefix.size());
            auto& to = is_err ? st.err : st.out;
            if (to.size() < kKeep) to += c.substr(0, kKeep - to.size());
        },
        [this, gen](const RunEnd& end) {
            m_timer.disconnect();
            if (gen != m_generation || m_next >= m_stages.size()) return;
            auto& st = m_stages[m_next];
            st.done = true;
            st.exit_code = end.exit_code;
            st.failed = !end.failed.empty();
            paint(st);
            ++m_next;
            if (m_next < m_stages.size()) {
                paint(m_stages[m_next]);
                run_next();
            }
        });
    if (!started) {
        s.done = s.failed = true;
        paint(s);
        return;
    }
    m_timer = Glib::signal_timeout().connect_seconds([this, gen] {
        if (gen == m_generation && m_next < m_stages.size()) {
            m_stages[m_next].timed_out = true;
            m_runner->stop();
        }
        return false;
    }, kLimitSeconds);
}

}  // namespace mage
