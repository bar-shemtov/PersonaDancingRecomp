// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "ps4_config.h"

// The folders of the second setup page; a blank one leaves its setting alone.
struct ExtraFolders {
    std::string dlc, saves, otherGame, otherDlc;
};

// The game whose songs can be added to the game with this title ID.
inline const char* OtherGameId(const std::string& title_id) {
    return title_id == "CUSA12636" ? "CUSA12380" : "CUSA12636";
}
inline std::string OtherGameName(const std::string& title_id) {
    return title_id == "CUSA12636" ? "Persona 5 Dancing" : "Persona 3 Dancing";
}

// Why `folder` cannot be the other game's extracted folder, or "". Only its data is read, so its
// executable may be any version.
inline std::string CheckOtherGame(const std::filesystem::path& folder, const std::string& title_id) {
    std::error_code error;
    const std::string name = OtherGameName(title_id);
    std::ifstream sfo(folder / "sce_sys/param.sfo", std::ios::binary);
    if (!sfo || !std::filesystem::is_regular_file(folder / "eboot.bin", error))
        return "Choose the extracted folder of " + name + " that contains eboot.bin and sce_sys.";
    const std::string text((std::istreambuf_iterator<char>(sfo)), {});
    if (text.find(OtherGameId(title_id)) == std::string::npos)
        return "This folder is not " + name + " (" + OtherGameId(title_id) + ").";
    return {};
}

// A folder of packages that were not extracted would list no add-ons.
inline std::string CheckDlc(const std::filesystem::path& folder) {
    std::error_code error;
    bool packages = false;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (std::filesystem::exists(entry.path() / "sce_sys/param.sfo", error)) return {};
        packages |= entry.path().extension() == ".pkg";
    }
    return packages ? "The DLC folder " + folder.string() + " contains .pkg packages. Extract them first, one folder per add-on."
                    : std::string();
}

// The other game's folder that the game's settings name, or "".
inline std::string SavedOtherGame(const std::filesystem::path& file) {
    Ps4Config cfg;
    if (file.native().size() >= sizeof(cfg.path) ||
        ps4_config_load(&cfg, file.c_str(), [](const char*) -> const char* { return nullptr; }) != 0) return {};
    return cfg.file.other_game_folder;
}

// A blank choice leaves the in-game setting alone. Never copy a process
// override into the file, and let the runtime reject malformed settings.
inline std::string SaveFolders(const std::filesystem::path& file, const std::string& title_id, const ExtraFolders& chosen) {
    if (chosen.dlc.empty() && chosen.saves.empty() && chosen.otherGame.empty() && chosen.otherDlc.empty()) return {};
    if (!chosen.otherGame.empty())
        if (auto error = CheckOtherGame(chosen.otherGame, title_id); !error.empty()) return error;
    for (const auto* dlc : {&chosen.dlc, &chosen.otherDlc})
        if (!dlc->empty())
            if (auto error = CheckDlc(*dlc); !error.empty()) return error;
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
    if (!set(cfg.file.dlc_folder, chosen.dlc) || !set(cfg.file.save_folder, chosen.saves) ||
        !set(cfg.file.other_game_folder, chosen.otherGame) || !set(cfg.file.other_dlc_folder, chosen.otherDlc))
        return "Choose a shorter folder path without control characters.";
    if (ps4_config_save(&cfg) != 0) return cfg.error;
    return {};
}
