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
#include <csignal>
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
#include <memory>
#include <mutex>

#ifdef MT_HAVE_LIBAV
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}
#endif
#ifdef MT_HAVE_MAGICK
#include <Magick++.h>
#endif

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
// Run a program (argv[0] looked up on $PATH, no shell), `input` written to
// its stdin (when given; /dev/null otherwise) and its stdout captured (when
// `capture`) or left on the screen. Returns the exit status; `out` gets the
// lines it printed.
inline int run_argv(const std::vector<std::string>& args, const Lines* input, bool capture, Lines* out) {
    std::signal(SIGPIPE, SIG_IGN);   // a program that stops reading early (head) must not stop this one
    std::cout.flush();
    int in_pipe[2] = {-1, -1}, out_pipe[2] = {-1, -1};
    if (input && ::pipe(in_pipe) != 0) { fail(args[0], std::strerror(errno)); return 127; }
    if (capture && ::pipe(out_pipe) != 0) { fail(args[0], std::strerror(errno)); return 127; }
    std::vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const pid_t pid = ::fork();
    if (pid < 0) { fail(args[0], std::strerror(errno)); return 127; }
    if (pid == 0) {
        std::signal(SIGPIPE, SIG_DFL);   // the program itself gets the usual SIGPIPE
        if (input) { ::dup2(in_pipe[0], 0); ::close(in_pipe[0]); ::close(in_pipe[1]); }
        else {
            const int null = ::open("/dev/null", O_RDONLY);   // a box with no input reads nothing
            if (null >= 0) { ::dup2(null, 0); ::close(null); }
        }
        if (capture) { ::dup2(out_pipe[1], 1); ::close(out_pipe[0]); ::close(out_pipe[1]); }
        ::execvp(argv[0], argv.data());
        std::fprintf(stderr, "%s: %s\n", argv[0], std::strerror(errno));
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

// bash -c LINE, with $file set to `file`: a box run by the real program.
inline int run_shell(const std::string& line, const Lines* input, const std::string& file, bool capture, Lines* out) {
    return run_argv({"bash", "-c", "file=$1\n" + line, "mage-tool", file}, input, capture, out);
}

// Is `name` a program on $PATH?
inline bool have_program(const std::string& name) {
    const char* path = std::getenv("PATH");
    std::stringstream dirs(path ? path : "/usr/bin:/bin");
    for (std::string d; std::getline(dirs, d, ':');)
        if (!d.empty() && ::access((d + "/" + name).c_str(), X_OK) == 0) return true;
    return false;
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

// ── media boxes: libav and Magick++ when the build found them ───────────────
// Built with libav (CMake defines MT_HAVE_LIBAV), the media boxes read and
// write audio and video through FFmpeg's libraries; without it they run the
// ffmpeg and ffprobe programs, the same commands as the flow's script. The
// same for the picture boxes and Magick++ (MT_HAVE_MAGICK) / magick.

inline std::string stem_of(const std::string& file) {
    const std::string b = base_name(file);
    const auto dot = b.rfind('.');
    return dot == std::string::npos || dot == 0 ? b : b.substr(0, dot);
}

// mkdir -p, and ffmpeg's -n: never over a file that is already there.
inline bool ready_to_write(const std::string& folder, const std::string& out) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) { fail("mkdir", folder + ": " + ec.message()); return false; }
    if (fs::exists(out, ec)) {
        std::cerr << "File '" << out << "' already exists. Exiting.\n";
        status = 1;
        return false;
    }
    return true;
}

// "00:01:30", "1:30", "90" or "90.5" -> seconds
inline double seconds_of(const std::string& t) {
    double total = 0;
    std::stringstream ss(t);
    for (std::string part; std::getline(ss, part, ':');) total = total * 60 + std::atof(part.c_str());
    return total;
}

// The ending ffmpeg's stream copy wants for an audio codec (extract-audio's case).
inline std::string audio_ending(const std::string& codec) {
    if (codec == "aac") return "m4a";
    if (codec == "mp3" || codec == "opus" || codec == "flac") return codec;
    if (codec == "vorbis") return "ogg";
    return "mka";
}

#ifdef MT_HAVE_LIBAV

inline std::string av_words(int e) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(e, buf, sizeof buf);
    return buf;
}

