#include "save.hpp"

#include "features.hpp"
#include "fsio.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

namespace {
constexpr uint32_t kMagic = 0x31227687;
constexpr uint32_t kKind = 0x40001;
constexpr size_t kHeaderSize = 0x130;

const SaveLayout kLayouts[] = {
    {0x02000046, "1.0.4", 0x3EF3DC, 0x3ECF92, 0x3ED7C1, 0, 0, 0, 4600},
    {0x0200017D, "2.0.1", 0x470CED, 0x46E0E5, 0x46ECEA, 0x46D080, 0x402ED9, 4600, 4600},
    {0x02000258, "3.0.0", 0x47BAA5, 0x478A9A, 0x479AA2, 0x477A35, 0x40D22B, 6000, 6000},
};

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

// allow_empty: a 0-byte file reads as empty (used to verify the copy of an
// empty CMNDAT byte for byte); otherwise it is an error.
bool read_file(const std::string& path, std::vector<uint8_t>& out, std::string& error,
               bool allow_empty = false) {
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path.c_str(), "rb"),
                                                      &std::fclose);
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    if (std::fseek(file.get(), 0, SEEK_END) != 0) {
        error = trf("no se puede posicionar en {0}", {path});
        return false;
    }
    long size = std::ftell(file.get());
    if (size == 0 && allow_empty) {
        out.clear();
        if (std::fclose(file.release()) != 0) {
            error = trf("lectura incompleta de {0}", {path});
            return false;
        }
        return true;
    }
    if (size <= 0) {
        error = trf("fichero vacío: {0}", {path});
        return false;
    }
    if (size > 64 * 1024 * 1024) {
        error = trf("fichero demasiado grande: {0}", {path});
        return false;
    }
    std::rewind(file.get());
    // resize() can throw: the guard closes the file on the way out.
    out.resize(static_cast<size_t>(size));
    size_t read = std::fread(out.data(), 1, out.size(), file.get());
    int close_rc = std::fclose(file.release());
    if (read != out.size() || close_rc != 0) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    return true;
}

bool read_common_file(const std::string& path, std::vector<uint8_t>& out,
                      std::string& error) {
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path.c_str(), "rb"),
                                                      &std::fclose);
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    uint8_t head[kHeaderSize];
    if (std::fread(head, 1, sizeof(head), file.get()) != sizeof(head)) {
        error = tr("save demasiado pequeño");
        return false;
    }
    const uint32_t magic = read_u32(head);
    const uint32_t version = read_u32(head + 4);
    const uint32_t kind = read_u32(head + 8);
    const int32_t length = read_i32(head + 0x10);
    const SaveLayout* layout = save_layout_for(version);
    if (magic != kMagic) {
        error = tr("magia incorrecta (no es CMNDAT.BIN de Pokopia)");
        return false;
    }
    if (kind != kKind) {
        error = tr("tipo de payload no soportado");
        return false;
    }
    if (!layout) {
        char number[16];
        std::snprintf(number, sizeof(number), "0x%08X", version);
        error = trf("versión de save {0} no soportada", {number});
        return false;
    }
    if (length <= static_cast<int32_t>(kHeaderSize) ||
        length > 64 * 1024 * 1024) {
        error = tr("longitud comprimida inválida");
        return false;
    }
    if (std::fseek(file.get(), 0, SEEK_END) != 0) {
        error = tr("no se puede medir el save");
        return false;
    }
    long size = std::ftell(file.get());
    if (size < length || size > 64L * 1024 * 1024) {
        error = tr("tamaño de save inválido");
        return false;
    }
    // resize() can throw: the guard closes the file on the way out.
    out.resize(static_cast<size_t>(size));
    std::memcpy(out.data(), head, kHeaderSize);
    if (std::fseek(file.get(), kHeaderSize, SEEK_SET) != 0 ||
        std::fread(out.data() + kHeaderSize, 1, out.size() - kHeaderSize, file.get()) !=
            out.size() - kHeaderSize) {
        error = tr("lectura incompleta del save");
        return false;
    }
    int close_rc = std::fclose(file.release());
    if (close_rc != 0) {
        error = tr("cierre incompleto del save");
        return false;
    }
    return true;
}

