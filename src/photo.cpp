#include "photo.hpp"

#include "fsio.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <new>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

namespace {
constexpr uint32_t kMagic = 0x31227687;

constexpr uint32_t kKind = 0x40001;
// A 3.0.0 SCSHDAT can hold 322 photos; JPEGs barely compress, so a full
// file can exceed 64 MiB. 128 MiB leaves room for the 82,7 MiB payload.
constexpr size_t kMaxFile = 128u * 1024 * 1024;
constexpr size_t kChunk = 64u * 1024;

// Decompressed SCSHDAT.BIN layouts.
//   2.0.1: 187 sizes (u32), 187 entries (26 B), u64 pool length, 187 * 256.000
//          pool, two u64 trailers and a 256.001-byte tail.
//   3.0.0: two banks. Bank 0: 187 sizes, 187 records of 234 B (26-byte entry
//          + 208 B of decoration), pool length at 76.636, 187 * 256.000 pool.
//          Then the special RocketHouse image, m_bDataInitialized and bank 1:
//          135 sizes at 0xADDA, 135 records at 0xAFF6, u64 length 34.560.000
//          at 0x2DF8B75 and a 135 * 256.000 pool at 0x2DF8B7D. A logical photo
//          slot is 0..186 in bank 0 and 187..321 in bank 1.
struct PhotoLayout {
    uint32_t version;
    size_t data_size;
    int primary_count;
    int secondary_count;
    size_t entry_stride;
    size_t primary_metadata;
    size_t primary_pool_start;
    size_t primary_pool_length;
    size_t primary_length_offset;
    size_t secondary_metadata;
    size_t secondary_pool_start;
    size_t secondary_pool_length;
    size_t secondary_length_offset;
    int max_slot_count;
};

constexpr PhotoLayout kPhotoLayouts[] = {
    {kPhotoVersion201, 0x2DE7603, 187, 0, 26, 748, 5618, 187u * 256000u, 5610, 0, 0, 0,
     0, 187},
    {kPhotoVersion300, 0x4EEE37D, 187, 135, 234, 748, 76644, 187u * 256000u, 76636,
     45046, 48204669, 135u * 256000u, 48204661, 322},
};

const PhotoLayout* photo_layout(uint32_t version) {
    for (const PhotoLayout& layout : kPhotoLayouts)
        if (layout.version == version) return &layout;
    return nullptr;
}

uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
void write_u32(uint8_t* p, uint32_t value) {
    p[0] = static_cast<uint8_t>(value);
    p[1] = static_cast<uint8_t>(value >> 8);
    p[2] = static_cast<uint8_t>(value >> 16);
    p[3] = static_cast<uint8_t>(value >> 24);
}
int32_t read_i32(const uint8_t* p) { return static_cast<int32_t>(read_u32(p)); }
uint64_t read_u64(const uint8_t* p) {
    return static_cast<uint64_t>(read_u32(p)) | (static_cast<uint64_t>(read_u32(p + 4)) << 32);
}

constexpr uint64_t kFnvOffset = 1469598103934665603ULL;

uint64_t fnv1a_update(uint64_t hash, const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

uint64_t fnv1a(const std::vector<uint8_t>& data) {
    return fnv1a_update(kFnvOffset, data.data(), data.size());
}

std::string errno_text(int err) {
    return std::string(std::strerror(err)) + " (errno " + std::to_string(err) + ")";
}

bool read_file(const std::string& path, std::vector<uint8_t>& out, std::string& error) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        error = trf("no se puede posicionar en {0}", {path});
        return false;
    }
    long size = std::ftell(file);
    if (size <= 0) {
        std::fclose(file);
        error = trf("fichero vacío: {0}", {path});
        return false;
    }
    if (size > static_cast<long>(kMaxFile)) {
        std::fclose(file);
        error = trf("fichero demasiado grande: {0}", {path});
        return false;
    }
    std::rewind(file);
    out.resize(static_cast<size_t>(size));
    size_t read = std::fread(out.data(), 1, out.size(), file);
    int close_rc = std::fclose(file);
    if (read != out.size() || close_rc != 0) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    return true;
}

// --- Tri-state existence -------------------------------------------------
// A path is missing only on ENOENT/ENOTDIR. Any other error (EIO...) is
// "unknown" and must stop the writer before it renames or removes anything:
// treating it as absent once replaced a different .old and deleted it.
enum class FileState { Missing, Present, Unknown };

struct Probe {
    FileState state = FileState::Missing;
    struct stat info {};
    std::string error;
};

Probe probe_file(const std::string& path) {
    Probe probe;
    struct stat info {};
    if (io_lstat(path.c_str(), &info) == 0) {
        probe.state = FileState::Present;
        probe.info = info;
        return probe;
    }
    const int err = errno ? errno : EIO;
    if (err == ENOENT || err == ENOTDIR) {
        probe.state = FileState::Missing;
        return probe;
    }
    probe.state = FileState::Unknown;
    probe.error = trf("no se pudo consultar {0}: {1}", {path, errno_text(err)});
    return probe;
}

// --- Fingerprints --------------------------------------------------------

struct Fingerprint {
    uint64_t hash = 0;
    size_t size = 0;
};

// Size + FNV-1a of a whole file, read in 64 KiB chunks (no full copy).
bool fingerprint_file(const std::string& path, Fingerprint& out, std::string& error) {
    out = Fingerprint{};
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = trf("no se puede abrir {0}: {1}", {path, errno_text(errno ? errno : EIO)});
        return false;
    }
    std::vector<uint8_t> chunk(kChunk);
    uint64_t hash = kFnvOffset;
    size_t total = 0;
    bool ok = true;
    for (;;) {
        const size_t got = std::fread(chunk.data(), 1, chunk.size(), file);
        if (got == 0) {
            if (std::ferror(file)) {
                error = trf("lectura incompleta de {0}", {path});
                ok = false;
            }
            break;
        }
        hash = fnv1a_update(hash, chunk.data(), got);
        total += got;
        if (total > kMaxFile) {
            error = trf("fichero demasiado grande: {0}", {path});
            ok = false;
            break;
        }
    }
    if (std::fclose(file) != 0 && ok) {
        error = trf("lectura incompleta de {0}", {path});
        ok = false;
    }
    if (!ok) return false;
    out.hash = hash;
    out.size = total;
    return true;
}

// False when the file differs (error stays empty) or cannot be read (error
// set): callers tell a changed file from an I/O error.
bool file_matches(const std::string& path, uint64_t hash, size_t size, std::string& error) {
    error.clear();
    Fingerprint actual;
    if (!fingerprint_file(path, actual, error)) return false;
    return actual.size == size && actual.hash == hash;
}

// Compares a file with known bytes in 64 KiB chunks: no second full copy of
// a compressed output. False + empty error when the bytes differ.
bool file_equals(const std::string& path, const uint8_t* data, size_t size, std::string& error) {
    error.clear();
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = trf("no se puede abrir {0}: {1}", {path, errno_text(errno ? errno : EIO)});
        return false;
    }
    struct stat info {};
    if (fstat(fileno(file), &info) != 0) {
        std::fclose(file);
        error = trf("no se pudo consultar {0}", {path});
        return false;
    }
    if (!S_ISREG(info.st_mode) || static_cast<size_t>(info.st_size) != size) {
        std::fclose(file);
        return false;
    }
    std::vector<uint8_t> chunk(kChunk);
    size_t offset = 0;
    bool same = true;
    while (offset < size) {
        const size_t want = std::min(chunk.size(), size - offset);
        const size_t got = std::fread(chunk.data(), 1, want, file);
        if (got != want) {
            error = trf("lectura incompleta de {0}", {path});
            same = false;
            break;
        }
        if (std::memcmp(chunk.data(), data + offset, want) != 0) {
            same = false;
            break;
        }
        offset += want;
    }
    if (std::fclose(file) != 0 && same) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    return same;
}

// Writes, flushes, fsyncs and closes an open stream. Any real error (EIO,
// ENOSPC...) fails; fsync "not supported" is accepted by io_sync.
bool finish_write(FILE* file, const std::string& path, const uint8_t* data, size_t size,
                  std::string& error) {
    const bool written = io_fwrite(data, size, file) == size;
    const int write_err = written ? 0 : (errno ? errno : EIO);
    const int sync_err = io_sync(file);
    const int close_err = io_close(file);
    if (written && !sync_err && !close_err) return true;
    const int err = write_err ? write_err : sync_err ? sync_err : close_err;
    error = trf("escritura incompleta en {0}: {1}", {path, errno_text(err)});
    return false;
}

