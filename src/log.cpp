#include "log.hpp"

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>

namespace {

FILE* g_log = nullptr;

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

}  // namespace

bool log_open(const std::string& path) {
    log_close();
    const size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && !make_dirs(path.substr(0, slash))) return false;
    struct stat st{};
    if (stat(path.c_str(), &st) == 0 && st.st_size > 512 * 1024) {
        const std::string old = path + ".1";
        std::remove(old.c_str());
        std::rename(path.c_str(), old.c_str());
    }
    g_log = std::fopen(path.c_str(), "a");
    return g_log != nullptr;
}

void log_close() {
    if (g_log) {
        std::fclose(g_log);
        g_log = nullptr;
    }
}

void log_printf(const char* fmt, ...) {
    if (!g_log) return;
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
    std::fprintf(g_log, "[%s] ", stamp);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_log, fmt, args);
    va_end(args);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}
