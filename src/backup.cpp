#include "backup.hpp"

#include "fsio.hpp"
#include "i18n.hpp"
#include "log.hpp"
#include "manifest.hpp"
#include "save.hpp"
#include "zip.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr size_t kChunk = 64u * 1024u;
constexpr uint32_t kMaxManifestBytes = 1024u * 1024u;
constexpr uint32_t kMaxCommonBytes = 64u * 1024u * 1024u;
constexpr uint64_t kSpaceMargin = 1024u * 1024u;
const char* const kSaveParts[] = {"G00", "B00", "S00"};

std::function<bool(const std::string&)> g_hook;
std::function<void(const std::string&)> g_progress;

bool hook(const std::string& step) {
    if (g_progress) g_progress(step);
    return !g_hook || g_hook(step);
}

std::string errno_text(int err) {
    return std::string(std::strerror(err)) + " (errno " + std::to_string(err) + ")";
}

bool make_dirs(const std::string& path) {
    std::string current;
    for (size_t i = 0; i < path.size(); ++i) {
        current.push_back(path[i]);
        if (path[i] == '/' && current.size() > 1) mkdir(current.c_str(), 0777);
    }
    mkdir(path.c_str(), 0777);
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool is_dir(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool is_file(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// Conservative: only ENOENT means "absent". An error (EIO, ENOTDIR...)
// counts as present, so a caller never retires, creates or skips something
// it could not look at.
bool exists(const std::string& path) {
    struct stat st{};
    if (io_lstat(path.c_str(), &st) == 0) return true;
    return errno != ENOENT;
}

std::string timestamp() {
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}

std::string format_time(time_t when) {
    std::tm local{};
    localtime_r(&when, &local);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
    return text;
}

std::string without_trailing_slash(std::string path) {
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    return path;
}

bool inside(const std::string& child, const std::string& parent) {
    return child == parent ||
           (child.size() > parent.size() &&
            child.compare(0, parent.size(), parent) == 0 &&
            child[parent.size()] == '/');
}

std::string lower_ascii(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

bool ends_with(const std::string& text, const char* suffix) {
    const size_t n = std::strlen(suffix);
    return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
}

bool ends_with_ci(const std::string& text, const char* suffix) {
    return ends_with(lower_ascii(text), lower_ascii(suffix).c_str());
}

// FAT is case-insensitive: "X.OLD" is the same leftover as "X.old".
bool temp_name(const std::string& name) {
    return ends_with_ci(name, ".tmp") || ends_with_ci(name, ".old") || name == ".DS_Store";
}

std::string base_name(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string parent_dir(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string top_part(const std::string& rel) {
    const size_t slash = rel.find('/');
    return slash == std::string::npos ? std::string() : lower_ascii(rel.substr(0, slash));
}

bool is_save_part(const std::string& top) { return top == "g00" || top == "b00" || top == "s00"; }

std::string hex8(uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "%08x", value);
    return text;
}

// Streaming CRC-32 of a file.
bool file_crc(const std::string& path, uint64_t& size, uint32_t& crc, std::string& error) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    std::vector<uint8_t> buffer(kChunk);
    uLong value = crc32(0L, Z_NULL, 0);
    size = 0;
    for (;;) {
        const size_t got = std::fread(buffer.data(), 1, buffer.size(), file);
        if (got == 0) break;
        value = crc32(value, buffer.data(), static_cast<uInt>(got));
        size += got;
    }
    const bool read_error = std::ferror(file) != 0;
    std::fclose(file);
    if (read_error) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    crc = static_cast<uint32_t>(value);
    return true;
}

// Regular files below save/G00, B00, S00 (relative names). Temporary names go
// to temps. A save part or entry that is a symlink/special file is an error:
// nothing is written through links.
// dirs (optional): every folder below the save parts, and the parts
// themselves, as relative names.
bool scan_save(const std::string& save, std::vector<InventoryEntry>& files,
               std::vector<std::string>& temps, bool with_crc, std::string& error,
               std::vector<std::string>* dirs = nullptr) {
    files.clear();
    temps.clear();
    if (dirs) dirs->clear();
    std::function<bool(const std::string&)> walk = [&](const std::string& rel_dir) -> bool {
        const std::string dir_path = save + "/" + rel_dir;
        DIR* dir = opendir(dir_path.c_str());
        if (!dir) {
            error = trf("no se puede abrir la carpeta {0}", {dir_path});
            return false;
        }
        bool ok = true;
        errno = 0;
        while (dirent* entry = readdir(dir)) {
            const std::string name = entry->d_name;
            if (name == "." || name == "..") {
                errno = 0;
                continue;
            }
            const std::string rel = rel_dir + "/" + name;
            struct stat st{};
            if (lstat((save + "/" + rel).c_str(), &st) != 0) {
                error = trf("no se puede leer {0}", {save + "/" + rel});
                ok = false;
                break;
            }
            if (S_ISDIR(st.st_mode)) {
                if (dirs) dirs->push_back(rel);
                if (!walk(rel)) {
                    ok = false;
                    break;
                }
            } else if (S_ISREG(st.st_mode)) {
                if (temp_name(name)) {
                    temps.push_back(rel);
                } else {
                    InventoryEntry item;
                    item.name = rel;
                    item.size = static_cast<uint64_t>(st.st_size);
                    if (with_crc && !file_crc(save + "/" + rel, item.size, item.crc, error)) {
                        ok = false;
                        break;
                    }
                    files.push_back(item);
                }
            } else {
                error = trf("entrada no soportada (enlace o especial) en el save: {0}", {rel});
                ok = false;
                break;
            }
            errno = 0;
        }
        if (ok && errno != 0) {
            error = trf("error leyendo la carpeta {0}", {dir_path});
            ok = false;
        }
        closedir(dir);
        return ok;
    };
    for (const char* part : kSaveParts) {
        struct stat st{};
        const std::string path = save + "/" + part;
        if (io_lstat(path.c_str(), &st) != 0) {
            const int err = errno;
            if (err == ENOENT) continue;  // the part really is absent
            // Anything else (EIO, ENOTDIR...) is not "absent": an inventory
            // without this part could grant retirements or hide files.
            error = trf("no se puede consultar {0}: {1}", {path, errno_text(err)});
            return false;
        }
        if (!S_ISDIR(st.st_mode)) {
            error = trf("{0} no es una carpeta normal en {1}", {part, save});
            return false;
        }
        if (dirs) dirs->push_back(part);
        if (!walk(part)) return false;
    }
    std::sort(files.begin(), files.end(),
              [](const InventoryEntry& a, const InventoryEntry& b) { return a.name < b.name; });
    std::sort(temps.begin(), temps.end());
    if (dirs) std::sort(dirs->begin(), dirs->end());
    return true;
}

// ----------------------------------------------------------------- manifest

// The only manifest format this version knows. Any other value (older,
// newer or not a plain number) is read as a partial backup.
constexpr int kManifestFormat = 2;

struct Manifest {
    int format = -1;          // -1: absent or not a plain decimal number
    bool complete = false;    // only the exact line "complete: yes"
    std::string save_version;
    std::vector<std::string> dirs;   // "dir: X/" lines
    std::vector<InventoryEntry> files;
};

std::string build_manifest(const std::string& source, const std::string& version_text,
                           bool common_valid, const std::string& common_error,
                           const std::string& pending_old,
                           const std::vector<ZipEntryInfo>& entries) {
    bool has_common = false, has_system = false;
    for (const ZipEntryInfo& entry : entries) {
        if (entry.dir) continue;
        if (entry.name == "G00/CMNDAT.BIN") has_common = true;
        if (entry.name == "S00/SYDAT.BIN") has_system = true;
    }
    std::string reason;
    if (!has_common) reason = "falta G00/CMNDAT.BIN";
    else if (!common_valid) reason = "G00/CMNDAT.BIN no es válido: " + common_error;
    else if (!has_system) reason = "falta S00/SYDAT.BIN";
    else if (!pending_old.empty()) reason = "hay copias .old pendientes: " + pending_old;

    std::string text;
    text += "PokoEdit backup\n";
    text += "format: " + std::to_string(kManifestFormat) + "\n";
    text += std::string("app: PokoEdit ") + kPokoEditVersion + "\n";
    text += "created: " + format_time(std::time(nullptr)) + "\n";
    text += "source: " + source + "\n";
    text += "save_version: " + version_text + "\n";
    text += reason.empty() ? "complete: yes\n" : "complete: no (" + reason + ")\n";
    for (const ZipEntryInfo& entry : entries)
        if (entry.dir) text += "dir: " + entry.name + "\n";
    for (const ZipEntryInfo& entry : entries)
        if (!entry.dir)
            text += "file: " + std::to_string(entry.size) + " " + hex8(entry.crc) + " " +
                    entry.name + "\n";
    text += "contents: G00/B00/S00 (sin .tmp/.old)\n";
    text += "restore: PokoEdit > Backups > A, o descomprimir G00/B00/S00 en una carpeta "
            "nueva y copiarla con el juego cerrado\n";
    return text;
}

// Shared with the Backups list (manifest.cpp): a repeated control field or a
// bad inventory line fails the whole manifest.
bool parse_manifest(const std::string& text, Manifest& manifest, std::string& error) {
    manifest = Manifest{};
    ManifestData data;
    if (!manifest_parse(text, data, error)) return false;
    manifest.format = data.format;
    manifest.complete = data.complete;
    manifest.save_version = data.save_version;
    manifest.dirs = data.dirs;
    for (const ManifestFile& file : data.files)
        manifest.files.push_back(InventoryEntry{file.name, file.size, file.crc});
    return true;
}

bool read_text_file(const std::string& path, std::string& text, std::string& error) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    text.clear();
    char buffer[4096];
    for (;;) {
        const size_t got = std::fread(buffer, 1, sizeof(buffer), file);
        if (got == 0) break;
        text.append(buffer, got);
        if (text.size() > 4u * 1024 * 1024) {
            std::fclose(file);
            error = tr("journal demasiado grande");
            return false;
        }
    }
    const bool read_error = std::ferror(file) != 0;
    std::fclose(file);
    if (read_error) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    return true;
}

std::string join_list(const std::vector<std::string>& items, size_t max = 6) {
    std::string text;
    for (size_t i = 0; i < items.size() && i < max; ++i) text += (i ? ", " : "") + items[i];
    if (items.size() > max) text += trf(" y {0} más", {std::to_string(items.size() - max)});
    return text;
}

// Differences between two inventories (case-insensitive names, size, CRC).
std::vector<std::string> inventory_changes(const std::vector<InventoryEntry>& before_list,
                                           const std::vector<InventoryEntry>& now) {
    std::vector<std::string> changed;
    std::map<std::string, const InventoryEntry*> before;
    for (const InventoryEntry& item : before_list) before[lower_ascii(item.name)] = &item;
    std::set<std::string> seen;
    for (const InventoryEntry& item : now) {
        const std::string key = lower_ascii(item.name);
        seen.insert(key);
        auto it = before.find(key);
        if (it == before.end()) changed.push_back(trf("{0} (nuevo)", {item.name}));
        else if (it->second->size != item.size || it->second->crc != item.crc)
            changed.push_back(trf("{0} (cambiado)", {item.name}));
    }
    for (const InventoryEntry& item : before_list)
        if (!seen.count(lower_ascii(item.name)))
            changed.push_back(trf("{0} (borrado)", {item.name}));
    return changed;
}

// The whole save (files below G00/B00/S00, temporary names aside) compared

bool parse_backup_name(const std::string& name, BackupInfo& info) {
    std::string middle;
    if (name.compare(0, 5, "save-") == 0 && ends_with_ci(name, ".zip") && name.size() > 9) {
        info.full = true;
        middle = name.substr(5, name.size() - 9);
    } else if (name.compare(0, 7, "CMNDAT-") == 0 && ends_with_ci(name, ".bin") &&
               name.size() > 11) {
        info.full = false;
        middle = name.substr(7, name.size() - 11);
    } else {
        return false;
    }
    info.stamp.clear();
    info.suffix = 0;
    if (middle.size() >= 15) {
        bool stamp_ok = middle[8] == '-';
        for (size_t i = 0; i < 15 && stamp_ok; ++i)
            if (i != 8 && (middle[i] < '0' || middle[i] > '9')) stamp_ok = false;
        if (stamp_ok) {
            info.stamp = middle.substr(0, 15);
            const std::string rest = middle.substr(15);
            if (rest.size() > 1 && rest[0] == '-' &&
                rest.find_first_not_of("0123456789", 1) == std::string::npos)
                info.suffix = std::atoi(rest.c_str() + 1);
        }
    }
    return true;
}

std::string sort_key(const BackupInfo& info) {
    if (!info.stamp.empty()) return info.stamp;
    std::tm local{};
    localtime_r(&info.mtime, &local);
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}

// What the save's current CMNDAT.BIN is, keeping the raw header version.
CurrentCommon classify_common(const std::string& path, uint32_t& raw_version,
                              std::string& text) {
    raw_version = 0;
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        const int err = errno;
        if (err == ENOENT) {
            text = tr("no existe");
            return CurrentCommon::Absent;
        }
        text = trf("no se puede abrir: {0}", {errno_text(err)});
        return CurrentCommon::Unreadable;
    }
    uint8_t head[8] = {};
    const size_t got = std::fread(head, 1, sizeof(head), file);
    const bool read_error = std::ferror(file) != 0;
    std::fclose(file);
    if (read_error) {
        text = tr("error de lectura");
        return CurrentCommon::Unreadable;
    }
    if (got < sizeof(head)) {
        text = tr("demasiado pequeño");
        return CurrentCommon::Corrupt;
    }
    const uint32_t magic = head[0] | head[1] << 8 | head[2] << 16 |
                           static_cast<uint32_t>(head[3]) << 24;
    raw_version = head[4] | head[5] << 8 | head[6] << 16 | static_cast<uint32_t>(head[7]) << 24;
    if (magic != 0x31227687u) {
        text = tr("no es un CMNDAT.BIN de Pokopia (magia incorrecta)");
        return CurrentCommon::Corrupt;
    }
    if (!save_layout_for(raw_version)) {
        text = save_version_text(raw_version);
        return CurrentCommon::UnknownVersion;
    }
    std::vector<uint8_t> bytes;
    uint32_t version = 0;
    std::string error;
    if (!save_validate_file(path, bytes, version, error)) {
        text = error;
        const std::string open_prefix = trf("no se puede abrir {0}", {std::string()});
        const bool io = error.compare(0, open_prefix.size(), open_prefix) == 0 ||
                        error == tr("no se puede medir el save") ||
                        error == tr("lectura incompleta del save") ||
                        error == tr("cierre incompleto del save");
        return io ? CurrentCommon::Unreadable : CurrentCommon::Corrupt;
    }
    text = save_version_text(version);
    return CurrentCommon::Valid;
}

}  // namespace

void restore_set_test_hook(std::function<bool(const std::string& step)> hook_fn) {
    g_hook = std::move(hook_fn);
}

void restore_set_progress_hook(std::function<void(const std::string& step)> progress) {
    g_progress = std::move(progress);
}

bool backup_full_save_ex(const std::string& save_dir, const std::string& backup_dir,
                         std::string& zip_path, std::vector<InventoryEntry>& inventory,
                         std::string& error, bool allow_empty) {
    zip_path.clear();
    inventory.clear();
    error.clear();
    // One spelling of the folder for every comparison below (journal,
    // manifest, final inventory).
    const std::string source = save_dir.empty() ? std::string() : normalize_save_folder(save_dir);
    const std::string destino = backup_dir.empty() ? std::string() : normalize_save_folder(backup_dir);
    if (source.empty() || destino.empty()) {
        error = tr("carpeta de save o de backups vacía");
        return false;
    }
    if (inside(lower_ascii(destino), lower_ascii(source)) ||
        inside(lower_ascii(source), lower_ascii(destino))) {
        error = tr("la carpeta de backups no puede estar dentro del save (ni al revés)");
        return false;
    }
    if (!make_dirs(destino)) {
        error = trf("no se pudo crear {0}", {destino});
        return false;
    }
    // A pending 0.4/0.5 restore of this folder means the save may be half
    // restored (a file present only as .old): refused until it is resolved
    // with that version or from the PC. An unreadable journal also refuses.
    {
        const LegacyJournal pending = legacy_journal_check(destino);
        if (legacy_journal_blocks(pending, source)) {
            error = trf("hay una restauración de PokoEdit 0.4/0.5 sin terminar ({0}); "
                        "termínala con esa versión o revisa el save desde el PC antes de "
                        "hacer un backup completo", {pending.path});
            return false;
        }
    }
    // Leftover .old copies (interrupted save or restore): the ZIP would miss
    // the file they stand for, so it is marked partial (never retires).
    std::string pending_old;
    std::vector<std::string> olds_before;
    {
        std::vector<InventoryEntry> files;
        std::vector<std::string> temps;
        if (!scan_save(source, files, temps, false, error)) return false;
        for (const std::string& rel : temps)
            if (ends_with_ci(rel, ".old")) olds_before.push_back(rel);
    }

    // Everything below goes into the manifest inside the ZIP: build it in
    // Spanish whatever the UI language, so the file never depends on it.
    std::vector<uint8_t> common;
    uint32_t version = 0;
    std::string common_error;
    bool common_valid = false;
    std::string version_text;
    {
        I18nLangScope manifest_lang(Lang::Es);
        pending_old = olds_before.empty() ? std::string() : join_list(olds_before);
        common_valid =
            save_validate_file(source + "/G00/CMNDAT.BIN", common, version, common_error);
        version_text =
            common_valid ? save_version_text(version) : "desconocida (" + common_error + ")";
    }
    common.clear();
    common.shrink_to_fit();

    ZipCreateOptions options;
    options.roots = {"G00", "B00", "S00"};
    options.manifest_name = kBackupManifest;
    options.manifest_max = kMaxManifestBytes;  // same limit restore accepts
    options.allow_empty = allow_empty;
    options.manifest = [&](const std::vector<ZipEntryInfo>& entries) {
        return build_manifest(source, version_text, common_valid, common_error, pending_old,
                              entries);
    };

    const std::string base = destino + "/save-" + timestamp();
    for (int suffix = 0; suffix < 1000; ++suffix) {
        const std::string final_path =
            base + (suffix ? "-" + std::to_string(suffix) : "") + ".zip";
        if (exists(final_path)) continue;
        // Only the ".part" is written: a crash never leaves an empty final name.
        const std::string part = final_path + ".part";
        if (exists(part) && io_remove(part.c_str()) != 0) continue;
        std::vector<ZipEntryInfo> stored;
        if (!zip_create(source, part, error, options, &stored)) {
            if (error == tr("el ZIP ya existe")) continue;
            std::remove(part.c_str());
            return false;
        }
        if (!zip_verify(part, error)) {
            std::remove(part.c_str());
            error = trf("el backup no se pudo verificar: {0}", {error});
            return false;
        }
        // Final, stable inventory: the save right now must be exactly what
        // the ZIP holds (a zone added after the folders were listed, or a
        // file changed after it was read, would make a "complete" ZIP that
        // misses it). Otherwise nothing is published.
        {
            std::vector<InventoryEntry> now, archived;
            std::vector<std::string> temps;
            std::string scan_error;
            if (!scan_save(source, now, temps, true, scan_error)) {
                std::remove(part.c_str());
                error = trf("no se pudo comprobar el save tras el backup ({0})", {scan_error});
                return false;
            }
            for (const ZipEntryInfo& entry : stored)
                if (!entry.dir) archived.push_back(InventoryEntry{entry.name, entry.size, entry.crc});
            std::vector<std::string> changed = inventory_changes(archived, now);
            std::vector<std::string> olds_now;
            for (const std::string& rel : temps)
                if (ends_with_ci(rel, ".old")) olds_now.push_back(rel);
            if (olds_now != olds_before) changed.push_back(tr("copias .old"));
            if (!changed.empty()) {
                std::remove(part.c_str());
                error = trf("el save cambió mientras se hacía el backup ({0}); no se ha "
                            "publicado. Cierra el juego y el FTP/MTP y vuelve a intentarlo",
                            {join_list(changed)});
                return false;
            }
        }
        if (exists(final_path)) {
            std::remove(part.c_str());
            continue;
        }
        if (int err = io_rename(part.c_str(), final_path.c_str())) {
            error = trf("backup verificado en {0} pero no se pudo publicar: {1}",
                    {part, errno_text(err)});
            return false;
        }
        for (const ZipEntryInfo& entry : stored)
            if (!entry.dir) inventory.push_back(InventoryEntry{entry.name, entry.size, entry.crc});
        zip_path = final_path;
        return true;
    }
    error = tr("no se pudo elegir un nombre de backup libre");
    return false;
}

bool backup_full_save(const std::string& save_dir, const std::string& backup_dir,
                      std::string& zip_path, std::string& error) {
    std::vector<InventoryEntry> inventory;
    return backup_full_save_ex(save_dir, backup_dir, zip_path, inventory, error);
}

bool list_backups(const std::string& backup_dir, std::vector<BackupInfo>& out,
                  std::string& error) {
    out.clear();
    error.clear();
    const std::string dir_path = without_trailing_slash(backup_dir);
    DIR* dir = opendir(dir_path.c_str());
    if (!dir) {
        if (errno == ENOENT) return true;
        error = trf("no se puede abrir {0}", {dir_path});
        return false;
    }
    errno = 0;
    while (dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        BackupInfo info;
        if (!name.empty() && name[0] != '.' && parse_backup_name(name, info)) {
            info.name = name;
            info.path = dir_path + "/" + name;
            struct stat st{};
            if (stat(info.path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                info.size = static_cast<uint64_t>(st.st_size);
                info.mtime = st.st_mtime;
                info.broken = info.size < (info.full ? 22u : 0x130u);
                out.push_back(info);
            }
        }
        errno = 0;
    }
    const bool read_ok = errno == 0;
    closedir(dir);
    if (!read_ok) {
        error = trf("error leyendo {0}", {dir_path});
        return false;
    }
    std::sort(out.begin(), out.end(), [](const BackupInfo& a, const BackupInfo& b) {
        const std::string ka = sort_key(a), kb = sort_key(b);
        if (ka != kb) return ka > kb;
        if (a.suffix != b.suffix) return a.suffix > b.suffix;
        if (a.full != b.full) return a.full;  // a ZIP before a CMNDAT of the same second
        return a.name > b.name;
    });
    return true;
}

std::string backup_display_date(const BackupInfo& info) {
    if (info.stamp.size() == 15) {
        const std::string& s = info.stamp;
        return s.substr(0, 4) + "-" + s.substr(4, 2) + "-" + s.substr(6, 2) + " " +
               s.substr(9, 2) + ":" + s.substr(11, 2) + ":" + s.substr(13, 2);
    }
    return format_time(info.mtime);
}

bool disk_free_bytes(const std::string& path, uint64_t& free_bytes) {
    struct statvfs st{};
    if (statvfs(path.c_str(), &st) != 0) return false;
    const uint64_t unit = st.f_frsize ? st.f_frsize : st.f_bsize;
    free_bytes = static_cast<uint64_t>(st.f_bavail) * unit;
    return true;
}

std::string normalize_save_folder(const std::string& path) {
    std::string prefix, rest = path;
    const size_t colon = path.find(':');
    const size_t slash = path.find('/');
    if (colon != std::string::npos && (slash == std::string::npos || colon < slash)) {
        prefix = path.substr(0, colon + 1);
        rest = path.substr(colon + 1);
    }
    const bool absolute = !rest.empty() && rest[0] == '/';
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= rest.size()) {
        size_t next = rest.find('/', pos);
        if (next == std::string::npos) next = rest.size();
        const std::string part = rest.substr(pos, next - pos);
        pos = next + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!absolute) parts.push_back(part);
            continue;  // never above the root
        }
        parts.push_back(part);
    }
    std::string out = prefix + (absolute ? "/" : "");
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? "/" : "") + parts[i];
    if (out.empty()) out = ".";
    return out;
}