// An opened input; closed when it goes.
struct MediaIn {
    AVFormatContext* fmt = nullptr;
    explicit MediaIn(const std::string& file) {
        av_log_set_level(AV_LOG_ERROR);
        int e = avformat_open_input(&fmt, file.c_str(), nullptr, nullptr);
        if (e < 0) { fail("ffmpeg", file + ": " + av_words(e)); fmt = nullptr; return; }
        if ((e = avformat_find_stream_info(fmt, nullptr)) < 0) {
            fail("ffmpeg", file + ": " + av_words(e));
            avformat_close_input(&fmt);
        }
    }
    ~MediaIn() { if (fmt) avformat_close_input(&fmt); }
    MediaIn(const MediaIn&) = delete;
    MediaIn& operator=(const MediaIn&) = delete;
    explicit operator bool() const { return fmt != nullptr; }
    int best(AVMediaType t) const { return av_find_best_stream(fmt, t, -1, -1, nullptr, 0); }
};

// An output file being written; freed (and closed) when it goes.
struct MediaOut {
    AVFormatContext* fmt = nullptr;
    bool header = false;
    std::string path;
    explicit MediaOut(const std::string& p) : path(p) {
        const int e = avformat_alloc_output_context2(&fmt, nullptr, nullptr, p.c_str());
        if (e < 0 || !fmt) { fail("ffmpeg", p + ": no kind of file has that ending"); fmt = nullptr; }
    }
    bool open() {
        if (!(fmt->oformat->flags & AVFMT_NOFILE)) {
            const int e = avio_open(&fmt->pb, path.c_str(), AVIO_FLAG_WRITE);
            if (e < 0) { fail("ffmpeg", path + ": " + av_words(e)); return false; }
        }
        const int e = avformat_write_header(fmt, nullptr);
        if (e < 0) { fail("ffmpeg", path + ": " + av_words(e)); return false; }
        header = true;
        return true;
    }
    ~MediaOut() {
        if (!fmt) return;
        if (header) av_write_trailer(fmt);
        if (!(fmt->oformat->flags & AVFMT_NOFILE) && fmt->pb) avio_closep(&fmt->pb);
        avformat_free_context(fmt);
    }
    MediaOut(const MediaOut&) = delete;
    MediaOut& operator=(const MediaOut&) = delete;
};

// Copy streams as they are (ffmpeg -c copy), from `start` seconds for
// `length` seconds (0: to the end), shifted so the copy starts at 0.
inline bool remux(const std::string& in_path, const std::string& out_path, std::vector<int> keep,
                  double start = 0, double length = 0) {
    MediaIn in(in_path);
    if (!in) return false;
    MediaOut out(out_path);
    if (!out.fmt) return false;
    std::vector<int> map(in.fmt->nb_streams, -1);
    for (const int i : keep) {
        if (i < 0) continue;
        AVStream* s = avformat_new_stream(out.fmt, nullptr);
        avcodec_parameters_copy(s->codecpar, in.fmt->streams[i]->codecpar);
        s->codecpar->codec_tag = 0;
        map[static_cast<std::size_t>(i)] = s->index;
    }
    if (!out.open()) return false;
    if (start > 0) {
        const auto ts = static_cast<int64_t>(start * AV_TIME_BASE);
        avformat_seek_file(in.fmt, -1, INT64_MIN, ts, ts, 0);   // back to the key frame before it, like ffmpeg -ss
    }
    AVPacket* pkt = av_packet_alloc();
    std::set<int> done;
    while (av_read_frame(in.fmt, pkt) >= 0) {
        const int si = pkt->stream_index;
        const int os_index = map[static_cast<std::size_t>(si)];
        if (os_index < 0 || done.count(si)) { av_packet_unref(pkt); continue; }
        AVStream* is = in.fmt->streams[si];
        AVStream* os = out.fmt->streams[os_index];
        if (length > 0 && pkt->pts != AV_NOPTS_VALUE && pkt->pts * av_q2d(is->time_base) >= start + length) {
            done.insert(si);
            av_packet_unref(pkt);
            if (done.size() == static_cast<std::size_t>(out.fmt->nb_streams)) break;
            continue;
        }
        if (start > 0) {
            const int64_t off = av_rescale_q(static_cast<int64_t>(start * AV_TIME_BASE), AV_TIME_BASE_Q, is->time_base);
            if (pkt->pts != AV_NOPTS_VALUE) pkt->pts -= off;
            if (pkt->dts != AV_NOPTS_VALUE) pkt->dts -= off;
        }
        av_packet_rescale_ts(pkt, is->time_base, os->time_base);
        pkt->stream_index = os_index;
        pkt->pos = -1;
        const int e = av_interleaved_write_frame(out.fmt, pkt);
        if (e < 0) { fail("ffmpeg", out_path + ": " + av_words(e)); break; }
    }
    av_packet_free(&pkt);
    return true;
}

