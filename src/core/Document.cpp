#include "core/Document.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace mage::core {

std::string doc_display_name(const DocState& d) {
    if (d.path.empty()) return "Untitled";
    const std::string stem = fs::path(d.path).stem().string();
    return stem.empty() ? fs::path(d.path).filename().string() : stem;
}

std::string window_title(const std::string& app, const DocState& d) {
    if (!d.open) return app;
    return std::string(d.dirty ? "• " : "") + doc_display_name(d) + " — " + app;
}

const std::vector<std::string>& doc_actions() {
    static const std::vector<std::string> k = {"save", "save-as", "close",
        // s005: the run panel runs the open script
        "run-check", "run-sandbox", "run-folder", "run-stop"};
    return k;
}

bool valid_utf8(const std::string& s) {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const std::size_t n = s.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char c = p[i];
        std::size_t len;
        unsigned int cp;
        if (c < 0x80)              { ++i; continue; }
        else if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
        else return false;
        if (i + len > n) return false;
        for (std::size_t k = 1; k < len; ++k) {
            if ((p[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        // Overlong forms, surrogates and past U+10FFFF are not UTF-8.
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += len;
    }
    return true;
}

bool read_text_file(const std::string& path, std::string& out, std::string& why) {
    std::error_code ec;
    if (!fs::exists(path, ec))      { why = "The file is not there any more."; return false; }
    if (fs::is_directory(path, ec)) { why = "That is a folder, not a document."; return false; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { why = "The file could not be read."; return false; }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (!valid_utf8(text)) { why = "That is not a plain text file (it is not UTF-8)."; return false; }
    out = std::move(text);
    return true;
}

bool write_text_file(const std::string& path, const std::string& text, std::string& why) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { why = "The folder could not be written to."; return false; }
        f << text;
        f.flush();
        if (!f) { why = "Writing the file failed (is the disk full?)."; return false; }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        why = "The file could not be replaced.";
        return false;
    }
    return true;
}

}  // namespace mage::core