std::string save_folder_key(const std::string& path) {
    return lower_ascii(normalize_save_folder(path));
}

bool same_save_folder(const std::string& a, const std::string& b) {
    return save_folder_key(a) == save_folder_key(b);
}

bool save_folder_complete(const std::string& dir, std::string& why) {
    const std::string base = normalize_save_folder(dir);
    const std::string prefix = base.empty() || base.back() == '/' ? base : base + "/";
    if (!is_file(prefix + "G00/CMNDAT.BIN") && !is_file(prefix + "G00/CMNDAT.BIN.old")) {
        why = tr("falta G00/CMNDAT.BIN");
        return false;
    }
    if (!is_dir(prefix + "S00")) {
        why = tr("falta la carpeta S00");
        return false;
    }
    return true;
}

const char* current_common_text(CurrentCommon state) {
    switch (state) {
        case CurrentCommon::Valid: return tr("válido");
        case CurrentCommon::Absent: return tr("no existe");
        case CurrentCommon::Unreadable: return tr("no se puede leer");
        case CurrentCommon::Corrupt: return tr("dañado");
        case CurrentCommon::UnknownVersion: return tr("versión desconocida");
    }
    return "?";
}

// ------------------------------------------------- 0.4/0.5 restore journal

LegacyJournal legacy_journal_check(const std::string& backup_dir) {
    LegacyJournal out;
    out.path = without_trailing_slash(backup_dir) + "/" + kRestoreJournal;
    struct stat st{};
    if (io_lstat(out.path.c_str(), &st) != 0) {
        // Only ENOENT is "no journal"; anything else blocks (unreadable).
        out.present = errno != ENOENT;
        return out;
    }
    out.present = true;
    std::string text, error;
    if (!read_text_file(out.path, text, error)) return out;
    // Known header, then exactly one complete "save: <folder>" line. Only
    // lines ended by '\n' count (a truncated last line is not trusted); a
    // trailing '\r' (CRLF) is dropped. Anything else stays unreadable, which
    // blocks every folder.
    std::vector<std::string> lines;
    size_t start = 0;
    bool truncated = false;
    while (start < text.size()) {
        const size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            truncated = true;
            break;
        }
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        start = end + 1;
    }
    if (lines.empty() ||
        (lines[0] != "PokoEdit restore journal 1" && lines[0] != "PokoEdit restore journal 2"))
        return out;
    std::string folder;
    int save_lines = 0;
    for (const std::string& line : lines)
        if (line.compare(0, 5, "save:") == 0) {
            ++save_lines;
            folder = line.size() > 6 && line[5] == ' ' ? line.substr(6) : std::string();
        }
    // A truncated tail could be (or hide) the save line itself.
    if (save_lines != 1 || folder.empty() || truncated ||
        folder.find_first_of(std::string("\r\0", 2)) != std::string::npos ||
        (folder[0] != '/' && folder.find(":/") == std::string::npos))
        return out;
    out.save_dir = folder;
    out.readable = true;
    return out;
}

