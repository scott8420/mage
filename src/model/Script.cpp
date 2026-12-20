#include "model/Script.hpp"
#include "model/Inventory.hpp"

#include <cctype>
#include <map>
#include <regex>
#include <set>

// model/Script.cpp -- LexParser (Mage's own bash tokenizer) and the hover
// texts. The lexer emits possibly-overlapping tokens in order (a word first,
// then the quotes and $vars inside it); flatten() lets later ones win and
// cuts the result into non-overlapping runs.

namespace mage::model {

const char* owner_name(Owner o) {
    switch (o) {
        case Owner::Keyword:  return "Bash keywords";
        case Owner::Builtin:  return "Bash builtins";
        case Owner::Function: return "Your functions";
        case Owner::External: return "External apps";
        case Owner::Flag:     return "Flags";
        case Owner::Argument: return "Arguments";
        case Owner::Plumbing: return "Plumbing";
        case Owner::Variable: return "Variables";
        case Owner::Quote:    return "Quoted text";
        case Owner::MiniLang: return "Mini-languages";
        case Owner::Comment:  return "Comments";
    }
    return "?";
}

const char* owner_line(Owner o) {
    switch (o) {
        case Owner::Keyword:  return "Bash keyword: part of bash's own grammar.";
        case Owner::Builtin:  return "Bash builtin: part of bash itself, no separate program runs.";
        case Owner::Function: return "A function defined in this script: bash runs it itself.";
        case Owner::External: return "External program: bash finds it on $PATH and starts it.";
        case Owner::Flag:     return "A flag: an option read by the program it belongs to.";
        case Owner::Argument: return "An argument: bash hands it to the program as it is.";
        case Owner::Plumbing: return "Plumbing: bash wiring programs, files and streams together.";
        case Owner::Variable: return "A variable: bash replaces it with its value before running.";
        case Owner::Quote:    return "Quoted text: one word, however many spaces are inside.";
        case Owner::MiniLang: return "A mini-language: read by the program, not by bash.";
        case Owner::Comment:  return "A comment: bash ignores it.";
    }
    return "";
}

namespace {

const std::set<std::string>& keywords() {
    static const std::set<std::string> k = {
        "if", "then", "else", "elif", "fi", "for", "do", "done", "while", "until",
        "case", "esac", "function", "select", "time", "{", "}", "!", "[[", "]]", "coproc",
    };
    return k;
}

const std::set<std::string>& builtins() {
    static const std::set<std::string> b = {
        "echo", "printf", "read", "cd", "pwd", "pushd", "popd", "dirs", "export", "unset",
        "local", "declare", "typeset", "readonly", "set", "shift", "source", ".", "exit",
        "return", "break", "continue", "eval", "exec", "test", "[", "true", "false", "let",
        "type", "command", "builtin", "alias", "unalias", "trap", "wait", "kill", "jobs",
        "fg", "bg", "disown", "umask", "getopts", "hash", "help", "history", "mapfile",
        "readarray", "shopt", "times", "ulimit", "enable", "caller", "logout", ":",
    };
    return b;
}

bool is_grep(const std::string& c) { return c == "grep" || c == "egrep" || c == "fgrep" || c == "rg" || c == "zgrep"; }
bool is_sed(const std::string& c)  { return c == "sed"; }
bool is_awk(const std::string& c)  { return c == "awk" || c == "gawk" || c == "mawk" || c == "nawk"; }

bool op_char(char c) { return c == '|' || c == '&' || c == ';' || c == '<' || c == '>' || c == '(' || c == ')'; }
bool blank(char c)   { return c == ' ' || c == '\t' || c == '\r'; }
bool name_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

struct Tok {
    std::size_t b, e;
    Owner       o;
    std::string cmd, lang;
    bool        clear = false;   // wipe what is under it (a $( ) inside quotes)
};

// Past the ')' that closes the '(' just before `from` (quote-aware, nested).
std::size_t close_paren(const std::string& s, std::size_t from, std::size_t e) {
    int depth = 1;
    for (std::size_t i = from; i < e; ++i) {
        const char c = s[i];
        if (c == '\\') { ++i; continue; }
        if (c == '\'') { const auto k = s.find('\'', i + 1); if (k == std::string::npos || k >= e) return e; i = k; continue; }
        if (c == '"') {
            for (++i; i < e && s[i] != '"'; ++i) if (s[i] == '\\') ++i;
            continue;
        }
        if (c == '(') ++depth;
        else if (c == ')' && --depth == 0) return i + 1;
    }
    return e;
}

std::size_t close_brace(const std::string& s, std::size_t from, std::size_t e) {
    int depth = 1;
    for (std::size_t i = from; i < e; ++i) {
        if (s[i] == '\\') { ++i; continue; }
        if (s[i] == '{') ++depth;
        else if (s[i] == '}' && --depth == 0) return i + 1;
    }
    return e;
}

// Past the '"' that closes a double-quoted string starting at `from`.
std::size_t close_dquote(const std::string& s, std::size_t from, std::size_t e) {
    for (std::size_t i = from; i < e; ++i) {
        if (s[i] == '\\') { ++i; continue; }
        if (s[i] == '"') return i + 1;
        if (s[i] == '$' && i + 1 < e && s[i + 1] == '(') { i = close_paren(s, i + 2, e) - 1; continue; }
    }
    return e;
}

struct Lexer {
    const std::string&           s;
    std::vector<Tok>&            out;
    const std::set<std::string>& funcs;