// One stream being decoded, filtered and encoded (or copied).
struct Lane {
    int in_index = -1;
    bool copy = false;
    AVCodecContext* dec = nullptr;
    AVCodecContext* enc = nullptr;
    AVFilterGraph* graph = nullptr;
    AVFilterContext* src = nullptr;
    AVFilterContext* sink = nullptr;
    int out_index = -1;
    ~Lane() {
        avcodec_free_context(&dec);
        avcodec_free_context(&enc);
        avfilter_graph_free(&graph);
    }
};

// What an encoder can take: its list, or empty when it takes anything.
template <class T>
inline std::vector<T> supported(const AVCodecContext* ctx, const AVCodec* codec, int which, T end) {
    std::vector<T> out;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* list = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(ctx, codec, static_cast<AVCodecConfig>(which), 0, &list, &n) >= 0 && list)
        for (int i = 0; i < n; ++i) out.push_back(static_cast<const T*>(list)[i]);
    (void)end;
#else
    (void)ctx;
    const T* list = nullptr;
    if (which == 0) list = reinterpret_cast<const T*>(codec->pix_fmts);
    else if (which == 2) list = reinterpret_cast<const T*>(codec->supported_samplerates);
    else if (which == 3) list = reinterpret_cast<const T*>(codec->sample_fmts);
    if (list) for (; !(list[0] == end); ++list) out.push_back(*list);
#endif
    return out;
}

inline bool build_graph(Lane& l, const std::string& src_name, const std::string& src_args, const std::string& sink_name,
                        const std::string& spec) {
    l.graph = avfilter_graph_alloc();
    if (avfilter_graph_create_filter(&l.src, avfilter_get_by_name(src_name.c_str()), "in", src_args.c_str(), nullptr, l.graph) < 0 ||
        avfilter_graph_create_filter(&l.sink, avfilter_get_by_name(sink_name.c_str()), "out", nullptr, nullptr, l.graph) < 0)
        return false;
    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();
    outputs->name = av_strdup("in");
    outputs->filter_ctx = l.src;
    inputs->name = av_strdup("out");
    inputs->filter_ctx = l.sink;
    int e = avfilter_graph_parse_ptr(l.graph, spec.c_str(), &inputs, &outputs, nullptr);
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    if (e >= 0) e = avfilter_graph_config(l.graph, nullptr);
    if (e < 0) fail("ffmpeg", "filter " + spec + ": " + av_words(e));
    return e >= 0;
}

inline bool open_decoder(Lane& l, AVFormatContext* in) {
    AVStream* s = in->streams[l.in_index];
    const AVCodec* c = avcodec_find_decoder(s->codecpar->codec_id);
    if (!c) { fail("ffmpeg", std::string("no decoder for ") + avcodec_get_name(s->codecpar->codec_id)); return false; }
    l.dec = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(l.dec, s->codecpar);
    l.dec->pkt_timebase = s->time_base;
    if (l.dec->codec_type == AVMEDIA_TYPE_VIDEO) l.dec->framerate = av_guess_frame_rate(in, s, nullptr);
    return avcodec_open2(l.dec, c, nullptr) >= 0;
}