bool legacy_journal_blocks(const LegacyJournal& journal, const std::string& save_dir) {
    if (!journal.present) return false;
    if (!journal.readable) return true;
    return same_save_folder(journal.save_dir, save_dir);
}

namespace {

std::string legacy_block_text(const LegacyJournal& journal) {
    return trf("hay una restauración de PokoEdit 0.4/0.5 sin terminar ({0}{1}). PokoEdit 0.6 "
               "no la resuelve: termínala o deshazla con la versión anterior, o revisa el "
               "save y ese fichero desde el PC. No se ha tocado nada",
               {journal.path, journal.readable
                                    ? trf(", carpeta {0}", {journal.save_dir})
                                    : std::string(tr(", ilegible"))});
}

uint32_t bytes_crc(const std::vector<uint8_t>& bytes) {
    uLong crc = crc32(0L, Z_NULL, 0);
    if (!bytes.empty()) crc = crc32(crc, bytes.data(), static_cast<uInt>(bytes.size()));
    return static_cast<uint32_t>(crc);
}

// 1: read, 0: absent (ENOENT), -1: present but unreadable.
int read_bytes(const std::string& path, std::vector<uint8_t>& out, std::string& error) {
    out.clear();
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        const int err = errno;
        if (err == ENOENT) return 0;
        error = trf("no se puede abrir {0}: {1}", {path, errno_text(err)});
        return -1;
    }
    std::vector<uint8_t> buffer(kChunk);
    for (;;) {
        const size_t got = std::fread(buffer.data(), 1, buffer.size(), file);
        if (got == 0) break;
        out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<long>(got));
        if (out.size() > kMaxCommonBytes) {
            std::fclose(file);
            error = trf("{0} es demasiado grande", {path});
            return -1;
        }
    }
    const bool read_error = std::ferror(file) != 0;
    std::fclose(file);
    if (read_error) {
        error = trf("lectura incompleta de {0}", {path});
        return -1;
    }
    return 1;
}