    enum class Special { None, ForVar, ForIn, ForList, CaseWord, CaseIn, CasePattern, FuncName };

    bool        cmd_pos = true;
    std::string cmd;
    int         nargs = 0;
    std::string want;            // the value the last flag expects: regex / sed / awk / value
    bool        pattern_given = false;
    bool        in_test = false;  // inside [[ ]]
    bool        after_match = false;   // just saw =~
    bool        redirect_target = false;
    bool        heredoc_next = false, heredoc_strip = false;
    Special     special = Special::None;
    std::vector<std::pair<std::string, bool>> heredocs;   // delimiter, strip tabs

    struct Sub { std::size_t b, e; Owner o; };
    struct Range { std::size_t b, e; };

    void emit(std::size_t b, std::size_t e, Owner o, std::string c = {}, std::string l = {}) {
        if (e > b) out.push_back(Tok{b, e, o, std::move(c), std::move(l)});
    }

    void new_command() {
        cmd_pos = true;
        cmd.clear();
        nargs = 0;
        want.clear();
        pattern_given = false;
        redirect_target = false;
        after_match = false;
        if (special != Special::CasePattern) special = Special::None;
    }

    // A $... at i: Variable / $( ) / $(( )). Returns the end.
    std::size_t dollar(std::size_t i, std::size_t e, std::vector<Sub>& subs, std::vector<Range>& rec) {
        if (i + 2 < e && s[i + 1] == '(' && s[i + 2] == '(') {
            const auto k = close_paren(s, i + 2, e);
            const auto k2 = (k < e && s[k] == ')') ? k + 1 : k;
            subs.push_back({i, k2, Owner::Variable});   // $(( arithmetic ))
            return k2;
        }
        if (i + 1 < e && s[i + 1] == '(') {
            const auto k = close_paren(s, i + 2, e);
            subs.push_back({i, i + 2, Owner::Plumbing});
            if (k > i + 2 && s[k - 1] == ')') subs.push_back({k - 1, k, Owner::Plumbing});
            rec.push_back({i + 2, (k > i + 2 && s[k - 1] == ')') ? k - 1 : k});
            return k;
        }
        if (i + 1 < e && s[i + 1] == '{') {
            const auto k = close_brace(s, i + 2, e);
            subs.push_back({i, k, Owner::Variable});
            return k;
        }
        if (i + 1 < e && (std::isalpha(static_cast<unsigned char>(s[i + 1])) || s[i + 1] == '_')) {
            std::size_t k = i + 1;
            while (k < e && name_char(s[k])) ++k;
            subs.push_back({i, k, Owner::Variable});
            return k;
        }
        if (i + 1 < e && (std::isdigit(static_cast<unsigned char>(s[i + 1])) ||
                          std::string_view("@#?$!*-").find(s[i + 1]) != std::string_view::npos)) {
            subs.push_back({i, i + 2, Owner::Variable});
            return i + 2;
        }
        return i + 1;   // a lone $
    }

