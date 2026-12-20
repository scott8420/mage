#include "model/FlowCpp.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <set>

// F8 (s019): a flow as a C++ program. See include/model/FlowCpp.hpp.

namespace mage::model {

namespace {

std::string value_in(const Node& n, const Param& p) {
    const auto it = n.values.find(p.id);
    return it != n.values.end() ? it->second : p.def;
}

// A C++ string literal: every byte that is not plain printable ASCII as a
// three-digit octal escape (never \x, which would run into the next letter).
std::string lit(const std::string& s) {
    std::string out = "\"";
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') { out += '\\'; out += ch; }
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20 || c >= 0x7f || c == '?') {   // '?': no trigraph-looking text either
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\%03o", c);
            out += buf;
        } else out += ch;
    }
    return out + "\"";
}

// Text as // comment lines (a line ending in a backslash would swallow the next).
std::string comment(const std::string& text, const std::string& ind) {
    std::string out;
    std::size_t at = 0;
    for (;;) {
        const auto nl = text.find('\n', at);
        std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        if (!line.empty() && line.back() == '\\') line += "   (the line goes on)";
        out += ind + "//" + (line.empty() ? "" : " " + line) + "\n";
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    return out;
}

std::string ident(std::string s) {
    for (auto& c : s)
        if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
    return s;
}

std::string slug_of(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!out.empty() && out.back() != '-') out += '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "mage-tool" : out;
}

bool is_true(const std::string& v) { return v == "true" || v == "1" || v == "yes"; }

// The boxes Mage can write in C++ (the rest run their line with bash).
bool native(const NodeDef& d, const Node& n) {
    static const std::set<std::string> ids = {
        "read-file", "list-files", "files-of-type", "keep-lines", "drop-lines", "replace-text", "pick-column",
        "cut-fields", "sort-lines", "squash-repeats", "first-lines", "last-lines", "count-lines", "swap-characters",
        "delete-characters", "save-file", "append-file", "for-each-file", "say-name", "copy-to-folder",
        "move-to-folder", "count-lines-in", "count-matches-in", "if-ends-with", "if-has-pattern", "if-bigger-than",
        "if-already-in",
        // s020: through libav / Magick++ when the build finds them, else ffmpeg / magick
        "media-info", "extract-audio", "convert-audio", "convert-video", "resize-video", "cut-clip", "if-has-audio",
        "resize-image", "convert-image"};
    if (!ids.count(d.id)) return false;
    // tr's [:classes:] and awk's many-character separators (a regex) stay with the real program.
    for (const auto& p : d.params) {
        const std::string v = value_in(n, p);
        if ((d.id == "swap-characters" || d.id == "delete-characters") && v.find('[') != std::string::npos) return false;
        if (d.id == "pick-column" && p.id == "separator" && v.size() > 1) return false;
        if (d.id == "cut-fields" && p.id == "separator" && v.size() != 1) return false;
    }
    return true;
}

// Which library a box uses when the tool is built with it ("" = none).
std::string library_of(const NodeDef& d) {
    if (d.tool == "ffmpeg") return "libav";
    if (d.tool == "magick") return "Magick++";
    return {};
}

struct Opt {
    std::string flag;     // "--pattern"
    std::string member;   // "pattern"
    const Param* p = nullptr;
    std::string value;    // the box's value in the flow: the default
    std::string label;    // "2. Keep lines with a pattern: Pattern"
};

}  // namespace