// Create/truncate path with bytes, flushed and fsync'ed. Removed on failure.
bool write_bytes(const std::string& path, const std::vector<uint8_t>& bytes, std::string& error) {
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        error = trf("no se puede escribir {0}: {1}", {path, errno_text(errno ? errno : EIO)});
        return false;
    }
    const bool written = io_fwrite(bytes.data(), bytes.size(), file) == bytes.size();
    const int write_err = written ? 0 : (errno ? errno : EIO);
    const int sync_err = io_sync(file);
    const int close_err = io_close(file);
    if (!written || sync_err || close_err) {
        io_remove(path.c_str());
        error = trf("escritura incompleta en {0}: {1}",
                    {path, errno_text(write_err ? write_err : sync_err ? sync_err : close_err)});
        return false;
    }
    return true;
}

bool crashed(const std::string& step, std::string& error) {
    error = trf("interrumpido (simulado) en {0}", {step});
    return false;
}

std::vector<InventoryEntry> sorted(std::vector<InventoryEntry> items) {
    std::sort(items.begin(), items.end(),
              [](const InventoryEntry& a, const InventoryEntry& b) { return a.name < b.name; });
    return items;
}

bool same_inventory(const std::vector<InventoryEntry>& a, const std::vector<InventoryEntry>& b) {
    const std::vector<InventoryEntry> x = sorted(a), y = sorted(b);
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i)
        if (x[i].name != y[i].name || x[i].size != y[i].size || x[i].crc != y[i].crc) return false;
    return true;
}

// Top-level names of the save that are not G00/B00/S00.
bool list_extra(const std::string& save, std::vector<std::string>& extra, std::string& error) {
    extra.clear();
    DIR* dir = opendir(save.c_str());
    if (!dir) {
        error = trf("no se puede abrir {0}", {save});
        return false;
    }
    errno = 0;
    while (dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name != "." && name != ".." && !is_save_part(lower_ascii(name))) extra.push_back(name);
        errno = 0;
    }
    const bool ok = errno == 0;
    closedir(dir);
    if (!ok) error = trf("error leyendo {0}", {save});
    std::sort(extra.begin(), extra.end());
    return ok;
}