uint64_t fnv1a(const std::vector<uint8_t>& data) {
    uint64_t hash = 1469598103934665603ULL;
    for (uint8_t byte : data) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool file_exists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

bool utf8_valid(const uint8_t* text, size_t length) {
    size_t i = 0;
    while (i < length) {
        const uint8_t first = text[i];
        uint32_t codepoint = 0;
        size_t extra = 0;
        if (first < 0x80) {
            codepoint = first;
        } else if ((first & 0xE0) == 0xC0) {
            codepoint = first & 0x1F;
            extra = 1;
        } else if ((first & 0xF0) == 0xE0) {
            codepoint = first & 0x0F;
            extra = 2;
        } else if ((first & 0xF8) == 0xF0) {
            codepoint = first & 0x07;
            extra = 3;
        } else {
            return false;
        }
        if (i + extra >= length) return false;
        for (size_t k = 1; k <= extra; ++k) {
            const uint8_t next = text[i + k];
            if ((next & 0xC0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3F);
        }
        // Reject overlong forms, UTF-16 surrogates and out-of-range values.
        if (extra == 1 && codepoint < 0x80) return false;
        if (extra == 2 && codepoint < 0x800) return false;
        if (extra == 3 && (codepoint < 0x10000 || codepoint > 0x10FFFF)) return false;
        if (codepoint >= 0xD800 && codepoint <= 0xDFFF) return false;
        // No C0 controls, DEL or C1 controls.
        if (codepoint < 0x20 || (codepoint >= 0x7F && codepoint <= 0x9F)) return false;
        i += extra + 1;
    }
    return true;
}

std::string errno_text(int err) {
    return std::string(std::strerror(err)) + " (errno " + std::to_string(err) + ")";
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

// Creates a new file, failing if it already exists (O_EXCL). Used for backups
// so two editors cannot truncate each other's copy. open_err receives the
// errno of a failed open (0 when the open worked and the write failed).
bool write_new_file(const std::string& path, const std::vector<uint8_t>& data,
                    std::string& error, int& open_err) {
    open_err = 0;
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
        open_err = errno ? errno : EIO;
        error = (open_err == EEXIST)
                     ? tr("el fichero ya existe")
                     : trf("no se puede crear {0}: {1}", {path, errno_text(open_err)});
        return false;
    }
    FILE* file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        io_remove(path.c_str());
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    if (!finish_write(file, path, data.data(), data.size(), error)) {
        io_remove(path.c_str());
        return false;
    }
    return true;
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

bool decompress_payload(const std::vector<uint8_t>& file, std::vector<uint8_t>& out,
                        std::string& error) {
    if (file.size() < kHeaderSize) {
        error = tr("save demasiado pequeño");
        return false;
    }
    uint32_t magic = read_u32(file.data());
    uint32_t version = read_u32(file.data() + 4);
    uint32_t kind = read_u32(file.data() + 8);
    int32_t length = read_i32(file.data() + 0x10);
    if (magic != kMagic) {
        error = tr("magia incorrecta (no es CMNDAT.BIN de Pokopia)");
        return false;
    }
    if (kind != kKind) {
        error = tr("tipo de payload no soportado");
        return false;
    }
    const SaveLayout* layout = save_layout_for(version);
    if (!layout) {
        char number[16];
        std::snprintf(number, sizeof(number), "0x%08X", version);
        error = trf("versión de save {0} no soportada", {number});
        return false;
    }
    if (length <= static_cast<int32_t>(kHeaderSize) ||
        static_cast<size_t>(length) > file.size()) {
        error = tr("longitud comprimida inválida");
        return false;
    }
    out.resize(layout->data_size);
    uLongf dest_len = static_cast<uLongf>(out.size());
    int zr = uncompress(out.data(), &dest_len, file.data() + kHeaderSize,
                        static_cast<uLong>(length - kHeaderSize));
    if (zr != Z_OK || dest_len != out.size()) {
        error = tr("zlib no pudo descomprimir el save");
        return false;
    }
    return true;
}

std::string timestamp() {
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}

// Loose CMNDAT copy under dir: written as "<name>.part" (never truncating an
// existing file), read back and compared byte by byte, and only then
// published under its final name. tag: optional word in the name ("old").
bool write_verified_backup(const std::string& dir, const std::vector<uint8_t>& data,
                           std::string& out_path, std::string& error,
                           const std::string& tag = std::string()) {
    out_path.clear();
    if (!make_dirs(dir)) {
        error = trf("no se pudo crear {0}", {dir});
        return false;
    }
    const std::string base = dir + "/CMNDAT-" + timestamp() + (tag.empty() ? "" : "-" + tag);
    for (int suffix = 0; suffix < 1000; ++suffix) {
        const std::string final_path = base + (suffix ? "-" + std::to_string(suffix) : "") + ".BIN";
        const std::string part = final_path + ".part";
        if (file_exists(final_path) || file_exists(part)) continue;
        std::string write_error;
        int open_err = 0;
        bool written = write_new_file(part, data, write_error, open_err);
        if (!written) {
            // The name appeared between the check and open: try the next suffix.
            if (open_err == EEXIST) continue;
            if (open_err != 0 && io_unsupported(open_err) && !file_exists(part)) {
                // O_EXCL is not supported on this filesystem; the name was free,
                // so a plain create is still safe here. Only this case falls
                // back: a write/fsync/close error is a real failure.
                written = write_file(part, data.data(), data.size(), write_error);
            }
            if (!written) {
                error = write_error;
                return false;
            }
        }
        std::vector<uint8_t> check;
        std::string read_error;
        if (!read_file(part, check, read_error, data.empty()) || check != data) {
            io_remove(part.c_str());
            error = tr("el backup no se pudo verificar");
            return false;
        }
        if (file_exists(final_path)) {
            io_remove(part.c_str());
            continue;
        }
        if (int err = io_rename(part.c_str(), final_path.c_str())) {
            io_remove(part.c_str());
            error = trf("backup verificado pero no se pudo publicar {0}: {1}",
                    {final_path, errno_text(err)});
            return false;
        }
        out_path = final_path;
        return true;
    }
    error = tr("no se pudo crear un backup único");
    return false;
}
}  // namespace

const SaveLayout* save_layout_for(uint32_t version) {
    for (const SaveLayout& layout : kLayouts) {
        if (layout.version == version) return &layout;
    }
    return nullptr;
}

bool save_validate_bytes(const std::vector<uint8_t>& file, uint32_t& version,
                         std::string& error) {
    if (file.size() < kHeaderSize) {
        error = tr("save demasiado pequeño");
        return false;
    }
    if (file.size() > 64u * 1024 * 1024) {
        error = tr("tamaño de save inválido");
        return false;
    }
    std::vector<uint8_t> payload;
    if (!decompress_payload(file, payload, error)) return false;
    version = read_u32(file.data() + 4);
    return true;
}

bool save_validate_file(const std::string& path, std::vector<uint8_t>& bytes,
                        uint32_t& version, std::string& error) {
    bytes.clear();
    if (!read_common_file(path, bytes, error)) return false;
    return save_validate_bytes(bytes, version, error);
}

bool save_write_backup_copy(const std::string& dir, const std::vector<uint8_t>& data,
                            std::string& out_path, std::string& error) {
    return write_verified_backup(dir, data, out_path, error);
}

std::string save_version_text(uint32_t version) {
    const SaveLayout* layout = save_layout_for(version);
    char text[64];
    std::snprintf(text, sizeof(text), "%s (0x%08X)", layout ? layout->label : tr("desconocida"),
                  version);
    return text;
}

uint32_t ItemSlot::raw() const { return read_u32(bytes); }
void ItemSlot::set_raw(uint32_t value) { write_u32(bytes, value); }

void ItemSlot::set_item(uint16_t id, int quantity) {
    if (id == 0 || quantity <= 0) {
        std::memset(bytes, 0, sizeof(bytes));
        return;
    }
    // Keep paint bits only when the item id does not change.
    uint32_t value = raw();
    if ((value & 0x1FFF) != id) value = 0;
    value = (value & ~0x1FFFu) | (id & 0x1FFF);
    write_u32(bytes, value);
    bytes[4] = static_cast<uint8_t>(std::min(quantity, 255));
}

bool SaveFile::load(const std::string& path, std::string& error) {
    loaded_ = false;
    dirty_ = false;
    recovered_ = false;
    // A previous failed save() leaves a fingerprint of the file it tried to
    // promote. It belongs to the previous load: never let a later load adopt
    // those bytes as its own baseline.
    pending_valid_ = false;
    pending_size_ = 0;
    pending_hash_ = 0;
    path_ = path;
    std::vector<uint8_t> file;
    std::string primary_error;
    if (!read_common_file(path, file, primary_error)) {
        struct stat st{};
        const bool missing = stat(path.c_str(), &st) != 0 && errno == ENOENT;
        const std::string previous = path + ".old";
        if (!missing) {
            error = primary_error;
            if (file_exists(previous))
                error = trf("{0} (CMNDAT.BIN existe; no se toca, y el .old se conserva)",
                            {error});
            return false;
        }
        if (!file_exists(previous)) {
            error = primary_error;
            return false;
        }
        // Validate the candidate completely before promoting it.
        std::vector<uint8_t> old_file;
        std::string old_error;
        if (!read_common_file(previous, old_file, old_error)) {
            error = trf("CMNDAT.BIN ausente y .old inválido: {0}", {old_error});
            return false;
        }
        std::vector<uint8_t> old_payload;
        if (!decompress_payload(old_file, old_payload, old_error)) {
            error = trf("CMNDAT.BIN ausente y .old no descomprime: {0}", {old_error});
            return false;
        }
        if (int err = io_rename(previous.c_str(), path.c_str())) {
            error = trf("hay un .old válido pero no se pudo restaurar: {0}", {errno_text(err)});
            return false;
        }
        file = std::move(old_file);
        recovered_ = true;
    }
    layout_ = save_layout_for(read_u32(file.data() + 4));
    // Feature offsets are version-dependent (2.0.1 / 3.0.0): pin them to the
    // save that is being opened before anything else runs.
    features::features_set_version(layout_ ? layout_->version : 0);
    if (!decompress_payload(file, data_, error)) return false;
    original_file_size_ = file.size();
    original_hash_ = fnv1a(file);
    header_.assign(file.begin(), file.begin() + kHeaderSize);
    original_data_ = data_;
    items_.resize(kInventoryCount);
    for (int i = 0; i < kInventoryCount; ++i) {
        std::memcpy(items_[i].bytes, data_.data() + layout_->inventory_offset + i * 5, 5);
    }
    loaded_ = true;
    refresh();
    // Fix now which name fields belong to the active name: later renames only
    // touch these (never another copy that happens to match a new name), and
    // going back to the loaded name restores their original bytes.
    loaded_name_ = player_name_;
    name_fields_.clear();
    if (name_valid_) {
        for (int i = 0; i < kNameCount && !player_name_.empty(); ++i) {
            const size_t offset = layout_->name_offset + static_cast<size_t>(i) * kNameSize;
            const char* slot = reinterpret_cast<const char*>(data_.data() + offset);
            if (strnlen(slot, kNameSize) == player_name_.size() &&
                std::memcmp(slot, player_name_.data(), player_name_.size()) == 0)
                name_fields_.push_back(i);
        }
        if (name_fields_.empty()) name_fields_.push_back(0);
    }
    return true;
}

bool SaveFile::has_changes() const {
    if (!loaded_ || !layout_ || data_.size() != original_data_.size()) return false;
    const size_t inv = layout_->inventory_offset;
    const size_t inv_end = inv + static_cast<size_t>(kInventoryCount) * 5;
    for (int i = 0; i < kInventoryCount; ++i)
        if (std::memcmp(items_[i].bytes, original_data_.data() + inv + i * 5, 5) != 0) return true;
    if (std::memcmp(data_.data(), original_data_.data(), inv) != 0) return true;
    return std::memcmp(data_.data() + inv_end, original_data_.data() + inv_end,
                       data_.size() - inv_end) != 0;
}

size_t SaveFile::changed_bytes() const {
    if (!loaded_ || !layout_ || data_.size() != original_data_.size()) return 0;
    const size_t inv = layout_->inventory_offset;
    const size_t inv_end = inv + static_cast<size_t>(kInventoryCount) * 5;
    size_t count = 0;
    for (size_t i = 0; i < data_.size(); ++i) {
        const uint8_t now = (i >= inv && i < inv_end) ? items_[(i - inv) / 5].bytes[(i - inv) % 5]
                                                      : data_[i];
        if (now != original_data_[i]) ++count;
    }
    return count;
}

int SaveFile::newly_collected() const {
    if (!loaded_ || !layout_ || layout_->obtained_offset == 0 ||
        layout_->obtained_count <= 0)
        return 0;
    int count = 0;
    for (size_t id = 1; id < static_cast<size_t>(layout_->obtained_count); ++id) {
        const size_t at = layout_->obtained_offset + id;
        if (original_data_[at] == 0 && data_[at] != 0) ++count;
    }
    return count;
}

void SaveFile::refresh() {
    if (!layout_) return;
    player_name_.clear();
    name_valid_ = true;
    for (int i = 0; i < kNameCount; ++i) {
        size_t offset = layout_->name_offset + static_cast<size_t>(i) * kNameSize;
        const uint8_t* text = data_.data() + offset;
        if (text[0] == '\0') continue;
        const size_t length = strnlen(reinterpret_cast<const char*>(text), kNameSize);
        if (length == kNameSize || !utf8_valid(text, length)) {
            name_valid_ = false;
            return;
        }
        player_name_.assign(reinterpret_cast<const char*>(text), length);
        return;
    }
}

bool SaveFile::set_player_name(const std::string& name, std::string& error) {
    if (!loaded_ || !layout_) {
        error = tr("no hay save cargado");
        return false;
    }
    if (name.empty() || name.find_first_not_of(" \t") == std::string::npos) {
        error = tr("el nombre no puede estar vacío");
        return false;
    }
    if (name.size() >= kNameSize) {
        error = tr("el nombre no cabe en 24 bytes UTF-8");
        return false;
    }
    if (!utf8_valid(reinterpret_cast<const uint8_t*>(name.data()), name.size())) {
        error = tr("el nombre tiene caracteres de control o UTF-8 inválido");
        return false;
    }
    if (!name_valid_) {
        error = tr("el nombre actual no es válido; repáralo antes con PokoHex");
        return false;
    }
    // Only the fields fixed at load time; the loaded name gets its original
    // bytes back (padding included), so Ash -> Gary -> Ash changes nothing.
    for (int i : name_fields_) {
        const size_t offset = layout_->name_offset + static_cast<size_t>(i) * kNameSize;
        if (name == loaded_name_) {
            std::memcpy(data_.data() + offset, original_data_.data() + offset, kNameSize);
        } else {
            std::memset(data_.data() + offset, 0, kNameSize);
            std::memcpy(data_.data() + offset, name.data(), name.size());
        }
    }
    player_name_ = name;
    name_valid_ = true;
    dirty_ = true;
    return true;
}

int32_t SaveFile::life_coins() const {
    if (!layout_ || layout_->life_coins_offset == 0) return 0;
    return read_i32(data_.data() + layout_->life_coins_offset);
}

void SaveFile::set_life_coins(int32_t value) {
    if (!layout_ || layout_->life_coins_offset == 0) return;
    if (value < 0) value = 0;
    write_u32(data_.data() + layout_->life_coins_offset, static_cast<uint32_t>(value));
    dirty_ = true;
}

void SaveFile::mark_item_collected(uint16_t id) {
    if (!layout_ || layout_->obtained_offset == 0 || layout_->obtained_count <= 0) return;
    if (id == 0 || id >= static_cast<uint16_t>(layout_->obtained_count)) return;
    uint8_t& flag = data_[layout_->obtained_offset + id];
    if (flag == 0) {
        flag = 0x43;
        dirty_ = true;
    }
}

bool SaveFile::save(const std::string& backup_dir, std::string& backup_path,
                    std::string& error) {
    backup_path.clear();
    warning_.clear();
    pending_valid_ = false;
    pending_size_ = 0;
    pending_hash_ = 0;
    if (!loaded_ || !layout_) {
        error = tr("no hay save cargado");
        return false;
    }
    // Fold the edited slots back into the payload.
    for (int i = 0; i < kInventoryCount; ++i) {
        std::memcpy(data_.data() + layout_->inventory_offset + i * 5, items_[i].bytes, 5);
    }
    if (data_ == original_data_) {
        // Nothing really changed: do not touch the SD copy.
        dirty_ = false;
        return true;
    }

    // The file must still be the one we loaded. If the game (or another tool)
    // saved in the meantime, writing now would discard those changes.
    std::vector<uint8_t> current;
    std::string read_error;
    if (!read_file(path_, current, read_error)) {
        error = trf("no se puede leer el save actual: {0}", {read_error});
        return false;
    }
    if (fnv1a(current) != original_hash_) {
        error = tr("el save cambió en la SD desde que lo abriste; vuelve a cargarlo");
        return false;
    }

    uLongf bound = compressBound(static_cast<uLong>(data_.size()));
    std::vector<uint8_t> compressed(bound);
    if (compress2(compressed.data(), &bound, data_.data(),
                  static_cast<uLong>(data_.size()), 9) != Z_OK) {
        error = tr("no se pudo comprimir el save");
        return false;
    }
    size_t length = kHeaderSize + bound;
    // Keep the original file capacity when compression shrinks; the header keeps
    // the active length, exactly like PokoHex does.
    std::vector<uint8_t> output(std::max<size_t>(length, original_file_size_), 0);
    std::memcpy(output.data(), header_.data(), kHeaderSize);
    std::memcpy(output.data() + kHeaderSize, compressed.data(), bound);
    write_u32(output.data() + 0x10, static_cast<uint32_t>(length));

    // Verify the payload before touching the SD copy.
    std::vector<uint8_t> check;
    if (!decompress_payload(output, check, error) || check != data_) {
        error = tr("la verificación interna falló; no se escribe nada");
        return false;
    }
    // Fingerprint of the exact bytes this save is about to promote. If an
    // exception escapes after the promotion, handle_save can tell "the new
    // file is on the SD and verified" from "unknown" without reopening.
    pending_size_ = output.size();
    pending_hash_ = fnv1a(output);
    pending_valid_ = true;

    if (!write_verified_backup(backup_dir, current, backup_path, error)) {
        return false;
    }

    // Write the temporary and check it on the SD before promoting it. A write,
    // fsync or close error stops here: the save has not been touched.
    const std::string temp = path_ + ".tmp";
    if (!write_file(temp, output.data(), output.size(), error)) {
        error = trf("{0}; no se toca el save (backup en {1})", {error, backup_path});
        return false;
    }
    std::vector<uint8_t> temp_check;
    if (!read_file(temp, temp_check, read_error) || temp_check != output) {
        io_remove(temp.c_str());
        error = tr("el temporal no coincide con lo verificado; no se reemplaza el save");
        return false;
    }
    temp_check.clear();
    temp_check.shrink_to_fit();
    compressed.clear();
    compressed.shrink_to_fit();
    check.clear();
    check.shrink_to_fit();

    // Keep the previous file until the new one is verified. The first move is
    // mandatory: without a safe copy we do not touch the destination.
    const std::string previous = path_ + ".old";
    if (file_exists(previous)) {
        // A .old this save did not create (an interrupted save, a manual
        // copy...) is never deleted unseen: identical to the current file (so
        // already in the verified backup) it is removed; anything else is
        // first archived as a verified copy in backup_dir.
        struct stat st{};
        if (stat(previous.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            io_remove(temp.c_str());
            error = trf("hay un {0} que no es un fichero normal; no se toca el save. "
                        "Revísalo desde el PC", {previous});
            return false;
        }
        std::string archived;
        if (st.st_size > 0) {
            std::vector<uint8_t> stray;
            std::string stray_error;
            if (!read_file(previous, stray, stray_error)) {
                io_remove(temp.c_str());
                error = trf("hay un CMNDAT.BIN.old que no se puede leer ({0}); no se toca "
                            "el save. Revísalo desde el PC", {stray_error});
                return false;
            }
            if (stray != current) {
                std::string archive_error;
                if (!write_verified_backup(backup_dir, stray, archived, archive_error, "old")) {
                    io_remove(temp.c_str());
                    error = trf("no se pudo archivar el CMNDAT.BIN.old previo ({0}); no se "
                                "toca el save", {archive_error});
                    return false;
                }
                warning_ = trf("había un CMNDAT.BIN.old de otra operación: archivado en {0}",
                               {archived});
            }
        }
        if (io_remove(previous.c_str()) != 0 || file_exists(previous)) {
            io_remove(temp.c_str());
            error = trf("no se pudo retirar el .old anterior{0}; no se toca el save",
                        {archived.empty()
                             ? std::string()
                             : trf(" (copia verificada en {0})", {archived})});
            return false;
        }
    }
    if (int err = io_rename(path_.c_str(), previous.c_str())) {
        io_remove(temp.c_str());
        error = trf("no se pudo apartar CMNDAT.BIN ({0}); no se toca el save",
                    {errno_text(err)});
        return false;
    }
    if (!file_exists(previous)) {
        const bool restored = io_rename(previous.c_str(), path_.c_str()) == 0;
        io_remove(temp.c_str());
        error = restored ? tr("no se pudo confirmar el .old; se restauró el original")
                         : trf("el original se movió a {0} pero no se pudo confirmar; "
                               "revisa esa ruta", {previous});
        return false;
    }

    // The set-aside file must be byte-identical to the one we fingerprinted.
    std::vector<uint8_t> set_aside;
    if (!read_file(previous, set_aside, read_error) || set_aside != current) {
        const bool restored = io_rename(previous.c_str(), path_.c_str()) == 0;
        io_remove(temp.c_str());
        error = restored
                    ? tr("el save cambió durante el guardado; se restauró el original")
                    : trf("el save cambió y no se pudo restaurar; original en {0}, backup "
                          "en {1}", {previous, backup_path});
        return false;
    }
    set_aside.clear();
    set_aside.shrink_to_fit();
    current.clear();
    current.shrink_to_fit();

    if (io_rename(temp.c_str(), path_.c_str()) != 0) {
        const bool restored = io_rename(previous.c_str(), path_.c_str()) == 0;
        io_remove(temp.c_str());
        error = restored
                    ? tr("no se pudo reemplazar CMNDAT.BIN; se restauró el original")
                    : trf("no se pudo reemplazar ni restaurar; original en {0}, backup en "
                          "{1}", {previous, backup_path});
        return false;
    }

    // Compare the promoted file with the exact bytes we verified (header
    // included), not just the decompressed payload.
    std::vector<uint8_t> promoted;
    if (!read_file(path_, promoted, read_error) || promoted != output) {
        io_remove(path_.c_str());
        const bool restored = io_rename(previous.c_str(), path_.c_str()) == 0;
        error = restored
                    ? tr("el fichero escrito no coincide; se restauró el original")
                    : trf("la verificación falló y no se pudo restaurar; original en {0}, "
                          "backup en {1}", {previous, backup_path});
        return false;
    }
    promoted.clear();
    promoted.shrink_to_fit();
    // The new file is verified; the .old is only a leftover now (the backup
    // keeps the previous bytes). If it cannot be removed the save still
    // succeeded, but the pending cleanup is reported (warning()); the next
    // save archives or retires it before writing.
    if (int err = io_remove(previous.c_str())) {
        warning_ += std::string(warning_.empty() ? "" : "; ") +
                    trf("no se pudo borrar {0} ({1}): limpieza pendiente; el próximo "
                        "guardado lo archivará", {previous, errno_text(err)});
    } else if (file_exists(previous)) {
        warning_ += std::string(warning_.empty() ? "" : "; ") +
                    trf("{0} sigue en la SD: limpieza pendiente", {previous});
    }
    original_data_ = data_;
    loaded_name_ = player_name_;
    original_file_size_ = pending_size_;
    original_hash_ = pending_hash_;
    dirty_ = false;
    pending_valid_ = false;
    pending_size_ = 0;
    pending_hash_ = 0;
    return true;
}

// Read-only check that the file on the SD is still the one this SaveFile
// loaded (or wrote last). Uses the same fingerprint and size save() compares, so
// both cannot disagree about "the file changed".
bool SaveFile::disk_unchanged(std::string& error) const {
    error.clear();
    if (!loaded_) {
        error = tr("no hay save cargado");
        return false;
    }
    std::vector<uint8_t> current;
    std::string read_error;
    if (!read_file(path_, current, read_error)) {
        error = trf("no se puede leer el save actual: {0}", {read_error});
        return false;
    }
    if (current.size() != original_file_size_ || fnv1a(current) != original_hash_) {
        error = tr("el save cambió en la SD desde que lo abriste; vuelve a cargarlo");
        return false;
    }
    return true;
}

SaveFile::DiskState SaveFile::disk_state(std::string& error) const {
    error.clear();
    if (!loaded_) {
        error = tr("no hay save cargado");
        return DiskState::Unknown;
    }
    std::vector<uint8_t> current;
    std::string read_error;
    if (!read_file(path_, current, read_error)) {
        error = trf("no se puede leer el save actual: {0}", {read_error});
        return DiskState::Unknown;
    }
    if (current.size() == original_file_size_ && fnv1a(current) == original_hash_)
        return DiskState::Original;
    if (pending_valid_ && current.size() == pending_size_ &&
        fnv1a(current) == pending_hash_)
        return DiskState::NewVerified;
    error = tr("el save en la SD no coincide ni con el original ni con lo que se intentó "
               "guardar");
    return DiskState::Unknown;
}

bool SaveFile::adopt_pending(std::string& error) {
    error.clear();
    if (!pending_valid_) {
        error = tr("no hay un guardado pendiente que confirmar");
        return false;
    }
    const DiskState state = disk_state(error);
    if (state != DiskState::NewVerified) return false;
    // The bytes on the SD are the verified ones; rebuild the in-memory baseline
    // so later saves and diffs use the new file. If this allocation fails the
    // caller keeps the pending fingerprint and reports the verified state.
    original_data_ = data_;
    loaded_name_ = player_name_;
    original_file_size_ = pending_size_;
    original_hash_ = pending_hash_;
    dirty_ = false;
    pending_valid_ = false;
    pending_size_ = 0;
    pending_hash_ = 0;
    return true;
}

bool SaveFile::backup_now(const std::string& backup_dir, std::string& backup_path,
                          std::string& error) {
    backup_path.clear();
    if (!loaded_) {
        error = tr("no hay save cargado");
        return false;
    }
    std::vector<uint8_t> current;
    std::string read_error;
    if (!read_file(path_, current, read_error)) {
        error = trf("no se puede leer el save actual: {0}", {read_error});
        return false;
    }
    return write_verified_backup(backup_dir, current, backup_path, error);
}
