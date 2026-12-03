#include "model/Concept.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace mage::model {

// ─────────────────────────────────────────────────────────────────────────────
// The concepts. Teaching order: what a program sees (streams, arguments),
// how bash wires programs together, what bash does to words before a program
// sees them, then the system around a script.
// ─────────────────────────────────────────────────────────────────────────────
const std::vector<Concept>& concepts() {
    static const std::vector<Concept> all = {
        {"streams", "stdin, stdout and stderr",
         "Every program reads from stdin and writes to two outputs: stdout for results, stderr for errors.",
         "A program started by bash gets three open streams. stdin (number 0) is where it reads "
         "input. stdout (1) is where its results go. stderr (2) is where its complaints go.\n\n"
         "In a terminal all three are the terminal itself, so results and errors look the same. "
         "They are not: a pipe or a > only takes stdout, and errors still reach your screen. "
         "That is on purpose -- an error should not end up in your output file.\n\n"
         "Mage's run panel shows stderr in red so you can see which is which.",
         "ls /etc /nope            # the list is stdout, the complaint about /nope is stderr\n"
         "ls /etc /nope > out.txt  # the list goes to out.txt, the complaint still shows",
         {"pipes", "redirection", "exit-codes"}},

        {"arguments", "Words, flags and arguments",
         "bash splits a line into words; the first names the program, the rest are handed to it.",
         "bash cuts each line into words at spaces. The first word is the command. Every other "
         "word is handed to that program as it is, in order -- bash does not know what they mean.\n\n"
         "By custom, words that start with - are flags (options): -n, -v, --help. Several short "
         "flags can share one dash: -rn is -r and -n. A flag may take the next word as its value: "
         "head -n 5. Everything else is an argument: a file name, a pattern, a number.\n\n"
         "Each program decides what its flags mean, which is why Mage's hover says who reads them. "
         "Inside a script, $1, $2 and \"$@\" are the words the script itself was given.",
         "sort -rn sizes.txt   # sort gets two words: -rn and sizes.txt\n"
         "head -n 3 notes.txt  # -n takes 3 as its value",
         {"quoting", "commands"}},

        {"commands", "Programs, builtins and $PATH",
         "A command is a program on disk found through $PATH, a builtin inside bash, or a function in the script.",
         "When bash reads a command name it looks in three places. A function defined in the "
         "script comes first. Then the builtins, which are part of bash itself (cd, echo, read, "
         "exit). Last, the programs on disk: bash tries each folder listed in $PATH, in order.\n\n"
         "A program on disk is a separate process; a builtin runs inside bash. That is why cd "
         "has to be a builtin -- a separate program could only change its own folder.\n\n"
         "\"command not found\" (exit status 127) means none of the three had that name: a typo, "
         "or the program is not installed. Mage's Inventory page shows which are.",
         "type ls cd     # ls is a program on disk, cd is a builtin\n"
         "echo \"$PATH\"   # the folders bash searches, separated by :",
         {"processes", "environment", "exit-codes"}},

        {"pipes", "Pipes",
         "A | connects one program's stdout to the next one's stdin, so small programs build one big tool.",
         "cmd1 | cmd2 starts both programs at the same time and joins them: whatever cmd1 writes "
         "to stdout, cmd2 reads on stdin. Neither knows about the other. Chains can be as long "
         "as you like; each program does one small job.\n\n"
         "Only stdout goes through the pipe. Errors (stderr) still go to the screen unless you "
         "add 2>&1 before the |, or use |& .\n\n"
         "The pipeline's exit status is the last program's, unless the script says "
         "set -o pipefail: then any failing stage fails the whole line. The pipe visualizer on "
         "the Script page shows what flows between the stages.",
         "cut -d, -f2 people.csv | sort | uniq -c | sort -rn | head -n 3",
         {"streams", "redirection", "exit-codes"}},

        {"redirection", "Redirection",
         "> sends stdout to a file, < reads stdin from one, and 2> and 2>&1 decide where errors go.",
         "Redirections rewire a program's streams before it starts. The program never sees them; "
         "bash opens the files.\n\n"
         "> file replaces the file with stdout; >> file adds to its end. < file feeds the file to "
         "stdin. A number in front picks the stream: 2> file catches errors. 2>&1 means \"send "
         "stderr where stdout is going right now\", so order matters: > out.txt 2>&1 puts both "
         "in out.txt, while 2>&1 > out.txt does not.\n\n"
         "<< WORD starts a here-document: the lines up to WORD become stdin. > replaces "
         "without asking -- one typo can empty a file.",
         "sort < names.txt > sorted.txt\n"
         "make > build.log 2>&1     # results and errors, one file",
         {"streams", "pipes"}},

        {"exit-codes", "Exit status",
         "Every command ends with a number: 0 means it worked, anything else is a kind of failure.",
         "When a program ends it hands bash a number from 0 to 255. 0 means success. The rest mean "
         "failure, and each program says which number means what: grep exits 1 when nothing "
         "matched and 2 on a real error.\n\n"
         "bash keeps the last one in $?. if, while, && and || all run on it: if cmd; then ... "
         "runs when cmd exited 0. [[ ]] and test are commands too, whose status is the answer.\n\n"
         "A few numbers come from bash itself: 126 = found but not allowed to run, 127 = not "
         "found, 128 + n = killed by signal n (130 is Ctrl+C). set -e makes a script stop at the "
         "first failure.",
         "grep -q root /etc/passwd && echo found || echo missing\n"
         "false; echo \"$?\"   # 1",
         {"commands", "signals", "streams"}},

        {"quoting", "Quoting",
         "Quotes keep a value as one word and stop bash from changing it: single quotes stop everything.",
         "Before a program runs, bash rewrites the words: it fills in $variables, expands * into "
         "file names and splits on spaces. Quotes control that.\n\n"
         "'single quotes' stop all of it: what is inside is handed over exactly. \"double "
         "quotes\" still fill in $variables and $( ), but keep the result as one word, spaces "
         "and all. A backslash protects one character.\n\n"
         "The rule of thumb: put \"$variables\" in double quotes, and patterns for grep, sed and "
         "awk in single quotes. A file called my notes.txt is one word only when quoted. Mage "
         "quotes every value it puts into a recipe for this reason.",
         "file='my notes.txt'\n"
         "wc -l \"$file\"   # one argument\n"
         "wc -l $file     # two arguments: my and notes.txt",
         {"variables", "globbing", "arguments"}},

        {"globbing", "Wildcards (globbing)",
         "Unquoted * ? and [ ] are patterns bash turns into the matching file names before the program runs.",
         "In an unquoted word, * matches any text, ? matches one character and [abc] one of the "
         "listed characters. bash replaces the word with every matching file name, sorted, "
         "before the program starts -- ls *.txt hands ls a list of names, not a star.\n\n"
         "If nothing matches, bash hands over the pattern unchanged (*.txt itself), which is a "
         "classic surprise. Quoting turns globbing off: grep 'a*b' gives grep the pattern, "
         "not file names.\n\n"
         "Globs are not regular expressions: in a glob * is \"anything\", in a regex it is "
         "\"repeat the last thing\".",
         "ls *.jpg\n"
         "for f in ./*.txt; do wc -l \"$f\"; done",
         {"quoting", "paths", "regex"}},

        {"variables", "Variables",
         "name=value stores text; $name or ${name} puts it back. There are no spaces around the =.",
         "A variable holds text. name=value sets it -- with no spaces around =, or bash reads "
         "\"name\" as a command. $name or ${name} is replaced with the value before the command "
         "runs, so quote it: \"$name\".\n\n"
         "${name:-default} uses a default when name is empty. $(( 2 + 3 )) does arithmetic. "
         "Some variables are set by bash: $1 and $@ are the script's arguments, $? the last exit "
         "status, $$ this shell's process id.\n\n"
         "A plain variable lives only in this shell. export makes it part of the environment, "
         "so programs started from here see it too.",
         "name=world\n"
         "echo \"hello $name\"\n"
         "dir=\"${1:-.}\"   # the first argument, or . if none",
         {"quoting", "environment", "substitution"}},

        {"environment", "The environment",
         "Exported variables (PATH, HOME, LANG ...) are copied into every program bash starts.",
         "Every process carries a list of name=value pairs: its environment. A child process gets "
         "a copy of its parent's. That is how every program knows HOME, USER, PATH and LANG "
         "without asking.\n\n"
         "export name=value adds a variable to the environment of this shell, so programs started "
         "after it see it. NAME=value cmd sets it for that one command only. A child can never "
         "change its parent's environment -- which is why a script cannot cd your terminal.\n\n"
         "env prints the environment; printenv HOME prints one value.",
         "LANG=C sort names.txt   # sort in plain byte order, just this once\n"
         "export EDITOR=nano",
         {"variables", "processes", "commands"}},

        {"substitution", "Command substitution",
         "$( command ) runs the command and puts its output into the line, as text.",
         "bash runs what is inside $( ) first, takes its stdout, drops the trailing newlines and "
         "puts the text where the $( ) was. Backticks `...` are the old spelling of the same.\n\n"
         "Quote it like a variable -- \"$(cmd)\" -- or the output is split on spaces and globbed. "
         "The command inside runs in a subshell, so variables it sets do not come back out.",
         "today=\"$(date +%F)\"\n"
         "echo \"There are $(ls | wc -l) entries here\"",
         {"variables", "quoting", "processes"}},

        {"loops", "Conditions and loops",
         "if, while and for decide what runs and how often; if and while test an exit status.",
         "if cmd; then ...; fi runs the block when cmd exits 0. [[ ... ]] is a command for "
         "tests: [[ -f $f ]] (a file exists), [[ $a == $b ]], [[ $n -gt 3 ]].\n\n"
         "for x in a b c; do ...; done runs once per word; for f in *.txt runs once per file. "
         "while cmd; do ...; done repeats as long as cmd succeeds -- while read -r line reads a "
         "file line by line.\n\n"
         "A whole loop is one command: you can pipe its output on (done | sort) or redirect it.",
         "for f in ./*.log; do\n"
         "    [[ -s $f ]] && echo \"$f is not empty\"\n"
         "done",
         {"exit-codes", "globbing"}},

        {"functions", "Functions",
         "name() { ... } bundles commands under a new name; call it like any command.",
         "A function is a small command made inside the script. It gets its own arguments as $1, "
         "$2, \"$@\", and its exit status is its last command's (or return n).\n\n"
         "Functions run in the same shell, so they can change variables -- use local inside a "
         "function to keep a variable its own.",
         "shout() { echo \"== $* ==\" >&2; }\n"
         "shout \"almost done\"",
         {"commands", "variables"}},

        {"regex", "Regular expressions",
         "A small language for describing text, read by grep, sed and awk -- not by bash.",
         "A regular expression is a pattern: ^ is the start of a line, $ the end, . any "
         "character, * \"repeat the last thing\", [0-9] one digit, \\. a real dot. grep -E and "
         "sed -E also allow +, ? and ( | ).\n\n"
         "bash never reads a regex; the program does. That is why patterns go in single quotes: "
         "so bash leaves $ and * alone and hands the pattern over intact.\n\n"
         "Mage colours them as a mini-language for this reason.",
         "grep -E '^[0-9]{4}-' dates.txt\n"
         "sed 's/colou\\?r/hue/g' notes.txt",
         {"quoting", "globbing"}},

        {"paths", "Paths and the filesystem",
         "Every file has a path: /absolute/from/the/top or relative/to/the/current/folder.",
         "Linux has one tree of folders starting at /. A path that starts with / is absolute. "
         "Anything else is relative to the current folder (pwd), which cd changes. . is the "
         "current folder, .. its parent, ~ your home.\n\n"
         "Names are case-sensitive and may contain spaces, which is why paths need quotes. "
         "Files whose names start with . are hidden from ls and from *.\n\n"
         "\"No such file or directory\" usually means a relative path from the wrong folder. "
         "Mage runs scripts in a sandbox folder so relative paths land somewhere safe.",
         "cd ~/Documents && ls ../Pictures\n"
         "realpath notes.txt   # the absolute path",
         {"permissions", "globbing"}},

        {"permissions", "Permissions",
         "Each file says who may read, write or run it: its owner, its group, everyone else.",
         "ls -l shows a file's permissions as rwxr-x---: three letters for the owner, then the "
         "group, then everyone else. r = read, w = write, x = execute (for a folder: enter it).\n\n"
         "chmod changes them (chmod +x script.sh to make it runnable), chown changes the owner. "
         "\"Permission denied\" means you are not in a class with that letter. Exit status 126 is "
         "a file that is there but not runnable.\n\n"
         "sudo runs one command as root, who may do anything. Mage asks before running a script "
         "that uses it.",
         "ls -l script.sh\n"
         "chmod u+x script.sh && ./script.sh",
         {"paths", "processes"}},

        {"processes", "Processes",
         "Every running program is a process with a number (PID), a parent and its own copy of everything.",
         "When bash starts a program it creates a new process: a copy of itself that becomes the "
         "program. Each has a PID, a parent, an environment, a current folder and its three "
         "streams.\n\n"
         "A trailing & runs a command in the background, so the script carries on; $! is its PID "
         "and wait waits for it. ( ... ) and $( ) run in a subshell: a copy of bash whose changes "
         "do not come back.\n\n"
         "ps and top list processes; kill sends one a signal.",
         "sleep 30 &\n"
         "echo \"started $!\"\n"
         "wait",
         {"signals", "environment", "commands"}},

        {"signals", "Signals",
         "A signal is a short message to a process: stop (TERM), stop now (KILL), you were interrupted (INT).",
         "Signals are how processes are told to stop or pause. Ctrl+C sends INT. kill sends TERM "
         "by default: \"please stop\", which a program may catch to clean up. KILL (kill -9) "
         "cannot be caught -- the process just ends, with no clean-up.\n\n"
         "A process killed by a signal exits with 128 + the signal's number: 130 for INT, 143 "
         "for TERM, 137 for KILL. A script can catch signals with trap.\n\n"
         "Mage's Stop sends TERM, and KILL two seconds later if the script is still going.",
         "trap 'echo cleaning up; rm -f \"$tmp\"' EXIT\n"
         "kill -TERM \"$pid\"",
         {"processes", "exit-codes"}},

        {"timers", "Timers, units and the journal",
         "systemd starts things for you: a unit says what to run, a timer or a path unit says when.",
         "On most Linux systems, systemd starts and watches everything that runs on its own. Each "
         "thing it manages is a unit, a small text file. A .service unit says what to run "
         "(ExecStart=) and where (WorkingDirectory=). A .timer unit starts a service at times "
         "written as a calendar (OnCalendar=Mon..Fri 08:30). A .path unit starts one when a file or "
         "folder changes.\n\n"
         "Your own units live in ~/.config/systemd/user and run as you, with no root: systemctl "
         "--user enable --now turns one on, disable --now turns it off, list-timers shows when "
         "each will next run.\n\n"
         "There is no terminal: whatever the script prints goes to the journal, the system's log. "
         "journalctl --user -u NAME shows it. Mage's Triggers page writes these files for you and "
         "shows them before installing. (cron is the older way to do the same.)",
         "systemctl --user list-timers\n"
         "journalctl --user -n 20 --no-pager\n"
         "systemd-analyze calendar 'Mon..Fri 08:30'",
         {"processes", "streams", "paths"}},
    };
    return all;
}