bool plan_cmndat(RestorePlan& plan, std::string& error) {
    if (!is_file(plan.source)) {
        error = trf("no existe {0}", {plan.source});
        return false;
    }
    std::vector<uint8_t> bytes;
    uint32_t version = 0;
    std::string load_error;
    if (!save_validate_file(plan.source, bytes, version, load_error)) {
        error = trf("el backup no es un CMNDAT válido ({0}); no se toca nada", {load_error});
        return false;
    }
    if (!is_dir(plan.save_dir + "/G00")) {
        error = tr("el save no tiene carpeta G00; restaura un ZIP completo");
        return false;
    }
    plan.backup_version = save_version_text(version);
    plan.backup_version_raw = version;
    plan.backup_size = bytes.size();
    plan.backup_crc = bytes_crc(bytes);

    std::vector<uint8_t> current;
    std::string read_error;
    const int state = read_bytes(plan.common_path, current, read_error);
    if (state < 0) {
        error = trf("no se puede leer el CMNDAT.BIN actual ({0}): no se puede guardar una "
                    "copia previa. Restaura un ZIP completo o revísalo desde el PC",
                    {read_error});
        return false;
    }
    plan.current_present = state == 1;
    plan.current_size = current.size();
    plan.current_crc = bytes_crc(current);
    if (exists(plan.common_path + ".old")) {
        error = trf("hay un {0}.old pendiente de una operación interrumpida; ábrelo en el "
                    "editor (si falta el principal se recupera) o revísalo desde el PC "
                    "antes de restaurar", {plan.common_path});
        return false;
    }
    plan.identical = plan.current_present && plan.current_size == plan.backup_size &&
                     plan.current_crc == plan.backup_crc;
    plan.write_bytes = plan.identical ? 0 : bytes.size();
    // The copy of the current CMNDAT plus the staged .tmp.
    plan.needed_bytes = plan.identical ? 0 : plan.current_size + bytes.size() + kSpaceMargin;
    plan.notes.push_back(tr("solo se reemplaza G00/CMNDAT.BIN; el resto del save no cambia"));
    if (plan.current_present)
        plan.notes.push_back(tr("antes se guarda una copia verificada del CMNDAT.BIN actual en "
                               "la carpeta de backups"));
    if (!is_dir(plan.save_dir + "/S00"))
        plan.notes.push_back(tr("la carpeta no tiene S00: tras restaurar seguirá en modo "
                               "recuperación (no se podrá editar)"));
    return true;
}

bool plan_zip(RestorePlan& plan, std::string& error) {
    const std::string& save = plan.save_dir;
    if (base_name(save).empty() || base_name(save).back() == ':' || parent_dir(save).empty()) {
        error = trf("no se puede restaurar un ZIP sobre {0} (hace falta una carpeta con nombre)",
                    {save});
        return false;
    }
    if (inside(lower_ascii(normalize_save_folder(plan.source)), lower_ascii(save))) {
        error = tr("el ZIP está dentro de la carpeta del save; muévelo a la carpeta de backups");
        return false;
    }
    std::string zip_error;
    if (!zip_verify(plan.source, zip_error)) {
        error = trf("el ZIP no es válido: {0}", {zip_error});
        return false;
    }
    std::vector<ZipEntryInfo> entries;
    if (!zip_list(plan.source, entries, zip_error)) {
        error = trf("el ZIP no es válido: {0}", {zip_error});
        return false;
    }
    std::set<std::string> seen;
    std::set<std::string> zip_dirs;  // every directory entry, as stored
    bool has_manifest_entry = false, has_s00 = false;
    int ignored = 0, skipped_temp = 0;
    std::string common_entry;
    for (const ZipEntryInfo& entry : entries) {
        if (!zip_safe_name(entry.name)) {
            error = trf("ruta insegura en el ZIP: {0}; no se toca nada", {entry.name});
            return false;
        }
        std::string key = lower_ascii(entry.name);
        while (!key.empty() && key.back() == '/') key.pop_back();
        if (!seen.insert(key).second) {
            error = trf("entrada duplicada en el ZIP: {0}; no se toca nada", {entry.name});
            return false;
        }
        if (entry.dir && entry.size != 0) {
            error = trf("directorio con datos en el ZIP: {0}", {entry.name});
            return false;
        }
        if (entry.dir) zip_dirs.insert(entry.name);
        if (entry.name == kBackupManifest) {
            has_manifest_entry = true;
            continue;
        }
        const std::string top =
            entry.dir ? lower_ascii(key.substr(0, key.find('/'))) : top_part(entry.name);
        if (!is_save_part(top)) {
            ++ignored;
            continue;
        }
        if (top == "s00") has_s00 = true;
        if (entry.dir) {
            plan.folders.push_back(entry.name.substr(0, entry.name.size() - 1));
            continue;
        }
        if (temp_name(base_name(entry.name))) {
            ++skipped_temp;
            continue;
        }
        if (key == "g00/cmndat.bin") common_entry = entry.name;
        plan.contents.push_back(InventoryEntry{entry.name, entry.size, entry.crc});
        plan.write_bytes += entry.size;
    }
    if (!has_s00) {
        error = tr("el ZIP no contiene S00 (no parece un backup de save); no se toca nada");
        return false;
    }
    if (common_entry.empty()) {
        error = tr("el ZIP no contiene G00/CMNDAT.BIN; no se toca nada");
        return false;
    }
    std::vector<uint8_t> common;
    if (!zip_read_entry(plan.source, common_entry, common, zip_error, kMaxCommonBytes)) {
        error = trf("no se pudo leer G00/CMNDAT.BIN del ZIP: {0}", {zip_error});
        return false;
    }
    uint32_t version = 0;
    std::string load_error;
    if (!save_validate_bytes(common, version, load_error)) {
        error = trf("el CMNDAT.BIN del ZIP no es válido ({0}); no se toca nada", {load_error});
        return false;
    }
    plan.backup_version = save_version_text(version);
    plan.backup_version_raw = version;

    if (has_manifest_entry) {
        std::vector<uint8_t> raw;
        Manifest manifest;
        std::string manifest_error;
        zip_error.clear();
        if (!zip_read_entry(plan.source, kBackupManifest, raw, zip_error, kMaxManifestBytes) ||
            !parse_manifest(std::string(raw.begin(), raw.end()), manifest, manifest_error)) {
            error = trf("manifiesto ilegible: {0}",
                        {zip_error.empty() ? manifest_error : zip_error});
            return false;
        }
        if (manifest.format == kManifestFormat) {
            // The inventory must describe exactly what the ZIP holds.
            std::vector<InventoryEntry> archived;
            for (const ZipEntryInfo& entry : entries)
                if (!entry.dir && entry.name != kBackupManifest)
                    archived.push_back(InventoryEntry{entry.name, entry.size, entry.crc});
            const std::set<std::string> listed_dirs(manifest.dirs.begin(), manifest.dirs.end());
            if (!same_inventory(manifest.files, archived) ||
                listed_dirs.size() != manifest.dirs.size() || listed_dirs != zip_dirs) {
                error = tr("el manifiesto no coincide con el contenido del ZIP; no se toca nada");
                return false;
            }
            plan.has_manifest = true;
            plan.complete = manifest.complete && ignored == 0 && skipped_temp == 0;
            if (!plan.complete) plan.notes.push_back(tr("backup marcado como parcial"));
        } else {
            plan.notes.push_back(tr("manifiesto de otro formato: no se usa su inventario"));
        }
    } else {
        plan.notes.push_back(tr("ZIP sin manifiesto de PokoEdit"));
    }
    if (ignored)
        plan.notes.push_back(trf("{0} entrada(s) fuera de G00/B00/S00 no se extraen",
                                 {std::to_string(ignored)}));
    if (skipped_temp)
        plan.notes.push_back(trf("{0} entrada(s) .tmp/.old del ZIP no se extraen",
                                 {std::to_string(skipped_temp)}));

    // The save as it is now: identical (nothing to do) and what else moves.
    // Kept in the plan: the swap is refused if it changes after confirming.
    std::string scan_error;
    plan.current_scanned = scan_save(save, plan.current_files, plan.current_temps, true,
                                     scan_error, &plan.current_dirs);
    if (plan.current_scanned) {
        // Identical only when the trees match folder for folder too (an
        // extra empty folder in the save is a difference).
        std::set<std::string> want;
        for (const std::string& dir : plan.folders) want.insert(lower_ascii(dir));
        for (const InventoryEntry& item : plan.contents)
            for (std::string p = parent_dir(item.name); !p.empty(); p = parent_dir(p))
                want.insert(lower_ascii(p));
        std::set<std::string> have;
        for (const std::string& dir : plan.current_dirs) have.insert(lower_ascii(dir));
        plan.identical = plan.current_temps.empty() && want == have &&
                         same_inventory(plan.current_files, plan.contents);
    } else {
        plan.current_files.clear();
        plan.current_dirs.clear();
        plan.current_temps.clear();
        plan.notes.push_back(
            trf("no se pudo leer el save actual ({0}): se aparta entero igualmente, sin "
                "leerlo", {scan_error}));
    }
    std::string extra_error;
    if (!list_extra(save, plan.extra, extra_error)) {
        error = trf("no se puede leer la carpeta del save: {0}", {extra_error});
        return false;
    }
    if (plan.identical) {
        plan.write_bytes = 0;
        plan.needed_bytes = 0;
        plan.notes.push_back(tr("el save ya coincide con el backup: no hay nada que restaurar"));
        return true;
    }
    if (!plan.extra.empty())
        plan.notes.push_back(
            trf("también se apartan (no son G00/B00/S00): {0}", {join_list(plan.extra)}));
    if (!plan.complete)
        plan.notes.push_back(
            tr("ZIP parcial o sin inventario completo: tras el cambio, la carpeta del save "
               "solo tendrá lo que trae el ZIP y puede faltar alguna zona. Lo anterior queda "
               "entero en la carpeta -old; comprueba en Pokopia que están todas las zonas "
               "antes de borrarla"));
    plan.needed_bytes = plan.write_bytes + kSpaceMargin;
    return true;
}

