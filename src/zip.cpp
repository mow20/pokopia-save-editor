#include "zip.hpp"

#include "fsio.hpp"
#include "i18n.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <new>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kLocalSig = 0x04034b50;
constexpr uint32_t kCentralSig = 0x02014b50;
constexpr uint32_t kEndSig = 0x06054b50;
constexpr size_t kChunk = 64u * 1024u;
// Small files are deflated in memory; bigger ones are streamed as STORE.
constexpr size_t kDeflateMaxBytes = 1024u * 1024u;
// The central directory is the only part of the archive kept in RAM.
constexpr uint32_t kMaxCentralBytes = 16u * 1024u * 1024u;
// General-purpose flags we refuse: encryption (0, 6, 13) and data descriptor (3).
constexpr uint16_t kFlagEncrypted = 0x0001 | 0x0040 | 0x2000;
constexpr uint16_t kFlagDescriptor = 0x0008;

uint32_t g_max_entry_bytes = kZipDefaultMaxEntryBytes;
uint64_t g_max_total_bytes = kZipDefaultMaxTotalBytes;
std::function<void(const std::string&)> g_before_read;
std::function<void(const std::string&)> g_progress;

struct SourceFile {
    std::string name;  // relative path inside the zip, '/'-separated ("dir/" for folders)
    std::string path;  // full path on SD
    uint64_t size = 0;
    time_t mtime = 0;
    bool dir = false;
};

struct CentralEntry {
    std::string name;
    uint16_t flags = 0;
    uint16_t method = 0;
    uint16_t time = 0;
    uint16_t date = 0;
    uint32_t crc = 0;
    uint32_t compressed = 0;
    uint32_t uncompressed = 0;
    uint32_t offset = 0;  // local header offset
    uint32_t external = 0;
    // Runtime (reader): where the next local record (or the central
    // directory) starts. The entry's data must end at or before it.
    uint64_t limit = 0;
};

using Sink = std::function<bool(const uint8_t*, size_t, std::string&)>;

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
void put_u16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}
void put_u32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

std::string lower_ascii(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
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
    return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// Reads a file that must still have the size seen when it was listed.
bool read_small_file(const std::string& path, uint64_t expected, std::vector<uint8_t>& out,
                     std::string& error) {
    if (expected > kDeflateMaxBytes * 4) {
        error = trf("tamaño inesperado de {0}", {path});
        return false;
    }
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    out.resize(static_cast<size_t>(expected));
    const size_t got = out.empty() ? 0 : std::fread(out.data(), 1, out.size(), file);
    uint8_t probe = 0;
    const size_t extra = std::fread(&probe, 1, 1, file);  // must be at EOF
    const bool read_error = std::ferror(file) != 0;
    const int close_rc = std::fclose(file);
    if (read_error || close_rc != 0) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    if (got != out.size() || extra != 0) {
        error = trf("el fichero cambió de tamaño durante el backup: {0}", {path});
        return false;
    }
    return true;
}

void dos_time(time_t when, uint16_t& dos_date, uint16_t& dos_time) {
    std::tm local{};
    localtime_r(&when, &local);
    if (local.tm_year < 80) local.tm_year = 80;
    dos_time = static_cast<uint16_t>((local.tm_hour << 11) | (local.tm_min << 5) |
                                    (local.tm_sec / 2));
    dos_date = static_cast<uint16_t>(((local.tm_year - 80) << 9) |
                                    ((local.tm_mon + 1) << 5) | local.tm_mday);
}

// Case-insensitive: on FAT "X.OLD" is the same leftover as "X.old".
bool skip_entry(const std::string& name) {
    const std::string lower = lower_ascii(name);
    auto ends_with = [&](const char* suffix) {
        size_t n = std::strlen(suffix);
        return lower.size() >= n && lower.compare(lower.size() - n, n, suffix) == 0;
    };
    return ends_with(".tmp") || ends_with(".old") || name == ".DS_Store";
}

// Regular files and folders below root/relative. Symlinks and other special
// entries are ignored.
void collect_files(const std::string& root, const std::string& relative,
                   std::vector<SourceFile>& out, std::string& error) {
    const std::string dir_path = relative.empty() ? root : root + "/" + relative;
    DIR* dir = opendir(dir_path.c_str());
    if (!dir) {
        error = trf("no se puede abrir la carpeta {0}", {dir_path});
        return;
    }
    errno = 0;
    while (dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..") {
            errno = 0;
            continue;
        }
        const std::string rel = relative.empty() ? name : relative + "/" + name;
        const std::string full = root + "/" + rel;
        struct stat st{};
        if (lstat(full.c_str(), &st) != 0) {
            error = trf("no se puede leer {0}", {full});
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            SourceFile folder;
            folder.name = rel + "/";
            folder.path = full;
            folder.mtime = st.st_mtime;
            folder.dir = true;
            out.push_back(folder);
            collect_files(root, rel, out, error);
            if (!error.empty()) break;
        } else if (S_ISREG(st.st_mode) && !skip_entry(name)) {
            SourceFile file;
            file.name = rel;
            file.path = full;
            file.size = static_cast<uint64_t>(st.st_size);
            file.mtime = st.st_mtime;
            out.push_back(file);
        }
        errno = 0;
    }
    if (error.empty() && errno != 0) error = trf("error leyendo la carpeta {0}", {dir_path});
    closedir(dir);
}