// Plain create/truncate (the .tmp of a save). A failed file is removed.
bool write_file(const std::string& path, const uint8_t* data, size_t size, std::string& error) {
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        error = trf("no se puede escribir {0}: {1}", {path, errno_text(errno ? errno : EIO)});
        return false;
    }
    if (!finish_write(file, path, data, size, error)) {
        io_remove(path.c_str());
        return false;
    }
    return true;
}

// The photo journal needs a real barrier: unlike write_file(), an fsync the
// platform does not support is a failure here, not a silent success.
bool write_journal_file(const std::string& path, const char* text, size_t size,
                        std::string& error) {
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        error = trf("no se puede escribir {0}: {1}", {path, errno_text(errno ? errno : EIO)});
        return false;
    }
    const bool written = std::fwrite(text, 1, size, file) == size;
    const int sync_err = written ? io_sync_strict(file) : (errno ? errno : EIO);
    const int close_err = std::fclose(file);
    if (!written || sync_err || close_err) {
        io_remove(path.c_str());
        const int err = sync_err ? sync_err : close_err ? close_err : EIO;
        error = trf("no se pudo sincronizar {0}: {1}", {path, errno_text(err)});
        return false;
    }
    std::vector<uint8_t> check;
    std::string read_error;
    if (!read_file(path, check, read_error) || check.size() != size ||
        std::memcmp(check.data(), text, size) != 0) {
        io_remove(path.c_str());
        error = trf("el journal no se pudo verificar: {0}",
                    {read_error.empty() ? tr("los bytes no coinciden") : read_error});
        return false;
    }
    return true;
}

// Best effort on platforms that cannot open/sync a directory (the .tmp
// fallback still blocks), but a real I/O error stops the journal publication.
bool sync_dir_checked(const std::string& dir, std::string& error) {
    const int err = io_sync_dir(dir.c_str());
    if (err == 0) return true;
    if (io_unsupported(err) || err == EACCES || err == EISDIR || err == EPERM) return true;
    error = trf("no se pudo sincronizar {0}: {1}", {dir, errno_text(err)});
    return false;
}

bool make_dirs(const std::string& path) {
    std::string current;
    for (size_t i = 0; i < path.size(); ++i) {
        current.push_back(path[i]);
        if (path[i] == '/' && current.size() > 1) {
            mkdir(current.c_str(), 0777);
        }
    }
    mkdir(path.c_str(), 0777);
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string timestamp() {
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}

// Compresses raw at level 9, appending the stream after a zeroed 0x40-byte
// header placeholder. Streaming keeps the peak at roughly one compressed
// copy instead of compressBound (~the whole payload, 48/82.7 MB).
bool compress_raw(const std::vector<uint8_t>& raw, std::vector<uint8_t>& out,
                  size_t& length, std::string& error) {
    out.assign(kPhotoHeaderSize, 0);
    out.reserve(kPhotoHeaderSize + raw.size() / 4);
    z_stream zs{};
    if (deflateInit(&zs, Z_BEST_COMPRESSION) != Z_OK) {
        error = tr("zlib no pudo inicializarse");
        return false;
    }
    zs.next_in = const_cast<Bytef*>(raw.data());
    zs.avail_in = static_cast<uInt>(raw.size());
    std::vector<uint8_t> chunk(64 * 1024);
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        zs.next_out = chunk.data();
        zs.avail_out = static_cast<uInt>(chunk.size());
        ret = deflate(&zs, Z_FINISH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            deflateEnd(&zs);
            out.clear();
            error = tr("no se pudo comprimir SCSHDAT");
            return false;
        }
        const size_t made = chunk.size() - zs.avail_out;
        out.insert(out.end(), chunk.data(), chunk.data() + made);
    }
    deflateEnd(&zs);
    length = out.size();
    return true;
}

// Decompresses file's active payload and compares it with raw, in chunks:
// no second copy of the full payload. Also re-checks magic, version, kind and
// length, like SaveFolder.ExportFiles does through Read.
bool verify_bytes(const std::vector<uint8_t>& file, const std::vector<uint8_t>& raw,
                  std::string& error) {
    if (file.size() < kPhotoHeaderSize) {
        error = tr("el SCSHDAT serializado es demasiado pequeño");
        return false;
    }
    if (read_u32(file.data()) != kMagic ||
        photo_layout(read_u32(file.data() + 4)) == nullptr ||
        read_u32(file.data() + 8) != kKind) {
        error = tr("el SCSHDAT serializado tiene una cabecera incorrecta");
        return false;
    }
    const int32_t length = read_i32(file.data() + 0x10);
    if (length <= static_cast<int32_t>(kPhotoHeaderSize) ||
        static_cast<size_t>(length) > file.size()) {
        error = tr("el SCSHDAT serializado tiene una longitud incorrecta");
        return false;
    }
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) {
        error = tr("zlib no pudo inicializarse");
        return false;
    }
    zs.next_in = const_cast<Bytef*>(file.data() + kPhotoHeaderSize);
    zs.avail_in = static_cast<uInt>(length - kPhotoHeaderSize);
    std::vector<uint8_t> chunk(64 * 1024);
    size_t offset = 0;
    bool ok = true;
    for (;;) {
        zs.next_out = chunk.data();
        zs.avail_out = static_cast<uInt>(chunk.size());
        const int ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            ok = false;
            break;
        }
        const size_t made = chunk.size() - zs.avail_out;
        if (offset + made > raw.size() ||
            (made != 0 && std::memcmp(raw.data() + offset, chunk.data(), made) != 0)) {
            ok = false;
            break;
        }
        offset += made;
        if (ret == Z_STREAM_END) break;
        if (made == 0 && zs.avail_in == 0) {
            ok = false;  // truncated stream
            break;
        }
    }
    const uLong used = zs.total_in;
    inflateEnd(&zs);
    if (!ok || offset != raw.size() || used != static_cast<uLong>(length - kPhotoHeaderSize)) {
        error = tr("el payload serializado no coincide con el original");
        return false;
    }
    return true;
}