// ZIP: the destination (files with size+CRC, folders, temporaries, extra
// top-level names) is still what the confirmation showed.
bool same_destination(const RestorePlan& now, const RestorePlan& confirmed) {
    return now.current_scanned == confirmed.current_scanned &&
           same_inventory(now.current_files, confirmed.current_files) &&
           now.current_dirs == confirmed.current_dirs &&
           now.current_temps == confirmed.current_temps && now.extra == confirmed.extra;
}

// Same backup, same save state as when the plan was confirmed.
bool same_plan(const RestorePlan& now, const RestorePlan& confirmed) {
    if (now.full != confirmed.full || now.save_dir != normalize_save_folder(confirmed.save_dir) ||
        now.identical != confirmed.identical || now.current_state != confirmed.current_state ||
        now.current_raw_version != confirmed.current_raw_version ||
        now.backup_version != confirmed.backup_version)
        return false;
    if (!now.full)
        return now.common_path == confirmed.common_path && now.backup_size == confirmed.backup_size &&
               now.backup_crc == confirmed.backup_crc &&
               now.current_present == confirmed.current_present &&
               now.current_size == confirmed.current_size && now.current_crc == confirmed.current_crc;
    return same_inventory(now.contents, confirmed.contents) && now.folders == confirmed.folders &&
           same_destination(now, confirmed);
}

bool run_cmndat(const RestorePlan& plan, const std::string& backup_dir, RestoreResult& result,
                std::string& error) {
    const std::string& common = plan.common_path;
    const std::string tmp = common + ".tmp";
    const std::string old = common + ".old";

    // The exact bytes that are written: read once, validated, same as planned.
    std::vector<uint8_t> bytes;
    uint32_t version = 0;
    std::string load_error;
    if (!save_validate_file(plan.source, bytes, version, load_error) ||
        bytes.size() != plan.backup_size || bytes_crc(bytes) != plan.backup_crc) {
        error = trf("el backup cambió o ya no es válido desde la confirmación{0}; no se ha "
                    "tocado nada",
                    {load_error.empty() ? std::string()
                                        : trf(" ({0})", {load_error})});
        return false;
    }
    std::vector<uint8_t> current;
    std::string read_error;
    const int state = read_bytes(common, current, read_error);
    if (state < 0 || (state == 1) != plan.current_present ||
        current.size() != plan.current_size || bytes_crc(current) != plan.current_crc) {
        error = tr("el CMNDAT.BIN del save cambió desde la confirmación; vuelve a revisar la "
                   "restauración. No se ha tocado nada");
        return false;
    }
    if (!hook("validated")) return crashed("validated", error);

    // 1. Verified copy of the current CMNDAT in the backup folder.
    if (plan.current_present) {
        std::string copy_error;
        if (!save_write_backup_copy(backup_dir, current, result.previous, copy_error)) {
            error = trf("no se pudo copiar el CMNDAT.BIN actual a los backups ({0}); no se "
                        "toca el save", {copy_error});
            return false;
        }
        log_printf("restore cmndat: previous copy %s", result.previous.c_str());
    }
    if (!hook("backup")) return crashed("backup", error);

    // 2. .tmp written and read back.
    if (exists(old)) {
        error = trf("hay un {0} pendiente; no se toca el save", {old});
        return false;
    }
    if (!write_bytes(tmp, bytes, error)) {
        error = trf("{0}; no se toca el save", {error});
        return false;
    }
    {
        std::vector<uint8_t> check;
        std::string check_error;
        if (read_bytes(tmp, check, check_error) != 1 || check != bytes) {
            io_remove(tmp.c_str());
            error = tr("el temporal no coincide con el backup validado; no se toca el save");
            return false;
        }
    }
    if (!hook("staged")) return crashed("staged", error);

    // Rollback helpers. A path is only named in a message after its bytes
    // were read back; anything unverified leaves the editor in recovery.
    auto holds = [&](const std::string& path, const std::vector<uint8_t>& want) {
        std::vector<uint8_t> got;
        std::string ignored;
        return read_bytes(path, got, ignored) == 1 && got == want;
    };
    // Moves .old back to CMNDAT.BIN and checks it holds `want`.
    auto put_back = [&](const std::vector<uint8_t>& want) {
        return plan.current_present && io_rename(old.c_str(), common.c_str()) == 0 &&
               holds(common, want);
    };
    // Where the original is now, for a failed rollback (sets recovery).
    auto lost = [&](const std::vector<uint8_t>& want) {
        result.recovery = true;
        std::string where;
        if (!plan.current_present)
            where = tr("no había CMNDAT.BIN antes de restaurar");
        else if (holds(old, want))
            where = trf("el original (verificado) está en {0}: renómbralo a CMNDAT.BIN "
                        "desde el PC", {old});
        else
            where = tr("no se pudo verificar dónde quedó el original");
        if (!result.previous.empty())
            where += trf(". Copia previa verificada: {0}", {result.previous});
        const std::string state = exists(common) ? tr("G00/CMNDAT.BIN no está verificado")
                                                 : tr("G00/CMNDAT.BIN no existe");
        log_printf("restore cmndat rollback FAILED: %s; %s", state.c_str(), where.c_str());
        return trf("{0}; {1}. Edición bloqueada (modo recuperación)", {state, where});
    };

    // 3. The current file is set aside as .old and must be what was checked.
    if (plan.current_present) {
        if (int err = io_rename(common.c_str(), old.c_str())) {
            io_remove(tmp.c_str());
            if (!holds(common, current)) {
                error = trf("no se pudo apartar CMNDAT.BIN ({0}) y {1}",
                            {errno_text(err), lost(current)});
                return false;
            }
            error = trf("no se pudo apartar CMNDAT.BIN ({0}); no se toca el save",
                    {errno_text(err)});
            return false;
        }
        std::vector<uint8_t> aside;
        std::string aside_error;
        const int aside_state = read_bytes(old, aside, aside_error);
        if (aside_state != 1 || aside != current) {
            // Whatever is there goes back; it is verified only if readable.
            bool back = false;
            if (aside_state == 1) back = put_back(aside);
            else io_rename(old.c_str(), common.c_str());
            io_remove(tmp.c_str());
            error = back
                        ? tr("el CMNDAT.BIN cambió durante la restauración; se dejó el que "
                             "había")
                        : trf("el CMNDAT.BIN cambió durante la restauración y no se pudo "
                              "devolver: {0}", {lost(aside)});
            return false;
        }
    }
    if (!hook("set_aside")) return crashed("set_aside", error);

    // 4. Promotion and comparison with the validated bytes.
    if (int err = io_rename(tmp.c_str(), common.c_str())) {
        const bool back = put_back(current);
        io_remove(tmp.c_str());
        error = trf("no se pudo colocar el CMNDAT restaurado ({0}); {1}",
                    {errno_text(err),
                     back ? std::string(tr("el original sigue en su sitio (verificado)"))
                          : lost(current)});
        return false;
    }
    if (!holds(common, bytes)) {
        // Retire the promoted file; put_back then must leave the original,
        // verified, in place (or the editor stays in recovery).
        const int removed = io_remove(common.c_str());
        const bool back = put_back(current);
        const std::string back_text =
            back ? std::string(tr("se devolvió el original (verificado)"))
                 : (removed ? trf("no se pudo retirar ({0}) y ", {errno_text(removed)})
                            : std::string()) +
                       lost(current);
        error = trf("el CMNDAT escrito no coincide con el backup; {0}", {back_text});
        return false;
    }
    if (!hook("promoted")) return crashed("promoted", error);

    // 5. The .old is only a leftover now (its bytes are in result.previous).
    if (plan.current_present) {
        if (int err = io_remove(old.c_str()))
            result.warning = trf("no se pudo borrar {0} ({1}): bórralo desde el PC; el "
                                 "próximo guardado lo archivará", {old, errno_text(err)});
    }
    result.changed = true;
    result.files = 1;
    result.status = RestoreStatus::Ok;  // the promoted bytes were read back above
    log_printf("restore cmndat OK: %s -> %s", plan.source.c_str(), common.c_str());
    return true;
}