bool deflate_raw(const uint8_t* in, size_t size, std::vector<uint8_t>& out,
                 std::string& error) {
    z_stream stream{};
    if (deflateInit2(&stream, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        error = tr("no se pudo iniciar deflate");
        return false;
    }
    out.resize(deflateBound(&stream, static_cast<uLong>(size)));
    stream.next_in = const_cast<Bytef*>(in);
    stream.avail_in = static_cast<uInt>(size);
    stream.next_out = out.data();
    stream.avail_out = static_cast<uInt>(out.size());
    int rc = deflate(&stream, Z_FINISH);
    if (rc != Z_STREAM_END) {
        deflateEnd(&stream);
        error = tr("deflate falló");
        return false;
    }
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return true;
}

bool write_bytes(FILE* file, const void* data, size_t size) {
    return size == 0 || io_fwrite(data, size, file) == size;
}

std::string write_error_text() {
    return trf("escritura fallida en el ZIP: {0}", {errno_text(errno ? errno : EIO)});
}

bool write_local(FILE* file, const CentralEntry& entry) {
    uint8_t header[30];
    put_u32(header, kLocalSig);
    put_u16(header + 4, 20);
    put_u16(header + 6, 0x0800);  // UTF-8 names
    put_u16(header + 8, entry.method);
    put_u16(header + 10, entry.time);
    put_u16(header + 12, entry.date);
    put_u32(header + 14, entry.crc);
    put_u32(header + 18, entry.compressed);
    put_u32(header + 22, entry.uncompressed);
    put_u16(header + 26, static_cast<uint16_t>(entry.name.size()));
    put_u16(header + 28, 0);
    return write_bytes(file, header, sizeof(header)) &&
           write_bytes(file, entry.name.data(), entry.name.size());
}

bool write_central(FILE* file, const CentralEntry& entry) {
    uint8_t header[46];
    put_u32(header, kCentralSig);
    put_u16(header + 4, 20);
    put_u16(header + 6, 20);
    put_u16(header + 8, 0x0800);
    put_u16(header + 10, entry.method);
    put_u16(header + 12, entry.time);
    put_u16(header + 14, entry.date);
    put_u32(header + 16, entry.crc);
    put_u32(header + 20, entry.compressed);
    put_u32(header + 24, entry.uncompressed);
    put_u16(header + 28, static_cast<uint16_t>(entry.name.size()));
    put_u16(header + 30, 0);  // extra
    put_u16(header + 32, 0);  // comment
    put_u16(header + 34, 0);  // disk
    put_u16(header + 36, 0);  // internal attrs
    put_u32(header + 38, entry.external);
    put_u32(header + 42, entry.offset);
    return write_bytes(file, header, sizeof(header)) &&
           write_bytes(file, entry.name.data(), entry.name.size());
}

// Writes an in-memory entry, deflated when that makes it smaller.
bool write_memory_entry(FILE* out, CentralEntry& entry, const uint8_t* data, size_t size,
                        std::string& error) {
    entry.uncompressed = static_cast<uint32_t>(size);
    entry.crc = crc32(0L, Z_NULL, 0);
    if (size) entry.crc = crc32(entry.crc, data, static_cast<uInt>(size));
    std::vector<uint8_t> compressed;
    entry.method = 0;
    if (size > 0) {
        if (!deflate_raw(data, size, compressed, error)) return false;
        if (compressed.size() < size) entry.method = 8;
    }
    const uint8_t* payload = entry.method == 8 ? compressed.data() : data;
    const size_t payload_size = entry.method == 8 ? compressed.size() : size;
    entry.compressed = static_cast<uint32_t>(payload_size);
    if (!write_local(out, entry) || !write_bytes(out, payload, payload_size)) {
        error = write_error_text();
        return false;
    }
    return true;
}

// Streams a big file as STORE and patches CRC/sizes in the local header.
bool write_stream_entry(FILE* out, CentralEntry& entry, const SourceFile& source,
                        long header_offset, std::string& error) {
    entry.method = 0;
    entry.crc = 0;
    entry.compressed = entry.uncompressed = static_cast<uint32_t>(source.size);
    if (!write_local(out, entry)) {
        error = write_error_text();
        return false;
    }
    FILE* in = std::fopen(source.path.c_str(), "rb");
    if (!in) {
        error = trf("no se puede abrir {0}", {source.path});
        return false;
    }
    std::vector<uint8_t> buffer(kChunk);
    uLong crc = crc32(0L, Z_NULL, 0);
    uint64_t total = 0;
    bool ok = true;
    for (;;) {
        size_t got = std::fread(buffer.data(), 1, buffer.size(), in);
        if (got == 0) break;
        total += got;
        if (total > g_max_entry_bytes || total > source.size) {
            error = trf("el fichero creció durante el backup: {0}", {source.name});
            ok = false;
            break;
        }
        crc = crc32(crc, buffer.data(), static_cast<uInt>(got));
        if (!write_bytes(out, buffer.data(), got)) {
            error = write_error_text();
            ok = false;
            break;
        }
    }
    if (ok && std::ferror(in)) {
        error = trf("lectura incompleta de {0}", {source.path});
        ok = false;
    }
    std::fclose(in);
    if (!ok) return false;
    if (total != source.size) {
        error = trf("el fichero cambió durante el backup: {0}", {source.name});
        return false;
    }
    entry.crc = static_cast<uint32_t>(crc);
    uint8_t patch[12];
    put_u32(patch, entry.crc);
    put_u32(patch + 4, entry.compressed);
    put_u32(patch + 8, entry.uncompressed);
    if (std::fseek(out, header_offset + 14, SEEK_SET) != 0 ||
        !write_bytes(out, patch, sizeof(patch)) || std::fseek(out, 0, SEEK_END) != 0) {
        error = trf("no se pudo completar la cabecera de {0}", {source.name});
        return false;
    }
    return true;
}

// Flushes, fsyncs and closes a file we wrote. Returns false with error set.
bool finish_file(FILE* file, const std::string& path, std::string& error) {
    const int sync_err = io_sync(file);
    const int close_err = io_close(file);
    if (sync_err) {
        error = trf("no se pudo sincronizar {0}: {1}", {path, errno_text(sync_err)});
        return false;
    }
    if (close_err) {
        error = trf("no se pudo cerrar {0}: {1}", {path, errno_text(close_err)});
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ reader

class ZipReader {
public:
    ~ZipReader() {
        if (file_) std::fclose(file_);
    }

    bool open(const std::string& path, std::string& error) {
        file_ = std::fopen(path.c_str(), "rb");
        if (!file_) {
            error = trf("no se puede abrir {0}", {path});
            return false;
        }
        if (std::fseek(file_, 0, SEEK_END) != 0) {
            error = tr("no se puede medir el ZIP");
            return false;
        }
        const long size = std::ftell(file_);
        if (size < 22) {
            error = size == 0 ? tr("ZIP vacío (0 bytes; backup interrumpido)")
                              : tr("ZIP demasiado pequeño");
            return false;
        }
        if (static_cast<uint64_t>(size) > kZipMaxArchiveBytes) {
            error = tr("ZIP demasiado grande (ZIP64 no soportado)");
            return false;
        }
        size_ = static_cast<uint64_t>(size);

        // EOCD: last 22 bytes plus up to 64 KiB of comment.
        const uint64_t tail_size = std::min<uint64_t>(size_, 22 + 0xFFFF);
        std::vector<uint8_t> tail(static_cast<size_t>(tail_size));
        if (!read_at(size_ - tail_size, tail.data(), tail.size())) {
            error = tr("no se pudo leer el final del ZIP");
            return false;
        }
        bool found = false;
        size_t eocd = 0;
        for (size_t i = 0; i + 22 <= tail.size(); ++i) {
            const size_t pos = tail.size() - 22 - i;
            if (read_u32(tail.data() + pos) == kEndSig &&
                pos + 22 + read_u16(tail.data() + pos + 20) == tail.size()) {
                eocd = pos;
                found = true;
                break;
            }
        }
        if (!found) {
            error = tr("no se encontró el fin del directorio del ZIP");
            return false;
        }
        const uint8_t* end = tail.data() + eocd;
        const uint64_t eocd_offset = size_ - tail_size + eocd;
        const uint16_t disk = read_u16(end + 4);
        const uint16_t central_disk = read_u16(end + 6);
        const uint16_t disk_count = read_u16(end + 8);
        const uint16_t count = read_u16(end + 10);
        const uint32_t central_size = read_u32(end + 12);
        central_offset_ = read_u32(end + 16);
        if (disk != 0 || central_disk != 0) {
            error = tr("ZIP multidisco no soportado");
            return false;
        }
        if (count == 0xFFFF || central_size == 0xFFFFFFFFu || central_offset_ == 0xFFFFFFFFu) {
            error = tr("ZIP64 no soportado");
            return false;
        }
        if (count == 0 || count != disk_count) {
            error = tr("recuento de entradas del ZIP incoherente");
            return false;
        }
        if (static_cast<uint64_t>(central_offset_) + central_size != eocd_offset) {
            error = tr("el directorio central no termina en el EOCD");
            return false;
        }
        if (central_size > kMaxCentralBytes) {
            error = tr("directorio central demasiado grande");
            return false;
        }
        std::vector<uint8_t> central(central_size);
        if (!read_at(central_offset_, central.data(), central.size())) {
            error = tr("no se pudo leer el directorio central");
            return false;
        }
        size_t cursor = 0;
        entries.reserve(count);
        for (uint16_t i = 0; i < count; ++i) {
            CentralEntry entry;
            if (!parse_central(central, cursor, entry, error)) return false;
            entries.push_back(std::move(entry));
        }
        if (cursor != central.size()) {
            error = tr("tamaño del directorio central incorrecto");
            return false;
        }
        // Budget for everything a verify would inflate, before inflating.
        uint64_t total = 0;
        for (const CentralEntry& entry : entries) total += entry.uncompressed;
        if (total > g_max_total_bytes) {
            error = trf("el ZIP descomprimido ocuparía {0} B (límite {1} B)",
                        {std::to_string(total), std::to_string(g_max_total_bytes)});
            return false;
        }
        // Entries must not overlap. Each local record is measured with its
        // real local name and extra field lengths; each entry gets as limit
        // the start of the next record (or of the central directory).
        std::vector<std::pair<uint64_t, size_t>> starts;  // offset, entry index
        std::vector<uint64_t> ends(entries.size());
        starts.reserve(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            const CentralEntry& entry = entries[i];
            uint8_t local[30];
            if (static_cast<uint64_t>(entry.offset) + 30 > central_offset_ ||
                !read_at(entry.offset, local, sizeof(local)) || read_u32(local) != kLocalSig) {
                error = trf("cabecera local inválida para {0}", {entry.name});
                return false;
            }
            ends[i] = static_cast<uint64_t>(entry.offset) + 30 + read_u16(local + 26) +
                      read_u16(local + 28) + entry.compressed;
            starts.emplace_back(entry.offset, i);
        }
        std::sort(starts.begin(), starts.end());
        for (size_t k = 0; k < starts.size(); ++k) {
            const uint64_t limit = k + 1 < starts.size() ? starts[k + 1].first : central_offset_;
            if (ends[starts[k].second] > limit) {
                error = tr("entradas solapadas o fuera de sitio en el ZIP");
                return false;
            }
            entries[starts[k].second].limit = limit;
        }
        return true;
    }

    // Streams one entry through sink (may be empty) checking sizes and CRC.
    bool stream(const CentralEntry& entry, const Sink& sink, std::string& error) {
        if (entry.uncompressed > g_max_entry_bytes) {
            error = trf("entrada demasiado grande: {0}", {entry.name});
            return false;
        }
        if (entry.offset > central_offset_ || central_offset_ - entry.offset < 30) {
            error = trf("cabecera local fuera del fichero para {0}", {entry.name});
            return false;
        }
        uint8_t local[30];
        if (!read_at(entry.offset, local, sizeof(local)) || read_u32(local) != kLocalSig) {
            error = trf("cabecera local inválida para {0}", {entry.name});
            return false;
        }
        const uint16_t name_len = read_u16(local + 26);
        const uint16_t extra_len = read_u16(local + 28);
        if (read_u16(local + 6) & kFlagDescriptor) {
            error = trf("descriptor de datos (bit 3) no soportado en {0}", {entry.name});
            return false;
        }
        if (read_u16(local + 6) != entry.flags || read_u16(local + 8) != entry.method ||
            read_u32(local + 14) != entry.crc || read_u32(local + 18) != entry.compressed ||
            read_u32(local + 22) != entry.uncompressed) {
            error = trf("cabecera local no coincide con el directorio en {0}", {entry.name});
            return false;
        }
        const uint64_t name_offset = static_cast<uint64_t>(entry.offset) + 30;
        if (name_len != entry.name.size() || name_offset + name_len > central_offset_) {
            error = trf("nombre local fuera del fichero para {0}", {entry.name});
            return false;
        }
        std::string local_name(name_len, '\0');
        if (name_len && !read_at(name_offset, &local_name[0], name_len)) {
            error = trf("nombre local ilegible en {0}", {entry.name});
            return false;
        }
        if (local_name != entry.name) {
            error = trf("nombre local no coincide en {0}", {entry.name});
            return false;
        }
        const uint64_t data_offset = name_offset + name_len + extra_len;
        const uint64_t limit = entry.limit ? entry.limit : central_offset_;
        if (data_offset > limit || entry.compressed > limit - data_offset) {
            error = trf("datos fuera de su sitio para {0} (pisarían la entrada siguiente)",
                        {entry.name});
            return false;
        }
        if (std::fseek(file_, static_cast<long>(data_offset), SEEK_SET) != 0) {
            error = trf("no se puede posicionar en {0}", {entry.name});
            return false;
        }

        uLong crc = crc32(0L, Z_NULL, 0);
        uint64_t produced = 0;
        auto emit = [&](const uint8_t* data, size_t size) -> bool {
            produced += size;
            if (produced > entry.uncompressed) {
                error = trf("tamaño incorrecto en {0}", {entry.name});
                return false;
            }
            crc = crc32(crc, data, static_cast<uInt>(size));
            if (sink && !sink(data, size, error)) return false;
            return true;
        };

        std::vector<uint8_t> in(kChunk);
        uint32_t remaining = entry.compressed;
        if (entry.method == 0) {
            if (entry.compressed != entry.uncompressed) {
                error = trf("tamaños STORE incoherentes en {0}", {entry.name});
                return false;
            }
            while (remaining > 0) {
                const size_t want = std::min<size_t>(in.size(), remaining);
                if (std::fread(in.data(), 1, want, file_) != want) {
                    error = trf("lectura incompleta en {0}", {entry.name});
                    return false;
                }
                remaining -= static_cast<uint32_t>(want);
                if (!emit(in.data(), want)) return false;
            }
        } else if (entry.method == 8) {
            z_stream stream{};
            if (inflateInit2(&stream, -15) != Z_OK) {
                error = tr("no se pudo iniciar inflate");
                return false;
            }
            std::vector<uint8_t> out(kChunk);
            bool done = false;
            bool ok = true;
            while (ok && !done) {
                if (stream.avail_in == 0 && remaining > 0) {
                    const size_t want = std::min<size_t>(in.size(), remaining);
                    if (std::fread(in.data(), 1, want, file_) != want) {
                        error = trf("lectura incompleta en {0}", {entry.name});
                        ok = false;
                        break;
                    }
                    remaining -= static_cast<uint32_t>(want);
                    stream.next_in = in.data();
                    stream.avail_in = static_cast<uInt>(want);
                }
                // The last call may run with avail_in == 0: inflate can still
                // hold output that did not fit in the previous buffer.
                const uInt in_before = stream.avail_in;
                stream.next_out = out.data();
                stream.avail_out = static_cast<uInt>(out.size());
                const int rc = inflate(&stream, Z_NO_FLUSH);
                const size_t have = out.size() - stream.avail_out;
                if (have && !emit(out.data(), have)) {
                    ok = false;
                    break;
                }
                if (rc == Z_STREAM_END) {
                    done = true;
                } else if (rc == Z_OK || rc == Z_BUF_ERROR) {
                    const bool progress = have > 0 || stream.avail_in != in_before;
                    if (!progress) {
                        error = (stream.avail_in == 0 && remaining == 0)
                                    ? trf("datos deflate truncados en {0}", {entry.name})
                                    : trf("inflate sin progreso en {0}", {entry.name});
                        ok = false;
                    }
                } else {
                    error = trf("inflate falló en {0} (datos corruptos)", {entry.name});
                    ok = false;
                }
            }
            const bool tail_clean = stream.avail_in == 0 && remaining == 0;
            inflateEnd(&stream);
            if (!ok) return false;
            if (!tail_clean) {
                error = trf("datos sobrantes tras deflate en {0}", {entry.name});
                return false;
            }
        } else {
            error = trf("método de compresión {0} no soportado en {1}",
                        {std::to_string(entry.method), entry.name});
            return false;
        }
        if (produced != entry.uncompressed) {
            error = trf("tamaño incorrecto en {0}", {entry.name});
            return false;
        }
        if (static_cast<uint32_t>(crc) != entry.crc) {
            error = trf("CRC incorrecto en {0}", {entry.name});
            return false;
        }
        return true;
    }

    std::vector<CentralEntry> entries;

private:
    bool read_at(uint64_t offset, void* data, size_t size) {
        if (offset + size > size_) return false;
        if (std::fseek(file_, static_cast<long>(offset), SEEK_SET) != 0) return false;
        return std::fread(data, 1, size, file_) == size;
    }

    bool parse_central(const std::vector<uint8_t>& data, size_t& offset,
                       CentralEntry& entry, std::string& error) {
        if (data.size() < 46 || offset > data.size() - 46 ||
            read_u32(data.data() + offset) != kCentralSig) {
            error = tr("directorio central corrupto");
            return false;
        }
        const uint8_t* p = data.data() + offset;
        entry.flags = read_u16(p + 8);
        entry.method = read_u16(p + 10);
        entry.time = read_u16(p + 12);
        entry.date = read_u16(p + 14);
        entry.crc = read_u32(p + 16);
        entry.compressed = read_u32(p + 20);
        entry.uncompressed = read_u32(p + 24);
        const size_t name_len = read_u16(p + 28);
        const size_t extra_len = read_u16(p + 30);
        const size_t comment_len = read_u16(p + 32);
        const uint16_t disk_start = read_u16(p + 34);
        entry.external = read_u32(p + 38);
        entry.offset = read_u32(p + 42);
        if (46 + name_len + extra_len + comment_len > data.size() - offset) {
            error = tr("entrada central fuera del fichero");
            return false;
        }
        entry.name.assign(reinterpret_cast<const char*>(p + 46), name_len);
        if (entry.flags & kFlagEncrypted) {
            error = trf("ZIP cifrado no soportado ({0})", {entry.name});
            return false;
        }
        if (entry.flags & kFlagDescriptor) {
            error = trf("descriptor de datos (bit 3) no soportado en {0}; vuelve a crear "
                        "el ZIP sin streaming", {entry.name});
            return false;
        }
        if (disk_start != 0) {
            error = trf("ZIP multidisco no soportado ({0})", {entry.name});
            return false;
        }
        if (entry.compressed == 0xFFFFFFFFu || entry.uncompressed == 0xFFFFFFFFu ||
            entry.offset == 0xFFFFFFFFu) {
            error = tr("ZIP64 no soportado");
            return false;
        }
        offset += 46 + name_len + extra_len + comment_len;
        return true;
    }

    FILE* file_ = nullptr;
    uint64_t size_ = 0;
    uint32_t central_offset_ = 0;
};

// Streams one entry into a new file (O_EXCL), fsync'ed and closed.
bool extract_to_file(ZipReader& reader, const CentralEntry& entry, const std::string& target,
                     std::string& error) {
    int fd = open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
        error = trf("no se puede crear {0}: {1}", {target, errno_text(errno)});
        return false;
    }
    FILE* out = fdopen(fd, "wb");
    if (!out) {
        close(fd);
        std::remove(target.c_str());
        error = trf("no se puede abrir {0}", {target});
        return false;
    }
    bool ok = reader.stream(
        entry,
        [&](const uint8_t* data, size_t size, std::string& sink_error) {
            if (!write_bytes(out, data, size)) {
                sink_error = trf("escritura fallida en {0}: {1}",
                                 {target, errno_text(errno ? errno : EIO)});
                return false;
            }
            return true;
        },
        error);
    std::string finish_error;
    const bool finished = finish_file(out, target, finish_error);
    if (ok && !finished) {
        error = finish_error;
        ok = false;
    }
    if (!ok) {
        std::remove(target.c_str());
        return false;
    }
    return true;
}

}  // namespace

void zip_set_max_entry_bytes(uint32_t bytes) {
    g_max_entry_bytes = bytes ? bytes : kZipDefaultMaxEntryBytes;
}

uint32_t zip_max_entry_bytes() { return g_max_entry_bytes; }

void zip_set_max_total_bytes(uint64_t bytes) { g_max_total_bytes = bytes; }
uint64_t zip_max_total_bytes() { return g_max_total_bytes; }

void zip_set_test_hook(std::function<void(const std::string& path)> before_read) {
    g_before_read = std::move(before_read);
}

void zip_set_progress_hook(std::function<void(const std::string& path)> progress) {
    g_progress = std::move(progress);
}

bool zip_safe_name(const std::string& name) {
    if (name.empty() || name.size() > 0xFFFF || name[0] == '/') return false;
    for (unsigned char c : name)
        if (c < 0x20 || c == 0x7F || c == ':' || c == '\\') return false;
    std::string body = name;
    if (body.back() == '/') body.pop_back();  // a trailing '/' marks a directory
    if (body.empty()) return false;
    size_t start = 0;
    for (;;) {
        const size_t slash = body.find('/', start);
        const std::string part = body.substr(
            start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part.empty() || part == "." || part == "..") return false;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

bool zip_create(const std::string& source_dir, const std::string& zip_path,
                std::string& error, const ZipCreateOptions& options,
                std::vector<ZipEntryInfo>* stored) {
    error.clear();
    if (stored) stored->clear();
    std::vector<SourceFile> files;
    if (options.roots.empty()) {
        collect_files(source_dir, "", files, error);
    } else {
        for (const std::string& root : options.roots) {
            struct stat st{};
            const std::string full = source_dir + "/" + root;
            if (io_lstat(full.c_str(), &st) != 0) {
                const int err = errno;
                if (err == ENOENT) continue;  // root really absent (ENOTDIR is an error)
                error = trf("no se puede consultar {0}: {1}", {full, errno_text(err)});
                break;
            }
            if (!S_ISDIR(st.st_mode)) {
                error = trf("{0} no es una carpeta normal", {full});
                break;
            }
            SourceFile folder;
            folder.name = root + "/";
            folder.path = full;
            folder.mtime = st.st_mtime;
            folder.dir = true;
            files.push_back(folder);
            collect_files(source_dir, root, files, error);
            if (!error.empty()) break;
        }
    }
    if (!error.empty()) return false;
    const bool any_file =
        std::any_of(files.begin(), files.end(), [](const SourceFile& f) { return !f.dir; });
    if (!any_file && !options.allow_empty) {
        error = tr("la carpeta del save está vacía");
        return false;
    }
    std::sort(files.begin(), files.end(),
              [](const SourceFile& a, const SourceFile& b) { return a.name < b.name; });
    const size_t total_entries =
        files.size() + options.extra.size() + (options.manifest ? 1 : 0);
    if (total_entries > 0xFFFF) {
        error = tr("demasiadas entradas para ZIP clásico");
        return false;
    }
    std::set<std::string> names;
    for (const SourceFile& file : files) names.insert(lower_ascii(file.name));
    std::vector<std::string> extra_names;
    for (const ZipExtraEntry& entry : options.extra) extra_names.push_back(entry.name);
    if (options.manifest) extra_names.push_back(options.manifest_name);
    for (const std::string& name : extra_names) {
        if (!zip_safe_name(name) || !names.insert(lower_ascii(name)).second) {
            error = trf("entrada extra duplicada o inválida: {0}", {name});
            return false;
        }
    }

    int fd = open(zip_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
        error = (errno == EEXIST)
                    ? tr("el ZIP ya existe")
                    : trf("no se puede crear {0}: {1}", {zip_path, errno_text(errno)});
        return false;
    }
    FILE* out = fdopen(fd, "wb");
    if (!out) {
        close(fd);
        std::remove(zip_path.c_str());
        error = trf("no se puede abrir {0}", {zip_path});
        return false;
    }
    std::vector<CentralEntry> central;
    std::vector<ZipEntryInfo> infos;
    bool ok = true;

    auto begin_entry = [&](const std::string& name, uint64_t size, CentralEntry& entry,
                           long& offset) -> bool {
        if (name.size() > 0xFFFF) {
            error = trf("nombre demasiado largo en el ZIP: {0}", {name});
            return false;
        }
        if (size > g_max_entry_bytes) {
            error = trf("entrada demasiado grande: {0}", {name});
            return false;
        }
        offset = std::ftell(out);
        if (offset < 0) {
            error = tr("no se puede posicionar en el ZIP");
            return false;
        }
        if (static_cast<uint64_t>(offset) + 30 + name.size() + size > kZipMaxArchiveBytes) {
            error = tr("el ZIP superaría 4 GiB (ZIP64 no soportado)");
            return false;
        }
        entry = CentralEntry{};
        entry.name = name;
        entry.offset = static_cast<uint32_t>(offset);
        return true;
    };

    auto add_memory = [&](const std::string& name, const std::string& data) -> bool {
        CentralEntry entry;
        long offset = 0;
        if (!begin_entry(name, data.size(), entry, offset)) return false;
        dos_time(std::time(nullptr), entry.date, entry.time);
        if (!write_memory_entry(out, entry, reinterpret_cast<const uint8_t*>(data.data()),
                                data.size(), error))
            return false;
        central.push_back(entry);
        return true;
    };

    for (const SourceFile& source : files) {
        CentralEntry entry;
        long offset = 0;
        if (!begin_entry(source.name, source.size, entry, offset)) {
            ok = false;
            break;
        }
        dos_time(source.mtime, entry.date, entry.time);
        if (!source.dir && g_progress) g_progress(source.path);
        if (!source.dir && g_before_read) g_before_read(source.path);
        if (source.dir) {
            entry.external = 0x10;  // MS-DOS directory attribute
            entry.crc = crc32(0L, Z_NULL, 0);
            if (!write_local(out, entry)) {
                error = write_error_text();
                ok = false;
                break;
            }
        } else if (source.size <= kDeflateMaxBytes) {
            std::vector<uint8_t> data;
            if (!read_small_file(source.path, source.size, data, error) ||
                !write_memory_entry(out, entry, data.data(), data.size(), error)) {
                ok = false;
                break;
            }
        } else if (!write_stream_entry(out, entry, source, offset, error)) {
            ok = false;
            break;
        }
        central.push_back(entry);
        ZipEntryInfo info;
        info.name = entry.name;
        info.size = entry.uncompressed;
        info.crc = entry.crc;
        info.dir = source.dir;
        infos.push_back(info);
    }
    if (ok) {
        for (const ZipExtraEntry& item : options.extra)
            if (!add_memory(item.name, item.data)) {
                ok = false;
                break;
            }
    }
    if (ok && options.manifest) {
        const std::string text = options.manifest(infos);
        if (options.manifest_max && text.size() > options.manifest_max) {
            error = trf("el manifiesto ocuparía {0} B (límite {1} B)",
                        {std::to_string(text.size()), std::to_string(options.manifest_max)});
            ok = false;
        } else {
            ok = add_memory(options.manifest_name, text);
        }
    }

    if (ok) {
        long central_offset = std::ftell(out);
        if (central_offset < 0) {
            error = tr("no se puede posicionar el directorio central");
            ok = false;
        } else {
            for (const CentralEntry& entry : central)
                if (!write_central(out, entry)) {
                    error = write_error_text();
                    ok = false;
                    break;
                }
        }
        if (ok) {
            long central_end = std::ftell(out);
            long central_size = central_end - central_offset;
            if (central_end < 0 || central_size < 0 ||
                static_cast<uint64_t>(central_end) + 22 > kZipMaxArchiveBytes) {
                error = tr("directorio central fuera del límite ZIP");
                ok = false;
            } else {
                uint8_t end[22];
                put_u32(end, kEndSig);
                put_u16(end + 4, 0);
                put_u16(end + 6, 0);
                put_u16(end + 8, static_cast<uint16_t>(central.size()));
                put_u16(end + 10, static_cast<uint16_t>(central.size()));
                put_u32(end + 12, static_cast<uint32_t>(central_size));
                put_u32(end + 16, static_cast<uint32_t>(central_offset));
                put_u16(end + 20, 0);
                if (!write_bytes(out, end, sizeof(end))) {
                    error = write_error_text();
                    ok = false;
                }
            }
        }
    }

    std::string finish_error;
    const bool finished = finish_file(out, zip_path, finish_error);
    if (!ok || !finished) {
        std::remove(zip_path.c_str());
        if (ok) error = finish_error;
        if (error.empty()) error = tr("no se pudo cerrar el ZIP");
        return false;
    }
    if (stored) *stored = std::move(infos);
    return true;
}

bool zip_verify(const std::string& zip_path, std::string& error) {
    ZipReader reader;
    if (!reader.open(zip_path, error)) return false;
    for (const CentralEntry& entry : reader.entries)
        if (!reader.stream(entry, Sink(), error)) return false;
    return true;
}

bool zip_list(const std::string& zip_path, std::vector<ZipEntryInfo>& out, std::string& error) {
    out.clear();
    ZipReader reader;
    if (!reader.open(zip_path, error)) return false;
    for (const CentralEntry& entry : reader.entries) {
        ZipEntryInfo info;
        info.name = entry.name;
        info.size = entry.uncompressed;
        info.crc = entry.crc;
        info.dir = !entry.name.empty() && entry.name.back() == '/';
        out.push_back(info);
    }
    return true;
}

bool zip_read_entry(const std::string& zip_path, const std::string& name,
                    std::vector<uint8_t>& out, std::string& error, uint32_t max_bytes) {
    out.clear();
    ZipReader reader;
    if (!reader.open(zip_path, error)) return false;
    const uint32_t limit = max_bytes ? std::min(max_bytes, g_max_entry_bytes) : g_max_entry_bytes;
    for (const CentralEntry& entry : reader.entries) {
        if (entry.name != name) continue;
        if (entry.uncompressed > limit) {
            error = trf("entrada demasiado grande para leerla en memoria: {0}", {name});
            return false;
        }
        try {
            out.reserve(entry.uncompressed);
        } catch (const std::bad_alloc&) {
            error = trf("sin memoria para la entrada {0}", {name});
            return false;
        }
        return reader.stream(
            entry,
            [&](const uint8_t* data, size_t size, std::string&) {
                out.insert(out.end(), data, data + size);
                return true;
            },
            error);
    }
    error = trf("no está en el ZIP: {0}", {name});
    return false;
}

bool zip_extract_all(const std::string& zip_path, const std::string& dest_dir,
                     std::vector<std::string>& files, std::string& error) {
    files.clear();
    struct stat st{};
    if (stat(dest_dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        error = trf("la carpeta de destino no existe: {0}", {dest_dir});
        return false;
    }
    ZipReader reader;
    if (!reader.open(zip_path, error)) return false;

    // Validate every name before writing a single byte.
    std::set<std::string> seen;
    for (const CentralEntry& entry : reader.entries) {
        if (!zip_safe_name(entry.name)) {
            error = trf("ruta insegura en el ZIP: {0}", {entry.name});
            return false;
        }
        std::string key = lower_ascii(entry.name);
        while (!key.empty() && key.back() == '/') key.pop_back();
        if (!seen.insert(key).second) {
            error = trf("entrada duplicada en el ZIP: {0}", {entry.name});
            return false;
        }
        if (entry.name.back() == '/' && entry.uncompressed != 0) {
            error = trf("directorio con datos en el ZIP: {0}", {entry.name});
            return false;
        }
    }

    for (const CentralEntry& entry : reader.entries) {
        const std::string target = dest_dir + "/" + entry.name;
        if (entry.name.back() == '/') {
            if (!make_dirs(target.substr(0, target.size() - 1))) {
                error = trf("no se pudo crear {0}", {target});
                return false;
            }
            continue;
        }
        const size_t slash = target.find_last_of('/');
        if (!make_dirs(target.substr(0, slash))) {
            error = trf("no se pudo crear la carpeta de {0}", {entry.name});
            return false;
        }
        if (!extract_to_file(reader, entry, target, error)) return false;
        files.push_back(entry.name);
    }
    return true;
}

bool zip_extract_entries(const std::string& zip_path,
                         const std::vector<std::pair<std::string, std::string>>& items,
                         std::vector<std::string>& created, std::string& error) {
    created.clear();
    ZipReader reader;
    if (!reader.open(zip_path, error)) return false;
    std::map<std::string, size_t> index;
    for (size_t i = 0; i < reader.entries.size(); ++i) index[reader.entries[i].name] = i;
    for (const auto& [name, target] : items) {
        auto it = index.find(name);
        if (it == index.end() || name.empty() || name.back() == '/') {
            error = trf("no está en el ZIP: {0}", {name});
            return false;
        }
        if (!extract_to_file(reader, reader.entries[it->second], target, error)) return false;
        created.push_back(target);
    }
    return true;
}
