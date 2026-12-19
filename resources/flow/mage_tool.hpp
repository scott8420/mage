// mage_tool.hpp -- the small library a tool built by Mage stands on.
//
// Mage (https://github.com/scott8420/mage) writes this file next to main.cpp
// when it builds a flow into a C++ program. Each box of the flow is one
// function in main.cpp; the functions call these helpers.
//
// Two kinds of box:
//   * done in C++ here: the text boxes (grep, sed, sort, ...) and the file
//     boxes (find, cp, mv, wc, ...), with <regex> and <filesystem>;
//   * done by the real program: ffmpeg, magick, du and your own commands.
//     run_shell() starts bash with the box's line, the same line the flow's
//     script has, and hands it the lines (or the file) the box gets.
//
// A text wire is a list of lines (Lines). The program reads all of a box's
// input before the next box starts, where bash streams it: fine for files,
// not for a never-ending input like `tail -f`.
//
// C++23, the standard library and POSIX only. Public domain (CC0): use it
// in your own programs as you like.
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <fnmatch.h>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace mt {

namespace fs = std::filesystem;
using Lines = std::vector<std::string>;

// The program's exit status: 0 unless a box said something went wrong.
inline int status = 0;
inline void fail(const std::string& who, const std::string& what) {
    std::cerr << who << ": " << what << "\n";
    status = 1;
}

inline Lines split_lines(const std::string& text) {
    Lines out;
    std::size_t at = 0;
    while (at < text.size()) {
        const auto nl = text.find('\n', at);
        if (nl == std::string::npos) { out.push_back(text.substr(at)); break; }
        out.push_back(text.substr(at, nl - at));
        at = nl + 1;
    }
    return out;
}

inline void print(const Lines& lines) {
    for (const auto& l : lines) std::cout << l << '\n';
    std::cout.flush();
}

inline std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ── the process back end ────────────────────────────────────────────────────
// bash -c LINE, with $file set to `file`, `input` written to its stdin (when
// given) and its stdout captured (when `capture`) or left on the screen.
// Returns the exit status; `out` gets the lines it printed.
inline int run_shell(const std::string& line, const Lines* input, const std::string& file, bool capture, Lines* out) {
    std::cout.flush();
    int in_pipe[2] = {-1, -1}, out_pipe[2] = {-1, -1};
    if (input && ::pipe(in_pipe) != 0) { fail("bash", std::strerror(errno)); return 127; }
    if (capture && ::pipe(out_pipe) != 0) { fail("bash", std::strerror(errno)); return 127; }
    const std::string script = "file=$1\n" + line;
    const pid_t pid = ::fork();
    if (pid < 0) { fail("bash", std::strerror(errno)); return 127; }
    if (pid == 0) {
        if (input) { ::dup2(in_pipe[0], 0); ::close(in_pipe[0]); ::close(in_pipe[1]); }
        else {
            const int null = ::open("/dev/null", O_RDONLY);   // a box with no input reads nothing
            if (null >= 0) { ::dup2(null, 0); ::close(null); }
        }
        if (capture) { ::dup2(out_pipe[1], 1); ::close(out_pipe[0]); ::close(out_pipe[1]); }
        const char* argv[] = {"bash", "-c", script.c_str(), "mage-tool", file.c_str(), nullptr};
        ::execvp("bash", const_cast<char* const*>(argv));
        std::perror("bash");
        ::_exit(127);
    }
    std::thread writer;
    if (input) {
        ::close(in_pipe[0]);
        writer = std::thread([fd = in_pipe[1], input] {
            for (const auto& l : *input) {
                const std::string s = l + "\n";
                std::size_t at = 0;
                while (at < s.size()) {
                    const ssize_t n = ::write(fd, s.data() + at, s.size() - at);
                    if (n <= 0) { ::close(fd); return; }   // it stopped reading (head): fine
                    at += static_cast<std::size_t>(n);
                }
            }
            ::close(fd);
        });
    }
    if (capture) {
        ::close(out_pipe[1]);
        std::string text;
        char buf[65536];
        for (ssize_t n; (n = ::read(out_pipe[0], buf, sizeof buf)) > 0;) text.append(buf, static_cast<std::size_t>(n));
        ::close(out_pipe[0]);
        if (out) *out = split_lines(text);
    }
    if (writer.joinable()) writer.join();
    int ws = 0;
    while (::waitpid(pid, &ws, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(ws) ? WEXITSTATUS(ws) : 128 + WTERMSIG(ws);
}

// ── sources ─────────────────────────────────────────────────────────────────

// cat -- FILE
inline Lines read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { fail("cat", path + ": " + std::strerror(errno)); return {}; }
    std::stringstream ss;
    ss << in.rdbuf();
    return split_lines(ss.str());
}

// find FOLDER -type f, keeping the files `keep` says yes to (by name).
template <class Keep>
inline Lines find_files(const std::string& folder, Keep keep) {
    Lines out;
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) { fail("find", "'" + folder + "': " + ec.message()); return out; }
    for (; it != end; it.increment(ec)) {
        if (ec) { fail("find", ec.message()); break; }
        const auto& e = *it;
        if (e.symlink_status(ec).type() == fs::file_type::regular && keep(e.path().filename().string()))
            out.push_back(e.path().string());
    }
    return out;
}

// find FOLDER -type f -name PATTERN
inline Lines list_files(const std::string& folder, const std::string& pattern) {
    return find_files(folder, [&](const std::string& name) { return ::fnmatch(pattern.c_str(), name.c_str(), 0) == 0; });
}

// find FOLDER -type f \( -iname '*.mp4' -o -iname '*.mkv' \)   ("mp4 mkv"; empty: every file)
inline Lines files_of_type(const std::string& folder, const std::string& types) {
    std::vector<std::string> ends;
    std::string w;
    for (const char c : types + " ") {
        if (c == ' ' || c == ',' || c == '\t') {
            while (!w.empty() && (w.front() == '*' || w.front() == '.')) w.erase(0, 1);
            if (!w.empty()) ends.push_back("." + lower(w));
            w.clear();
        } else {
            w += c;
        }
    }
    return find_files(folder, [&](const std::string& name) {
        if (ends.empty()) return true;
        const std::string n = lower(name);
        for (const auto& e : ends)
            if (n.size() > e.size() && n.ends_with(e)) return true;
        return false;
    });
}

// ── text boxes ──────────────────────────────────────────────────────────────

// grep's patterns are POSIX basic regular expressions; so is std::regex::basic.
inline std::regex grep_re(const std::string& pattern, bool ignore_case) {
    auto flags = std::regex::basic;
    if (ignore_case) flags |= std::regex::icase;
    return std::regex(pattern, flags);
}

// grep [-v] [-i] -- PATTERN
inline Lines keep_lines(const Lines& in, const std::string& pattern, bool ignore_case, bool drop) {
    const auto re = grep_re(pattern, ignore_case);
    Lines out;
    for (const auto& l : in)
        if (std::regex_search(l, re) != drop) out.push_back(l);
    return out;
}

// sed 's/FIND/WITH/g', FIND and WITH taken as plain text (Mage escapes them).
inline Lines replace_text(const Lines& in, const std::string& find, const std::string& with) {
    Lines out;
    for (auto l : in) {
        if (!find.empty())
            for (std::size_t at = 0; (at = l.find(find, at)) != std::string::npos; at += with.size())
                l.replace(at, find.size(), with);
        out.push_back(std::move(l));
    }
    return out;
}

// awk [-F SEP] '{print $N}': fields split on runs of blanks, or on SEP.
inline Lines pick_column(const Lines& in, int column, const std::string& sep) {
    Lines out;
    for (const auto& l : in) {
        if (column == 0) { out.push_back(l); continue; }
        std::vector<std::string> f;
        if (sep.empty() || sep == " ") {
            std::istringstream ss(l);
            for (std::string w; ss >> w;) f.push_back(w);
        } else {
            std::size_t at = 0;
            for (;;) {
                const auto k = l.find(sep, at);
                f.push_back(l.substr(at, k == std::string::npos ? std::string::npos : k - at));
                if (k == std::string::npos) break;
                at = k + sep.size();
            }
        }
        out.push_back(column <= static_cast<int>(f.size()) ? f[static_cast<std::size_t>(column - 1)] : std::string());
    }
    return out;
}

// cut -d SEP -f LIST   (LIST like 1,3 or 2-4 or 3-)
inline Lines cut_fields(const Lines& in, char sep, const std::string& list) {
    std::vector<std::pair<int, int>> ranges;
    std::string part;
    for (const char c : list + ",") {
        if (c != ',') { part += c; continue; }
        if (part.empty()) continue;
        const auto dash = part.find('-');
        if (dash == std::string::npos) { const int k = std::atoi(part.c_str()); ranges.push_back({k, k}); }
        else {
            const int a = dash == 0 ? 1 : std::atoi(part.substr(0, dash).c_str());
            const int b = dash + 1 == part.size() ? 1 << 30 : std::atoi(part.substr(dash + 1).c_str());
            ranges.push_back({a, b});
        }
        part.clear();
    }
    Lines out;
    for (const auto& l : in) {
        if (l.find(sep) == std::string::npos) { out.push_back(l); continue; }   // cut prints these whole
        std::vector<std::string> f;
        std::size_t at = 0;
        for (;;) {
            const auto k = l.find(sep, at);
            f.push_back(l.substr(at, k == std::string::npos ? std::string::npos : k - at));
            if (k == std::string::npos) break;
            at = k + 1;
        }
        std::string line;
        bool first = true;
        for (int i = 1; i <= static_cast<int>(f.size()); ++i)
            for (const auto& [a, b] : ranges)
                if (i >= a && i <= b) {
                    line += (first ? "" : std::string(1, sep)) + f[static_cast<std::size_t>(i - 1)];
                    first = false;
                    break;
                }
        out.push_back(line);
    }
    return out;
}

// sort [-n] [-r] [-u], in the language's order (strcoll), like sort.
inline Lines sort_lines(Lines in, bool numeric, bool reverse, bool unique) {
    const auto num = [](const std::string& s) { return std::strtod(s.c_str(), nullptr); };
    const auto key = [&](const std::string& a, const std::string& b) -> int {   // -1 0 1 on the key
        if (numeric) { const double x = num(a), y = num(b); return x < y ? -1 : x > y ? 1 : 0; }
        const int c = std::strcoll(a.c_str(), b.c_str());
        return c < 0 ? -1 : c > 0 ? 1 : 0;
    };
    const auto whole = [&](const std::string& a, const std::string& b) {
        int c = key(a, b);
        if (c == 0 && !unique) c = a < b ? -1 : a > b ? 1 : 0;   // sort's last resort: the whole line
        return reverse ? c > 0 : c < 0;
    };
    std::stable_sort(in.begin(), in.end(), whole);
    if (unique)
        in.erase(std::unique(in.begin(), in.end(), [&](const auto& a, const auto& b) { return key(a, b) == 0; }), in.end());
    return in;
}

// uniq [-c]
inline Lines squash_repeats(const Lines& in, bool count) {
    Lines out;
    for (std::size_t i = 0; i < in.size();) {
        std::size_t j = i;
        while (j < in.size() && in[j] == in[i]) ++j;
        if (count) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%7zu ", j - i);
            out.push_back(buf + in[i]);
        } else {
            out.push_back(in[i]);
        }
        i = j;
    }
    return out;
}

