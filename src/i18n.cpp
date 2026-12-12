#include "i18n.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// POSIX dirent: provided by libnx on the console and by the Linux host tests.
// (std::filesystem is not available in the devkitA64 target.)
#include <dirent.h>

namespace {

Lang g_lang = Lang::En;

// Spanish key -> English text of the loaded table.
using Table = std::unordered_map<std::string, std::string>;

// Every i18n_load() creates a new table and keeps the previous ones alive
// (a handful of KB, and the console loads once): that way a const char*
// returned by tr() stays valid for the whole program lifetime, even after a
// reload, instead of dangling when the map is replaced.
std::vector<std::unique_ptr<Table>> g_tables;
Table* g_table = nullptr;

std::string join(const std::string& dir, const std::string& name) {
    if (name.empty()) return dir;
    if (dir.empty()) return name;
    return dir.back() == '/' ? dir + name : dir + "/" + name;
}

std::string lower_ascii(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

// \n, \t and \\ in a TSV column. Any other backslash sequence is kept as is,
// so a stray backslash never eats the following character.
std::string unescape(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c != '\\' || i + 1 >= raw.size()) {
            out.push_back(c);
            continue;
        }
        const char next = raw[i + 1];
        if (next == 'n') {
            out.push_back('\n');
            ++i;
        } else if (next == 't') {
            out.push_back('\t');
            ++i;
        } else if (next == '\\') {
            out.push_back('\\');
            ++i;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

struct Entry {
    std::string es;
    std::string en;
    std::string where;  // path:line, used by the duplicate report
};

bool list_tsv(const std::string& dir, std::vector<std::string>& files, std::string& error) {
    DIR* handle = opendir(dir.c_str());
    if (!handle) {
        error = "cannot open directory " + dir;
        return false;
    }
    while (struct dirent* entry = readdir(handle)) {
        const std::string name = entry->d_name;
        if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".tsv") != 0) continue;
        files.push_back(join(dir, name));
    }
    closedir(handle);
    std::sort(files.begin(), files.end());
    return true;
}

// One "<spanish>\t<english>" pair per line. '#' comment lines and blank lines
// are skipped; the first tab splits the columns, so the English side may hold
// literal tabs (written as \t like the Spanish side).
bool load_file(const std::string& path, std::vector<Entry>& entries, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open " + path;
        return false;
    }
    std::string line;
    int number = 0;
    while (std::getline(file, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (number == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);  // UTF-8 BOM from an editor
        }
        if (line.empty() || line[0] == '#') continue;
        const size_t tab = line.find('\t');
        const std::string where = path + ":" + std::to_string(number);
        if (tab == std::string::npos) {
            error = where + ": missing tab between the Spanish and the English column";
            return false;
        }
        const std::string es = line.substr(0, tab);
        const std::string en = line.substr(tab + 1);
        if (es.empty() || en.empty()) {
            error = where + ": empty column";
            return false;
        }
        entries.push_back(Entry{unescape(es), unescape(en), where});
    }
    if (file.bad()) {
        error = "read error in " + path;
        return false;
    }
    return true;
}

// Walks a translated format and replaces {N}; "{{" and "}}" stay as one brace.
std::string format_args(const std::string& format, const std::vector<std::string>& args) {
    std::string out;
    out.reserve(format.size() + 16);
    for (size_t i = 0; i < format.size(); ++i) {
        const char c = format[i];
        if (c == '{') {
            if (i + 1 < format.size() && format[i + 1] == '{') {
                out.push_back('{');
                ++i;
                continue;
            }
            size_t j = i + 1;
            size_t digits = 0;
            uint64_t index = 0;
            while (j < format.size() && format[j] >= '0' && format[j] <= '9' && digits < 6) {
                index = index * 10 + static_cast<uint64_t>(format[j] - '0');
                ++j;
                ++digits;
            }
            if (digits > 0 && j < format.size() && format[j] == '}') {
                if (index < args.size())
                    out += args[static_cast<size_t>(index)];
                else
                    out.append(format, i, j - i + 1);  // no such argument: keep "{N}"
                i = j;
                continue;
            }
            out.push_back(c);
            continue;
        }
        if (c == '}') {
            if (i + 1 < format.size() && format[i + 1] == '}') {
                out.push_back('}');
                ++i;
                continue;
            }
            out.push_back('}');
            continue;
        }
        out.push_back(c);
    }
    return out;
}

}  // namespace

Lang i18n_lang() { return g_lang; }

void i18n_set_lang(Lang lang) { g_lang = lang; }

const char* i18n_code(Lang lang) { return lang == Lang::En ? "en" : "es"; }

bool i18n_parse(const std::string& text, Lang& out) {
    std::string code;
    code.reserve(text.size());
    for (char c : text)
        if (!std::isspace(static_cast<unsigned char>(c))) code.push_back(c);
    code = lower_ascii(code);
    if (code == "es") {
        out = Lang::Es;
        return true;
    }
    if (code == "en") {
        out = Lang::En;
        return true;
    }
    return false;
}

bool i18n_load(const std::string& dir, std::string& error) {
    error.clear();
    const std::string lang_dir = join(dir, "en");
    std::vector<std::string> files;
    if (!list_tsv(lang_dir, files, error)) return false;
    if (files.empty()) {
        error = "no *.tsv files in " + lang_dir;
        return false;
    }
    std::vector<Entry> entries;
    for (const std::string& path : files)
        if (!load_file(path, entries, error)) return false;

    // The same Spanish key may appear in several files, but only with the same
    // English text: two different translations would make the UI depend on the
    // readdir order.
    std::vector<Entry> unique;
    std::unordered_map<std::string, size_t> seen;
    for (const Entry& entry : entries) {
        auto it = seen.find(entry.es);
        if (it == seen.end()) {
            seen.emplace(entry.es, unique.size());
            unique.push_back(entry);
            continue;
        }
        const Entry& first = unique[it->second];
        if (first.en != entry.en) {
            error = entry.where + ": duplicate key with a different translation: \"" +
                    entry.es + "\" (first seen at " + first.where + ")";
            return false;
        }
    }

    // Commit: a fresh map becomes the table on duty; the old ones stay alive
    // so pointers handed out by tr() never dangle.
    auto table = std::make_unique<Table>();
    for (const Entry& entry : unique) table->emplace(entry.es, entry.en);
    g_table = table.get();
    g_tables.push_back(std::move(table));
    return true;
}

const char* tr(const char* es) {
    if (!es) return "";
    if (g_lang != Lang::En || !g_table) return es;
    auto it = g_table->find(std::string(es));
    if (it == g_table->end()) return es;
    return it->second.c_str();
}

std::string tr(const std::string& es) {
    if (g_lang != Lang::En || !g_table) return es;
    auto it = g_table->find(es);
    if (it == g_table->end()) return es;
    return it->second;
}

std::string trf(const char* es_fmt, std::initializer_list<std::string> args) {
    if (!es_fmt) return std::string();
    const std::vector<std::string> values(args);
    return format_args(tr(es_fmt), values);
}

std::string i18n_number(int64_t value) {
    const char separator = g_lang == Lang::En ? ',' : '.';
    const bool negative = value < 0;
    const uint64_t magnitude = negative ? static_cast<uint64_t>(-(value + 1)) + 1
                                        : static_cast<uint64_t>(value);
    const std::string digits = std::to_string(magnitude);
    std::string out;
    out.reserve(digits.size() + digits.size() / 3 + 1);
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        if (i && (n - i) % 3 == 0) out.push_back(separator);
        out.push_back(digits[i]);
    }
    return negative ? "-" + out : out;
}