    // Variables and $( ) inside a double-quoted string (b, e exclusive of quotes).
    void scan_dquote(std::size_t b, std::size_t e, std::vector<Sub>& subs, std::vector<Range>& rec) {
        for (std::size_t i = b; i < e;) {
            if (s[i] == '\\') { i += 2; continue; }
            if (s[i] == '$') { i = dollar(i, e, subs, rec); continue; }
            if (s[i] == '`') {
                auto k = s.find('`', i + 1);
                if (k == std::string::npos || k >= e) k = e - 1;
                subs.push_back({i, i + 1, Owner::Plumbing});
                subs.push_back({k, k + 1, Owner::Plumbing});
                rec.push_back({i + 1, k});
                i = k + 1;
                continue;
            }
            ++i;
        }
    }

    std::size_t read_heredocs(std::size_t i, std::size_t e) {
        for (const auto& [delim, strip] : heredocs) {
            const std::size_t body = i;
            bool found = false;
            while (i < e) {
                auto nl = s.find('\n', i);
                if (nl == std::string::npos || nl > e) nl = e;
                std::string line = s.substr(i, nl - i);
                std::size_t lead = 0;
                if (strip) while (lead < line.size() && line[lead] == '\t') ++lead;
                if (line.substr(lead) == delim) {
                    emit(body, i, Owner::Quote);
                    emit(i, nl, Owner::Plumbing);
                    i = nl < e ? nl + 1 : e;
                    found = true;
                    break;
                }
                i = nl < e ? nl + 1 : e;
            }
            if (!found) emit(body, e, Owner::Quote);
        }
        heredocs.clear();
        return i;
    }

    std::size_t lex_op(std::size_t start, std::size_t at, std::size_t e) {
        static const char* ops[] = {"&&", "||", ";;", "|&", "&>>", "&>", ">>", "<<<", "<<-", "<<",
                                    ">&", "<&", "<>", ">|", "|", "&", ";", "<", ">", "(", ")"};
        std::string op;
        for (const char* o : ops) {
            const std::string_view v(o);
            if (s.compare(at, v.size(), v) == 0 && at + v.size() <= e) { op = o; break; }
        }
        if (op.empty()) op = std::string(1, s[at]);
        std::size_t k = at + op.size();
        bool target = false;
        if (op == ">&" || op == "<&") {
            const std::size_t d = k;
            while (k < e && (std::isdigit(static_cast<unsigned char>(s[k])) || s[k] == '-')) ++k;
            target = (k == d);   // >&file (rare): a file follows
        } else if (op == ">" || op == ">>" || op == "<" || op == "&>" || op == "&>>" || op == ">|" ||
                   op == "<>" || op == "<<<") {
            target = true;
        }
        emit(start, k, Owner::Plumbing);

        if (op == "<<" || op == "<<-") { heredoc_next = true; heredoc_strip = (op == "<<-"); return k; }
        if (target) { redirect_target = true; return k; }
        if (special == Special::CasePattern) {
            if (op == ")") { special = Special::None; new_command(); }
            return k;   // '|' between patterns, '(' before one
        }
        if (op == ";;") { special = Special::CasePattern; new_command(); return k; }
        if (op == ")") { cmd_pos = false; return k; }
        new_command();   // | |& && || ; & (
        return k;
    }