// head -n N / tail -n N / wc -l
inline Lines first_lines(const Lines& in, int n) { return Lines(in.begin(), in.begin() + std::min<std::size_t>(in.size(), static_cast<std::size_t>(n))); }
inline Lines last_lines(const Lines& in, int n) { return Lines(in.end() - std::min<std::size_t>(in.size(), static_cast<std::size_t>(n)), in.end()); }
inline Lines count_lines(const Lines& in) { return {std::to_string(in.size())}; }

// tr's sets: a-z ranges and \n \r \t \\ escapes.
inline std::string tr_set(const std::string& s) {
    std::string chars;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            const char e = s[++i];
            c = e == 'n' ? '\n' : e == 'r' ? '\r' : e == 't' ? '\t' : e;
        }
        if (i + 2 < s.size() && s[i + 1] == '-') {
            const char to = s[i + 2];
            for (int k = static_cast<unsigned char>(c); k <= static_cast<unsigned char>(to); ++k) chars += static_cast<char>(k);
            i += 2;
            continue;
        }
        chars += c;
    }
    return chars;
}

// tr -- FROM TO  (TO shorter: its last character repeats, like GNU tr)
inline Lines swap_characters(const Lines& in, const std::string& from, const std::string& to) {
    const std::string a = tr_set(from), b = tr_set(to);
    char map[256];
    for (int i = 0; i < 256; ++i) map[i] = static_cast<char>(i);
    for (std::size_t i = 0; i < a.size() && !b.empty(); ++i)
        map[static_cast<unsigned char>(a[i])] = i < b.size() ? b[i] : b.back();
    Lines out;
    for (auto l : in) {
        for (auto& c : l) c = map[static_cast<unsigned char>(c)];
        out.push_back(std::move(l));
    }
    return out;
}