const Concept* find_concept(const std::string& id) {
    for (const auto& c : concepts())
        if (c.id == id) return &c;
    return nullptr;
}

namespace {

void add(std::vector<std::string>& v, const char* id) {
    if (std::find(v.begin(), v.end(), id) == v.end()) v.emplace_back(id);
}

bool has_glob(const std::string& t) {
    return t.find_first_of("*?[") != std::string::npos;
}

}  // namespace

std::vector<std::string> concepts_for(const Run& r, const std::string& script) {
    std::vector<std::string> out;
    if (r.end <= r.begin || r.end > script.size()) return out;
    const std::string t = script.substr(r.begin, r.end - r.begin);
    switch (r.owner) {
        case Owner::Plumbing:
            if (t == "|" || t == "|&") { add(out, "pipes"); add(out, "streams"); }
            else if (t == "&&" || t == "||" || t == ";") add(out, "exit-codes");   // ; = whatever the status
            else if (t == ";;") add(out, "loops");
            else if (t == "&") add(out, "processes");
            else if (t == "$(" || t == "`") add(out, "substitution");
            else if (t == "(" || t == ")") add(out, "processes");
            else if (t == "()") add(out, "functions");
            else if (t.find_first_of("<>") != std::string::npos) {
                add(out, "redirection");
                if (t.find('2') != std::string::npos || t.find('&') != std::string::npos) add(out, "streams");
            }
            break;
        case Owner::Variable:
            if (t == "$?") add(out, "exit-codes");
            else if (t == "$$" || t == "$!") add(out, "processes");
            else if (t.size() == 2 && t[0] == '$' &&
                     (std::isdigit(static_cast<unsigned char>(t[1])) || t[1] == '@' || t[1] == '*' || t[1] == '#'))
                add(out, "arguments");
            else if (t.rfind("$((", 0) == 0) add(out, "variables");
            else {
                static const std::set<std::string> env = {"PATH", "HOME", "USER", "LANG", "LC_ALL",
                                                          "SHELL", "PWD", "TMPDIR", "EDITOR"};
                std::string name = t;
                if (!name.empty() && name[0] == '$') name.erase(0, 1);
                if (!name.empty() && name[0] == '{') name.erase(0, 1);
                std::size_t e = 0;
                while (e < name.size() && (std::isalnum(static_cast<unsigned char>(name[e])) || name[e] == '_')) ++e;
                name.resize(e);
                if (env.count(name)) add(out, "environment");
                if (!name.empty() && std::isdigit(static_cast<unsigned char>(name[0]))) add(out, "arguments");
                add(out, "variables");
            }
            break;
        case Owner::Quote:
            add(out, "quoting");
            break;
        case Owner::MiniLang:
            if (r.lang == "regex" || r.lang == "sed") add(out, "regex");
            add(out, "quoting");
            break;
        case Owner::Argument:
            if (has_glob(t)) add(out, "globbing");
            if (!t.empty() && (t[0] == '/' || t[0] == '~' || t.rfind("./", 0) == 0 || t.rfind("../", 0) == 0))
                add(out, "paths");
            break;
        case Owner::Flag:
            add(out, "arguments");
            break;
        case Owner::Function:
            add(out, "functions");
            break;
        case Owner::Keyword:
            add(out, "loops");   // if / for / while and their do, then, done, fi ...
            if (t == "if" || t == "while" || t == "until" || t == "[[" || t == "!") add(out, "exit-codes");
            break;
        case Owner::Builtin:
            if (t == "exit" || t == "return" || t == "test" || t == "[" || t == "true" || t == "false")
                add(out, "exit-codes");
            else if (t == "export" || t == "unset" || t == "env")
                add(out, "environment");
            else if (t == "kill" || t == "trap") add(out, "signals");
            else if (t == "wait" || t == "jobs" || t == "bg" || t == "fg" || t == "exec") add(out, "processes");
            else if (t == "cd" || t == "pwd") add(out, "paths");
            else if (t == "read") add(out, "streams");
            else if (t == "local" || t == "declare" || t == "readonly") add(out, "variables");
            else if (t == "set") add(out, "exit-codes");
            add(out, "commands");
            break;
        case Owner::External:
            if (t == "chmod" || t == "chown" || t == "chgrp" || t == "sudo" || t == "umask" ||
                t == "doas" || t == "pkexec")
                add(out, "permissions");
            else if (t == "kill" || t == "pkill" || t == "killall" || t == "timeout")
                add(out, "signals");
            else if (t == "ps" || t == "top" || t == "htop" || t == "nohup" || t == "pgrep")
                add(out, "processes");
            else if (t == "env" || t == "printenv") add(out, "environment");
            else if (t == "realpath" || t == "pwd" || t == "basename" || t == "dirname") add(out, "paths");
            else if (t == "systemctl" || t == "journalctl" || t == "crontab" || t == "systemd-run" ||
                     t == "loginctl")
                add(out, "timers");
            add(out, "commands");
            break;
        case Owner::Comment:
            break;
    }
    return out;
}