std::string parent_dir(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

// Newest SCSHDAT-*.BIN names under dir (timestamp names sort by time).
std::vector<std::string> newest_backups(const std::string& dir, size_t max) {
    std::vector<std::string> names;
    DIR* handle = opendir(dir.c_str());
    if (!handle) return names;
    while (struct dirent* entry = readdir(handle)) {
        const std::string name = entry->d_name;
        if (name.size() < 8 + 1 + 4) continue;
        if (name.compare(0, 8, "SCSHDAT-") != 0) continue;
        if (name.compare(name.size() - 4, 4, ".BIN") != 0) continue;
        names.push_back(name);
    }
    closedir(handle);
    std::sort(names.begin(), names.end(),
              [](const std::string& a, const std::string& b) { return a > b; });
    if (names.size() > max) names.resize(max);
    std::vector<std::string> paths;
    paths.reserve(names.size());
    for (const std::string& name : names) paths.push_back(dir + "/" + name);
    return paths;
}

// True when the .old at `path` is a copy this program made and may retire: the
// current file (already in this save's verified backup), the backup recorded
// by the previous save, or one of the newest backups in backup_dir (max 5).
// `error` is set only when the .old cannot be read; false with an empty error
// means "unknown copy: keep it".
bool old_is_retirable(const std::string& path, uint64_t current_hash, size_t current_size,
                      const std::string& last_backup, const std::string& backup_dir,
                      std::string& error) {
    error.clear();
    Fingerprint old_fp;
    if (!fingerprint_file(path, old_fp, error)) return false;
    if (old_fp.size == current_size && old_fp.hash == current_hash) return true;
    if (!last_backup.empty()) {
        Fingerprint expected;
        std::string ignored;
        if (fingerprint_file(last_backup, expected, ignored) && expected.size == old_fp.size &&
            expected.hash == old_fp.hash)
            return true;
    }
    if (!backup_dir.empty()) {
        for (const std::string& candidate : newest_backups(backup_dir, 5)) {
            Fingerprint expected;
            std::string ignored;
            if (fingerprint_file(candidate, expected, ignored) &&
                expected.size == old_fp.size && expected.hash == old_fp.hash)
                return true;
        }
    }
    return false;
}

std::string unknown_state_text(const std::string& path, const std::string& previous,
                               const std::string& temp, const std::string& backup,
                               const std::string& detail) {
    std::string text =
        trf("estado de SCSHDAT.BIN sin confirmar: {0}. Comprueba desde el PC estas rutas: "
            "principal {1}, apartado {2}, temporal {3}", {detail, path, previous, temp});
    if (!backup.empty()) text += trf(", backup verificado {0}", {backup});
    text += tr(". No borres ninguna: alguna puede ser la única copia buena. Después vuelve a "
               "abrir SCSHDAT.BIN");
    return text;
}

// Puts the set-aside previous file back at `path`. Succeeds only when the
// rename works AND the file at `path` is byte-identical (size + FNV-1a) to the
// expected bytes: only then may the caller say the original was restored.
bool restore_original(const std::string& path, const std::string& previous, uint64_t hash,
                      size_t size, std::string& detail) {
    if (int err = io_rename(previous.c_str(), path.c_str())) {
        detail = trf("no se pudo renombrar de vuelta ({0})", {errno_text(err)});
        return false;
    }
    const Probe check = probe_file(path);
    if (check.state != FileState::Present) {
        detail = trf("no se pudo confirmar {0}", {path});
        return false;
    }
    std::string cmp;
    if (!file_matches(path, hash, size, cmp)) {
        detail = cmp.empty() ? tr("los bytes restaurados no coinciden") : cmp;
        return false;
    }
    return true;
}

// Verified loose copy of a file under dir: written as "<name>.part" (never
// truncating an existing file), read back and fingerprinted, and only then
// published under its final name. Everything is streamed in 64 KiB chunks.
bool write_verified_backup_file(const std::string& dir, const std::string& source,
                                uint64_t hash, size_t size, std::string& out_path,
                                std::string& error) {
    out_path.clear();
    if (!make_dirs(dir)) {
        error = trf("no se pudo crear {0}", {dir});
        return false;
    }
    FILE* in = std::fopen(source.c_str(), "rb");
    if (!in) {
        error = trf("no se puede abrir {0}: {1}", {source, errno_text(errno ? errno : EIO)});
        return false;
    }
    const std::string base = dir + "/SCSHDAT-" + timestamp();
    std::vector<uint8_t> chunk(kChunk);
    bool done = false;
    for (int suffix = 0; suffix < 1000 && !done; ++suffix) {
        const std::string final_path = base + (suffix ? "-" + std::to_string(suffix) : "") + ".BIN";
        const std::string part = final_path + ".part";
        const Probe final_state = probe_file(final_path);
        if (final_state.state == FileState::Unknown) {
            error = final_state.error;
            std::fclose(in);
            return false;
        }
        if (final_state.state == FileState::Present) continue;
        const Probe part_state = probe_file(part);
        if (part_state.state == FileState::Unknown) {
            error = part_state.error;
            std::fclose(in);
            return false;
        }
        if (part_state.state == FileState::Present) continue;

        std::rewind(in);
        int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (fd < 0) {
            const int open_err = errno ? errno : EIO;
            // The name appeared between the check and open: try the next suffix.
            if (open_err == EEXIST) continue;
            if (!io_unsupported(open_err)) {
                error = trf("no se puede crear {0}: {1}", {part, errno_text(open_err)});
                std::fclose(in);
                return false;
            }
            // O_EXCL is not supported here; the name was free, so a plain
            // create is still safe. A write/fsync/close error is real.
            fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd < 0) {
                error = trf("no se puede crear {0}: {1}", {part, errno_text(errno ? errno : EIO)});
                std::fclose(in);
                return false;
            }
        }
        FILE* out = fdopen(fd, "wb");
        if (!out) {
            close(fd);
            io_remove(part.c_str());
            error = trf("no se puede abrir {0}", {part});
            std::fclose(in);
            return false;
        }
        bool copied = true;
        for (;;) {
            const size_t got = std::fread(chunk.data(), 1, chunk.size(), in);
            if (got == 0) {
                if (std::ferror(in)) copied = false;
                break;
            }
            if (io_fwrite(chunk.data(), got, out) != got) {
                copied = false;
                break;
            }
        }
        const int write_err = copied ? 0 : (errno ? errno : EIO);
        const int sync_err = io_sync(out);
        const int close_err = io_close(out);
        if (!copied || sync_err || close_err) {
            io_remove(part.c_str());
            const int err = write_err ? write_err : sync_err ? sync_err : close_err;
            error = trf("no se pudo escribir {0}: {1}", {part, errno_text(err)});
            std::fclose(in);
            return false;
        }
        Fingerprint actual;
        std::string check_error;
        if (!fingerprint_file(part, actual, check_error)) {
            io_remove(part.c_str());
            error = trf("no se pudo verificar el backup: {0}", {check_error});
            std::fclose(in);
            return false;
        }
        if (actual.size != size || actual.hash != hash) {
            io_remove(part.c_str());
            error = tr("SCSHDAT.BIN cambió durante la copia de seguridad; no se toca el save");
            std::fclose(in);
            return false;
        }
        const Probe published = probe_file(final_path);
        if (published.state == FileState::Unknown) {
            io_remove(part.c_str());
            error = published.error;
            std::fclose(in);
            return false;
        }
        if (published.state == FileState::Present) {
            io_remove(part.c_str());
            continue;
        }
        if (int err = io_rename(part.c_str(), final_path.c_str())) {
            io_remove(part.c_str());
            error = trf("backup verificado pero no se pudo publicar {0}: {1}",
                        {final_path, errno_text(err)});
            std::fclose(in);
            return false;
        }
        out_path = final_path;
        done = true;
    }
    std::fclose(in);
    if (!done) {
        error = tr("no se pudo crear un backup único");
        return false;
    }
    return true;
}

// Copies a file to dest (created/truncated) and checks the result against the
// expected fingerprint before returning: a short copy is never promoted.
bool copy_file_checked(const std::string& source, const std::string& dest, uint64_t hash,
                       size_t size, std::string& error) {
    FILE* in = std::fopen(source.c_str(), "rb");
    if (!in) {
        error = trf("no se puede abrir {0}: {1}", {source, errno_text(errno ? errno : EIO)});
        return false;
    }
    FILE* out = std::fopen(dest.c_str(), "wb");
    if (!out) {
        std::fclose(in);
        error = trf("no se puede escribir {0}: {1}", {dest, errno_text(errno ? errno : EIO)});
        return false;
    }
    std::vector<uint8_t> chunk(kChunk);
    bool copied = true;
    for (;;) {
        const size_t got = std::fread(chunk.data(), 1, chunk.size(), in);
        if (got == 0) {
            if (std::ferror(in)) copied = false;
            break;
        }
        if (io_fwrite(chunk.data(), got, out) != got) {
            copied = false;
            break;
        }
    }
    if (std::fclose(in) != 0) copied = false;
    const int write_err = copied ? 0 : (errno ? errno : EIO);
    const int sync_err = io_sync(out);
    const int close_err = io_close(out);
    if (!copied || sync_err || close_err) {
        io_remove(dest.c_str());
        const int err = write_err ? write_err : sync_err ? sync_err : close_err;
        error = trf("no se pudo escribir {0}: {1}", {dest, errno_text(err)});
        return false;
    }
    Fingerprint actual;
    std::string check_error;
    if (!fingerprint_file(dest, actual, check_error)) {
        io_remove(dest.c_str());
        error = trf("no se pudo verificar {0}: {1}", {dest, check_error});
        return false;
    }
    if (actual.size != size || actual.hash != hash) {
        io_remove(dest.c_str());
        error = trf("la copia en {0} no coincide con el SCSHDAT.BIN anterior", {dest});
        return false;
    }
    return true;
}
}  // namespace

std::string photo_journal_path_with_basis(const std::string& backup_dir,
                                           const std::string& save_dir, uint64_t basis) {
    uint64_t hash = basis;
    size_t length = save_dir.size();
    while (length > 1 && save_dir[length - 1] == '/') --length;
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = static_cast<unsigned char>(save_dir[i]);
        if (byte >= 'A' && byte <= 'Z') byte = static_cast<unsigned char>(byte - 'A' + 'a');
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "%s-%016llx.txt", kPhotoPairJournal,
                  static_cast<unsigned long long>(hash));
    std::string dir = backup_dir;
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    return dir + "/" + name;
}

std::string photo_journal_path(const std::string& backup_dir, const std::string& save_dir) {
    return photo_journal_path_with_basis(backup_dir, save_dir, 14695981039346656037ULL);
}

std::string photo_journal_previous_path(const std::string& backup_dir,
                                        const std::string& save_dir) {
    return photo_journal_path_with_basis(backup_dir, save_dir, 1469598103934665603ULL);
}

std::string photo_journal_legacy_path(const std::string& backup_dir) {
    std::string dir = backup_dir;
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    return dir + "/photo-pair-journal.txt";
}