    std::size_t lex_word(std::size_t i, std::size_t e) {
        std::vector<Sub> subs;
        std::vector<Range> rec;
        std::string plain;
        bool quoted = false;
        std::size_t j = i;
        while (j < e) {
            const char c = s[j];
            if (blank(c) || c == '\n') break;
            if (op_char(c)) {
                // "=~" is not an operator; neither is a lone '<' or '>' inside [[ ]]
                break;
            }
            if (c == '\\') { if (j + 1 < e) plain += s[j + 1]; j += 2; continue; }
            if (c == '\'') {
                auto k = s.find('\'', j + 1);
                k = (k == std::string::npos || k >= e) ? e : k + 1;
                subs.push_back({j, k, Owner::Quote});
                if (k >= j + 2) plain += s.substr(j + 1, k - j - 2);
                quoted = true;
                j = k;
                continue;
            }
            if (c == '"') {
                const auto k = close_dquote(s, j + 1, e);
                subs.push_back({j, k, Owner::Quote});
                scan_dquote(j + 1, k > j + 1 ? k - 1 : k, subs, rec);
                if (k >= j + 2) plain += s.substr(j + 1, k - j - 2);
                quoted = true;
                j = k;
                continue;
            }
            if (c == '$') {
                const auto k = dollar(j, e, subs, rec);
                if (k == j + 1) plain += '$';
                else quoted = true;   // not a plain word any more
                j = k;
                continue;
            }
            if (c == '`') {
                auto k = s.find('`', j + 1);
                if (k == std::string::npos || k >= e) k = e - 1;
                subs.push_back({j, j + 1, Owner::Plumbing});
                subs.push_back({k, k + 1, Owner::Plumbing});
                rec.push_back({j + 1, k});
                quoted = true;
                j = k + 1;
                continue;
            }
            plain += c;
            ++j;
        }
        if (j == i) return i + 1;   // nothing (defensive)

        // name() -- a function definition.
        if (cmd_pos && !quoted && j + 1 < e && s[j] == '(' && s[j + 1] == ')') {
            emit(i, j, Owner::Function);
            emit(j, j + 2, Owner::Plumbing);
            new_command();
            return j + 2;
        }

        Owner base = Owner::Argument;
        std::string bcmd = cmd, blang;
        bool quotes_show = true;   // Quote subs paint over the base
        bool keep_cmd_pos = false;

        if (heredoc_next) {
            std::string d = plain;
            heredocs.emplace_back(d, heredoc_strip);
            heredoc_next = false;
            emit(i, j, Owner::Plumbing);
            return j;
        }
        if (redirect_target) {
            redirect_target = false;
            bcmd.clear();
        } else if (special == Special::FuncName) {
            base = Owner::Function;
            special = Special::None;
            keep_cmd_pos = true;
        } else if (special == Special::ForVar) {
            base = Owner::Variable;
            special = Special::ForIn;
        } else if (special == Special::ForIn && !quoted && plain == "in") {
            base = Owner::Keyword;
            special = Special::ForList;
        } else if (special == Special::ForList) {
            bcmd = "for";
        } else if (special == Special::CaseWord) {
            bcmd = "case";
            special = Special::CaseIn;
        } else if (special == Special::CaseIn && !quoted && plain == "in") {
            base = Owner::Keyword;
            special = Special::CasePattern;
        } else if (special == Special::CasePattern) {
            if (!quoted && plain == "esac") {
                base = Owner::Keyword;
                special = Special::None;
                cmd_pos = false;
            } else {
                bcmd = "case";
            }
        } else if (cmd_pos) {
            static const std::regex assign(R"(^[A-Za-z_][A-Za-z0-9_]*(\[[^\]]*\])?\+?=)");
            std::smatch m;
            const std::string word = s.substr(i, j - i);
            if (!quoted && keywords().contains(plain)) {
                base = Owner::Keyword;
                keep_cmd_pos = true;
                if (plain == "for" || plain == "select") special = Special::ForVar;
                else if (plain == "case") special = Special::CaseWord;
                else if (plain == "function") special = Special::FuncName;
                else if (plain == "[[") { in_test = true; keep_cmd_pos = false; cmd = "[["; nargs = 0; }
                else if (plain == "fi" || plain == "done" || plain == "esac" || plain == "}") keep_cmd_pos = false;
                bcmd.clear();
            } else if (std::regex_search(word, m, assign)) {
                const auto eq = static_cast<std::size_t>(m.length(0));
                emit(i, i + eq, Owner::Variable);
                emit(i + eq, j, Owner::Argument);
                for (const auto& sb : subs) if (sb.b >= i + eq) emit(sb.b, sb.e, sb.o);
                for (const auto& r : rec) sublex(r.b, r.e);
                return j;   // still at command position
            } else {
                base = funcs.contains(plain) ? Owner::Function
                     : builtins().contains(plain) ? Owner::Builtin : Owner::External;
                cmd = plain;
                bcmd = plain;
                nargs = 0;
                quotes_show = false;
            }
        } else if (in_test && !quoted && plain == "]]") {
            base = Owner::Keyword;
            in_test = false;
            bcmd.clear();
        } else if (in_test && !quoted && plain == "!") {
            base = Owner::Keyword;
            bcmd.clear();
        } else if (in_test && !quoted && plain == "=~") {
            base = Owner::Keyword;
            after_match = true;
            bcmd.clear();
        } else if (after_match) {
            base = Owner::MiniLang;
            blang = "regex";
            after_match = false;
            quotes_show = false;
        } else if (!want.empty()) {
            if (want == "regex" || want == "sed" || want == "awk") {
                base = Owner::MiniLang;
                blang = want;
                quotes_show = false;
                pattern_given = true;
            }
            want.clear();
        } else if (!quoted && plain.size() > 1 && plain[0] == '-') {
            base = Owner::Flag;
            if (is_grep(cmd)) {
                if (plain == "-e") want = "regex";
                else if (plain == "-f") { want = "value"; pattern_given = true; }
                else if (plain == "-m" || plain == "-A" || plain == "-B" || plain == "-C") want = "value";
            } else if (is_sed(cmd)) {
                if (plain == "-e") want = "sed";
                else if (plain == "-f") { want = "value"; pattern_given = true; }
            } else if (is_awk(cmd)) {
                if (plain == "-F" || plain == "-v") want = "value";
                else if (plain == "-f") { want = "value"; pattern_given = true; }
            }
        } else {
            ++nargs;
            if (!pattern_given && nargs == 1 && (is_grep(cmd) || is_sed(cmd) || is_awk(cmd))) {
                base = Owner::MiniLang;
                blang = is_grep(cmd) ? "regex" : is_sed(cmd) ? "sed" : "awk";
                quotes_show = false;
                pattern_given = true;
            }
        }

        emit(i, j, base, bcmd, blang);
        for (const auto& sb : subs) {
            if (sb.o == Owner::Quote && !quotes_show) continue;
            emit(sb.b, sb.e, sb.o);
        }
        for (const auto& r : rec) sublex(r.b, r.e);
        cmd_pos = keep_cmd_pos;   // if / then / do / function NAME: a command comes next
        return j;
    }

