#pragma once
// PipeView -- s007, milestone 6: the pipe visualizer.
//
//   ┌ 1 cut -d, -f2 people.csv ┐ │ ┌ 2 sort ┐ │ ┌ 3 uniq -c ┐
//   │ 6 lines                   │ → │ 6 lines │ → │ 4 lines   │
//   │ Ada                       │   │ Ada     │   │  2 Ada    │
//   └───────────────────────────┘   └─────────┘   └───────────┘
//
// Each box is what comes out of that stage. Mage finds the pipeline under the
// cursor (model::pipelines), then runs it in the sandbox once per stage, cut
// after that stage (model::pipe_prefix), one after another, each with a 5 s
// limit. stderr shows in red in the stage that wrote it. A pipeline that trips
// a guardrail is not run at all.
#include "widgets/Widgets.hpp"
#include "model/Concept.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mage {

class Runner;

class PipeView : public widgets::Box {
public:
    explicit PipeView(std::string_view name);
    ~PipeView() override;

    // Show the pipeline at byte `at` of `script`, running it in `sandbox`.
    void show(const std::string& script, std::size_t at, const std::string& sandbox);
    void stop();
    bool busy() const;

    std::function<void(const std::string& id)> on_concept;   // the "Pipes" link

    // s013 (flow page): each stage's body as it is painted (waiting, running,
    // its output), so the Flow page can show it on the box the stage belongs
    // to. The intro line says why nothing runs (no sandbox, a guardrail).
    std::function<void(std::size_t stage, const std::string& markup)> on_painted;
    std::string intro_markup() const { return m_intro.get_label().raw(); }

private:
    struct Stage {
        std::string text;    // the stage's own words
        std::string script;  // preamble + stages 0..k
        std::string out, err;
        bool        done = false, failed = false, timed_out = false;
        int         exit_code = 0;
        Gtk::Label* body = nullptr;
        Gtk::Label* head = nullptr;
    };
    void build_boxes();
    void run_next();
    void paint(Stage& s);

    std::unique_ptr<Runner> m_runner;
    std::vector<Stage>      m_stages;
    std::size_t             m_next = 0;
    std::string             m_sandbox, m_tmp;
    sigc::connection        m_timer;
    unsigned                m_generation = 0;

    widgets::Label          m_intro;
    widgets::ScrolledWindow m_scroll;
    widgets::Box            m_row;
};

}  // namespace mage