// Re-encode `in_path` into `out_path` (the kind of file by its ending, the
// encoders its defaults, like ffmpeg -i in out). `vf`: the video filter
// ("" = no video, like -vn). `audio`: 0 none, 1 re-encode, 2 copy (-c:a copy).
inline void transcode(const std::string& in_path, const std::string& out_path, const std::string& vf, int audio) {
    MediaIn in(in_path);
    if (!in) return;
    MediaOut out(out_path);
    if (!out.fmt) return;
    std::vector<std::unique_ptr<Lane>> lanes;
    const auto add = [&](AVMediaType type) -> Lane* {
        const int i = in.best(type);
        if (i < 0) return nullptr;
        lanes.push_back(std::make_unique<Lane>());
        lanes.back()->in_index = i;
        return lanes.back().get();
    };
    if (Lane* v = vf.empty() ? nullptr : add(AVMEDIA_TYPE_VIDEO)) {
        if (!open_decoder(*v, in.fmt)) return;
        const AVCodecID id = av_guess_codec(out.fmt->oformat, nullptr, out_path.c_str(), nullptr, AVMEDIA_TYPE_VIDEO);
        const AVCodec* c = avcodec_find_encoder(id);
        if (!c) { fail("ffmpeg", std::string("no video encoder for ") + avcodec_get_name(id) + " here"); return; }
        v->enc = avcodec_alloc_context3(c);
        const auto fmts = supported<AVPixelFormat>(v->enc, c, 0, AV_PIX_FMT_NONE);
        AVPixelFormat pf = v->dec->pix_fmt;
        if (!fmts.empty() && std::find(fmts.begin(), fmts.end(), pf) == fmts.end()) pf = fmts.front();
        AVStream* s = in.fmt->streams[v->in_index];
        const AVRational fr = v->dec->framerate.num ? v->dec->framerate : AVRational{25, 1};
        const std::string args = "video_size=" + std::to_string(v->dec->width) + "x" + std::to_string(v->dec->height) +
                                 ":pix_fmt=" + std::to_string(v->dec->pix_fmt) + ":time_base=" + std::to_string(s->time_base.num) +
                                 "/" + std::to_string(s->time_base.den) + ":pixel_aspect=" +
                                 std::to_string(v->dec->sample_aspect_ratio.num) + "/" +
                                 std::to_string(std::max(1, v->dec->sample_aspect_ratio.den)) + ":frame_rate=" +
                                 std::to_string(fr.num) + "/" + std::to_string(fr.den);
        if (!build_graph(*v, "buffer", args, "buffersink", vf + ",format=" + av_get_pix_fmt_name(pf))) return;
        v->enc->width = av_buffersink_get_w(v->sink);
        v->enc->height = av_buffersink_get_h(v->sink);
        v->enc->sample_aspect_ratio = av_buffersink_get_sample_aspect_ratio(v->sink);
        v->enc->pix_fmt = static_cast<AVPixelFormat>(av_buffersink_get_format(v->sink));
        v->enc->framerate = fr;
        v->enc->time_base = av_inv_q(fr);
        if (out.fmt->oformat->flags & AVFMT_GLOBALHEADER) v->enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        const int e = avcodec_open2(v->enc, c, nullptr);
        if (e < 0) { fail("ffmpeg", std::string("the ") + c->name + " encoder: " + av_words(e)); return; }
    }
    if (Lane* a = audio == 0 ? nullptr : add(AVMEDIA_TYPE_AUDIO)) {
        if (audio == 2) {
            a->copy = true;
        } else {
            if (!open_decoder(*a, in.fmt)) return;
            const AVCodecID id = av_guess_codec(out.fmt->oformat, nullptr, out_path.c_str(), nullptr, AVMEDIA_TYPE_AUDIO);
            const AVCodec* c = avcodec_find_encoder(id);
            if (!c) { fail("ffmpeg", std::string("no audio encoder for ") + avcodec_get_name(id) + " here"); return; }
            a->enc = avcodec_alloc_context3(c);
            const auto sfs = supported<AVSampleFormat>(a->enc, c, 3, AV_SAMPLE_FMT_NONE);
            AVSampleFormat sf = a->dec->sample_fmt;
            if (!sfs.empty() && std::find(sfs.begin(), sfs.end(), sf) == sfs.end()) sf = sfs.front();
            const auto rates = supported<int>(a->enc, c, 2, 0);
            int rate = a->dec->sample_rate;
            if (!rates.empty() && std::find(rates.begin(), rates.end(), rate) == rates.end()) {
                rate = rates.front();
                for (const int r : rates) if (r == 44100 || r == 48000) { rate = r; break; }
            }
            AVChannelLayout layout{};
            if (a->dec->ch_layout.nb_channels > 2) av_channel_layout_default(&layout, 2);   // most encoders take stereo
            else av_channel_layout_copy(&layout, &a->dec->ch_layout);
            if (layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&layout, layout.nb_channels);
            char dec_layout[128] = {}, out_layout[128] = {};
            AVChannelLayout dl{};
            av_channel_layout_copy(&dl, &a->dec->ch_layout);
            if (dl.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&dl, dl.nb_channels);
            av_channel_layout_describe(&dl, dec_layout, sizeof dec_layout);
            av_channel_layout_describe(&layout, out_layout, sizeof out_layout);
            av_channel_layout_uninit(&dl);
            AVStream* s = in.fmt->streams[a->in_index];
            const std::string args = "time_base=" + std::to_string(s->time_base.num) + "/" + std::to_string(s->time_base.den) +
                                     ":sample_rate=" + std::to_string(a->dec->sample_rate) + ":sample_fmt=" +
                                     av_get_sample_fmt_name(a->dec->sample_fmt) + ":channel_layout=" + dec_layout;
            if (!build_graph(*a, "abuffer", args, "abuffersink",
                             std::string("aformat=sample_fmts=") + av_get_sample_fmt_name(sf) + ":sample_rates=" +
                                 std::to_string(rate) + ":channel_layouts=" + out_layout))
                return;
            a->enc->sample_fmt = sf;
            a->enc->sample_rate = rate;
            av_channel_layout_copy(&a->enc->ch_layout, &layout);
            av_channel_layout_uninit(&layout);
            a->enc->time_base = AVRational{1, rate};
            if (out.fmt->oformat->flags & AVFMT_GLOBALHEADER) a->enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            const int e = avcodec_open2(a->enc, c, nullptr);
            if (e < 0) { fail("ffmpeg", std::string("the ") + c->name + " encoder: " + av_words(e)); return; }
            if (a->enc->frame_size > 0 && !(c->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE))
                av_buffersink_set_frame_size(a->sink, static_cast<unsigned>(a->enc->frame_size));
        }
    }
    if (lanes.empty()) { fail("ffmpeg", in_path + ": nothing in it to write"); return; }
    for (auto& l : lanes) {
        AVStream* os = avformat_new_stream(out.fmt, nullptr);
        if (l->copy) {
            avcodec_parameters_copy(os->codecpar, in.fmt->streams[l->in_index]->codecpar);
            os->codecpar->codec_tag = 0;
        } else {
            avcodec_parameters_from_context(os->codecpar, l->enc);
            os->time_base = l->enc->time_base;
        }
        l->out_index = os->index;
    }
    if (!out.open()) return;

    AVPacket* pkt = av_packet_alloc();
    AVPacket* opkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    AVFrame* filtered = av_frame_alloc();
    bool ok = true;
    const auto drain_encoder = [&](Lane& l) {
        while (avcodec_receive_packet(l.enc, opkt) == 0) {
            AVStream* os = out.fmt->streams[l.out_index];
            opkt->stream_index = l.out_index;
            av_packet_rescale_ts(opkt, l.enc->time_base, os->time_base);
            if (av_interleaved_write_frame(out.fmt, opkt) < 0) ok = false;
        }
    };
    const auto drain_filter = [&](Lane& l) {
        while (av_buffersink_get_frame(l.sink, filtered) >= 0) {
            if (filtered->pts != AV_NOPTS_VALUE)
                filtered->pts = av_rescale_q(filtered->pts, av_buffersink_get_time_base(l.sink), l.enc->time_base);
            if (l.dec->codec_type == AVMEDIA_TYPE_VIDEO) filtered->pict_type = AV_PICTURE_TYPE_NONE;
            avcodec_send_frame(l.enc, filtered);
            av_frame_unref(filtered);
            drain_encoder(l);
        }
    };
    const auto drain_decoder = [&](Lane& l) {
        while (avcodec_receive_frame(l.dec, frame) == 0) {
            frame->pts = frame->best_effort_timestamp;
            if (av_buffersrc_add_frame_flags(l.src, frame, 0) < 0) ok = false;
            av_frame_unref(frame);
            drain_filter(l);
        }
    };
    while (ok && av_read_frame(in.fmt, pkt) >= 0) {
        Lane* l = nullptr;
        for (auto& x : lanes) if (x->in_index == pkt->stream_index) l = x.get();
        if (!l) { av_packet_unref(pkt); continue; }
        if (l->copy) {
            AVStream* is = in.fmt->streams[l->in_index];
            AVStream* os = out.fmt->streams[l->out_index];
            av_packet_rescale_ts(pkt, is->time_base, os->time_base);
            pkt->stream_index = l->out_index;
            pkt->pos = -1;
            if (av_interleaved_write_frame(out.fmt, pkt) < 0) ok = false;
            continue;
        }
        avcodec_send_packet(l->dec, pkt);
        av_packet_unref(pkt);
        drain_decoder(*l);
    }
    for (auto& l : lanes) {   // the ends: what the decoder, the filter and the encoder still hold
        if (l->copy) continue;
        avcodec_send_packet(l->dec, nullptr);
        drain_decoder(*l);
        if (av_buffersrc_add_frame_flags(l->src, nullptr, 0) < 0) ok = false;
        drain_filter(*l);
        avcodec_send_frame(l->enc, nullptr);
        drain_encoder(*l);
    }
    if (!ok) fail("ffmpeg", out_path + ": could not write all of it");
    av_frame_free(&frame);
    av_frame_free(&filtered);
    av_packet_free(&pkt);
    av_packet_free(&opkt);
}

