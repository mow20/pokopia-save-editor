#pragma once

// Thin wrappers over the file operations whose failure must be propagated
// (write, flush+fsync, close, rename, remove, lstat, rmdir). Host tests can inject
// errors (EIO, ENOSPC...) into the N-th call of an operation, or into every
// call on a given path, to check that every caller reports them and keeps
// the originals.

#include <cstddef>
#include <cstdio>
#include <string>

#include <sys/stat.h>

enum class IoOp { Write = 0, Fsync, Close, Rename, Remove, Lstat, Rmdir, DirSync, Count };

// Fails `count` consecutive calls of op starting with the nth one (1-based,
// counted from this call) with errno = err. Replaces any earlier rule for op.
void fsio_inject(IoOp op, int nth, int err, int count = 1);
// Fails every call of op whose path (rename: source) ends with `suffix`.
// Replaces any earlier rule for op.
void fsio_inject_path(IoOp op, const std::string& suffix, int err);
// Host tests only: makes every call of op whose path (rename: source) ends
// with `suffix` throw std::bad_alloc before touching the file. Replaces any
// earlier rule for op; the console never arms it.
void fsio_inject_alloc(IoOp op, const std::string& suffix);
void fsio_reset();

size_t io_fwrite(const void* data, size_t size, FILE* file);
// fflush + fsync. Returns 0 or an errno value. ENOSYS/EINVAL/ENOTSUP (fsync
// not available on this filesystem) count as success; any other error
// (EIO, ENOSPC...) is real and must stop the caller.
int io_sync(FILE* file);
// Like io_sync but never treats an unsupported fsync as success: the photo
// journal needs the strongest barrier the platform offers before SCSHDAT is
// touched. Returns 0 or the errno value that stopped it.
int io_sync_strict(FILE* file);
// fclose; returns 0 or an errno value. The stream is always released.
int io_close(FILE* file);
// Returns 0 or an errno value (errno is also set).
int io_rename(const char* from, const char* to);
int io_remove(const char* path);
// lstat; returns 0 or -1 with errno set (only ENOENT = absent; anything else,
// ENOTDIR included, is an error that must not be read as "absent").
int io_lstat(const char* path, struct stat* st);
// rmdir; returns 0 or an errno value.
int io_rmdir(const char* path);
// fsync of a directory entry. Returns 0 when the platform does not support it
// (ENOSYS/EINVAL/ENOTSUP); any other error is returned. Host tests can inject
// IoOp::DirSync.
int io_sync_dir(const char* path);
// True when err means "this fsync/flag is not supported here" (not a failure).
bool io_unsupported(int err);
