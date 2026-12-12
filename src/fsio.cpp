#include "fsio.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <new>
#include <unistd.h>

namespace {

struct Rule {
    int calls = 0;   // calls seen since the rule was set
    int first = 0;   // first failing call (0 = no rule)
    int count = 0;
    int err = 0;
    std::string suffix;  // path rule (first == 0)
    bool alloc = false;  // throw std::bad_alloc instead of failing
};

Rule g_rules[static_cast<int>(IoOp::Count)];

bool ends_with(const char* path, const std::string& suffix) {
    if (!path) return false;
    const std::string text(path);
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// True when this call must throw std::bad_alloc (host tests only).
bool injected_alloc(IoOp op, const char* path) {
    const Rule& rule = g_rules[static_cast<int>(op)];
    return rule.alloc && !rule.suffix.empty() && ends_with(path, rule.suffix);
}

// True (and errno set) when this call must fail.
bool injected(IoOp op, const char* path = nullptr) {
    Rule& rule = g_rules[static_cast<int>(op)];
    if (rule.alloc) return false;
    if (!rule.suffix.empty()) {
        if (!ends_with(path, rule.suffix)) return false;
        errno = rule.err;
        return true;
    }
    if (rule.first == 0) return false;
    ++rule.calls;
    if (rule.calls >= rule.first && rule.calls < rule.first + rule.count) {
        errno = rule.err;
        return true;
    }
    return false;
}

}  // namespace

void fsio_inject(IoOp op, int nth, int err, int count) {
    Rule& rule = g_rules[static_cast<int>(op)];
    rule = Rule{};
    rule.first = nth;
    rule.count = count;
    rule.err = err;
}

void fsio_inject_path(IoOp op, const std::string& suffix, int err) {
    Rule& rule = g_rules[static_cast<int>(op)];
    rule = Rule{};
    rule.suffix = suffix;
    rule.err = err;
}

void fsio_inject_alloc(IoOp op, const std::string& suffix) {
    Rule& rule = g_rules[static_cast<int>(op)];
    rule = Rule{};
    rule.suffix = suffix;
    rule.alloc = true;
}

void fsio_reset() {
    for (Rule& rule : g_rules) rule = Rule{};
}

bool io_unsupported(int err) {
    return err == ENOSYS || err == EINVAL || err == ENOTSUP || err == EOPNOTSUPP;
}

size_t io_fwrite(const void* data, size_t size, FILE* file) {
    if (size == 0) return 0;
    if (injected(IoOp::Write)) return 0;
    return std::fwrite(data, 1, size, file);
}

int io_sync(FILE* file) {
    if (std::fflush(file) != 0) return errno ? errno : EIO;
    int err = 0;
    if (injected(IoOp::Fsync)) err = errno;  // as if fsync itself failed
    else if (fsync(fileno(file)) != 0) err = errno ? errno : EIO;
    if (err && io_unsupported(err)) return 0;
    return err;
}

int io_sync_strict(FILE* file) {
    if (std::fflush(file) != 0) return errno ? errno : EIO;
    if (injected(IoOp::Fsync)) return errno;
    if (fsync(fileno(file)) != 0) return errno ? errno : EIO;
    return 0;
}

int io_close(FILE* file) {
    if (injected(IoOp::Close)) {
        const int err = errno;
        std::fclose(file);
        errno = err;
        return err;
    }
    if (std::fclose(file) != 0) return errno ? errno : EIO;
    return 0;
}

int io_rename(const char* from, const char* to) {
    if (injected_alloc(IoOp::Rename, from)) throw std::bad_alloc{};
    if (injected(IoOp::Rename, from)) return errno;
    if (std::rename(from, to) != 0) return errno ? errno : EIO;
    return 0;
}

int io_remove(const char* path) {
    if (injected_alloc(IoOp::Remove, path)) throw std::bad_alloc{};
    if (injected(IoOp::Remove, path)) return errno;
    if (std::remove(path) != 0) return errno ? errno : EIO;
    return 0;
}

int io_lstat(const char* path, struct stat* st) {
    if (injected_alloc(IoOp::Lstat, path)) throw std::bad_alloc{};
    if (injected(IoOp::Lstat, path)) return -1;
    return lstat(path, st);
}

int io_rmdir(const char* path) {
    if (injected_alloc(IoOp::Rmdir, path)) throw std::bad_alloc{};
    if (injected(IoOp::Rmdir, path)) return errno;
    if (rmdir(path) != 0) return errno ? errno : EIO;
    return 0;
}

int io_sync_dir(const char* path) {
    if (injected(IoOp::DirSync, path)) return errno ? errno : EIO;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return errno ? errno : EIO;
    int err = 0;
    if (fsync(fd) != 0) err = errno ? errno : EIO;
    close(fd);
    if (err && io_unsupported(err)) return 0;
    return err;
}