// tr -d -- CHARS
inline Lines delete_characters(const Lines& in, const std::string& chars) {
    const std::string set = tr_set(chars);
    Lines out;
    for (auto l : in) {
        std::erase_if(l, [&](char c) { return set.find(c) != std::string::npos; });
        out.push_back(std::move(l));
    }
    return out;
}

// > FILE / >> FILE
inline void save_file(const Lines& in, const std::string& path, bool append) {
    std::ofstream out(path, append ? std::ios::app : std::ios::trunc);
    if (!out) { fail("bash", path + ": " + std::strerror(errno)); return; }
    for (const auto& l : in) out << l << '\n';
}

// ── per-file boxes (inside For each; the file is $file in the script) ───────

inline std::string base_name(const std::string& file) {
    const auto slash = file.rfind('/');
    return slash == std::string::npos ? file : file.substr(slash + 1);
}

// mkdir -p -- FOLDER && cp -- "$file" FOLDER/
inline void copy_to_folder(const std::string& file, const std::string& folder) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) { fail("mkdir", folder + ": " + ec.message()); return; }
    fs::copy_file(file, fs::path(folder) / base_name(file), fs::copy_options::overwrite_existing, ec);
    if (ec) fail("cp", file + ": " + ec.message());
}

// mkdir -p -- FOLDER && mv -n -- "$file" FOLDER/   (-n: never over a file already there)
inline void move_to_folder(const std::string& file, const std::string& folder) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) { fail("mkdir", folder + ": " + ec.message()); return; }
    const fs::path to = fs::path(folder) / base_name(file);
    if (fs::exists(fs::symlink_status(to, ec))) return;
    fs::rename(file, to, ec);
    if (ec == std::errc::cross_device_link) {   // another disk: copy, then remove
        ec.clear();
        fs::copy(file, to, fs::copy_options::copy_symlinks, ec);
        if (!ec) fs::remove(file, ec);
    }
    if (ec) fail("mv", file + ": " + ec.message());
}

