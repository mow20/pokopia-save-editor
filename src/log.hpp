#pragma once

#include <string>

bool log_open(const std::string& path);
void log_close();
void log_printf(const char* fmt, ...);