#endif  // MT_HAVE_LIBAV

// printf '%s\n' "$file"; ffprobe -v error -show_entries stream=codec_type,codec_name:format=duration -of compact=p=0 "$file"
inline void media_info(const std::string& file) {
    std::cout << file << '\n';
#ifdef MT_HAVE_LIBAV
    MediaIn in(file);
    if (!in) return;
    for (unsigned i = 0; i < in.fmt->nb_streams; ++i) {
        const AVCodecParameters* p = in.fmt->streams[i]->codecpar;
        const char* type = av_get_media_type_string(p->codec_type);
        std::cout << "codec_name=" << avcodec_get_name(p->codec_id) << "|codec_type=" << (type ? type : "unknown") << '\n';
    }
    if (in.fmt->duration == AV_NOPTS_VALUE) std::cout << "duration=N/A\n";
    else {
        char buf[64];
        std::snprintf(buf, sizeof buf, "duration=%f\n", static_cast<double>(in.fmt->duration) / AV_TIME_BASE);
        std::cout << buf;
    }
    std::cout.flush();
#else
    run_argv({"ffprobe", "-v", "error", "-show_entries", "stream=codec_type,codec_name:format=duration", "-of", "compact=p=0", file},
             nullptr, false, nullptr);
#endif
}

// [[ -n $(ffprobe -v error -select_streams a -show_entries stream=index -of csv=p=0 "$file") ]]
inline bool has_audio(const std::string& file) {
#ifdef MT_HAVE_LIBAV
    MediaIn in(file);
    return in && in.best(AVMEDIA_TYPE_AUDIO) >= 0;
#else
    Lines out;
    run_argv({"ffprobe", "-v", "error", "-select_streams", "a", "-show_entries", "stream=index", "-of", "csv=p=0", file}, nullptr, true, &out);
    return !out.empty();
#endif
}