JournalState photo_journal_state(const std::string& backup_dir, const std::string& save_dir,
                                 std::string& error, std::string* found) {
    error.clear();
    if (found) found->clear();
    const std::string path = photo_journal_path(backup_dir, save_dir);
    const std::string tmp = path + ".tmp";
    const std::string old = photo_journal_previous_path(backup_dir, save_dir);
    const std::string old_tmp = old + ".tmp";
    const std::string legacy = photo_journal_legacy_path(backup_dir);
    const std::string legacy_tmp = legacy + ".tmp";
    for (const std::string& candidate : {legacy, legacy_tmp, path, tmp, old, old_tmp}) {
        const Probe probe = probe_file(candidate);
        if (probe.state == FileState::Missing) continue;
        if (found) *found = candidate;
        if (probe.state == FileState::Unknown) {
            error = probe.error;
            return JournalState::Unknown;
        }
        if (!S_ISREG(probe.info.st_mode)) {
            error = trf("{0} no es un fichero normal", {candidate});
            return JournalState::Unknown;
        }
        return JournalState::Present;
    }
    return JournalState::Absent;
}

bool photo_journal_write(const std::string& backup_dir, const std::string& save_dir,
                         std::string& error) {
    error.clear();
    const std::string path = photo_journal_path(backup_dir, save_dir);
    const std::string tmp = path + ".tmp";
    const std::string old = photo_journal_previous_path(backup_dir, save_dir);
    const std::string old_tmp = old + ".tmp";
    const std::string legacy = photo_journal_legacy_path(backup_dir);
    const std::string legacy_tmp = legacy + ".tmp";
    for (const std::string& candidate : {legacy, legacy_tmp, path, tmp, old, old_tmp}) {
        const Probe probe = probe_file(candidate);
        if (probe.state != FileState::Missing) {
            if (probe.state != FileState::Present) {
                error = probe.error;
            } else if (candidate == legacy || candidate == legacy_tmp) {
                error = trf("hay un journal de fotos antiguo global ({0}): revisa todas las "
                            "carpetas y bórralo a mano desde el PC",
                            {candidate});
            } else if (candidate == old || candidate == old_tmp) {
                error = trf("hay un journal de una versión anterior para esta carpeta ({0}): "
                            "restaura el par completo y bórralo desde el PC",
                            {candidate});
            } else {
                error = trf("ya hay un journal de fotos pendiente ({0}): restaura el par "
                            "completo y bórralo desde el PC",
                            {candidate});
            }
            return false;
        }
    }
    if (!make_dirs(backup_dir)) {
        error = trf("no se puede crear {0}", {backup_dir});
        return false;
    }
    const std::string content =
        std::string("PokoEdit photo pair journal 1\nsave: ") + save_dir + "\n";
    if (!write_journal_file(tmp, content.data(), content.size(), error)) {
        error = trf("no se pudo crear el journal de fotos: {0}", {error});
        return false;
    }
    if (io_rename(tmp.c_str(), path.c_str()) != 0) {
        const int err = errno ? errno : EIO;
        io_remove(tmp.c_str());
        std::string leftover;
        if (probe_file(tmp).state != FileState::Missing) {
            leftover = trf("; queda {0}, bórralo desde el PC", {tmp});
        }
        error = trf("no se pudo publicar el journal de fotos: {0}{1}",
                    {errno_text(err), leftover});
        return false;
    }
    if (!sync_dir_checked(backup_dir, error)) {
        // Nothing has been written to SCSHDAT yet: a marker left by this
        // failure would only annoy the next save, so try to remove it.
        io_remove(path.c_str());
        io_remove(tmp.c_str());
        std::string leftover;
        if (probe_file(path).state != FileState::Missing ||
            probe_file(tmp).state != FileState::Missing) {
            leftover = tr("; el marcador sigue en la SD, bórralo desde el PC");
        }
        error = trf("no se pudo asegurar el journal de fotos: {0}{1}", {error, leftover});
        return false;
    }
    const Probe published = probe_file(path);
    if (published.state != FileState::Present) {
        io_remove(path.c_str());
        io_remove(tmp.c_str());
        error = published.state == FileState::Unknown
                    ? published.error
                    : trf("{0} no está en la SD tras crearlo", {path});
        return false;
    }
    return true;
}

bool photo_journal_remove(const std::string& backup_dir, const std::string& save_dir,
                          std::string& error) {
    error.clear();
    const std::string path = photo_journal_path(backup_dir, save_dir);
    const std::string tmp = path + ".tmp";
    for (const std::string& candidate : {path, tmp}) {
        if (io_remove(candidate.c_str()) != 0 && errno != ENOENT) {
            error = trf("no se pudo borrar {0}: {1}",
                        {candidate, errno_text(errno ? errno : EIO)});
            return false;
        }
        const Probe probe = probe_file(candidate);
        if (probe.state == FileState::Present) {
            error = trf("{0} sigue en la SD", {candidate});
            return false;
        }
        if (probe.state == FileState::Unknown) {
            error = probe.error;
            return false;
        }
    }
    return true;
}

uint64_t PhotoEntry::slot() const { return read_u64(bytes); }
bool PhotoEntry::empty() const { return slot() == UINT64_MAX; }
uint32_t PhotoEntry::op_id() const { return bytes[20]; }  // u8; +21..+23 are aspect/color
uint8_t PhotoEntry::kind() const { return bytes[25]; }
bool PhotoEntry::can_reset() const {
    return (kind() == 1 || kind() == 4) && read_u32(bytes + 16) == 0 && bytes[24] == 0;
}

bool ScreenshotSave::load(const std::string& path, std::string& error) {
    error.clear();
    if (reopen_required_) {
        loaded_ = false;
        error = tr("SCSHDAT.BIN se restauró en disco, pero la pareja sigue pendiente de "
                   "reabrir; cierra y vuelve a abrir el save completo, no solo las fotos");
        return false;
    }
    loaded_ = false;
    path_ = path;
    header_.clear();
    raw_.clear();
    original_file_.clear();
    entries_.clear();
    changed_.clear();
    warning_.clear();
    recovery_pending_ = false;
    recovery_detail_.clear();
    clear_rollback();
    leftover_backup_.clear();
    original_hash_ = 0;
    original_size_ = 0;
    std::vector<uint8_t> file;
    try {
        if (!read_file(path, file, error)) return false;
        if (!adopt_file(file, error)) return false;
        original_file_ = std::move(file);
    } catch (const std::bad_alloc&) {
        header_.clear();
        raw_.clear();
        entries_.clear();
        original_file_.clear();
        error = tr("memoria insuficiente para cargar SCSHDAT.BIN; vuelve a intentarlo");
        return false;
    }
    original_size_ = original_file_.size();
    original_hash_ = fnv1a(original_file_);
    loaded_ = true;
    return true;
}

