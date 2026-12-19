// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstring>
#include <filesystem>
#include <string>

#include "ps4_config.h"

// A blank choice leaves the in-game setting alone. Never copy a process
// override into the file, and let the runtime reject malformed settings.
inline std::string SaveFolders(const std::filesystem::path& file, const std::string& dlc, const std::string& saves) {
    if (dlc.empty() && saves.empty()) return {};
    Ps4Config cfg;
    if (file.native().size() >= sizeof(cfg.path)) return "The settings path is too long.";
    if (ps4_config_load(&cfg, file.c_str(), [](const char*) -> const char* { return nullptr; }) != 0)
        return cfg.error;
    auto set = [](auto& field, const std::string& value) {
        if (value.empty()) return true;
        if (value.size() >= sizeof(field)) return false;
        for (unsigned char c : value) if (c < 0x20) return false;
        std::memcpy(field, value.c_str(), value.size() + 1);
        return true;
    };
    if (!set(cfg.file.dlc_folder, dlc) || !set(cfg.file.save_folder, saves))
        return "Choose a shorter folder path without control characters.";
    if (ps4_config_save(&cfg) != 0) return cfg.error;
    return {};
}