// Unique sibling name "<base>[-n]" that does not exist (lstat ENOENT).
bool free_name(const std::string& base, std::string& out, std::string& error) {
    for (int n = 0; n < 1000; ++n) {
        const std::string candidate = base + (n ? "-" + std::to_string(n) : "");
        struct stat st{};
        if (io_lstat(candidate.c_str(), &st) == 0) continue;
        if (errno != ENOENT) {
            error = trf("no se puede consultar {0}: {1}", {candidate, errno_text(errno)});
            return false;
        }
        out = candidate;
        return true;
    }
    error = trf("no se pudo elegir un nombre libre para {0}", {base});
    return false;
}

bool run_zip(const RestorePlan& plan, RestoreResult& result, std::string& error) {
    const std::string& save = plan.save_dir;
    const std::string stamp = timestamp();

    // 1. Extract into "<save>.restored-<stamp>" (same parent, same volume).
    std::string temp;
    for (int n = 0; n < 1000 && temp.empty(); ++n) {
        const std::string candidate =
            save + ".restored-" + stamp + (n ? "-" + std::to_string(n) : "");
        if (exists(candidate)) continue;
        if (mkdir(candidate.c_str(), 0777) == 0) {
            temp = candidate;
        } else if (errno != EEXIST) {
            error = trf("no se pudo crear la carpeta temporal {0}: {1}; no se ha tocado nada",
                        {candidate, errno_text(errno)});
            return false;
        }
    }
    if (temp.empty()) {
        error = tr("no se pudo elegir un nombre para la carpeta temporal; no se ha tocado nada");
        return false;
    }
    result.temp_dir = temp;
    const std::string keep_temp =
        trf(". El save no se ha tocado; la carpeta temporal {0} se conserva (puedes "
            "borrarla)", {temp});
    if (!hook("extract")) return crashed("extract", error);

    std::set<std::string> wanted;
    auto add_parents = [&](std::string path) {
        while (!path.empty()) {
            wanted.insert(path);
            path = parent_dir(path);
        }
    };
    for (const std::string& dir : plan.folders) add_parents(dir);
    for (const InventoryEntry& item : plan.contents) add_parents(parent_dir(item.name));
    std::vector<std::string> ordered(wanted.begin(), wanted.end());
    std::sort(ordered.begin(), ordered.end(), [](const std::string& a, const std::string& b) {
        const auto da = std::count(a.begin(), a.end(), '/');
        const auto db = std::count(b.begin(), b.end(), '/');
        return da != db ? da < db : a < b;
    });
    for (const std::string& dir : ordered) {
        const std::string path = temp + "/" + dir;
        if (mkdir(path.c_str(), 0777) != 0 && !is_dir(path)) {
            error = trf("no se pudo crear {0}: {1}{2}", {path, errno_text(errno), keep_temp});
            return false;
        }
    }
    std::vector<std::pair<std::string, std::string>> items;
    for (const InventoryEntry& item : plan.contents)
        items.emplace_back(item.name, temp + "/" + item.name);
    std::vector<std::string> created;
    std::string zip_error;
    if (!zip_extract_entries(plan.source, items, created, zip_error)) {
        error = trf("no se pudo extraer el ZIP ({0}){1}", {zip_error, keep_temp});
        return false;
    }
    // The extracted folder must hold exactly the backup and be a loadable save.
    {
        std::vector<InventoryEntry> got;
        std::vector<std::string> temps;
        std::string scan_error;
        if (!scan_save(temp, got, temps, true, scan_error)) {
            error = trf("no se pudo comprobar la copia extraída ({0}){1}", {scan_error, keep_temp});
            return false;
        }
        std::vector<std::string> changed = inventory_changes(plan.contents, got);
        changed.insert(changed.end(), temps.begin(), temps.end());
        for (const std::string& dir : plan.folders)
            if (!is_dir(temp + "/" + dir)) changed.push_back(trf("{0}/ (falta)", {dir}));
        std::vector<uint8_t> common;
        uint32_t version = 0;
        std::string common_error;
        if (!save_validate_file(temp + "/G00/CMNDAT.BIN", common, version, common_error))
            changed.push_back(trf("G00/CMNDAT.BIN ({0})", {common_error}));
        if (!is_dir(temp + "/S00")) changed.push_back(tr("S00/ (falta)"));
        if (!changed.empty()) {
            error = trf("la copia extraída no coincide con el ZIP ({0}){1}",
                    {join_list(changed), keep_temp});
            return false;
        }
    }
    if (!hook("extracted")) return crashed("extracted", error);

    // The destination must still be what the confirmation showed (files with
    // size+CRC, folders, temporaries and extra names): a zone the game wrote
    // during the extraction must not go to -old unseen.
    {
        RestorePlan now;
        std::string scan_error, extra_error;
        now.current_scanned = scan_save(save, now.current_files, now.current_temps, true,
                                        scan_error, &now.current_dirs);
        if (!now.current_scanned) {
            now.current_files.clear();
            now.current_dirs.clear();
            now.current_temps.clear();
        }
        if (!list_extra(save, now.extra, extra_error) || !same_destination(now, plan)) {
            error = trf("el save cambió desde la confirmación ({0}); no se ha cambiado nada. "
                        "Vuelve a revisar la restauración{1}",
                        {extra_error.empty() ? std::string(tr("contenido distinto")) : extra_error,
                         keep_temp});
            return false;
        }
    }

    // 2. The current save becomes "<save>-old-<stamp>".
    std::string old;
    std::string name_error;
    if (!free_name(save + "-old-" + stamp, old, name_error)) {
        error = trf("{0}{1}", {name_error, keep_temp});
        return false;
    }
    if (!hook("rename_old")) return crashed("rename_old", error);
    if (int err = io_rename(save.c_str(), old.c_str())) {
        error = trf("no se pudo renombrar el save actual a {0} ({1}){2}",
                    {old, errno_text(err), keep_temp});
        return false;
    }
    result.previous = old;
    log_printf("restore zip: %s -> %s", save.c_str(), old.c_str());
    if (!hook("rename_new")) return crashed("rename_new", error);

    // 3. The extracted folder becomes the save; on failure the old one goes back.
    if (int err = io_rename(temp.c_str(), save.c_str())) {
        if (io_rename(old.c_str(), save.c_str()) == 0) {
            result.previous.clear();
            error = trf("no se pudo poner la copia restaurada en {0} ({1}); se devolvió el "
                        "save original a su sitio. La carpeta temporal {2} se conserva "
                        "(puedes borrarla)", {save, errno_text(err), temp});
        } else {
            result.save_missing = true;
            result.recovery = true;
            error = trf("no se pudo poner la copia restaurada en {0} ({1}) ni devolver el "
                        "original. Ahora NO hay save en {2}: el original está en {3} y la "
                        "copia restaurada en {4}. Renombra una de las dos a {5} desde el PC",
                        {save, errno_text(err), save, old, temp, base_name(save)});
        }
        log_printf("restore zip FAILED: %s", error.c_str());
        return false;
    }
    result.temp_dir.clear();
    result.changed = true;
    result.files = static_cast<int>(plan.contents.size());
    log_printf("restore zip: %s -> %s", temp.c_str(), save.c_str());

    if (!hook("verify")) return crashed("verify", error);

    // Final read-back (nothing is changed whatever it says). Only a complete
    // match (files, folders, no temporaries, valid CMNDAT) is Ok; otherwise
    // the folder WAS replaced but its integrity is not confirmed.
    std::vector<InventoryEntry> now;
    std::vector<std::string> temps, dirs;
    std::string scan_error;
    std::vector<std::string> problems;
    if (!scan_save(save, now, temps, true, scan_error, &dirs)) {
        problems.push_back(scan_error);
    } else {
        problems = inventory_changes(plan.contents, now);
        problems.insert(problems.end(), temps.begin(), temps.end());
        std::set<std::string> have;
        for (const std::string& dir : dirs) have.insert(lower_ascii(dir));
        for (const std::string& dir : plan.folders)
            if (!have.count(lower_ascii(dir))) problems.push_back(trf("{0}/ (falta)", {dir}));
        std::vector<uint8_t> common;
        uint32_t version = 0;
        std::string common_error;
        if (!save_validate_file(save + "/G00/CMNDAT.BIN", common, version, common_error))
            problems.push_back(trf("G00/CMNDAT.BIN ({0})", {common_error}));
    }
    if (problems.empty()) {
        result.status = RestoreStatus::Ok;
    } else {
        result.status = RestoreStatus::Warning;
        result.warning =
            trf("la carpeta se sustituyó, pero su integridad NO está confirmada ({0}). El "
                "save anterior sigue en {1}: no lo borres", {join_list(problems), old});
        log_printf("restore zip UNVERIFIED: %s", result.warning.c_str());
    }
    if (!hook("done")) return crashed("done", error);
    return true;
}

}  // namespace