// The audio, copied as it is into a file named for its codec (ffmpeg -vn -c:a copy).
inline void extract_audio(const std::string& file, const std::string& folder) {
#ifdef MT_HAVE_LIBAV
    std::string codec;
    int index = -1;
    {
        MediaIn in(file);
        if (!in) return;
        index = in.best(AVMEDIA_TYPE_AUDIO);
        if (index < 0) { fail("ffmpeg", file + ": no audio in it"); return; }
        codec = avcodec_get_name(in.fmt->streams[index]->codecpar->codec_id);
    }
    const std::string out = (fs::path(folder) / (stem_of(file) + "." + audio_ending(codec))).string();
    if (ready_to_write(folder, out)) remux(file, out, {index});
#else
    Lines c;
    run_argv({"ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries", "stream=codec_name", "-of", "csv=p=0", file},
             nullptr, true, &c);
    const std::string out = (fs::path(folder) / (stem_of(file) + "." + audio_ending(c.empty() ? "" : c[0]))).string();
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (int s = run_argv({"ffmpeg", "-nostdin", "-loglevel", "error", "-n", "-i", file, "-vn", "-c:a", "copy", out}, nullptr, false, nullptr)) status = s;
#endif
}

// ffmpeg -n -i "$file" -vn FOLDER/NAME.TO
inline void convert_audio(const std::string& file, const std::string& to, const std::string& folder) {
    const std::string out = (fs::path(folder) / (stem_of(file) + "." + to)).string();
#ifdef MT_HAVE_LIBAV
    if (ready_to_write(folder, out)) transcode(file, out, "", 1);
#else
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (int s = run_argv({"ffmpeg", "-nostdin", "-loglevel", "error", "-n", "-i", file, "-vn", out}, nullptr, false, nullptr)) status = s;
#endif
}

