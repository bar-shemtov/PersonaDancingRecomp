// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: replaces common/path_util.cpp (emulator user directories). GPU code only asks for
// dump/cache directories; they live under $PS4GPU_USER_DIR (default ./ps4gpu-user).
#include <cstdlib>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#include "common/path_util.h"

namespace Common::FS {

std::string PathToUTF8String(const std::filesystem::path& path);

const std::filesystem::path& GetUserPath(PathType type) {
    static const std::filesystem::path root = [] {
        const char* env = std::getenv("PS4GPU_USER_DIR");
        if (env && *env) {
            return std::filesystem::path(env);
        }
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // An iOS app's working directory can be read-only (its bundle, or a game folder used in
        // place); the app container's Documents is always writable. HOME is the container on iOS.
        if (const char* home = std::getenv("HOME"); home && *home) {
            return std::filesystem::path(home) / "Documents" / "ps4gpu-user";
        }
#endif
        return std::filesystem::path("ps4gpu-user");
    }();
    static std::filesystem::path paths[64];
    auto& p = paths[static_cast<size_t>(type) % 64];
    if (p.empty()) {
        p = root / std::to_string(static_cast<int>(type));
    }
    return p;
}

std::string GetUserPathString(PathType type) {
    return PathToUTF8String(GetUserPath(type));
}

std::string PathToUTF8String(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string{u8.begin(), u8.end()};
}

} // namespace Common::FS