std::vector<std::string> concepts_in(const std::string& script, const std::vector<Run>& runs) {
    std::set<std::string> used;
    for (const auto& r : runs)
        for (auto& id : concepts_for(r, script)) used.insert(std::move(id));
    std::vector<std::string> out;
    for (const auto& c : concepts())
        if (used.count(c.id)) out.push_back(c.id);
    return out;
}

std::vector<std::string> concepts_for_end(int code, bool signaled, const std::string& err) {
    std::vector<std::string> out;
    const auto has = [&](const char* s) { return err.find(s) != std::string::npos; };
    if (signaled || code > 128) { add(out, "signals"); add(out, "exit-codes"); }
    if (code == 127 || has("command not found")) { add(out, "commands"); add(out, "exit-codes"); }
    if (code == 126 || has("Permission denied") || has("Operation not permitted")) add(out, "permissions");
    if (has("No such file or directory") || has("Not a directory") || has("Is a directory")) add(out, "paths");
    if (has("unbound variable") || has("bad substitution")) add(out, "variables");
    if (has("unexpected EOF") || has("unexpected end of file") || has("unterminated")) add(out, "quoting");
    if (code != 0 && !signaled) add(out, "exit-codes");
    if (!err.empty()) add(out, "streams");
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Mastery
// ─────────────────────────────────────────────────────────────────────────────
bool Mastery::known(const std::string& id) const {
    const auto it = concepts.find(id);
    if (it == concepts.end()) return false;
    if (it->second.said != 0) return it->second.said > 0;
    return it->second.seen && it->second.used >= kUsesToKnow;
}

void Mastery::saw(const std::string& id) {
    if (find_concept(id)) concepts[id].seen = true;
}

void Mastery::ran_clean(const std::vector<std::string>& ids) {
    for (const auto& id : ids)
        if (find_concept(id)) {
            auto& p = concepts[id];
            if (p.used < 1000) ++p.used;
        }
}

void Mastery::say(const std::string& id, int said) {
    if (!find_concept(id)) return;
    auto& p = concepts[id];
    p.said = said > 0 ? 1 : (said < 0 ? -1 : 0);
}

bool Mastery::teach(const std::string& task) const {
    return std::find(just_do_it.begin(), just_do_it.end(), task) == just_do_it.end();
}

void Mastery::set_teach(const std::string& task, bool teach) {
    if (task.empty()) return;
    auto it = std::find(just_do_it.begin(), just_do_it.end(), task);
    if (teach && it != just_do_it.end()) just_do_it.erase(it);
    if (!teach && it == just_do_it.end()) {
        just_do_it.push_back(task);
        if (just_do_it.size() > 500) just_do_it.erase(just_do_it.begin());   // oldest first
    }
}

Mastery load_mastery(const std::string& file) {
    Mastery m;
    try {
        std::ifstream f(file);
        if (!f) return m;
        const auto j = nlohmann::json::parse(f, nullptr, false);
        if (!j.is_object()) return m;
        if (auto c = j.find("concepts"); c != j.end() && c->is_object())
            for (auto it = c->begin(); it != c->end(); ++it) {
                if (!find_concept(it.key()) || !it->is_object()) continue;
                ConceptProgress p;
                if (auto v = it->find("seen"); v != it->end() && v->is_boolean()) p.seen = v->get<bool>();
                if (auto v = it->find("used"); v != it->end() && v->is_number_integer())
                    p.used = std::clamp(v->get<int>(), 0, 1000);
                if (auto v = it->find("said"); v != it->end() && v->is_number_integer())
                    p.said = std::clamp(v->get<int>(), -1, 1);
                m.concepts[it.key()] = p;
            }
        if (auto st = j.find("steps"); st != j.end() && st->is_array())
            for (const auto& v : *st)
                if (v.is_string() && v.get<std::string>().size() < 200) m.steps.insert(v.get<std::string>());
        if (auto t = j.find("just_do_it"); t != j.end() && t->is_array())
            for (const auto& v : *t)
                if (v.is_string()) m.set_teach(v.get<std::string>(), false);
    } catch (const std::exception&) {
        return Mastery{};
    }
    return m;
}

bool save_mastery(const std::string& file, const Mastery& m) {
    try {
        fs::create_directories(fs::path(file).parent_path());
        nlohmann::json j;
        j["version"] = 1;
        j["concepts"] = nlohmann::json::object();
        for (const auto& [id, p] : m.concepts)
            j["concepts"][id] = {{"seen", p.seen}, {"used", p.used}, {"said", p.said}};
        j["just_do_it"] = m.just_do_it;
        j["steps"] = m.steps;
        const std::string tmp = file + ".tmp";
        {
            std::ofstream f(tmp);
            if (!f) return false;
            f << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
            if (!f) return false;
        }
        fs::rename(tmp, file);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string progress_words(const Mastery& m, const std::string& id) {
    const auto it = m.concepts.find(id);
    if (it == m.concepts.end()) return "new";
    const auto& p = it->second;
    if (p.said > 0) return "known (you said so)";
    if (p.said < 0) return "always explained (you said so)";
    if (m.known(id)) return "known";
    std::string w = p.seen ? "lesson read" : "lesson not read yet";
    w += ", used in " + std::to_string(std::min(p.used, kUsesToKnow)) + " of " +
         std::to_string(kUsesToKnow) + " clean runs";
    return w;
}

std::vector<Note> notes(const std::string& script, const std::vector<Run>& runs, const Inventory* inv,
                        const Mastery& m) {
    std::vector<Note> out;
    for (auto& [piece, what] : annotate(script, runs, inv)) {
        Note n{piece, what, {}, false};
        bool grammar = false;
        for (const auto& r : runs) {
            if (r.end - r.begin != piece.size() || script.compare(r.begin, piece.size(), piece) != 0) continue;
            n.concepts = concepts_for(r, script);
            grammar = r.owner == Owner::Plumbing || r.owner == Owner::Keyword ||
                      r.owner == Owner::Variable || r.owner == Owner::Quote;
            break;
        }
        n.known = grammar && !n.concepts.empty() &&
                  std::all_of(n.concepts.begin(), n.concepts.end(), [&](const std::string& id) { return m.known(id); });
        out.push_back(std::move(n));
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Pipelines. A walk over the lexer's runs: | splits stages; ; & && || ;; and a
// newline end a statement (a newline after | && || or a \ does not). Keywords
// for / while / until / if / case / select / { open a block that done / fi /
// esac / } close; $( ( ` open a nest. Only statements at depth 0 count.
// ─────────────────────────────────────────────────────────────────────────────
namespace {

struct Statement {
    Span whole;
    std::vector<Span> stages;
    std::vector<const Run*> runs;
};

Span trim(const std::string& s, std::size_t b, std::size_t e) {
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    for (;;) {   // trailing blanks, and a "\" that only continued the line
        while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
        if (e > b && s[e - 1] == '\\' && e < s.size() && std::isspace(static_cast<unsigned char>(s[e]))) { --e; continue; }
        break;
    }
    return {b, e};
}

std::vector<Statement> statements(const std::string& s, const std::vector<Run>& runs) {
    std::vector<Statement> out;
    int block = 0, nest = 0;
    bool backtick = false;
    Statement cur;
    bool open = false;          // cur has a first run
    std::size_t stage_begin = 0;
    std::string last;           // the last token seen at depth 0
    std::size_t prev_end = 0;

    const auto finish = [&](std::size_t end) {
        if (open) {
            cur.stages.push_back(trim(s, stage_begin, end));
            cur.whole = trim(s, cur.whole.begin, end);
            out.push_back(cur);
        }
        cur = Statement{};
        open = false;
        last.clear();
    };

    for (const auto& r : runs) {
        if (r.end <= r.begin || r.end > s.size() || r.begin < prev_end) continue;
        const bool top = (block == 0 && nest == 0 && !backtick);
        // A newline between the last run and this one ends the statement,
        // unless the line ended in | && || or a \ .
        if (top && open) {
            for (std::size_t i = prev_end; i < r.begin; ++i) {
                if (s[i] != '\n') continue;
                const bool cont = (i > 0 && s[i - 1] == '\\') || last == "|" || last == "|&" ||
                                  last == "&&" || last == "||";
                if (!cont) { finish(prev_end); break; }
            }
        }
        prev_end = r.end;
        if (r.owner == Owner::Comment) continue;
        const std::string t = s.substr(r.begin, r.end - r.begin);
        const bool sep = r.owner == Owner::Plumbing &&
                         (t == ";" || t == "&" || t == "&&" || t == "||" || t == ";;");
        const bool pipe = r.owner == Owner::Plumbing && (t == "|" || t == "|&");

        if (top && sep) { finish(r.begin); continue; }
        if (top && pipe && open) {
            cur.stages.push_back(trim(s, stage_begin, r.begin));
            stage_begin = r.end;
            last = t;
            continue;
        }
        if (!open) {
            cur.whole.begin = r.begin;
            stage_begin = r.begin;
            open = true;
        }
        cur.runs.push_back(&r);
        if (r.owner == Owner::Keyword) {
            if (t == "for" || t == "while" || t == "until" || t == "if" || t == "case" || t == "select" ||
                t == "{")
                ++block;
            else if (t == "done" || t == "fi" || t == "esac" || t == "}")
                block = std::max(0, block - 1);
        } else if (r.owner == Owner::Plumbing) {
            if (t == "$(" || t == "(") ++nest;
            else if (t == ")") nest = std::max(0, nest - 1);
            else if (t == "`") backtick = !backtick;
        }
        if (top || (block == 0 && nest == 0 && !backtick)) last = t;
    }
    if (open) finish(prev_end);
    return out;
}

}  // namespace

std::vector<Pipeline> pipelines(const std::string& script, const std::vector<Run>& runs) {
    std::vector<Pipeline> out;
    for (const auto& st : statements(script, runs)) {
        if (st.stages.size() < 2) continue;
        bool empty = false;
        for (const auto& sp : st.stages) empty = empty || sp.end <= sp.begin;
        if (empty) continue;
        out.push_back({st.whole, st.stages});
    }
    return out;
}

const Pipeline* pipeline_at(const std::vector<Pipeline>& ps, std::size_t at) {
    if (ps.empty()) return nullptr;
    for (const auto& p : ps) {
        // the whole line counts, from its start to its newline
        if (at >= p.whole.begin && at <= p.whole.end) return &p;
    }
    return &ps.front();
}

std::string pipe_preamble(const std::string& script, const std::vector<Run>& runs, const Pipeline& p) {
    std::string out;
    for (const auto& st : statements(script, runs)) {
        if (st.whole.begin >= p.whole.begin) break;
        bool ok = true;
        bool fn_def = false;
        for (std::size_t i = 0; i < st.runs.size(); ++i) {
            const Run& r = *st.runs[i];
            const std::string t = script.substr(r.begin, r.end - r.begin);
            if (i == 0 && r.owner == Owner::Function && i + 1 < st.runs.size() &&
                script.substr(st.runs[1]->begin, st.runs[1]->end - st.runs[1]->begin) == "()")
                fn_def = true;
            if (fn_def) break;   // a definition runs nothing
            if (r.owner == Owner::External) { ok = false; break; }
            if (r.owner == Owner::Plumbing && t.find('>') != std::string::npos &&
                t.find(">&") == std::string::npos)
                { ok = false; break; }   // writes a file (>&2 and 2>&1 do not)
            if (r.owner == Owner::Plumbing && (t == "$(" || t == "`" || t == "<" || t == "<<" || t == "<<<"))
                { ok = false; break; }   // runs or reads something
            if (r.owner == Owner::Builtin &&
                (t == "read" || t == "cd" || t == "eval" || t == "source" || t == "." || t == "exec" ||
                 t == "kill" || t == "trap" || t == "wait"))
                { ok = false; break; }
        }
        if (!ok || st.whole.end <= st.whole.begin) continue;
        out += script.substr(st.whole.begin, st.whole.end - st.whole.begin);
        out += "\n";
    }
    return out;
}

std::string pipe_prefix(const std::string& script, const std::vector<Run>& runs, const Pipeline& p,
                        std::size_t k) {
    if (p.stages.empty()) return {};
    if (k >= p.stages.size()) k = p.stages.size() - 1;
    std::string out = pipe_preamble(script, runs, p);
    out += script.substr(p.whole.begin, p.stages[k].end - p.whole.begin);
    out += "\n";
    return out;
}

Sample sample_of(const std::string& text, std::size_t lines, std::size_t width) {
    Sample s;
    s.bytes = text.size();
    std::size_t at = 0;
    while (at < text.size()) {
        auto nl = text.find('\n', at);
        const std::size_t e = nl == std::string::npos ? text.size() : nl;
        ++s.total_lines;
        if (s.lines.size() < lines) {
            std::string l = text.substr(at, e - at);
            if (l.size() > width) {
                std::size_t cut = width;
                while (cut > 0 && (static_cast<unsigned char>(l[cut]) & 0xC0) == 0x80) --cut;   // UTF-8 safe
                l = l.substr(0, cut) + "…";
            }
            s.lines.push_back(std::move(l));
        }
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    s.cut = s.total_lines > s.lines.size();
    return s;
}

}  // namespace mage::model