// ffmpeg -n -i "$file" FOLDER/NAME.TO
inline void convert_video(const std::string& file, const std::string& to, const std::string& folder) {
    const std::string out = (fs::path(folder) / (stem_of(file) + "." + to)).string();
#ifdef MT_HAVE_LIBAV
    if (ready_to_write(folder, out)) transcode(file, out, "null", 1);
#else
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (int s = run_argv({"ffmpeg", "-nostdin", "-loglevel", "error", "-n", "-i", file, out}, nullptr, false, nullptr)) status = s;
#endif
}

// ffmpeg -n -i "$file" -vf scale=-2:HEIGHT -c:a copy FOLDER/NAME
inline void resize_video(const std::string& file, long height, const std::string& folder) {
    const std::string out = (fs::path(folder) / base_name(file)).string();
#ifdef MT_HAVE_LIBAV
    if (ready_to_write(folder, out)) transcode(file, out, "scale=-2:" + std::to_string(height), 2);
#else
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (int s = run_argv({"ffmpeg", "-nostdin", "-loglevel", "error", "-n", "-i", file, "-vf", "scale=-2:" + std::to_string(height),
                          "-c:a", "copy", out}, nullptr, false, nullptr)) status = s;
#endif
}

// ffmpeg -n -ss START -t SECONDS -i "$file" -c copy FOLDER/NAME
inline void cut_clip(const std::string& file, const std::string& start, long seconds, const std::string& folder) {
    const std::string out = (fs::path(folder) / base_name(file)).string();
#ifdef MT_HAVE_LIBAV
    std::vector<int> keep;
    {
        MediaIn in(file);
        if (!in) return;
        keep = {in.best(AVMEDIA_TYPE_VIDEO), in.best(AVMEDIA_TYPE_AUDIO)};
    }
    if (ready_to_write(folder, out)) remux(file, out, keep, seconds_of(start), static_cast<double>(seconds));
#else
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (int s = run_argv({"ffmpeg", "-nostdin", "-loglevel", "error", "-n", "-ss", start, "-t", std::to_string(seconds), "-i", file,
                          "-c", "copy", out}, nullptr, false, nullptr)) status = s;
#endif
}

#ifdef MT_HAVE_MAGICK
inline void magick_start() {
    static std::once_flag once;
    std::call_once(once, [] { Magick::InitializeMagick(nullptr); });
}
#endif

// ImageMagick 7 is `magick`; 6 is `convert` (same arguments here).
inline std::string magick_program() { return have_program("magick") ? "magick" : "convert"; }

// magick "$file" -resize SIZE FOLDER/NAME
inline void resize_image(const std::string& file, const std::string& size, const std::string& folder) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    const std::string out = (fs::path(folder) / base_name(file)).string();
#ifdef MT_HAVE_MAGICK
    magick_start();
    try {
        Magick::Image img;
        img.read(file);
        img.resize(Magick::Geometry(size));
        img.write(out);
    } catch (const Magick::Exception& e) {
        fail("magick", e.what());
    }
#else
    if (int s = run_argv({magick_program(), file, "-resize", size, out}, nullptr, false, nullptr)) status = s;
#endif
}

// magick "$file" FOLDER/NAME.TO
inline void convert_image(const std::string& file, const std::string& to, const std::string& folder) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    const std::string out = (fs::path(folder) / (stem_of(file) + "." + to)).string();
#ifdef MT_HAVE_MAGICK
    magick_start();
    try {
        Magick::Image img;
        img.read(file);
        img.write(out);
    } catch (const Magick::Exception& e) {
        fail("magick", e.what());
    }
#else
    if (int s = run_argv({magick_program(), file, out}, nullptr, false, nullptr)) status = s;
#endif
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
