#include "manifest.hpp"

#include "i18n.hpp"

#include <cerrno>
#include <cstdlib>
#include <set>

bool manifest_parse(const std::string& text, ManifestData& out, std::string& error) {
    out = ManifestData{};
    error.clear();
    static const char* const kControl[] = {"format",   "app",      "created",  "source",
                                           "save_version", "complete", "contents", "restore"};
    std::set<std::string> seen;
    size_t start = 0;
    bool first = true;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (first) {
            if (line != "PokoEdit backup") {
                error = tr("cabecera del manifiesto desconocida");
                return false;
            }
            first = false;
            if (end == text.size()) break;
            continue;
        }
        const size_t colon = line.find(": ");
        const std::string key = colon == std::string::npos ? std::string() : line.substr(0, colon);
        const std::string value = colon == std::string::npos ? std::string() : line.substr(colon + 2);
        bool control = false;
        for (const char* name : kControl)
            if (key == name) control = true;
        if (control && !seen.insert(key).second) {
            error = trf("campo repetido en el manifiesto: {0}", {key});
            return false;
        }
        if (key == "format") {
            out.format = !value.empty() && value.size() <= 6 &&
                                 value.find_first_not_of("0123456789") == std::string::npos
                             ? std::atoi(value.c_str())
                             : -1;
        } else if (key == "complete") {
            out.complete = value == "yes";
            if (!out.complete) {
                const size_t open = value.find('(');
                const size_t close = value.rfind(')');
                if (open != std::string::npos && close != std::string::npos && close > open)
                    out.reason = value.substr(open + 1, close - open - 1);
            }
        } else if (key == "save_version") {
            out.save_version = value;
        } else if (key == "created") {
            out.created = value;
        } else if (key == "app") {
            out.app = value;
        } else if (key == "source") {
            out.source = value;
        } else if (key == "dir") {
            out.dirs.push_back(value);
        } else if (key == "file") {
            const char* p = value.c_str();
            char* next = nullptr;
            errno = 0;
            const unsigned long long size = std::strtoull(p, &next, 10);
            if (errno || next == p || *p == '-' || *next != ' ') {
                error = trf("línea de inventario inválida: {0}", {line});
                return false;
            }
            p = next + 1;
            const unsigned long crc = std::strtoul(p, &next, 16);
            if (errno || *p == '-' || next != p + 8 || *next != ' ' || next[1] == '\0') {
                error = trf("línea de inventario inválida: {0}", {line});
                return false;
            }
            ManifestFile item;
            item.size = size;
            item.crc = static_cast<uint32_t>(crc);
            item.name = std::string(next + 1);
            out.files.push_back(item);
        }
        if (end == text.size()) break;
    }
    if (first) {
        error = tr("manifiesto vacío");
        return false;
    }
    return true;
}
