// SPDX-License-Identifier: GPL-2.0-only
// Game-free launcher writes. Always exercise checks in Release builds.
#include <fstream>
#include <iostream>
#include <unistd.h>

#include "launcher_folders.h"

int main() {
    char dir[] = "launcher-test-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    const auto file = std::filesystem::path(dir) / "config.toml";
    const auto read = [&] { std::ifstream f(file); return std::string(std::istreambuf_iterator<char>(f), {}); };
    const auto check = [&](bool ok, const char* name) {
        if (!ok) {
            std::cerr << "Failed: " << name << '\n';
            std::exit(1);
        }
    };
    check(SaveFolders(file, "", "").empty() && !exists(file), "skip");
    check(SaveFolders(file, "/dlc", "/saves").empty(), "first use");
    check(read().find("\"/dlc\"") != std::string::npos && read().find("\"/saves\"") != std::string::npos, "both paths");
    std::ofstream(file) << "[display]\nframeRateCap = 120\n[dlc]\nfolder = \"/old\"\n";
    setenv("PS4_FRAME_RATE_CAP", "30", 1);
    check(SaveFolders(file, "", "/save \"a\"").empty(), "write one");
    const auto saved = read();
    check(saved.find("frameRateCap = 120") != std::string::npos && saved.find("\"/old\"") != std::string::npos &&
          saved.find("/save \\\"a\\\"") != std::string::npos, "preserve and escape");
    check(!SaveFolders(file, "/bad\nname", "").empty() && read() == saved, "invalid path");
    std::ofstream(file) << "[display]\nframeRateCap = 61\n";
    const auto broken = read();
    check(!SaveFolders(file, "/dlc", "").empty() && read() == broken, "malformed settings");
    std::filesystem::remove_all(dir);
}