// wc -l -- "$file"
inline void count_lines_in(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) { fail("wc", file + ": " + std::strerror(errno)); return; }
    std::size_t n = 0;
    char buf[65536];
    while (in.read(buf, sizeof buf) || in.gcount() > 0) n += static_cast<std::size_t>(std::count(buf, buf + in.gcount(), '\n'));
    std::cout << n << ' ' << file << '\n';
}

// How many lines of the file match (grep -c).
inline long matches_in(const std::string& file, const std::string& pattern, bool ignore_case, bool* ok = nullptr) {
    std::ifstream in(file, std::ios::binary);
    if (!in) { fail("grep", file + ": " + std::strerror(errno)); if (ok) *ok = false; return 0; }
    const auto re = grep_re(pattern, ignore_case);
    long n = 0;
    for (std::string l; std::getline(in, l);)
        if (std::regex_search(l, re)) ++n;
    if (ok) *ok = true;
    return n;
}

// grep -c -H [-i] -- PATTERN "$file"
inline void count_matches_in(const std::string& file, const std::string& pattern, bool ignore_case) {
    bool ok = false;
    const long n = matches_in(file, pattern, ignore_case, &ok);
    if (ok) std::cout << file << ':' << n << '\n';
}

// [[ "$file" == *.ENDING ]]
inline bool ends_with(const std::string& file, const std::string& ending) { return file.ends_with("." + ending); }
// grep -q [-i] -- PATTERN "$file"
inline bool has_pattern(const std::string& file, const std::string& pattern, bool ignore_case) {
    return matches_in(file, pattern, ignore_case) > 0;
}
// (( $(stat -c %s -- "$file") > MB * 1024 * 1024 ))
inline bool bigger_than(const std::string& file, long megabytes) {
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec) { fail("stat", file + ": " + ec.message()); return false; }
    return size > static_cast<std::uintmax_t>(megabytes) * 1024 * 1024;
}
// [[ -e FOLDER/"${file##*/}" ]]
inline bool already_in(const std::string& file, const std::string& folder) {
    std::error_code ec;
    return fs::exists(fs::path(folder) / base_name(file), ec);
}

// ── options ─────────────────────────────────────────────────────────────────

inline bool whole_number(const std::string& s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
}

// --name VALUE or --name=VALUE at argv[i]; moves i past the value.
inline bool opt_value(int argc, char** argv, int& i, const std::string& name, std::string& value) {
    const std::string a = argv[i];
    if (a.starts_with(name + "=")) { value = a.substr(name.size() + 1); return true; }
    if (a != name) return false;
    if (i + 1 >= argc) { std::cerr << name << " needs a value (try --help)\n"; std::exit(2); }
    value = argv[++i];
    return true;
}

}  // namespace mt
