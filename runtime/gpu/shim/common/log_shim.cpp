// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: minimal logging backend for the vendored shadPS4 GPU code (replaces
// common/logging/log.cpp, which needs spdlog and the emulator's settings). Messages go to
// stderr; the level is PS4GPU_LOG_LEVEL (0=trace .. 6=off, default 3=warning).
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <fmt/format.h>
#include "common/logging/log.h"

namespace Common::Log {

std::array<Level, NUM_LOG_CLASSES> g_class_levels = [] {
    std::array<Level, NUM_LOG_CLASSES> levels{};
    Level lvl = Level::Warning;
    if (const char* env = std::getenv("PS4GPU_LOG_LEVEL")) {
        const int v = std::atoi(env);
        if (v >= 0 && v <= 6) {
            lvl = static_cast<Level>(v);
        }
    }
    levels.fill(lvl);
    return levels;
}();

namespace {
std::mutex g_log_mutex;
constexpr const char* LevelName(Level l) {
    constexpr const char* names[] = {"Trace", "Debug", "Info", "Warning", "Error", "Critical", "Off"};
    return names[static_cast<int>(l)];
}
const char* Basename(const char* file) {
    const char* b = file;
    for (const char* p = file; *p; ++p) {
        if (*p == '/') {
            b = p + 1;
        }
    }
    return b;
}
} // namespace

void VLog(Class log_class, Level level, const char* file, int line, const char* func,
          fmt::string_view format, fmt::format_args args) {
    fmt::memory_buffer msg;
    fmt::vformat_to(fmt::appender(msg), format, args);
    std::lock_guard lock{g_log_mutex};
    std::fprintf(stderr, "[%.*s] <%s> %s:%d %s: %.*s\n", int(NameOf(log_class).size()),
                 NameOf(log_class).data(), LevelName(level), Basename(file), line, func,
                 int(msg.size()), msg.data());
    if (level >= Level::Error) {
        std::fflush(stderr);
    }
}

void Setup(std::string_view) {}
void Switch(std::string_view, bool) {}
void Shutdown() {}
void Flush() {
    std::fflush(stderr);
}
void Terminate() {}
void UpdateSinks() {}
void UpdateLogLevels(std::string_view) {}
void UpdateLogFlushLevel(std::string_view) {}

} // namespace Common::Log