    void sublex(std::size_t b, std::size_t e) {
        // The inside of $( ) is code again, even within "...": clear the
        // quote's colour first, then let the inner commands paint.
        if (e > b) out.push_back(Tok{b, e, Owner::Argument, {}, {}, true});
        Lexer inner{s, out, funcs};
        inner.lex(b, e);
    }

    void lex(std::size_t b, std::size_t e) {
        std::size_t i = b;
        while (i < e) {
            const char c = s[i];
            if (c == '\n') {
                ++i;
                if (!heredocs.empty()) i = read_heredocs(i, e);
                new_command();
                continue;
            }
            if (blank(c)) { ++i; continue; }
            if (c == '\\' && i + 1 < e && s[i + 1] == '\n') { i += 2; continue; }
            if (c == '#') {
                auto k = s.find('\n', i);
                if (k == std::string::npos || k > e) k = e;
                emit(i, k, Owner::Comment);
                i = k;
                continue;
            }
            std::size_t d = i;
            while (d < e && std::isdigit(static_cast<unsigned char>(s[d]))) ++d;
            if (d > i && d < e && (s[d] == '>' || s[d] == '<')) { i = lex_op(i, d, e); continue; }
            if (op_char(c)) { i = lex_op(i, i, e); continue; }
            i = lex_word(i, e);
        }
    }
};

std::set<std::string> defined_functions(const std::string& s) {
    std::set<std::string> f;
    static const std::regex def(R"((?:^|\n)[ \t]*(?:function[ \t]+)?([A-Za-z_][A-Za-z0-9_-]*)[ \t]*\(\s*\))");
    static const std::regex kw(R"((?:^|\n)[ \t]*function[ \t]+([A-Za-z_][A-Za-z0-9_-]*))");
    for (auto it = std::sregex_iterator(s.begin(), s.end(), def); it != std::sregex_iterator(); ++it)
        f.insert((*it)[1]);
    for (auto it = std::sregex_iterator(s.begin(), s.end(), kw); it != std::sregex_iterator(); ++it)
        f.insert((*it)[1]);
    return f;
}

}  // namespace

std::vector<Run> LexParser::parse(const std::string& script) const {
    std::vector<Tok> toks;
    const auto funcs = defined_functions(script);
    Lexer lx{script, toks, funcs};
    lx.lex(0, script.size());

    // Flatten: later tokens win, byte by byte; then cut into runs.
    std::vector<int> at(script.size(), -1);
    for (std::size_t t = 0; t < toks.size(); ++t)
        for (std::size_t k = toks[t].b; k < toks[t].e && k < at.size(); ++k)
            at[k] = toks[t].clear ? -1 : static_cast<int>(t);
    std::vector<Run> runs;
    for (std::size_t k = 0; k < at.size();) {
        if (at[k] < 0 || script[k] == '\n') { ++k; continue; }
        const int t = at[k];
        std::size_t m = k;
        while (m < at.size() && at[m] == t && script[m] != '\n') ++m;
        const auto& tk = toks[static_cast<std::size_t>(t)];
        runs.push_back(Run{k, m, tk.o, tk.cmd, tk.lang});
        k = m;
    }
    return runs;
}

const Run* run_at(const std::vector<Run>& runs, std::size_t at) {
    // Runs are sorted; a binary search would do, but scripts are small.
    for (const auto& r : runs) {
        if (at < r.begin) return nullptr;
        if (at < r.end) return &r;
    }
    return nullptr;
}

namespace {
const std::map<std::string, std::string>& word_help() {
    static const std::map<std::string, std::string> h = {
        // keywords
        {"if", "Run a command; if it succeeds (exit status 0), run the then part."},
        {"then", "What to run when the if (or elif) test succeeded."},
        {"else", "What to run when no test before it succeeded."},
        {"elif", "Another test, tried when the ones before it failed."},
        {"fi", "The end of an if."},
        {"for", "Run the body once for each word, with the variable set to it."},
        {"in", "The list of words that follows."},
        {"do", "The start of a loop's body."},
        {"done", "The end of a loop's body."},
        {"while", "Repeat the body as long as the test succeeds."},
        {"until", "Repeat the body until the test succeeds."},
        {"case", "Compare one word against patterns; run the first match."},
        {"esac", "The end of a case."},
        {"function", "Define a function: a named group of commands."},
        {"[[", "A test bash does itself: compare strings, check files, match patterns."},
        {"]]", "The end of a [[ test."},
        {"=~", "Match the left side against a regular expression."},
        {"!", "Turn success into failure and failure into success."},
        {"{", "Group commands together."},
        {"}", "The end of a group."},
        // builtins
        {"echo", "Print its arguments, then a newline."},
        {"printf", "Print with a format: printf '%s\\n' \"$x\"."},
        {"read", "Read a line from stdin into variables."},
        {"cd", "Change the current directory (it must be a builtin: a program could not change bash's)."},
        {"pwd", "Print the current directory."},
        {"export", "Make a variable visible to the programs this script starts."},
        {"local", "A variable that lives only inside this function."},
        {"declare", "Declare a variable with attributes (array, integer, read-only)."},
        {"set", "Change bash's options (set -e: stop on the first error)."},
        {"shift", "Drop $1 and move the other arguments down."},
        {"source", "Run another file's commands in this shell."},
        {".", "Run another file's commands in this shell."},
        {"exit", "End the script, with this exit status."},
        {"return", "End the function, with this exit status."},
        {"test", "Check a condition: files, strings, numbers."},
        {"[", "Check a condition: files, strings, numbers (the same as test)."},
        {"true", "Do nothing, successfully."},
        {"false", "Do nothing, and fail."},
        {"trap", "Run a command when the script gets a signal or exits."},
        {"wait", "Wait for background jobs to finish."},
        {"kill", "Send a signal to a process. (There is also /usr/bin/kill; bash uses its own.)"},
        {"eval", "Build a command as text, then run it. Rarely the right tool."},
        {"exec", "Replace this shell with the program, or redirect the shell's own streams."},
        {"unset", "Remove a variable or function."},
        {"getopts", "Parse the script's own flags, one at a time."},
        {"mapfile", "Read lines from stdin into an array."},
        {"readarray", "Read lines from stdin into an array."},
        {"let", "Do arithmetic: let n=n+1."},
        {"command", "Run a program, skipping functions with the same name."},
        {"type", "Say what a name is: keyword, builtin, function or program."},
        {"break", "Leave the loop."},
        {"continue", "Skip to the loop's next round."},
        {"shopt", "Turn bash options on or off."},
        {"umask", "Set the default permissions for new files."},
        {":", "Do nothing, successfully."},
    };
    return h;
}

const std::map<std::string, std::string>& plumbing_help() {
    static const std::map<std::string, std::string> h = {
        {"|", "Pipe: the left command's output (stdout) becomes the right command's input (stdin)."},
        {"|&", "Pipe both stdout and stderr into the next command."},
        {">", "Send stdout into a file, replacing what was there."},
        {">>", "Send stdout to the end of a file."},
        {"<", "Read stdin from a file."},
        {"2>", "Send stderr (the error messages) into a file."},
        {"2>>", "Add stderr to the end of a file."},
        {"2>&1", "Send stderr to wherever stdout is going."},
        {">&2", "Send stdout to stderr (print as an error)."},
        {"1>&2", "Send stdout to stderr (print as an error)."},
        {"&>", "Send stdout and stderr into a file."},
        {"&>>", "Add stdout and stderr to the end of a file."},
        {"&&", "Run the next command only if this one succeeded (exit status 0)."},
        {"||", "Run the next command only if this one failed."},
        {";", "Then run the next command, whatever happened."},
        {";;", "The end of one case branch."},
        {"&", "Run in the background; carry on without waiting."},
        {"(", "Run the group in a subshell (a copy of this shell)."},
        {")", "The end of the group."},
        {"$(", "Command substitution: run the command inside, use its output as text."},
        {"`", "Command substitution, old style: the same as $( )."},
        {"<<", "Here-document: the lines up to the delimiter are the command's stdin."},
        {"<<-", "Here-document, with leading tabs removed."},
        {"<<<", "Here-string: this word is the command's stdin."},
        {"()", "Define a function: the name before it, the body after."},
    };
    return h;
}

const std::map<std::string, std::string>& var_help() {
    static const std::map<std::string, std::string> h = {
        {"$0", "The script's own name."},
        {"$1", "The script's (or function's) first argument."},
        {"$2", "The second argument."},
        {"$@", "All the arguments, each one its own word (quote it: \"$@\")."},
        {"$*", "All the arguments as one string."},
        {"$#", "How many arguments there are."},
        {"$?", "The exit status of the last command: 0 = success."},
        {"$$", "This shell's process id."},
        {"$!", "The process id of the last background job."},
        {"$-", "bash's current option letters."},
    };
    return h;
}

const char* lang_line(const std::string& lang) {
    if (lang == "regex") return "A regular expression: a pattern for matching text.";
    if (lang == "sed")   return "A sed program, e.g. s/old/new/g: substitute, globally.";
    if (lang == "awk")   return "An awk program: {print $2} prints each line's second column.";
    return "";
}
}  // namespace

std::string explain(const Run& r, const std::string& script, const Inventory* inv) {
    const std::string text = script.substr(r.begin, r.end - r.begin);
    std::string out = std::string(owner_name(r.owner)) + "\n" + owner_line(r.owner);
    const auto add = [&](const std::string& line) { if (!line.empty()) out += "\n" + line; };

    switch (r.owner) {
        case Owner::Keyword:
        case Owner::Builtin:
            if (auto it = word_help().find(text); it != word_help().end()) add(it->second);
            break;
        case Owner::Plumbing:
            if (auto it = plumbing_help().find(text); it != plumbing_help().end()) add(it->second);
            break;
        case Owner::Variable: {
            const std::string key = text.size() >= 2 ? text.substr(0, 2) : text;
            if (auto it = var_help().find(key); it != var_help().end() && text.size() == 2) add(it->second);
            break;
        }
        case Owner::MiniLang:
            add(lang_line(r.lang));
            if (!r.cmd.empty()) add("Read by " + r.cmd + ", not by bash -- quote it so bash leaves it alone.");
            break;
        case Owner::External:
            if (inv) {
                if (const auto* e = inv->find(text)) {
                    if (e->tool) add(e->tool->summary);
                    add(std::string("Inventory: ") + state_label(e->state) +
                        (e->path.empty() ? "" : "  (" + e->path + ")"));
                } else {
                    add("Not on $PATH and not in Mage's catalog.");
                }
            }
            break;
        case Owner::Flag:
        {
            std::string what;
            if (inv && !r.cmd.empty())
                if (const auto* e = inv->find(r.cmd); e && e->tool)
                    for (const auto& f : e->tool->flags) {
                        const auto sp = f.flag.find(' ');
                        if (f.flag.substr(0, sp) != text) continue;
                        what = f.what;
                        // s021: the catalog's example value ("-n 20": "the first 20 lines")
                        // becomes the value this script gives it ("-n 10": "the first 10 lines").
                        if (sp != std::string::npos) {
                            const std::string example = f.flag.substr(sp + 1);
                            std::size_t b = r.end;
                            while (b < script.size() && (script[b] == ' ' || script[b] == '\t')) ++b;
                            std::size_t e2 = b;
                            while (e2 < script.size() && !std::isspace(static_cast<unsigned char>(script[e2])) &&
                                   script[e2] != '|' && script[e2] != ';' && script[e2] != '&' && script[e2] != ')')
                                ++e2;
                            std::string given = script.substr(b, e2 - b);
                            std::erase(given, '"');
                            std::erase(given, '\'');
                            const auto at = what.find(example);
                            if (!given.empty() && given != example && given[0] != '-' && at != std::string::npos)
                                what.replace(at, example.size(), given);
                        }
                        break;
                    }
            if (!r.cmd.empty()) add(what.empty() ? "For " + r.cmd + "." : r.cmd + ": " + what);
            break;
        }
        case Owner::Argument:
            if (!r.cmd.empty()) out += "\nHanded to " + r.cmd + ".";
            break;
        case Owner::Quote:
            if (!text.empty() && text.front() == '\'') add("Single quotes: nothing inside is touched, not even $.");
            else if (!text.empty() && text.front() == '"') add("Double quotes: $variables inside are still filled in.");
            break;
        default:
            break;
    }
    return out;
}

std::vector<std::pair<std::string, std::string>>
annotate(const std::string& script, const std::vector<Run>& runs, const Inventory* inv) {
    std::vector<std::pair<std::string, std::string>> out;
    std::set<std::string> seen;
    for (const auto& r : runs) {
        switch (r.owner) {
            case Owner::External: case Owner::Builtin: case Owner::Keyword: case Owner::Flag:
            case Owner::MiniLang: case Owner::Plumbing: break;
            default: continue;
        }
        const std::string piece = script.substr(r.begin, r.end - r.begin);
        const std::string key = std::to_string(static_cast<int>(r.owner)) + "|" + r.cmd + "|" + piece;
        if (!seen.insert(key).second) continue;
        // explain() is: owner name, owner line, then the specifics. The pane
        // wants the specifics; the owner line when there are none.
        const std::string all = explain(r, script, inv);
        std::vector<std::string> lines;
        std::size_t at = 0;
        while (at <= all.size()) {
            const auto nl = all.find('\n', at);
            lines.push_back(all.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
            if (nl == std::string::npos) break;
            at = nl + 1;
        }
        std::string what;
        for (std::size_t i = 2; i < lines.size(); ++i) {
            if (lines[i].rfind("Inventory:", 0) == 0) continue;   // the page shows states itself
            what += (what.empty() ? "" : " ") + lines[i];
        }
        if (what.empty() && lines.size() > 1) what = lines[1];
        out.emplace_back(piece, what);
    }
    return out;
}

const std::string& sample_script() {
    static const std::string s =
        "#!/usr/bin/env bash\n"
        "# Count the most common words in the text files of a folder.\n"
        "# Hover any piece to see who reads it; click a legend chip to spotlight one owner.\n"
        "set -euo pipefail\n"
        "\n"
        "dir=\"${1:-.}\"\n"
        "top=10\n"
        "\n"
        "shout() {\n"
        "    echo \"== $* ==\" >&2\n"
        "}\n"
        "\n"
        "if [[ ! -d $dir ]]; then\n"
        "    shout \"no such folder: $dir\"\n"
        "    exit 1\n"
        "fi\n"
        "\n"
        "for f in \"$dir\"/*.txt; do\n"
        "    grep -v '^#' \"$f\" | tr -s ' ' '\\n'\n"
        "done | sed 's/[[:punct:]]//g' \\\n"
        "     | sort | uniq -c | sort -rn | head -n \"$top\" \\\n"
        "     | awk '{printf \"%5d  %s\\n\", $1, $2}' > counts.txt 2>&1\n"
        "\n"
        "echo \"Wrote $(wc -l < counts.txt) lines to counts.txt\"\n";
    return s;
}

}  // namespace mage::model