bool plan_restore(const std::string& backup_path, bool full, const std::string& save_dir,
                  RestorePlan& plan, std::string& error) {
    plan = RestorePlan{};
    error.clear();
    plan.source = backup_path;
    plan.full = full;
    plan.save_dir = normalize_save_folder(save_dir);
    if (!is_dir(plan.save_dir)) {
        error = trf("la carpeta del save no existe: {0}", {plan.save_dir});
        return false;
    }
    plan.common_path = plan.save_dir + "/G00/CMNDAT.BIN";
    plan.current_state =
        classify_common(plan.common_path, plan.current_raw_version, plan.current_state_text);
    if (plan.current_state == CurrentCommon::Valid) {
        plan.current_version = plan.current_state_text;
    } else if (plan.current_state != CurrentCommon::Absent) {
        plan.notes.push_back(
            trf("CMNDAT.BIN actual: {0} ({1}); para reemplazarlo hay que confirmarlo con X",
                {current_common_text(plan.current_state), plan.current_state_text}));
    }
    if (!(full ? plan_zip(plan, error) : plan_cmndat(plan, error))) return false;
    // Consent (X) is needed to replace a CMNDAT of another version or one
    // that cannot be identified; an absent one is simply created.
    plan.version_mismatch =
        !plan.identical &&
        ((plan.current_state == CurrentCommon::Valid && plan.current_version != plan.backup_version) ||
         plan.current_state == CurrentCommon::Unreadable ||
         plan.current_state == CurrentCommon::Corrupt ||
         plan.current_state == CurrentCommon::UnknownVersion);
    return true;
}

bool execute_restore(const RestorePlan& confirmed, const std::string& backup_dir,
                     const RestoreOptions& options, RestoreResult& result, std::string& error) {
    result = RestoreResult{};
    error.clear();
    const std::string save = normalize_save_folder(confirmed.save_dir);
    const LegacyJournal legacy = legacy_journal_check(backup_dir);
    if (legacy_journal_blocks(legacy, save)) {
        error = legacy_block_text(legacy);
        return false;
    }
    RestorePlan plan;
    if (!plan_restore(confirmed.source, confirmed.full, save, plan, error)) return false;
    if (!same_plan(plan, confirmed)) {
        error = tr("el backup o el save cambiaron desde la confirmación; vuelve a revisar la "
                   "restauración. No se ha tocado nada");
        return false;
    }
    if (plan.identical) {
        result.status = RestoreStatus::Ok;
        result.warning = tr("el save ya coincide con el backup: no se ha escrito nada");
        log_printf("restore no-op: %s already matches %s", save.c_str(), plan.source.c_str());
        return true;
    }
    if (plan.version_mismatch && !options.allow_version_change) {
        if (plan.current_state == CurrentCommon::Valid)
            error = trf("el backup es de otra versión del save ({0}) que la partida actual "
                        "({1}); confirma el cambio de versión. No se ha tocado nada",
                        {plan.backup_version, plan.current_version});
        else
            error = trf("el CMNDAT.BIN actual no se puede identificar ({0}: {1}); confirma "
                        "con X que quieres reemplazarlo. No se ha tocado nada",
                        {current_common_text(plan.current_state), plan.current_state_text});
        return false;
    }
    uint64_t free_bytes = 0;
    std::string volume = plan.full ? parent_dir(save) : save;
    if (!volume.empty() && volume.back() == ':') volume += "/";
    if (disk_free_bytes(volume, free_bytes) && free_bytes < plan.needed_bytes) {
        error = trf("espacio libre insuficiente: hacen falta {0} B y quedan {1} B. No se ha "
                    "tocado nada", {std::to_string(plan.needed_bytes), std::to_string(free_bytes)});
        return false;
    }
    log_printf("restore start: %s -> %s (%s)", plan.source.c_str(), save.c_str(),
               plan.full ? "zip" : "cmndat");
    return plan.full ? run_zip(plan, result, error) : run_cmndat(plan, backup_dir, result, error);
}

bool restore_full_zip(const std::string& zip_path, const std::string& save_dir,
                      const std::string& backup_dir, RestoreResult& result,
                      std::string& error, const RestoreOptions& options) {
    result = RestoreResult{};
    RestorePlan plan;
    if (!plan_restore(zip_path, true, save_dir, plan, error)) return false;
    return execute_restore(plan, backup_dir, options, result, error);
}

bool restore_cmndat(const std::string& bin_path, const std::string& save_dir,
                    const std::string& backup_dir, RestoreResult& result,
                    std::string& error, const RestoreOptions& options) {
    result = RestoreResult{};
    RestorePlan plan;
    if (!plan_restore(bin_path, false, save_dir, plan, error)) return false;
    return execute_restore(plan, backup_dir, options, result, error);
}
