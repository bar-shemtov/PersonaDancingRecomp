// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include "ps4_config.h"

// What the launcher shows and changes of a game's settings file.
struct GameSettings {
    std::string dlc, saves, otherGame, otherDlc;
    std::string menus = "auto"; // "auto" (the game's own), "p3" or "p5"
    std::string persona4, persona4Dlc, persona4Japanese;
};

// Changes of a settings file: a member without a value is left alone, an empty folder is forgotten.
struct SettingsChange {
    std::optional<std::string> dlc, saves, otherGame, otherDlc, menus, persona4, persona4Dlc, persona4Japanese;
};

// The game whose songs can be added to the game with this title ID.
inline const char* OtherGameId(const std::string& title_id) {
    return title_id == "CUSA12636" ? "CUSA12380" : "CUSA12636";
}
inline std::string OtherGameName(const std::string& title_id) {
    return title_id == "CUSA12636" ? "Persona 5 Dancing" : "Persona 3 Dancing";
}

// Why `folder` is not the extracted folder of the game with this name and title ID, or "".
inline std::string CheckGameFolder(const std::filesystem::path& folder, const std::string& name, const char* id) {
    std::error_code error;
    std::ifstream sfo(folder / "sce_sys/param.sfo", std::ios::binary);
    if (!sfo || !std::filesystem::is_regular_file(folder / "eboot.bin", error))
        return "Choose the extracted folder of " + name + " that contains eboot.bin and sce_sys.";
    const std::string text((std::istreambuf_iterator<char>(sfo)), {});
    if (text.find(id) == std::string::npos) return "This folder is not " + name + " (" + id + ").";
    return {};
}
// Only the other game's data is read, so its executable may be any version.
inline std::string CheckOtherGame(const std::filesystem::path& folder, const std::string& title_id) {
    return CheckGameFolder(folder, OtherGameName(title_id), OtherGameId(title_id));
}

// Persona 4: Dancing All Night, whose songs a build of P3D can have. The build checks its executable.
inline bool TakesPersona4(const std::string& title_id) { return title_id == "CUSA12636"; }
inline std::string CheckPersona4(const std::filesystem::path& folder, const std::string& title_id) {
    if (!TakesPersona4(title_id)) return "Persona 4's songs cannot be added to this game yet.";
    return CheckGameFolder(folder, "Persona 4: Dancing All Night", "CUSA12112");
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

inline const char* NoOverride(const char*) { return nullptr; }

// The settings in the file; the defaults when it is missing or cannot be read.
inline GameSettings LoadSettings(const std::filesystem::path& file) {
    static const char* const menus[] = {"auto", "p3", "p5"};
    Ps4Config cfg;
    if (file.native().size() >= sizeof(cfg.path) || ps4_config_load(&cfg, file.c_str(), NoOverride) != 0) return {};
    return {cfg.file.dlc_folder, cfg.file.save_folder, cfg.file.other_game_folder, cfg.file.other_dlc_folder,
            menus[cfg.file.menu_look], cfg.file.persona4_folder[PS4_PERSONA4_GAME], cfg.file.persona4_folder[PS4_PERSONA4_DLC],
            cfg.file.persona4_folder[PS4_PERSONA4_JAPANESE]};
}

// Writes the changes and returns "", or says why nothing was written. Never copy a process override into the
// file, and let the runtime reject malformed settings.
inline std::string ChangeSettings(const std::filesystem::path& file, const std::string& title_id, const SettingsChange& change) {
    if (change.otherGame && !change.otherGame->empty())
        if (auto error = CheckOtherGame(*change.otherGame, title_id); !error.empty()) return error;
    for (const auto* four : {&change.persona4, &change.persona4Japanese})
        if (*four && !(*four)->empty())
            if (auto error = CheckPersona4(**four, title_id); !error.empty()) return error;
    for (const auto* dlc : {&change.dlc, &change.otherDlc, &change.persona4Dlc})
        if (*dlc && !(*dlc)->empty())
            if (auto error = CheckDlc(**dlc); !error.empty()) return error;
    Ps4Config cfg;
    if (file.native().size() >= sizeof(cfg.path)) return "The settings path is too long.";
    if (ps4_config_load(&cfg, file.c_str(), NoOverride) != 0) return cfg.error;
    auto set = [](auto& field, const std::optional<std::string>& value) {
        if (!value) return true;
        if (value->size() >= sizeof(field)) return false;
        for (unsigned char c : *value) if (c < 0x20) return false;
        std::memcpy(field, value->c_str(), value->size() + 1);
        return true;
    };
    if (!set(cfg.file.dlc_folder, change.dlc) || !set(cfg.file.save_folder, change.saves) ||
        !set(cfg.file.other_game_folder, change.otherGame) || !set(cfg.file.other_dlc_folder, change.otherDlc) ||
        !set(cfg.file.persona4_folder[PS4_PERSONA4_GAME], change.persona4) ||
        !set(cfg.file.persona4_folder[PS4_PERSONA4_DLC], change.persona4Dlc) ||
        !set(cfg.file.persona4_folder[PS4_PERSONA4_JAPANESE], change.persona4Japanese))
        return "Choose a shorter folder path without control characters.";
    if (change.menus)
        cfg.file.menu_look = *change.menus == "p3" ? PS4_MENU_LOOK_P3 : *change.menus == "p5" ? PS4_MENU_LOOK_P5 : PS4_MENU_LOOK_AUTO;
    if (ps4_config_save(&cfg) != 0) return cfg.error;
    return {};
}
