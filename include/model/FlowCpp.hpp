#pragma once
// F8 (s019) -- Build a tool: a flow written out as a small C++23 program.
//
// Each box becomes one function in main.cpp, with the bash line it stands for
// written above it, so the learner can lay the script and the program side
// by side. Two back ends, as docs/flow-editor.md planned ("hybrid"):
//
//   * C++ -- the text boxes (grep, sed, awk, cut, sort, uniq, head, tail,
//     wc, tr, > and >>) and the file boxes (find, cp, mv, wc, grep -c, the
//     If boxes) through <regex> and <filesystem>, in mage_tool.hpp;
//   * the real program -- ffmpeg, magick, du and "your own command" boxes:
//     the program runs bash with the box's line, $file set, the lines piped in.
//
// Every field of a C++ box is an option of the tool (--pattern WARN), its
// value in the flow the default; --help lists them. A box run by the real
// program keeps the values it has in the flow.
//
// The project is three files plus mage_tool.hpp (resources/flow/, written
// next to them by the page): main.cpp, CMakeLists.txt (C++23), README.md.
#include "model/Flow.hpp"

#include <optional>
#include <string>
#include <vector>

namespace mage::model {

struct CppTool {
    std::string name;        // the program's name: the flow's title as a slug ("warnings-counted")
    std::string main_cpp;
    std::string cmake;       // CMakeLists.txt
    std::string readme;      // README.md
    std::vector<std::string> in_cpp;       // "2. Keep lines with a pattern", done in C++
    std::vector<std::string> by_program;   // "3. Pull out its audio (ffmpeg)", run by the real program
    std::vector<std::string> options;      // "--pattern TEXT", for the page
    std::vector<std::string> programs;     // catalog tools the boxes run by the real program call ("ffmpeg")
    std::vector<std::string> libraries;    // s020: "libav", "Magick++" -- the catalog names of the libraries it can use
};

// nullopt (and `error`, in words) when the flow cannot become a script yet:
// the same check as Export script.
// `install` (optional): how to install, here, the programs the tool calls and
// what builds it ("sudo dnf install gcc-c++ cmake ffmpeg-free"), for README.md.
std::optional<CppTool> flow_to_cpp(const Flow& f, const NodeLibrary& lib, std::string& error,
                                   const std::string& install = {});

}  // namespace mage::model
