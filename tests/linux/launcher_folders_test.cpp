// SPDX-License-Identifier: GPL-2.0-only
// Game-free launcher writes. Always exercise checks in Release builds.
#include <fstream>
#include <iostream>
#include <unistd.h>

#include "launcher_folders.h"

int main() {
    char dir[] = "launcher-test-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    const std::string id = "CUSA12636";
    const auto file = std::filesystem::path(dir) / "config.toml";
    const auto read = [&] { std::ifstream f(file); return std::string(std::istreambuf_iterator<char>(f), {}); };
    const auto check = [&](bool ok, const char* name) {
        if (!ok) {
            std::cerr << "Failed: " << name << '\n';
            std::exit(1);
        }
    };
    check(LoadSettings(file).menus == "auto" && LoadSettings(file).dlc.empty() && !exists(file), "no settings yet");
    check(ChangeSettings(file, id, {"/dlc", "/saves", {}, {}, {}}).empty(), "first use");
    check(read().find("\"/dlc\"") != std::string::npos && read().find("\"/saves\"") != std::string::npos, "both paths");
    std::ofstream(file) << "[display]\nframeRateCap = 120\n[dlc]\nfolder = \"/old\"\n";
    setenv("PS4_FRAME_RATE_CAP", "30", 1);
    check(ChangeSettings(file, id, {{}, "/save \"a\"", {}, {}, {}}).empty(), "write one");
    const auto saved = read();
    check(saved.find("frameRateCap = 120") != std::string::npos && saved.find("\"/old\"") != std::string::npos &&
          saved.find("/save \\\"a\\\"") != std::string::npos, "preserve and escape");
    check(!ChangeSettings(file, id, {"/bad\nname", {}, {}, {}, {}}).empty() && read() == saved, "invalid path");
    std::ofstream(file) << "[display]\nframeRateCap = 61\n";
    const auto broken = read();
    check(!ChangeSettings(file, id, {"/dlc", {}, {}, {}, {}}).empty() && read() == broken, "malformed settings");
    // The other game's folder must be that game, extracted; its DLC goes to its own key.
    std::filesystem::remove(file);
    const auto other = std::filesystem::path(dir) / "other", dlc = std::filesystem::path(dir) / "dlc";
    std::filesystem::create_directories(other / "sce_sys");
    std::filesystem::create_directories(dlc);
    check(!ChangeSettings(file, id, {{}, {}, other.string(), {}, {}}).empty(), "other game without files");
    std::ofstream(other / "eboot.bin") << "x";
    std::ofstream(other / "sce_sys/param.sfo") << "TITLE_ID CUSA12636";
    check(!ChangeSettings(file, id, {{}, {}, other.string(), {}, {}}).empty() && !exists(file), "same game as other game");
    check(ChangeSettings(file, "CUSA12380", {{}, {}, other.string(), {}, {}}).empty(), "P3D's songs for P5D");
    std::filesystem::remove(file);
    std::ofstream(other / "sce_sys/param.sfo") << "TITLE_ID CUSA12380";
    std::ofstream(dlc / "a.pkg") << "x";
    check(!ChangeSettings(file, id, {{}, {}, other.string(), dlc.string(), {}}).empty() && !exists(file), "packages");
    std::filesystem::create_directories(dlc / "ADDON/sce_sys");
    std::ofstream(dlc / "ADDON/sce_sys/param.sfo") << "x";
    check(ChangeSettings(file, id, {{}, {}, other.string(), dlc.string(), {}}).empty(), "other game and its DLC");
    check(read().find("[otherGame]") != std::string::npos && read().find("dlcFolder = \"" + dlc.string()) != std::string::npos,
          "other game's keys");
    check(ChangeSettings(file, id, {{}, {}, {}, {}, "p5"}).empty() && LoadSettings(file).menus == "p5" &&
          LoadSettings(file).otherGame == other.string() && LoadSettings(file).otherDlc == dlc.string(), "menus and the rest kept");
    check(ChangeSettings(file, id, {{}, {}, "", "", {}}).empty() && LoadSettings(file).otherGame.empty() &&
          LoadSettings(file).otherDlc.empty() && LoadSettings(file).menus == "p5", "forget the other game");
    // Persona 4's songs.
    const auto with = [](std::string four, std::string japanese) {
        SettingsChange change;
        change.persona4 = four;
        change.persona4Japanese = japanese;
        return change;
    };
    check(!ChangeSettings(file, id, with(other.string(), "")).empty(), "another game as Persona 4");
    std::ofstream(other / "sce_sys/param.sfo") << "TITLE_ID CUSA12112";
    check(ChangeSettings(std::filesystem::path(dir) / "p5.toml", "CUSA12380", with(other.string(), "")).empty(), "Persona 4 for P5D");
    check(ChangeSettings(file, id, with(other.string(), other.string())).empty() && LoadSettings(file).persona4 == other.string() &&
          LoadSettings(file).persona4Japanese == other.string() && LoadSettings(file).persona4Dlc.empty() &&
          LoadSettings(file).menus == "p5", "Persona 4's folders");
    check(ChangeSettings(file, id, with("", "")).empty() && LoadSettings(file).persona4.empty(), "forget Persona 4");
    std::filesystem::remove_all(dir);
}