bool ScreenshotSave::adopt_file(const std::vector<uint8_t>& file, std::string& error) {
    history_changed_ = false;
    header_.clear();
    raw_.clear();
    entries_.clear();
    if (file.size() < kPhotoHeaderSize) {
        error = tr("SCSHDAT.BIN demasiado pequeño");
        return false;
    }
    if (read_u32(file.data()) != kMagic) {
        error = tr("magia incorrecta (no es SCSHDAT.BIN de Pokopia)");
        return false;
    }
    version_ = read_u32(file.data() + 4);
    const PhotoLayout* layout = photo_layout(version_);
    if (!layout) {
        error = tr("versión de SCSHDAT no soportada");
        return false;
    }
    if (read_u32(file.data() + 8) != kKind) {
        error = tr("tipo de payload no soportado");
        return false;
    }
    const int32_t length = read_i32(file.data() + 0x10);
    if (length <= static_cast<int32_t>(kPhotoHeaderSize) ||
        static_cast<size_t>(length) > file.size()) {
        error = tr("longitud comprimida inválida");
        return false;
    }
    data_size_ = layout->data_size;
    primary_count_ = layout->primary_count;
    secondary_count_ = layout->secondary_count;
    max_slot_count_ = layout->max_slot_count;
    entry_stride_ = layout->entry_stride;
    primary_metadata_ = layout->primary_metadata;
    secondary_metadata_ = layout->secondary_metadata;
    primary_pool_start_ = layout->primary_pool_start;
    secondary_pool_start_ = layout->secondary_pool_start;
    primary_pool_length_ = layout->primary_pool_length;
    secondary_pool_length_ = layout->secondary_pool_length;
    primary_length_offset_ = layout->primary_length_offset;
    secondary_length_offset_ = layout->secondary_length_offset;

    raw_.resize(data_size_);
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) {
        raw_.clear();
        error = tr("zlib no pudo inicializarse");
        return false;
    }
    zs.next_in = const_cast<Bytef*>(file.data() + kPhotoHeaderSize);
    zs.avail_in = static_cast<uInt>(length - kPhotoHeaderSize);
    zs.next_out = raw_.data();
    zs.avail_out = static_cast<uInt>(data_size_);
    const int ret = inflate(&zs, Z_FINISH);
    const size_t produced = data_size_ - zs.avail_out;
    const uLong used = zs.total_in;
    inflateEnd(&zs);
    if (ret != Z_STREAM_END || produced != data_size_ ||
        used != static_cast<uLong>(length - kPhotoHeaderSize)) {
        raw_.clear();
        error = tr("el payload de SCSHDAT no se pudo descomprimir entero");
        return false;
    }
    // Primary bank: pool length and its two allocation trailers.
    if (read_u64(raw_.data() + primary_length_offset_) != primary_pool_length_ ||
        read_u64(raw_.data() + primary_pool_start_ + primary_pool_length_) >
            kPhotoImageSize ||
        read_u64(raw_.data() + primary_pool_start_ + primary_pool_length_ + 8) !=
            kPhotoImageSize) {
        raw_.clear();
        error = tr("la asignación de fotos no es compatible");
        return false;
    }
    // Secondary bank: its own length and pool must fit the payload.
    if (secondary_count_ > 0) {
        if (secondary_length_offset_ + 8 > data_size_ ||
            secondary_pool_start_ + secondary_pool_length_ > data_size_ ||
            read_u64(raw_.data() + secondary_length_offset_) != secondary_pool_length_) {
            raw_.clear();
            error = tr("la segunda tabla de fotos no es compatible");
            return false;
        }
    }
    entries_.resize(static_cast<size_t>(primary_count_) + secondary_count_);
    for (int i = 0; i < primary_count_; ++i) {
        entries_[i].index = i;
        entries_[i].bank = 0;
        std::memcpy(entries_[i].bytes,
                    raw_.data() + primary_metadata_ +
                        static_cast<size_t>(i) * entry_stride_,
                    kPhotoEntrySize);
    }
    for (int i = 0; i < secondary_count_; ++i) {
        const int at = primary_count_ + i;
        entries_[at].index = at;
        entries_[at].bank = 1;
        std::memcpy(entries_[at].bytes,
                    raw_.data() + secondary_metadata_ +
                        static_cast<size_t>(i) * entry_stride_,
                    kPhotoEntrySize);
    }
    for (const PhotoEntry& entry : entries_) {
        if (entry.empty()) continue;
        const uint64_t slot = entry.slot();
        const bool valid = entry.bank == 0
                               ? slot < static_cast<uint64_t>(primary_count_)
                               : slot >= static_cast<uint64_t>(primary_count_) &&
                                     slot < static_cast<uint64_t>(max_slot_count_);
        if (!valid) {
            raw_.clear();
            entries_.clear();
            error = tr("una referencia de foto apunta fuera del búfer");
            return false;
        }
    }
    header_.assign(file.begin(), file.begin() + kPhotoHeaderSize);
    return true;
}

std::vector<int> ScreenshotSave::photos_for(uint32_t op_id) const {
    std::vector<int> photos;
    if (!loaded_) return photos;
    for (const PhotoEntry& entry : entries_) {
        if (!entry.empty() && entry.op_id() == op_id) photos.push_back(entry.index);
    }
    return photos;
}

const uint8_t* ScreenshotSave::preview(uint32_t op_id, size_t& size) const {
    size = 0;
    if (!loaded_) return nullptr;
    std::vector<int> photos = photos_for(op_id);
    // Same order as GetPreview: kind 4 first, entry order kept otherwise.
    std::stable_sort(photos.begin(), photos.end(), [this](int a, int b) {
        return (entries_[a].kind() == 4) > (entries_[b].kind() == 4);
    });
    for (int index : photos) {
        const uint64_t slot = entries_[index].slot();
        const uint8_t* base = nullptr;
        size_t local = 0;
        uint32_t word = 0;
        if (slot < static_cast<uint64_t>(primary_count_)) {
            local = static_cast<size_t>(slot);
            word = read_u32(raw_.data() + local * 4);
            base = raw_.data() + primary_pool_start_;
        } else if (secondary_count_ > 0 &&
                   slot < static_cast<uint64_t>(primary_count_ + secondary_count_)) {
            local = static_cast<size_t>(slot) - static_cast<size_t>(primary_count_);
            const size_t descriptors =
                primary_metadata_ + static_cast<size_t>(primary_count_) * entry_stride_;
            word = read_u32(raw_.data() + descriptors + local * 4);
            base = raw_.data() + secondary_pool_start_;
        } else {
            continue;
        }
        const uint32_t length = word & 0x0FFFFFFF;
        if ((word >> 28) != 0 || length < 4 || length > kPhotoImageSize) continue;
        const uint8_t* data = base + local * kPhotoImageSize;
        if (data[0] == 0xFF && data[1] == 0xD8 && data[length - 2] == 0xFF &&
            data[length - 1] == 0xD9) {
            size = length;
            return data;
        }
    }
    return nullptr;
}

bool ScreenshotSave::is_completed(const uint8_t* history, int index) {
    if (!history || index < 1 || index >= kPhotoHistorySize) return false;
    return (history[index] & 1) != 0;
}

std::string ScreenshotSave::reset_error(uint32_t op_id) const {
    if (!loaded_) return tr("no hay SCSHDAT cargado");
    if (recovery_pending_) return recovery_text();
    if (op_id < 1 || op_id >= static_cast<uint32_t>(kPhotoHistorySize)) {
        return tr("Selecciona una Photo Op.");
    }
    std::vector<int> matches;
    try {
        matches = photos_for(op_id);
    } catch (const std::bad_alloc&) {
        return tr("memoria insuficiente para preparar el reinicio");
    }
    for (int index : matches) {
        const PhotoEntry& entry = entries_[index];
        if (!entry.can_reset()) return tr("Esta Photo Op tiene datos de foto no compatibles.");
        // 3.0.0 keeps 208 B of per-photo decoration after the 26 B entry. If
        // they are not zero we do not know how to clear them together with the
        // photo, so leave the whole op untouched.
        if (entry_stride_ > kPhotoEntrySize) {
            const size_t at =
                entry.bank == 0
                    ? primary_metadata_ + static_cast<size_t>(entry.index) * entry_stride_
                    : secondary_metadata_ + static_cast<size_t>(entry.index - primary_count_) *
                                               entry_stride_;
            for (size_t i = kPhotoEntrySize; i < entry_stride_; ++i)
                if (raw_[at + i] != 0)
                    return tr("Esta Photo Op tiene datos de foto no compatibles.");
        }
    }
    return std::string();
}

bool ScreenshotSave::can_reset(uint32_t op_id, const uint8_t* history) const {
    return reset_error(op_id).empty() &&
           (is_completed(history, static_cast<int>(op_id)) || !photos_for(op_id).empty());
}

bool ScreenshotSave::reset(uint32_t op_id, uint8_t* history, std::string& error) {
    error.clear();
    if (recovery_pending_) {
        error = recovery_text();
        return false;
    }
    error = reset_error(op_id);
    if (!error.empty()) return false;
    if (!history) {
        error = tr("falta el historial de Photo Ops");
        return false;
    }
    std::vector<int> photos;
    try {
        photos = photos_for(op_id);
    } catch (const std::bad_alloc&) {
        error = tr("memoria insuficiente para preparar el reinicio");
        return false;
    }
    const bool completed = is_completed(history, static_cast<int>(op_id));
    if (!completed && photos.empty()) return true;
    // Reserve the undo records before touching the first entry: a bad_alloc
    // halfway would leave a partial undo and empty entries.
    try {
        changed_.reserve(changed_.size() + photos.size());
    } catch (const std::bad_alloc&) {
        error = tr("memoria insuficiente para preparar el reinicio; no se ha cambiado nada");
        return false;
    }
    // Gather every change before touching either save file (PhotoOps.Reset).
    uint8_t empty[kPhotoEntrySize] = {};
    std::memset(empty, 0xFF, 8);
    for (int index : photos) set_entry(index, empty);
    if (completed) {
        history[op_id] = static_cast<uint8_t>(history[op_id] & ~1u);
        history_changed_ = true;
    }
    return true;
}