std::optional<CppTool> flow_to_cpp(const Flow& f, const NodeLibrary& lib, std::string& error, const std::string& install) {
    const auto script = flow_script(f, lib, error);
    if (!script) return std::nullopt;
    const auto recipe = flow_to_recipe(f, lib).recipe;
    const auto order = walk_order(f);
    if (order.empty()) { error = "The flow is not one tree yet."; return std::nullopt; }

    CppTool t;
    t.name = slug_of(f.title);
    std::map<std::string, int> step_of;
    for (std::size_t i = 0; i < order.size(); ++i) step_of[order[i]] = static_cast<int>(i + 1);

    // ── options: every field of a C++ box ──
    std::map<std::string, int> uses;
    for (const auto& id : order) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (native(d, n)) for (const auto& p : d.params) ++uses[p.id];
    }
    std::map<std::string, std::map<std::string, std::string>> member_of;   // node -> param -> member
    std::vector<Opt> opts;
    for (const auto& id : order) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (!native(d, n)) continue;
        for (const auto& p : d.params) {
            std::string base = p.id;
            std::replace(base.begin(), base.end(), '_', '-');
            if (uses[p.id] > 1) base += "-" + std::to_string(step_of[id]);
            Opt o{"--" + base, ident(base), &p, value_in(n, p),
                  std::to_string(step_of[id]) + ". " + d.title + ": " + p.label};
            member_of[id][p.id] = o.member;
            opts.push_back(o);
        }
    }

    // ── one function per box ──
    std::string funcs;
    std::map<std::string, std::string> fn;   // node -> function name
    for (const auto& id : order) {
        const Node& n = *f.find(id);
        const NodeDef& d = *lib.find(n.def);
        if (d.kind == NodeKind::Each) continue;   // the loop is in main()
        const std::string name = id + "_" + ident(slug_of(d.title));
        fn[id] = name;
        const bool c = native(d, n);
        const std::string line = box_line(n, d);
        const std::string lib_name = c ? library_of(d) : std::string();
        if (!lib_name.empty() && std::find(t.libraries.begin(), t.libraries.end(), lib_name) == t.libraries.end())
            t.libraries.push_back(lib_name);
        const std::string head = std::to_string(step_of[id]) + ". " + d.title +
                                 (c ? (lib_name.empty() ? std::string()
                                                        : " -- through " + lib_name + " when the build finds it, else the " + d.tool + " program")
                                    : " -- run by the real program" + (d.tool.empty() ? std::string() : " (" + d.tool + ")"));
        if (!c && !d.tool.empty() && std::find(t.programs.begin(), t.programs.end(), d.tool) == t.programs.end())
            t.programs.push_back(d.tool);
        (c ? t.in_cpp : t.by_program).push_back(std::to_string(step_of[id]) + ". " + d.title +
                                                  (c || d.tool.empty() ? std::string() : " (" + d.tool + ")"));
        funcs += "\n" + comment(head, "") + "//   bash:\n" + comment(line, "//     ").substr(0);
        // (comment() put "//" after the indent: tidy "//     //" into "//     ")
        const auto m = [&](const std::string& pid) { return "opt." + member_of[id][pid]; };
        std::string body, sig;
        if (!c) {
            const std::string l = lit(line);
            switch (d.kind) {
            case NodeKind::Source:
                sig = "mt::Lines " + name + "()";
                body = "    mt::Lines out;\n    if (const int s = mt::run_shell(" + l + ", nullptr, \"\", true, &out)) mt::status = s;\n    return out;\n";
                break;
            case NodeKind::Filter:
                sig = "mt::Lines " + name + "(const mt::Lines& in)";
                body = "    mt::Lines out;\n    if (const int s = mt::run_shell(" + l + ", &in, \"\", true, &out)) mt::status = s;\n    return out;\n";
                break;
            case NodeKind::Sink:
                sig = "void " + name + "(const mt::Lines& in)";
                body = "    if (const int s = mt::run_shell(" + l + ", &in, \"\", false, nullptr)) mt::status = s;\n";
                break;
            case NodeKind::Step:
                sig = "void " + name + "(const std::string& file)";
                body = "    if (const int s = mt::run_shell(" + l + ", nullptr, file, false, nullptr)) mt::status = s;\n";
                break;
            case NodeKind::Test:
                sig = "bool " + name + "(const std::string& file)";
                body = "    return mt::run_shell(" + l + ", nullptr, file, false, nullptr) == 0;\n";
                break;
            case NodeKind::Each: break;
            }
        } else {
            const std::string& k = d.id;
            const auto b = [&](const std::string& pid) { return m(pid); };
            if (k == "read-file") { sig = "mt::Lines " + name + "()"; body = "    return mt::read_file(" + b("file") + ");\n"; }
            else if (k == "list-files") { sig = "mt::Lines " + name + "()"; body = "    return mt::list_files(" + b("folder") + ", " + b("pattern") + ");\n"; }
            else if (k == "files-of-type") { sig = "mt::Lines " + name + "()"; body = "    return mt::files_of_type(" + b("folder") + ", " + b("types") + ");\n"; }
            else if (k == "keep-lines" || k == "drop-lines") {
                sig = "mt::Lines " + name + "(const mt::Lines& in)";
                body = "    return mt::keep_lines(in, " + b("pattern") + ", " + b("ignore_case") + ", " + (k == "drop-lines" ? "true" : "false") + ");\n";
            } else if (k == "replace-text") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::replace_text(in, " + b("find") + ", " + b("with") + ");\n"; }
            else if (k == "pick-column") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::pick_column(in, static_cast<int>(" + b("column") + "), " + b("separator") + ");\n"; }
            else if (k == "cut-fields") {
                sig = "mt::Lines " + name + "(const mt::Lines& in)";
                body = "    return mt::cut_fields(in, " + b("separator") + ".empty() ? '\\t' : " + b("separator") + "[0], " + b("fields") + ");\n";
            } else if (k == "sort-lines") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::sort_lines(in, " + b("numeric") + ", " + b("reverse") + ", " + b("unique") + ");\n"; }
            else if (k == "squash-repeats") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::squash_repeats(in, " + b("count") + ");\n"; }
            else if (k == "first-lines") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::first_lines(in, static_cast<int>(" + b("count") + "));\n"; }
            else if (k == "last-lines") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::last_lines(in, static_cast<int>(" + b("count") + "));\n"; }
            else if (k == "count-lines") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::count_lines(in);\n"; }
            else if (k == "swap-characters") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::swap_characters(in, " + b("from") + ", " + b("to") + ");\n"; }
            else if (k == "delete-characters") { sig = "mt::Lines " + name + "(const mt::Lines& in)"; body = "    return mt::delete_characters(in, " + b("chars") + ");\n"; }
            else if (k == "save-file" || k == "append-file") {
                sig = "void " + name + "(const mt::Lines& in)";
                body = "    mt::save_file(in, " + b("file") + ", " + (k == "append-file" ? "true" : "false") + ");\n";
            } else if (k == "say-name") { sig = "void " + name + "(const std::string& file)"; body = "    std::cout << file << '\\n';\n"; }
            else if (k == "copy-to-folder") { sig = "void " + name + "(const std::string& file)"; body = "    mt::copy_to_folder(file, " + b("folder") + ");\n"; }
            else if (k == "move-to-folder") { sig = "void " + name + "(const std::string& file)"; body = "    mt::move_to_folder(file, " + b("folder") + ");\n"; }
            else if (k == "count-lines-in") { sig = "void " + name + "(const std::string& file)"; body = "    mt::count_lines_in(file);\n"; }
            else if (k == "count-matches-in") { sig = "void " + name + "(const std::string& file)"; body = "    mt::count_matches_in(file, " + b("pattern") + ", " + b("ignore_case") + ");\n"; }
            else if (k == "if-ends-with") { sig = "bool " + name + "(const std::string& file)"; body = "    return mt::ends_with(file, " + b("ending") + ");\n"; }
            else if (k == "if-has-pattern") { sig = "bool " + name + "(const std::string& file)"; body = "    return mt::has_pattern(file, " + b("pattern") + ", " + b("ignore_case") + ");\n"; }
            else if (k == "if-bigger-than") { sig = "bool " + name + "(const std::string& file)"; body = "    return mt::bigger_than(file, " + b("megabytes") + ");\n"; }
            else if (k == "if-already-in") { sig = "bool " + name + "(const std::string& file)"; body = "    return mt::already_in(file, " + b("folder") + ");\n"; }
            else if (k == "if-has-audio") { sig = "bool " + name + "(const std::string& file)"; body = "    return mt::has_audio(file);\n"; }
            else if (k == "media-info") { sig = "void " + name + "(const std::string& file)"; body = "    mt::media_info(file);\n"; }
            else if (k == "extract-audio") { sig = "void " + name + "(const std::string& file)"; body = "    mt::extract_audio(file, " + b("folder") + ");\n"; }
            else if (k == "convert-audio") { sig = "void " + name + "(const std::string& file)"; body = "    mt::convert_audio(file, " + b("to") + ", " + b("folder") + ");\n"; }
            else if (k == "convert-video") { sig = "void " + name + "(const std::string& file)"; body = "    mt::convert_video(file, " + b("to") + ", " + b("folder") + ");\n"; }
            else if (k == "resize-video") { sig = "void " + name + "(const std::string& file)"; body = "    mt::resize_video(file, " + b("height") + ", " + b("folder") + ");\n"; }
            else if (k == "cut-clip") { sig = "void " + name + "(const std::string& file)"; body = "    mt::cut_clip(file, " + b("start") + ", " + b("seconds") + ", " + b("folder") + ");\n"; }
            else if (k == "resize-image") { sig = "void " + name + "(const std::string& file)"; body = "    mt::resize_image(file, " + b("size") + ", " + b("folder") + ");\n"; }
            else if (k == "convert-image") { sig = "void " + name + "(const std::string& file)"; body = "    mt::convert_image(file, " + b("to") + ", " + b("folder") + ");\n"; }
        }
        funcs += sig + " {\n" + body + "}\n";
    }
    // comment() with an indent of "//     " doubles the slashes: tidy them.
    for (std::size_t at; (at = funcs.find("//     //")) != std::string::npos;) funcs.replace(at, 9, "//    ");

    // ── main(): the boxes called the way the wires go ──
    const auto nexts = [&](const std::string& id, const std::string& port) {
        std::vector<std::string> out;
        for (const auto& w : f.wires)
            if (w.from == id && w.port == port) out.push_back(w.to);
        return out;
    };
    std::function<std::string(const std::string&, int)> body_of;   // inside For each: steps and Ifs
    body_of = [&](const std::string& start, int depth) {
        const std::string ind(static_cast<std::size_t>(depth) * 4, ' ');
        std::string out;
        for (std::string id = start; !id.empty();) {
            const NodeDef& d = *lib.find(f.find(id)->def);
            if (d.kind == NodeKind::Test) {
                out += ind + "if (" + fn[id] + "(file)) {\n";
                const auto yes = nexts(id, "yes");
                const auto no = nexts(id, "no");
                if (!yes.empty()) out += body_of(yes[0], depth + 1);
                if (!no.empty()) out += ind + "} else {\n" + body_of(no[0], depth + 1);
                out += ind + "}\n";
                break;
            }
            out += ind + fn[id] + "(file);\n";
            const auto k = nexts(id, "");
            id = k.empty() ? std::string() : k[0];
        }
        return out;
    };
    // A box that gives text, and what follows it. `in` names its input ("" for a source).
    std::function<std::string(const std::string&, const std::string&)> stage;
    stage = [&](const std::string& id, const std::string& in) {
        const NodeDef& d = *lib.find(f.find(id)->def);
        const std::string ind = "    ";
        if (d.kind == NodeKind::Each) {
            const auto k = nexts(id, "");
            return ind + "for (const std::string& file : " + in + ") {   // " + std::to_string(step_of[id]) + ". " +
                   d.title + "\n" + (k.empty() ? std::string() : body_of(k[0], 2)) + ind + "}\n";
        }
        if (d.kind == NodeKind::Sink) return ind + fn[id] + "(" + in + ");\n";
        const std::string var = "lines_" + id;
        std::string out = ind + "const mt::Lines " + var + " = " + fn[id] + "(" + in + ");\n";
        const auto kids = nexts(id, "");
        if (kids.empty()) return out + ind + "mt::print(" + var + ");\n";
        for (std::size_t i = 1; i < kids.size(); ++i)   // a branch (tee in the script): its own way
            out += ind + "// a branch: the same lines go on to box " + std::to_string(step_of[kids[i]]) + " too\n" +
                   stage(kids[i], var);
        return out + stage(kids[0], var);
    };
    const std::string run = stage(order.front(), "");

    // ── the options and --help ──
    std::string members, parse, help;
    for (const auto& o : opts) {
        const auto kind = o.p->kind;
        if (kind == ParamKind::Bool) {
            members += "    bool " + o.member + " = " + (is_true(o.value) ? "true" : "false") + ";   // " + o.label + "\n";
            const std::string no = "--no-" + o.flag.substr(2);
            parse += "        if (a == " + lit(o.flag) + ") { opt." + o.member + " = true; continue; }\n";
            parse += "        if (a == " + lit(no) + ") { opt." + o.member + " = false; continue; }\n";
            help += "  " + o.flag + ", " + no;
        } else if (kind == ParamKind::Number) {
            const std::string v = o.value.find_first_not_of("0123456789") == std::string::npos && !o.value.empty() ? o.value : "0";
            members += "    long " + o.member + " = " + v + ";   // " + o.label + "\n";
            parse += "        if (mt::opt_value(argc, argv, i, " + lit(o.flag) + ", v)) {\n"
                     "            if (!mt::whole_number(v)) { std::cerr << " + lit(o.flag + " needs a whole number\n") + "; return 2; }\n"
                     "            opt." + o.member + " = std::stol(v);\n            continue;\n        }\n";
            help += "  " + o.flag + " N";
        } else {
            members += "    std::string " + o.member + " = " + lit(o.value) + ";   // " + o.label + "\n";
            parse += "        if (mt::opt_value(argc, argv, i, " + lit(o.flag) + ", v)) { opt." + o.member + " = v; continue; }\n";
            help += "  " + o.flag + (kind == ParamKind::Folder ? " FOLDER" : kind == ParamKind::Text ? " TEXT" : " FILE");
        }
        t.options.push_back(help.substr(help.rfind("  ") + 2));
        help += "\n      " + o.label + " (now: " + (kind == ParamKind::Bool ? (is_true(o.value) ? "on" : "off") : o.value) + ")\n";
    }
    std::string help_text = (f.title.empty() ? t.name : f.title) + " -- a tool Mage built from a flow.\n";
    if (recipe) help_text += recipe->intent + "\n";
    help_text += "\nUsage: " + t.name + " [options]\n\nOptions:\n  -h, --help\n      Show this and stop.\n" + help;
    if (!t.by_program.empty()) {
        help_text += "\nThese boxes run the real program (with bash); their values are the flow's:\n";
        for (const auto& b : t.by_program) help_text += "  " + b + "\n";
    }

    // ── main.cpp ──
    std::string m;
    m += "// " + t.name + " -- " + (f.title.empty() ? std::string("a flow") : f.title) + "\n";
    m += "// A command-line tool Mage (https://github.com/scott8420/mage) built from a flow.\n//\n";
    m += "// The flow, as the bash script Mage writes for it:\n//\n" + comment(script->substr(0, script->find_last_not_of('\n') + 1), "//  ").substr(0) + "//\n";
    m += "// Each box is a function below, its bash line above it. Most are plain C++\n"
         "// (mage_tool.hpp); a box marked \"run by the real program\" runs its line\n"
         "// with bash. The text a box gives is a list of lines (mt::Lines); one box\n"
         "// reads all of its input before the next box starts, where bash streams it.\n"
         "//\n// Build: cmake -S . -B build && cmake --build build      Run: ./build/" + t.name + " --help\n\n";
    for (std::size_t at; (at = m.find("//  //")) != std::string::npos;) m.replace(at, 6, "//  ");
    m += "#include \"mage_tool.hpp\"\n\n#include <clocale>\n#include <iostream>\n#include <string>\n\n";
    m += "// The fields of the boxes: their values in the flow, unless an option changes them.\nstruct Options {\n" +
         (members.empty() ? std::string("    // (no box here has a field you can change)\n") : members) + "};\nstatic Options opt;\n";
    m += funcs;
    m += "\nstatic const char* const kHelp =\n";
    {
        std::size_t at = 0;
        while (at < help_text.size()) {
            const auto nl = help_text.find('\n', at);
            const std::string line = help_text.substr(at, nl == std::string::npos ? std::string::npos : nl - at + 1);
            m += "    " + lit(line) + "\n";
            if (nl == std::string::npos) break;
            at = nl + 1;
        }
    }
    m += "    ;\n\nint main(int argc, char** argv) {\n";
    m += "    std::setlocale(LC_ALL, \"\");   // sort orders lines the way the language does, like sort\n";
    m += "    for (int i = 1; i < argc; ++i) {\n        const std::string a = argv[i];\n        std::string v;\n";
    m += "        if (a == \"-h\" || a == \"--help\") { std::cout << kHelp; return 0; }\n";
    m += parse;
    m += "        std::cerr << " + lit(t.name + ": I do not know ") + " << a << " + lit(" (try --help)\n") + ";\n        return 2;\n    }\n";
    m += "    try {\n" + run + "    } catch (const std::regex_error& e) {\n";
    m += "        std::cerr << " + lit(t.name + ": a pattern is not one grep reads: ") + " << e.what() << '\\n';\n        return 2;\n    }\n";
    m += "    return mt::status;\n}\n";
    // The run's lines sit one level deeper inside try { }.
    {
        const std::string from = "    try {\n" + run;
        std::string deeper;
        std::size_t at = 0;
        while (at < run.size()) {
            const auto nl = run.find('\n', at);
            deeper += "    " + run.substr(at, nl - at + 1);
            at = nl + 1;
        }
        m.replace(m.find(from), from.size(), "    try {\n" + deeper);
    }
    t.main_cpp = m;

    t.cmake = "# " + t.name + ": a tool Mage built from the flow \"" + f.title + "\".\n"
              "cmake_minimum_required(VERSION 3.20)\n"
              "project(" + t.name + " LANGUAGES CXX)\n\n"
              "set(CMAKE_CXX_STANDARD 23)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\nset(CMAKE_CXX_EXTENSIONS OFF)\n"
              "if(NOT CMAKE_BUILD_TYPE)\n  set(CMAKE_BUILD_TYPE Release)\nendif()\n\n"
              "add_executable(" + t.name + " main.cpp)\n"
              "find_package(Threads REQUIRED)   # mage_tool.hpp feeds a program its input on a thread\n"
              "target_link_libraries(" + t.name + " PRIVATE Threads::Threads)\n";
    if (!t.libraries.empty()) {
        // The libraries, through pkg-config. Found: the boxes use them. Not found: the
        // boxes call the programs instead -- unless MAGE_NEED_LIBS is ON, which stops
        // the build and says what to install.
        t.cmake += "\n# The media boxes use these libraries when they are here, and the programs\n"
                   "# (ffmpeg, magick) when they are not. -DMAGE_NEED_LIBS=ON: stop instead.\n"
                   "option(MAGE_NEED_LIBS \"Stop when a library is missing instead of calling the programs\" OFF)\n"
                   "find_package(PkgConfig)\n";
        struct L { const char* name; const char* var; const char* modules; const char* define; const char* program; const char* install; };
        static const L libs[] = {
            {"libav", "LIBAV", "libavformat libavcodec libavfilter libavutil", "MT_HAVE_LIBAV", "ffmpeg",
             "Fedora: sudo dnf install ffmpeg-free-devel   Debian / Ubuntu: sudo apt install libavfilter-dev   Arch: sudo pacman -S ffmpeg"},
            {"Magick++", "MAGICK", "Magick++", "MT_HAVE_MAGICK", "magick",
             "Fedora: sudo dnf install ImageMagick-c++-devel   Debian / Ubuntu: sudo apt install libmagick++-dev   Arch: sudo pacman -S imagemagick"}};
        for (const auto& l : libs) {
            if (std::find(t.libraries.begin(), t.libraries.end(), l.name) == t.libraries.end()) continue;
            const std::string v = l.var;
            t.cmake += "\nif(PKG_CONFIG_FOUND)\n  pkg_check_modules(" + v + " IMPORTED_TARGET " + l.modules + ")\nendif()\n"
                       "if(" + v + "_FOUND)\n"
                       "  target_link_libraries(" + t.name + " PRIVATE PkgConfig::" + v + ")\n"
                       "  target_compile_definitions(" + t.name + " PRIVATE " + l.define + ")\n"
                       "  message(STATUS \"" + l.name + " found: the boxes that need it use the library\")\n"
                       "elseif(MAGE_NEED_LIBS)\n"
                       "  message(FATAL_ERROR \"" + l.name + " is not installed (or pkg-config is missing). " + l.install + "\")\n"
                       "else()\n"
                       "  message(WARNING \"" + l.name + " is not installed: the boxes that need it will call the " + l.program +
                       " program instead. To use the library: " + l.install + "\")\n"
                       "endif()\n";
        }
    }

    std::string r = "# " + t.name + "\n\n" + (f.title.empty() ? std::string("A flow") : f.title) +
                    ", built by Mage into a C++ program.\n\n";
    if (recipe) r += recipe->intent + "\n\n";
    r += "## Build and run\n\n```\ncmake -S . -B build\ncmake --build build\n./build/" + t.name + " --help\n```\n\n"
         "It needs g++ (or clang) with C++23 and CMake 3.20 or newer.\n\n" +
         (install.empty() ? std::string() : "On the machine Mage built it on, this installs what it needs:\n\n```\n" + install + "\n```\n\n") +
         "## What is inside\n\n"
         + (t.libraries.empty() ? std::string()
                                : "The media boxes use " + [&] { std::string s; for (const auto& l : t.libraries) s += (s.empty() ? "" : " and ") + l; return s; }() +
                                      " when the build finds them (cmake says which), and the " +
                                      [&] { std::string s; for (const auto& l : t.libraries) s += (s.empty() ? "" : " and ") + std::string(l == "libav" ? "ffmpeg" : "magick"); return s; }() +
                                      " program" + (t.libraries.size() > 1 ? "s" : "") + " when it does not. `cmake -DMAGE_NEED_LIBS=ON ...` stops instead.\n\n") +
         "- `main.cpp` -- one function per box, the box's bash line written above it, and `main()` calling them "
         "the way the wires go.\n- `mage_tool.hpp` -- the helpers the boxes stand on.\n\n";
    if (!t.in_cpp.empty()) {
        r += "Done in C++:\n\n";
        for (const auto& b : t.in_cpp) r += "- " + b + "\n";
        r += "\n";
    }
    if (!t.by_program.empty()) {
        r += "Run by the real program (so it has to be installed where the tool runs):\n\n";
        for (const auto& b : t.by_program) r += "- " + b + "\n";
        r += "\n";
    }
    r += "## The flow as a bash script\n\n```bash\n" + *script + "```\n";
    t.readme = r;
    return t;
}

}  // namespace mage::model