void ScreenshotSave::set_entry(int index, const uint8_t* data) {
    for (size_t i = 0; i < changed_.size(); ++i) {
        if (changed_[i].index != index) continue;
        std::memcpy(entries_[index].bytes, data, kPhotoEntrySize);
        if (std::memcmp(entries_[index].bytes, changed_[i].before, kPhotoEntrySize) == 0) {
            changed_.erase(changed_.begin() + static_cast<std::ptrdiff_t>(i));
        }
        return;
    }
    Changed change;
    change.index = index;
    std::memcpy(change.before, entries_[index].bytes, kPhotoEntrySize);
    std::memcpy(entries_[index].bytes, data, kPhotoEntrySize);
    if (std::memcmp(entries_[index].bytes, change.before, kPhotoEntrySize) != 0) {
        changed_.push_back(change);
    }
}

void ScreenshotSave::undo_all() {
    for (const Changed& change : changed_) {
        std::memcpy(entries_[change.index].bytes, change.before, kPhotoEntrySize);
    }
    changed_.clear();
    history_changed_ = false;
}

bool ScreenshotSave::write(std::vector<uint8_t>& out, std::string& error) {
    out.clear();
    error.clear();
    if (!loaded_) {
        error = tr("no hay SCSHDAT cargado");
        return false;
    }
    if (changed_.empty()) {
        if (original_file_.empty()) {
            error = tr("no hay copia verificada de SCSHDAT.BIN en memoria; vuelve a cargarlo");
            return false;
        }
        out = original_file_;
        return true;
    }
    try {
        // Fold every entry back into the payload, not only the changed ones: a
        // failed write/save followed by undo_all() must not leave stale reset
        // bytes in raw_ that a later write would publish.
        for (const PhotoEntry& entry : entries_) {
            const size_t at =
                entry.bank == 0
                    ? primary_metadata_ + static_cast<size_t>(entry.index) * entry_stride_
                    : secondary_metadata_ +
                          static_cast<size_t>(entry.index - primary_count_) * entry_stride_;
            std::memcpy(raw_.data() + at, entry.bytes, kPhotoEntrySize);
        }
        size_t length = 0;
        if (!compress_raw(raw_, out, length, error)) return false;
        // Keep the original file capacity when compression shrinks; the header
        // keeps the active length, exactly like PokoHex does.
        out.resize(std::max(length, original_size_), 0);
        std::memcpy(out.data(), header_.data(), kPhotoHeaderSize);
        write_u32(out.data() + 0x10, static_cast<uint32_t>(length));
        if (!verify_bytes(out, raw_, error)) {
            out.clear();
            error = tr("la verificación interna falló; no se escribe nada");
            return false;
        }
        return true;
    } catch (const std::bad_alloc&) {
        out.clear();
        error = tr("memoria insuficiente para comprimir SCSHDAT.BIN; no se escribe nada");
        return false;
    }
}

bool ScreenshotSave::save(const std::string& backup_dir, std::string& backup_path,
                          std::string& error) {
    backup_path.clear();
    warning_.clear();
    error.clear();
    if (!loaded_) {
        error = tr("no hay SCSHDAT cargado");
        return false;
    }
    if (recovery_pending_) {
        error = recovery_text();
        return false;
    }
    if (changed_.empty()) {
        // Nothing really changed: do not touch the SD copy.
        return true;
    }

    std::string previous;
    std::string temp;
    const uint64_t expected_hash = original_hash_;
    const size_t expected_size = original_size_;
    bool disk_touched = false;
    bool released = false;

    // Failure after every probe said the disk is still ours: brings back the
    // in-memory copy when it was released to keep the peak low.
    auto fail_known = [&](const std::string& message) {
        error = message;
        if (released && !ensure_original_copy()) {
            recovery_pending_ = true;
            recovery_detail_ = trf("original {0}, apartado {1}, temporal {2}",
                                   {path_, previous, temp});
            error = trf("{0}; además no se pudo releer SCSHDAT.BIN: no se guarda nada hasta "
                        "revisarlo desde el PC", {error});
        }
        return false;
    };
    // Failure with the on-disk state unconfirmed: keep every candidate file and
    // never claim nothing was written.
    auto fail_unknown = [&](const std::string& detail) {
        recovery_pending_ = true;
        recovery_detail_ = trf("original {0}, apartado {1}, temporal {2}",
                                   {path_, previous, temp});
        if (!backup_path.empty())
            recovery_detail_ += trf(", backup verificado {0}", {backup_path});
        error = unknown_state_text(path_, previous, temp, backup_path, detail);
        return false;
    };

    try {
        previous = path_ + ".old";
        temp = path_ + ".tmp";
        // No write happens before every probe below reports a known state: an
        // EIO on one of these paths never replaces or deletes another file.
        const Probe destination = probe_file(path_);
        if (destination.state == FileState::Unknown) {
            error = trf("{0}; no se toca SCSHDAT.BIN", {destination.error});
            return false;
        }
        if (destination.state == FileState::Missing) {
            error = trf("SCSHDAT.BIN no existe en {0}; no se crea uno desde aquí. "
                        "Revísalo desde el PC", {path_});
            return false;
        }
        if (!S_ISREG(destination.info.st_mode)) {
            error = trf("{0} no es un fichero normal; no se toca SCSHDAT.BIN", {path_});
            return false;
        }
        const Probe temp_probe = probe_file(temp);
        if (temp_probe.state == FileState::Unknown) {
            error = trf("{0}; no se toca SCSHDAT.BIN", {temp_probe.error});
            return false;
        }
        if (temp_probe.state == FileState::Present && !S_ISREG(temp_probe.info.st_mode)) {
            error = trf("{0} existe y no es un fichero normal; no se toca SCSHDAT.BIN. "
                        "Revísalo desde el PC", {temp});
            return false;
        }
        const Probe old_probe = probe_file(previous);
        if (old_probe.state == FileState::Unknown) {
            error = trf("{0}; no se toca SCSHDAT.BIN", {old_probe.error});
            return false;
        }
        if (old_probe.state == FileState::Present && !S_ISREG(old_probe.info.st_mode)) {
            error = trf("hay un {0} que no es un fichero normal; no se toca SCSHDAT.BIN. "
                        "Revísalo desde el PC", {previous});
            return false;
        }

        // The file must still be the one we loaded. If the game saved in the
        // meantime, writing now would discard those photos.
        std::string compare_error;
        if (!file_matches(path_, expected_hash, expected_size, compare_error)) {
            error = compare_error.empty()
                        ? tr("SCSHDAT.BIN cambió en la SD desde que lo abriste; vuelve a "
                             "cargarlo")
                        : trf("no se puede leer SCSHDAT.BIN actual: {0}", {compare_error});
            return false;
        }

        // Verified loose copy of the previous bytes, streamed from the SD file
        // (no second full copy in memory).
        if (!write_verified_backup_file(backup_dir, path_, expected_hash, expected_size,
                                      backup_path, error)) {
            return false;
        }

        // From here the file is compared by (size, FNV-1a) and restored from the
        // verified backup or the destination, so the loaded copy can go: the
        // peak stays at the payload plus one compressed output.
        released = true;
        original_file_.clear();
        original_file_.shrink_to_fit();

        std::vector<uint8_t> output;
        if (!write(output, error)) return fail_known(error);

        // Write the temporary and check it on the SD before promoting it. A
        // write, fsync or close error stops here: the save has not been touched.
        if (!write_file(temp, output.data(), output.size(), error)) {
            return fail_known(
                trf("{0}; no se toca SCSHDAT.BIN (backup en {1})", {error, backup_path}));
        }
        std::string temp_error;
        if (!file_equals(temp, output.data(), output.size(), temp_error)) {
            io_remove(temp.c_str());
            return fail_known(
                temp_error.empty()
                    ? tr("el temporal no coincide con lo verificado; no se reemplaza "
                         "SCSHDAT.BIN")
                    : trf("no se pudo releer el temporal: {0}", {temp_error}));
        }

        // A .old left by another operation is only removed when it is a copy
        // this program made (current file, its last verified backup, or a
        // recent one); anything else is valuable and blocks the save.
        if (old_probe.state == FileState::Present) {
            std::string retire_error;
            if (!old_is_retirable(previous, expected_hash, expected_size, leftover_backup_,
                                 backup_dir, retire_error)) {
                io_remove(temp.c_str());
                if (!retire_error.empty()) {
                    return fail_known(
                        trf("hay un SCSHDAT.BIN.old que no se puede leer ({0}); no se toca "
                            "SCSHDAT.BIN. Revísalo desde el PC", {retire_error}));
                }
                return fail_known(
                    tr("hay un SCSHDAT.BIN.old que no es una copia de este programa; no se "
                       "toca SCSHDAT.BIN. Revísalo desde el PC"));
            }
            if (int err = io_remove(previous.c_str())) {
                io_remove(temp.c_str());
                return fail_known(
                    trf("no se pudo retirar el .old anterior ({0}); no se toca SCSHDAT.BIN",
                        {errno_text(err)}));
            }
            const Probe after = probe_file(previous);
            if (after.state != FileState::Missing) {
                io_remove(temp.c_str());
                return fail_known(tr("no se pudo confirmar la retirada del .old anterior; "
                                     "no se toca SCSHDAT.BIN"));
            }
        }

        // Keep the previous file until the new one is verified.
        if (int err = io_rename(path_.c_str(), previous.c_str())) {
            io_remove(temp.c_str());
            return fail_known(
                trf("no se pudo apartar SCSHDAT.BIN ({0}); no se toca el save",
                    {errno_text(err)}));
        }
        disk_touched = true;
        const Probe aside = probe_file(previous);
        if (aside.state != FileState::Present) {
            std::string detail;
            if (restore_original(path_, previous, expected_hash, expected_size, detail)) {
                io_remove(temp.c_str());
                return fail_known(tr("no se pudo confirmar el .old; se restauró el original"));
            }
            return fail_unknown(trf("no se pudo confirmar el .old y {0}", {detail}));
        }
        // The set-aside file must be byte-identical to the one we fingerprinted.
        std::string aside_error;
        if (!file_matches(previous, expected_hash, expected_size, aside_error)) {
            std::string detail;
            if (restore_original(path_, previous, expected_hash, expected_size, detail)) {
                io_remove(temp.c_str());
                return fail_known(
                    tr("el save cambió durante el guardado; se restauró el original"));
            }
            return fail_unknown(trf("el save cambió durante el guardado y {0}", {detail}));
        }

        if (int err = io_rename(temp.c_str(), path_.c_str())) {
            const std::string promote_error =
                trf("no se pudo reemplazar SCSHDAT.BIN ({0})", {errno_text(err)});
            std::string detail;
            if (restore_original(path_, previous, expected_hash, expected_size, detail)) {
                io_remove(temp.c_str());
                return fail_known(trf("{0}; se restauró el original", {promote_error}));
            }
            return fail_unknown(trf("{0} y {1}", {promote_error, detail}));
        }

        // Compare the promoted file with the exact bytes we verified (header
        // included), not just the decompressed payload.
        std::string promoted_error;
        if (!file_equals(path_, output.data(), output.size(), promoted_error)) {
            std::string detail;
            if (restore_original(path_, previous, expected_hash, expected_size, detail)) {
                io_remove(temp.c_str());
                return fail_known(
                    tr("el fichero escrito no coincide; se restauró el original"));
            }
            return fail_unknown(trf("el fichero escrito no coincide y {0}", {detail}));
        }

        // The new file is verified; the .old is only a leftover now. Its bytes
        // are in the verified backup, so if it cannot be removed the next save
        // may retire it once it matches that backup.
        leftover_backup_.clear();
        bool leftover = false;
        if (io_remove(previous.c_str()) != 0) {
            leftover = true;
        } else if (probe_file(previous).state != FileState::Missing) {
            leftover = true;
        }
        if (leftover) {
            leftover_backup_ = backup_path;
            warning_ = trf("no se pudo borrar {0}: limpieza pendiente; el próximo guardado lo "
                           "retirará (copia verificada en {1})", {previous, backup_path});
        }

        previous_backup_ = backup_path;
        previous_hash_ = original_hash_;
        previous_size_ = original_size_;
        previous_entries_ = entries_;
        previous_changed_ = changed_;
        original_file_ = std::move(output);
        original_size_ = original_file_.size();
        original_hash_ = fnv1a(original_file_);
        header_.assign(original_file_.begin(), original_file_.begin() + kPhotoHeaderSize);
        changed_.clear();
        return true;
    } catch (const std::bad_alloc&) {
        if (disk_touched) {
            recovery_pending_ = true;
            recovery_detail_ = trf("original {0}, apartado {1}, temporal {2}",
                                   {path_, previous, temp});
            error = trf("memoria insuficiente durante el guardado y el estado de SCSHDAT.BIN "
                        "no está confirmado. Comprueba {0}, {1}{2} desde el PC o vuelve a "
                        "abrir SCSHDAT.BIN",
                        {previous, temp,
                         backup_path.empty() ? std::string()
                                             : trf(" y {0}", {backup_path})});
            return false;
        }
        if (released && !ensure_original_copy()) {
            recovery_pending_ = true;
            recovery_detail_ = trf("original {0}, apartado {1}, temporal {2}",
                                   {path_, previous, temp});
            error = tr("memoria insuficiente durante el guardado y no se pudo releer "
                       "SCSHDAT.BIN; revísalo desde el PC");
            return false;
        }
        error = tr("memoria insuficiente para guardar SCSHDAT.BIN; no se ha modificado nada");
        return false;
    }
}

bool ScreenshotSave::disk_unchanged(std::string& error) const {
    error.clear();
    if (!loaded_) {
        error = tr("no hay SCSHDAT cargado");
        return false;
    }
    if (recovery_pending_) {
        error = recovery_text();
        return false;
    }
    const Probe probe = probe_file(path_);
    if (probe.state == FileState::Unknown) {
        error = probe.error;
        return false;
    }
    if (probe.state == FileState::Missing) {
        error = trf("SCSHDAT.BIN no existe en {0}", {path_});
        return false;
    }
    if (!S_ISREG(probe.info.st_mode)) {
        error = trf("{0} no es un fichero normal", {path_});
        return false;
    }
    std::string compare_error;
    if (!file_matches(path_, original_hash_, original_size_, compare_error)) {
        error = compare_error.empty()
                    ? tr("SCSHDAT.BIN cambió en la SD desde que lo abriste")
                    : compare_error;
        return false;
    }
    return true;
}

bool ScreenshotSave::rollback_last_save(std::string& error) {
    // Every allocation (path suffixes included) happens inside the try: an
    // out-of-memory error must not escape before the state flags are set, or
    // handle_save could not tell whether the SD was touched.
    std::string previous;
    std::string temp;
    uint64_t before_hash = 0;
    size_t before_size = 0;
    uint64_t target_hash = 0;
    size_t target_size = 0;
    bool aux_touched = false;
    bool main_touched = false;
    bool disk_done = false;
    auto fail_unknown = [&](const std::string& detail) {
        recovery_pending_ = true;
        recovery_detail_ = trf("original {0}, apartado {1}, temporal {2}, backup "
                               "verificado {3}", {path_, previous, temp, previous_backup_});
        error = unknown_state_text(path_, previous, temp, previous_backup_, detail);
        return false;
    };

    try {
        error.clear();
        warning_.clear();
        if (!loaded_) {
            error = tr("no hay SCSHDAT cargado");
            return false;
        }
        if (recovery_pending_) {
            error = recovery_text();
            return false;
        }
        if (previous_backup_.empty()) {
            error = tr("no hay un guardado anterior que deshacer: la operación ya se confirmó o "
                       "el fichero se volvió a abrir");
            return false;
        }
        previous = path_ + ".old";
        temp = path_ + ".tmp";
        before_hash = original_hash_;  // what the save wrote
        before_size = original_size_;
        target_hash = previous_hash_;  // what must come back
        target_size = previous_size_;

        // Probes first: an unknown state never renames nor removes anything.
        const Probe destination = probe_file(path_);
        if (destination.state == FileState::Unknown) {
            error = trf("{0}; no se deshace el último guardado", {destination.error});
            return false;
        }
        if (destination.state == FileState::Missing) {
            error = trf("SCSHDAT.BIN no existe en {0}; no se deshace el último guardado. El "
                        "fichero anterior está en {1}", {path_, previous_backup_});
            return false;
        }
        if (!S_ISREG(destination.info.st_mode)) {
            error = trf("{0} no es un fichero normal; no se deshace el último guardado", {path_});
            return false;
        }
        const Probe temp_probe = probe_file(temp);
        if (temp_probe.state == FileState::Unknown) {
            error = trf("{0}; no se deshace el último guardado", {temp_probe.error});
            return false;
        }
        if (temp_probe.state == FileState::Present && !S_ISREG(temp_probe.info.st_mode)) {
            error = trf("{0} existe y no es un fichero normal; no se deshace el último guardado",
                    {temp});
            return false;
        }
        const Probe old_probe = probe_file(previous);
        if (old_probe.state == FileState::Unknown) {
            error = trf("{0}; no se deshace el último guardado", {old_probe.error});
            return false;
        }
        if (old_probe.state == FileState::Present && !S_ISREG(old_probe.info.st_mode)) {
            error = trf("hay un {0} que no es un fichero normal; no se deshace el último "
                        "guardado. Revísalo desde el PC", {previous});
            return false;
        }

        // The file being undone must still be the one on the SD.
        std::string compare_error;
        if (!file_matches(path_, before_hash, before_size, compare_error)) {
            error = compare_error.empty()
                        ? tr("SCSHDAT.BIN cambió en la SD desde que se guardó; no se deshace "
                             "el último guardado")
                        : trf("no se puede leer SCSHDAT.BIN actual: {0}", {compare_error});
            return false;
        }
        // The previous bytes must still be in the verified backup.
        if (!file_matches(previous_backup_, target_hash, target_size, compare_error)) {
            error = trf("no se encuentra la copia verificada del guardado anterior ({0}){1}; "
                        "no se toca SCSHDAT.BIN. Restáurala desde el PC",
                        {previous_backup_,
                         compare_error.empty() ? std::string()
                                               : trf(": {0}", {compare_error})});
            return false;
        }
        // A leftover .old is only retired when it is a copy this program made.
        if (old_probe.state == FileState::Present) {
            std::string retire_error;
            if (!old_is_retirable(previous, before_hash, before_size, leftover_backup_,
                                  parent_dir(previous_backup_), retire_error)) {
                if (!retire_error.empty()) {
                    error = trf("hay un SCSHDAT.BIN.old que no se puede leer ({0}); no se "
                                "deshace el último guardado. Revísalo desde el PC",
                                {retire_error});
                } else {
                    error = tr("hay un SCSHDAT.BIN.old que no es una copia de este programa; "
                               "no se deshace el último guardado. Revísalo desde el PC");
                }
                return false;
            }
            aux_touched = true;
            if (int err = io_remove(previous.c_str())) {
                error = trf("no se pudo retirar el .old anterior ({0}); no se deshace el "
                            "último guardado", {errno_text(err)});
                return false;
            }
            const Probe after = probe_file(previous);
            if (after.state != FileState::Missing) {
                error = tr("no se pudo confirmar la retirada del .old anterior; no se "
                           "deshace el último guardado");
                return false;
            }
        }

        // The temporary comes from the verified backup, chunk by chunk.
        aux_touched = true;
        if (!copy_file_checked(previous_backup_, temp, target_hash, target_size, error)) {
            error = trf("{0}; no se toca SCSHDAT.BIN", {error});
            return false;
        }

        if (int err = io_rename(path_.c_str(), previous.c_str())) {
            io_remove(temp.c_str());
            error = trf("no se pudo apartar SCSHDAT.BIN ({0}); no se deshace el último "
                        "guardado", {errno_text(err)});
            return false;
        }
        main_touched = true;
        const Probe aside = probe_file(previous);
        if (aside.state != FileState::Present) {
            std::string detail;
            if (restore_original(path_, previous, before_hash, before_size, detail)) {
                io_remove(temp.c_str());
                error = tr("no se pudo confirmar el .old; se dejó el guardado actual");
                return false;
            }
            return fail_unknown(trf("no se pudo confirmar el .old y {0}", {detail}));
        }
        std::string aside_error;
        if (!file_matches(previous, before_hash, before_size, aside_error)) {
            std::string detail;
            if (restore_original(path_, previous, before_hash, before_size, detail)) {
                io_remove(temp.c_str());
                error = tr("SCSHDAT.BIN cambió durante la operación; se dejó el guardado "
                           "actual");
                return false;
            }
            return fail_unknown(trf("el save cambió durante la operación y {0}", {detail}));
        }

        if (int err = io_rename(temp.c_str(), path_.c_str())) {
            const std::string promote_error =
                trf("no se pudo reemplazar SCSHDAT.BIN ({0})", {errno_text(err)});
            std::string detail;
            if (restore_original(path_, previous, before_hash, before_size, detail)) {
                io_remove(temp.c_str());
                error = trf("{0}; se dejó el guardado actual", {promote_error});
                return false;
            }
            return fail_unknown(trf("{0} y {1}", {promote_error, detail}));
        }

        std::string promoted_error;
        if (!file_matches(path_, target_hash, target_size, promoted_error)) {
            std::string detail;
            if (restore_original(path_, previous, before_hash, before_size, detail)) {
                error = tr("la copia restaurada no coincide; se dejó el guardado actual");
                return false;
            }
            return fail_unknown(trf("la copia restaurada no coincide y {0}", {detail}));
        }
        disk_done = true;

        // The previous file is back and verified. Its bytes are only in the
        // backup now; the .old (the undone save) can go, but never silently
        // losing it if the removal fails.
        std::string leftover_note;
        if (io_remove(previous.c_str()) != 0 ||
            probe_file(previous).state != FileState::Missing) {
            leftover_note = trf("no se pudo borrar {0}, que contiene el guardado que se "
                                "deshizo; bórralo desde el PC", {previous});
        }

        // Back to "previous file loaded + the same pending resets".
        std::vector<uint8_t> restored;
        std::string adopt_error;
        bool restored_ok = read_file(previous_backup_, restored, adopt_error);
        if (restored_ok &&
            (restored.size() != target_size || fnv1a(restored) != target_hash)) {
            restored_ok = false;
            adopt_error = tr("la copia verificada cambió entre la comprobación y la lectura");
        }
        if (!restored_ok || !adopt_file(restored, adopt_error)) {
            header_.clear();
            raw_.clear();
            entries_.clear();
            changed_.clear();
            original_file_.clear();
            clear_rollback();
            loaded_ = false;
            reopen_required_ = true;
            error = trf("se restauró SCSHDAT.BIN anterior, pero no se pudo recargar en "
                        "memoria ({0}); vuelve a abrirlo", {adopt_error});
            return false;
        }
        original_file_ = std::move(restored);
        original_hash_ = previous_hash_;
        original_size_ = previous_size_;
        entries_ = previous_entries_;
        changed_ = previous_changed_;
        clear_rollback();
        leftover_backup_.clear();
        warning_ = leftover_note;
        return true;
    } catch (const std::bad_alloc&) {
        if (disk_done) {
            header_.clear();
            raw_.clear();
            entries_.clear();
            changed_.clear();
            original_file_.clear();
            clear_rollback();
            loaded_ = false;
            reopen_required_ = true;
            recovery_pending_ = false;
            error = tr("memoria insuficiente al deshacer el guardado: SCSHDAT.BIN anterior ya "
                       "está restaurado y verificado; vuelve a abrirlo");
            return false;
        }
        if (main_touched) {
            recovery_pending_ = true;
            recovery_detail_ = trf("original {0}, apartado {1}, temporal {2}, backup "
                                   "verificado {3}", {path_, previous, temp, previous_backup_});
            error = trf("memoria insuficiente durante la operación y el estado de SCSHDAT.BIN "
                        "no está confirmado. Comprueba {0}, {1} y {2} desde el PC o vuelve "
                        "a abrir SCSHDAT.BIN", {previous, temp, previous_backup_});
            return false;
        }
        if (aux_touched) {
            error = trf("memoria insuficiente al deshacer el guardado: SCSHDAT.BIN no se ha "
                        "tocado, pero pueden quedar {0} y {1} auxiliares; revísalos desde el PC",
                        {previous, temp});
            return false;
        }
        error = tr("memoria insuficiente para deshacer el guardado; no se ha modificado nada");
        return false;
    }
}

void ScreenshotSave::forget_last_save() {
    clear_rollback();
    history_changed_ = false;
}

void ScreenshotSave::clear_rollback() {
    previous_backup_.clear();
    previous_hash_ = 0;
    previous_size_ = 0;
    previous_entries_.clear();
    previous_changed_.clear();
}

bool ScreenshotSave::ensure_original_copy() {
    if (!original_file_.empty()) return true;
    try {
        std::vector<uint8_t> file;
        std::string read_error;
        if (!read_file(path_, file, read_error)) return false;
        if (file.size() != original_size_ || fnv1a(file) != original_hash_) return false;
        original_file_ = std::move(file);
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

std::string ScreenshotSave::recovery_text() const {
    std::string text = tr("el último guardado dejó SCSHDAT.BIN en un estado desconocido; no "
                          "se guarda ni se edita hasta arreglarlo desde el PC o volver a "
                          "abrir el fichero");
    if (!recovery_detail_.empty()) text += trf(" ({0})", {recovery_detail_});
    return text;
}
