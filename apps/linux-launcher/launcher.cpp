// SPDX-License-Identifier: GPL-2.0-only
//
// Persona Dancing Recomp: the Linux launcher, after apps/macos-launcher (docs/dev/linux-port.md, Launcher).
// It contains no game code. It asks for the user's decrypted folders of Persona 3 Dancing and Persona 5
// Dancing, one or both, runs tools/linux_build.py from this repository checkout to translate and compile a
// game on this computer, then starts it as its own process. With both, each game gets the songs, dancers and
// SOCIAL of the other. Everything game-derived lives under $XDG_DATA_HOME/PS4Recomp/<TITLE_ID>/ (by
// default ~/.local/share/PS4Recomp), the same data root the Linux game uses.

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "launcher_folders.h"
#include "launcher_theme.h"

namespace fs = std::filesystem;
namespace ui = launcher_theme;
using ps4gpu_theme::Color;

extern char** environ;

namespace {

constexpr const char* kAppName = "Persona Dancing Recomp";

double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// MARK: - Small JSON (flat objects of strings and numbers)

std::string JsonQuote(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buffer[8];
                snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out += buffer;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out + "\"";
}

// The string and number members of one flat JSON object; nested values and anything malformed are skipped.
std::map<std::string, std::string> JsonFlat(const std::string& text) {
    std::map<std::string, std::string> out;
    size_t i = 0;
    auto skip = [&] { while (i < text.size() && strchr(" \t\r\n,:{}", text[i])) ++i; };
    auto string = [&](std::string& value) -> bool {
        if (i >= text.size() || text[i] != '"') return false;
        ++i;
        while (i < text.size() && text[i] != '"') {
            char c = text[i++];
            if (c == '\\' && i < text.size()) {
                c = text[i++];
                if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
                else if (c == 'u' && i + 4 <= text.size()) {
                    const unsigned code = std::strtoul(text.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    if (code < 0x80) value += static_cast<char>(code);
                    else if (code < 0x800) { value += static_cast<char>(0xC0 | code >> 6); value += static_cast<char>(0x80 | (code & 63)); }
                    else { value += static_cast<char>(0xE0 | code >> 12); value += static_cast<char>(0x80 | (code >> 6 & 63)); value += static_cast<char>(0x80 | (code & 63)); }
                    continue;
                }
            }
            value += c;
        }
        ++i;
        return true;
    };
    while (true) {
        skip();
        std::string key, value;
        if (!string(key)) break;
        skip();
        if (i < text.size() && text[i] == '"') {
            string(value);
            out[key] = value;
        } else {
            const size_t start = i;
            while (i < text.size() && !strchr(",}\n", text[i])) ++i;
            value = text.substr(start, i - start);
            while (!value.empty() && value.back() == ' ') value.pop_back();
            if (!value.empty() && value != "null") out[key] = value;
        }
    }
    return out;
}

std::string ReadFile(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

bool WriteFileAtomic(const fs::path& path, const std::string& text) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    const fs::path temporary = path.string() + ".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return false;
        stream << text;
        if (!stream) return false;
    }
    fs::rename(temporary, path, error);
    return !error;
}

std::string Tail(const std::string& text, size_t lines) {
    size_t count = 0, i = text.size();
    if (i > 0 && text[i - 1] == '\n') --i;
    while (i > 0) {
        if (text[i - 1] == '\n' && ++count == lines) break;
        --i;
    }
    return text.substr(i);
}

// MARK: - Data root and settings

// $XDG_DATA_HOME/PS4Recomp (an absolute path), else ~/.local/share/PS4Recomp, as the Linux game.
fs::path DataRoot() {
    const char* xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0] == '/') return fs::path(xdg) / "PS4Recomp";
    const char* home = getenv("HOME");
    return fs::path(home && home[0] == '/' ? home : "/") / ".local/share/PS4Recomp";
}

// A path for display, with the home folder as ~.
std::string Pretty(const fs::path& path) {
    const char* home = getenv("HOME");
    const std::string text = path.string();
    if (home && home[0] == '/' && text.rfind(std::string(home) + "/", 0) == 0) return "~" + text.substr(strlen(home));
    return text;
}

// launcher.json: the folders of the games. Everything else lives in each game's own config.toml.
struct Settings {
    std::map<std::string, std::string> folders; // title ID -> its folder
    bool together = true;                        // each game gets the other's songs
    std::string gameFolder, dlcFolder, savesFolder; // of launchers that knew one game

    static fs::path File() { return DataRoot() / "launcher.json"; }

    static Settings Load() {
        auto values = JsonFlat(ReadFile(File()));
        Settings out;
        for (const char* id : {"CUSA12636", "CUSA12380"})
            if (!values[id].empty()) out.folders[id] = values[id];
        out.together = values["together"] != "false";
        out.gameFolder = values["gameFolder"];
        out.dlcFolder = values["dlcFolder"];
        out.savesFolder = values["savesFolder"];
        return out;
    }

    bool Save() const {
        std::string text = "{\n";
        for (const auto& [id, folder] : folders) text += "  " + JsonQuote(id) + " : " + JsonQuote(folder) + ",\n";
        return WriteFileAtomic(File(), text + "  \"together\" : " + (together ? "true" : "false") + "\n}\n");
    }
};

// MARK: - Child processes

// One child in its own process group, so a cancel reaches everything it started (Ninja, the compiler).
// Output goes to a pipe the main loop reads, or straight to a file.
class Child {
public:
    ~Child() { if (fd_ >= 0) close(fd_); }

    bool Start(const std::vector<std::string>& args, const std::string& cwd,
               const std::map<std::string, std::string>& env, const std::string& output_file, std::string* error) {
        std::vector<std::string> environment;
        for (char** e = environ; *e; ++e) {
            const std::string entry = *e;
            const std::string key = entry.substr(0, entry.find('='));
            if (!env.count(key)) environment.push_back(entry);
        }
        for (const auto& [key, value] : env) {
            if (!value.empty()) environment.push_back(key + "=" + value);
        }
        // The child changes directory through /bin/sh: posix_spawn_file_actions_addchdir_np needs
        // glibc 2.29, and the AppImage is built against glibc 2.28.
        static const std::string shell = "/bin/sh", script = "cd \"$0\" && exec \"$@\"", dash_c = "-c";
        std::vector<char*> argv, envp;
        for (const std::string* a : {&shell, &dash_c, &script, &cwd}) argv.push_back(const_cast<char*>(a->c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        for (const auto& e : environment) envp.push_back(const_cast<char*>(e.c_str()));
        envp.push_back(nullptr);

        int out = -1, pipe_fds[2] = {-1, -1};
        if (output_file.empty()) {
            if (pipe2(pipe_fds, O_CLOEXEC) != 0) { *error = strerror(errno); return false; }
            out = pipe_fds[1];
        } else {
            out = open(output_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (out < 0) { *error = output_file + ": " + strerror(errno); return false; }
        }
        const int null_in = open("/dev/null", O_RDONLY | O_CLOEXEC);
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attributes;
        posix_spawn_file_actions_init(&actions);
        posix_spawnattr_init(&attributes);
        posix_spawn_file_actions_adddup2(&actions, null_in, 0);
        posix_spawn_file_actions_adddup2(&actions, out, 1);
        posix_spawn_file_actions_adddup2(&actions, out, 2);
        posix_spawnattr_setpgroup(&attributes, 0);
        sigset_t defaults;
        sigemptyset(&defaults);
        sigaddset(&defaults, SIGPIPE);
        posix_spawnattr_setsigdefault(&attributes, &defaults);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF);
        const int status = posix_spawn(&pid_, shell.c_str(), &actions, &attributes, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attributes);
        close(null_in);
        close(out);
        if (status != 0) {
            if (pipe_fds[0] >= 0) close(pipe_fds[0]);
            pid_ = -1;
            *error = args[0] + ": " + strerror(status);
            return false;
        }
        fd_ = pipe_fds[0];
        if (fd_ >= 0) fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL) | O_NONBLOCK);
        return true;
    }

    // New output since the last call (empty for a file child).
    std::string Read() {
        std::string out;
        if (fd_ < 0) return out;
        char buffer[16384];
        while (true) {
            const ssize_t n = read(fd_, buffer, sizeof buffer);
            if (n > 0) { out.append(buffer, static_cast<size_t>(n)); continue; }
            if (n == 0) { close(fd_); fd_ = -1; }
            break;
        }
        return out;
    }

    // The wait status once the process has ended.
    std::optional<int> Poll() {
        if (pid_ < 0) return status_;
        int status = 0;
        if (waitpid(pid_, &status, WNOHANG) == pid_) {
            pid_ = -1;
            status_ = status;
        }
        return status_;
    }

    void Signal(int sig) { if (pid_ > 0) kill(-pid_, sig); }
    bool Running() const { return pid_ > 0; }
    pid_t Pid() const { return pid_; }

private:
    pid_t pid_ = -1;
    int fd_ = -1;
    std::optional<int> status_;
};

std::string DescribeExit(int status) {
    if (WIFSIGNALED(status)) return "signal " + std::to_string(WTERMSIG(status));
    return "status " + std::to_string(WEXITSTATUS(status));
}

bool ExitedCleanly(int status) { return WIFEXITED(status) && WEXITSTATUS(status) == 0; }

// MARK: - Model

enum class State { None, Checking, Invalid, Unbuilt, Stale, Ready, Building, Running };

struct Notice {
    std::string text;
    bool error = false;
    std::string log;
};

// One of the two games and what is known about it.
struct Game {
    std::string id;
    ui::Look look;
    std::string name, subtitle;
    std::string folder;
    State state = State::None;
    std::string note; // why it is invalid, or has to be built
    std::string version, executable, workingDir;
    GameSettings settings; // of its config.toml
    Notice notice;

    bool Usable() const { return state >= State::Unbuilt; }
    fs::path Files() const { return DataRoot() / id; }
    fs::path BuildBase() const { return Files() / "app-build"; }
    fs::path Config() const {
        const char* path = getenv("PS4_CONFIG_PATH");
        return path && *path ? fs::absolute(path) : Files() / "config.toml";
    }
};

// What lies over the two games.
enum class PanelKind { None, Settings, Log, Tools };

class Launcher {
public:
    SDL_Window* window = nullptr;
    fs::path repo; // the checkout with tools/linux_build.py
    Game games[2] = {{"CUSA12636", ui::Look::P3, "Persona 3", "Dancing in Moonlight", {}, State::None, {}, {}, {}, {}, {}, {}},
                     {"CUSA12380", ui::Look::P5, "Persona 5", "Dancing in Starlight", {}, State::None, {}, {}, {}, {}, {}, {}}};
    bool together = true;
    PanelKind panel = PanelKind::None;
    int panelGame = 0;
    std::string stageMessage, toolsMessage;
    float percent = -1.f;
    std::string logText;
    unsigned logVersion = 0;
    bool autoplay = false;

    bool Busy() const { return child_ || game_; }
    bool Both() const { return games[0].Usable() && games[1].Usable(); }
    bool Choosing() const { return static_cast<bool>(onChosen_); }
    void Open(PanelKind kind, int i) { panel = kind; panelGame = i; }

    // For the names of the development pictures.
    std::string ScreenName() const {
        static const char* const names[] = {"none", "checking", "invalid", "unbuilt", "stale", "ready", "building", "running"};
        static const char* const panels[] = {"", "-settings", "-log", "-tools"};
        return std::string(names[static_cast<int>(games[0].state)]) + "-" + names[static_cast<int>(games[1].state)] +
               panels[static_cast<int>(panel)];
    }

    // MARK: folders

    void Start() {
        settings_ = Settings::Load();
        together = settings_.together;
        if (repo.empty()) {
            games[0].notice = {"The project folder with tools/linux_build.py was not found. Start the launcher from its build "
                               "folder inside the repository, or pass --repo /path/to/PersonaDancingRecomp.", true, ""};
        }
        for (Game& game : games) game.folder = settings_.folders[game.id];
        if (settings_.folders["CUSA12636"].empty() && settings_.folders["CUSA12380"].empty() && !settings_.gameFolder.empty())
            Add(settings_.gameFolder, 0, true);
        for (int i = 0; i < 2; ++i)
            if (!games[i].folder.empty()) Refresh(i);
    }

    // A folder was chosen or dropped: it goes to the game it holds, whichever side it was given to.
    void Add(const std::string& folder, int side, bool quietly = false) {
        games[side].notice = {};
        const State before = games[side].state;
        games[side].state = State::Checking;
        Check(folder, [this, folder, side, before, quietly](const CheckResult& result) {
            if (games[side].state == State::Checking) games[side].state = before;
            int i = 0;
            while (i < 2 && games[i].id != result.title_id) ++i;
            if (i == 2) { games[side].notice = {result.error.empty() ? "This folder is neither game." : result.error, true, ""}; return; }
            if (i != side && !quietly)
                games[i].notice = {"This is the folder of " + games[i].name + " Dancing, so it was added here.", false, ""};
            games[i].folder = folder;
            // Launchers before the shared settings file kept these two themselves.
            if (folder == settings_.gameFolder) {
                SettingsChange change;
                const GameSettings now = LoadSettings(games[i].Config());
                if (now.dlc.empty() && !settings_.dlcFolder.empty()) change.dlc = settings_.dlcFolder;
                if (now.saves.empty() && !settings_.savesFolder.empty()) change.saves = settings_.savesFolder;
                if (change.dlc || change.saves) Report(i, ChangeSettings(games[i].Config(), games[i].id, change));
            }
            Save();
            Accept(i, result);
        });
    }

    // Forgets the folder. The build, the saves and the settings stay.
    void Remove(int i) {
        games[i].folder.clear();
        games[i].state = State::None;
        games[i].notice = {};
        panel = PanelKind::None;
        Save();
        Connect(true);
    }

    void Choose(const std::string& current, std::function<void(const std::string&)> done) {
        if (Choosing()) return;
        onChosen_ = std::move(done);
        SDL_ShowOpenFolderDialog(&Launcher::FolderChosen, this, window, current.empty() ? nullptr : current.c_str(), false);
    }
    void ChooseGame(int i) {
        Choose(games[i].folder, [this, i](const std::string& folder) { Add(folder, i); });
    }

    // Checks a game's folder, then looks at its last build and its settings.
    void Refresh(int i) {
        if (games[i].folder.empty() || games[i].state == State::Running) return;
        if (!games[i].Usable()) games[i].state = State::Checking;
        Check(games[i].folder, [this, i, folder = games[i].folder](const CheckResult& result) {
            if (games[i].folder != folder) return;
            if (result.title_id != games[i].id) {
                games[i].state = State::Invalid;
                games[i].note = result.error.empty() ? "This folder is not " + games[i].name + " Dancing." : result.error;
                return;
            }
            Accept(i, result);
        });
    }

    void SetTogether(bool on) {
        together = on;
        Save();
        Connect(true);
    }

    // Changes a game's settings file and shows what it says then.
    void Change(int i, const SettingsChange& change) {
        Report(i, ChangeSettings(games[i].Config(), games[i].id, change));
        Look(i);
        Connect();
    }

    // MARK: build

    void Build(int i) {
        if (games[i].folder.empty() || repo.empty() || Busy()) return;
        building_ = i;
        games[i].notice = {};
        games[i].state = State::Building;
        stageMessage = "Checking the build tools…";
        stage_ = "check";
        percent = -1.f;
        logText.clear();
        ++logVersion;
        cancelled_ = false;
        buildStarted_ = Now();
        std::string error;
        child_ = std::make_unique<Child>();
        if (!child_->Start({Python(), "tools/linux_preflight.py", "--stage", "translator"}, repo.string(), ToolEnv(), "",
                           &error)) {
            child_.reset();
            BuildEnded(true, "python3 could not be started: " + error);
            return;
        }
        preflight_ = true;
        childOutput_.clear();
    }

    void Cancel() {
        if (!child_ || cancelled_) return;
        cancelled_ = true;
        child_->Signal(SIGTERM);
        cancelSent_ = Now();
    }

    // MARK: play

    void Play(int i) {
        Game& game = games[i];
        if (game.folder.empty() || game.executable.empty() || Busy()) return;
        const fs::path logs = game.Files() / "logs";
        std::error_code error;
        fs::create_directories(logs, error);
        const fs::path log = logs / "game.log";
        // Keep the previous run's log (one generation) for a bug report about the run before.
        if (fs::exists(log, error)) fs::rename(log, logs / "game.previous.log", error);
        // A relative override must resolve to the same file after changing the child's working directory.
        std::map<std::string, std::string> env = {{"PS4_APP_DIR", game.folder}};
        if (getenv("PS4_CONFIG_PATH")) env["PS4_CONFIG_PATH"] = game.Config().string();
        std::string failure;
        auto child = std::make_unique<Child>();
        if (!child->Start({game.executable}, game.workingDir, env, log.string(), &failure)) {
            game.notice = {"The game could not be started: " + failure, true, ""};
            return;
        }
        game_ = std::move(child);
        playing_ = i;
        gameLog_ = log;
        stopRequested_ = false;
        game.notice = {};
        game.state = State::Running;
        runStarted = Now();
    }
    double runStarted = 0.0;

    void StopGame() {
        if (game_ && !stopRequested_) { stopRequested_ = true; game_->Signal(SIGTERM); cancelSent_ = Now(); }
    }

    void ShowFiles(int i) {
        std::error_code error;
        fs::create_directories(games[i].Files(), error);
        SDL_OpenURL(("file://" + games[i].Files().string()).c_str());
    }

    // Called every frame: child output, exits and folder-dialog results.
    void Update() {
        std::optional<std::string> chosen;
        {
            std::lock_guard<std::mutex> lock(chosenMutex_);
            chosen.swap(chosen_);
        }
        if (chosen) {
            auto done = std::move(onChosen_);
            onChosen_ = nullptr;
            if (done && !chosen->empty()) done(*chosen);
        }
        PollCheck();
        if (child_) PollBuild();
        if (game_) PollGame();
        if (autoplay && !Busy() && !check_ && checks_.empty()) {
            for (int i = 0; i < 2; ++i) {
                if (!games[i].Usable()) continue;
                if (games[i].state == State::Ready) { autoplay = false; Play(i); }
                else Build(i);
                break;
            }
        }
    }

    // Stop a build or check when the launcher closes; a running game keeps running on its own.
    void Shutdown() {
        for (Child* c : {child_.get(), check_.get()}) {
            if (c && c->Running()) {
                c->Signal(SIGTERM);
                for (int i = 0; i < 50 && c->Running(); ++i) { c->Poll(); std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
                c->Signal(SIGKILL);
                c->Poll();
            }
        }
    }

private:
    struct CheckResult { std::string title_id, version, error; };
    struct CheckJob { std::string folder; std::function<void(const CheckResult&)> done; };
    Settings settings_;
    std::unique_ptr<Child> child_, check_, game_;
    std::deque<CheckJob> checks_; // the first one runs in check_
    std::string checkOutput_, childOutput_, pendingLine_, stage_;
    std::string adoptedDlc_[2]; // of a game found in the other's settings
    bool preflight_ = false, cancelled_ = false, stopRequested_ = false;
    int building_ = 0, playing_ = 0;
    fs::path gameLog_;
    double cancelSent_ = 0.0, buildStarted_ = 0.0;
    std::string builtOtherGame_, builtPersona4_; // of the build that runs
    std::function<void(const std::string&)> onChosen_;
    std::mutex chosenMutex_;
    std::optional<std::string> chosen_;
    std::ofstream buildLog_;

    void Report(int i, const std::string& error) {
        if (!error.empty()) games[i].notice = {error, true, ""};
        else if (games[i].notice.error) games[i].notice = {};
    }

    void Save() {
        Settings out;
        for (const Game& game : games)
            if (!game.folder.empty()) out.folders[game.id] = game.folder;
        out.together = together;
        if (!out.Save()) games[0].notice = {"Could not save " + Pretty(Settings::File()), true, ""};
    }

    void Accept(int i, const CheckResult& result) {
        games[i].version = result.version;
        if (games[i].state != State::Building && games[i].state != State::Running) games[i].state = State::Unbuilt;
        Look(i);
        // The other game's folder in this game's settings, from the earlier launcher or CONFIG, is that game's.
        Game& other = games[1 - i];
        if (together && other.folder.empty() && other.state == State::None && !games[i].settings.otherGame.empty()) {
            adoptedDlc_[1 - i] = games[i].settings.otherDlc;
            Add(games[i].settings.otherGame, 1 - i, true);
        }
        if (!adoptedDlc_[i].empty()) {
            const std::string dlc = std::move(adoptedDlc_[i]);
            adoptedDlc_[i].clear();
            if (games[i].settings.dlc.empty()) { SettingsChange change; change.dlc = dlc; Change(i, change); return; }
        }
        Connect();
    }

    // Writes each game's folders into the other's settings, or takes them out. PS4_CONFIG_PATH names one
    // file for both games, so it is left alone.
    void Connect(bool clear = false) {
        if (const char* path = getenv("PS4_CONFIG_PATH"); path && *path) return;
        for (int i = 0; i < 2; ++i) {
            Game& game = games[i];
            const Game& other = games[1 - i];
            if (!game.Usable() || game.state == State::Building) continue;
            SettingsChange change;
            if (together && other.Usable()) {
                if (game.settings.otherGame != other.folder) change.otherGame = other.folder;
                if (game.settings.otherDlc != other.settings.dlc) change.otherDlc = other.settings.dlc;
            } else if (clear) {
                if (!game.settings.otherGame.empty()) change.otherGame = "";
                if (!game.settings.otherDlc.empty()) change.otherDlc = "";
            }
            if (!change.otherGame && !change.otherDlc) continue;
            Report(i, ChangeSettings(game.Config(), game.id, change));
            Look(i);
        }
    }

    // Reads a game's settings and its last build: executable, workingDir and why it should be built again.
    void Look(int i) {
        Game& game = games[i];
        if (!game.Usable()) return;
        game.settings = LoadSettings(game.Config());
        if (game.state == State::Building || game.state == State::Running) return;
        game.executable.clear();
        game.workingDir.clear();
        game.note.clear();
        game.state = State::Unbuilt;
        const fs::path current = game.BuildBase() / "current", app = current / "translated" / "ps4_app";
        auto stamp = JsonFlat(ReadFile(current / "stamp.json"));
        std::error_code error;
        if (!fs::is_regular_file(app, error) || stamp.empty()) return;
        game.executable = app.string();
        game.workingDir = app.parent_path().string();
        game.state = State::Stale;
        if (stamp["game_folder"] != game.folder) {
            // The executable is the same pinned version, but the build read this folder's modules.
            game.note = "The game folder changed; the game is built again to use it.";
        } else if (stamp["other_game"] != game.settings.otherGame) {
            // Its songs and events bring their own display, which is code of its executable.
            game.note = "The other game was added or changed; the game is built again.";
        } else if (stamp["persona4"] != game.settings.persona4) {
            game.note = "Persona 4 was added or removed; the game is built again.";
        } else if (const std::string source = SourceRevision(); !source.empty() && stamp["source"] != source) {
            game.note = "The project's source changed since the last build (" + stamp["source"] + " → " + source + ").";
        } else {
            game.state = State::Ready;
        }
    }

    // Inside the AppImage (decision 0012) the tools run with its own Python, and the source revision is the
    // one the kit was built from (kit/kit.json); in a checkout, python3 from PATH and git describe.
    std::string Python() const {
        std::error_code error;
        const fs::path bundled = repo / "kit/python/bin/python3";
        return !repo.empty() && fs::is_regular_file(bundled, error) ? bundled.string() : "python3";
    }

    std::string SourceRevision() const {
        if (repo.empty()) return "";
        if (std::ifstream kit(repo / "kit/kit.json"); kit) {
            const std::string text((std::istreambuf_iterator<char>(kit)), std::istreambuf_iterator<char>());
            const std::string key = "\"source\": \"";
            const size_t start = text.find(key);
            const size_t end = start == std::string::npos ? start : text.find('"', start + key.size());
            return end == std::string::npos ? "" : text.substr(start + key.size(), end - start - key.size());
        }
        const std::string command = "git -C '" + repo.string() + "' describe --always --dirty --abbrev=12 2>/dev/null";
        std::string out;
        if (FILE* pipe = popen(command.c_str(), "r")) {
            char buffer[256];
            while (fgets(buffer, sizeof buffer, pipe)) out += buffer;
            pclose(pipe);
        }
        while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
        return out;
    }

    // The local Go toolchain and cache under build/linux, when present (docs/dev/linux-port.md).
    std::map<std::string, std::string> ToolEnv() const {
        std::map<std::string, std::string> env;
        const fs::path go = repo / "build/linux/go/bin";
        std::error_code error;
        if (const fs::path kit = repo / "kit/bin"; fs::is_directory(kit, error)) {
            const char* path = getenv("PATH");
            env["PATH"] = kit.string() + ":" + (path ? path : "/usr/bin:/bin");
            return env;
        }
        if (fs::is_directory(go, error)) {
            const char* path = getenv("PATH");
            env["PATH"] = go.string() + ":" + (path ? path : "/usr/bin:/bin");
            if (!getenv("GOCACHE")) env["GOCACHE"] = (repo / "build/linux/go-cache").string();
        }
        return env;
    }

    static void SDLCALL FolderChosen(void* userdata, const char* const* files, int) {
        auto* self = static_cast<Launcher*>(userdata);
        {
            std::lock_guard<std::mutex> lock(self->chosenMutex_);
            self->chosen_ = files && files[0] ? files[0] : "";
        }
        SDL_Event wake{};
        wake.type = SDL_EVENT_USER;
        SDL_PushEvent(&wake);
    }

    // tools/linux_build.py --check of one folder after the other; `done` is called from Update.
    void Check(const std::string& folder, std::function<void(const CheckResult&)> done) {
        checks_.push_back({folder, std::move(done)});
    }

    void PollCheck() {
        CheckResult result;
        if (!check_) {
            if (checks_.empty()) return;
            check_ = std::make_unique<Child>();
            checkOutput_.clear();
            std::string error;
            if (!repo.empty() && check_->Start({Python(), "tools/linux_build.py", "--check", "--game", checks_.front().folder},
                                               repo.string(), ToolEnv(), "", &error)) return;
            result.error = repo.empty() ? "The game cannot be checked without the project folder." : "python3 could not be started: " + error;
        } else {
            checkOutput_ += check_->Read();
            const auto status = check_->Poll();
            if (!status) return;
            checkOutput_ += check_->Read();
            std::string json;
            std::istringstream lines(checkOutput_);
            for (std::string line; std::getline(lines, line);)
                if (!line.empty() && line[0] == '{') json = line;
            if (ExitedCleanly(*status) && !json.empty()) {
                auto game = JsonFlat(json);
                result = {game["title_id"], game["app_ver"], ""};
            } else {
                std::string text = Tail(checkOutput_, 1);
                while (!text.empty() && text.back() == '\n') text.pop_back();
                result.error = text.rfind("usage:", 0) == 0 || text.empty() ? "This folder cannot be used." : text;
            }
        }
        check_.reset();
        const auto done = std::move(checks_.front().done);
        checks_.pop_front();
        done(result);
    }

    static std::string StageName(const std::string& stage) {
        static const std::map<std::string, std::string> names = {
            {"check", "checking the build tools"}, {"prepare", "preparing the executable"},
            {"translator", "building the translator"}, {"translate", "translating"},
            {"configure", "configuring"}, {"compile", "compiling"}};
        auto it = names.find(stage);
        return it == names.end() ? stage : it->second;
    }

    void AppendLog(const std::string& text) {
        if (text.empty()) return;
        logText += text;
        if (logText.size() > 64 * 1024) logText = Tail(logText.substr(logText.size() - 48 * 1024), 400);
        ++logVersion;
        if (buildLog_) buildLog_ << text << std::flush;
    }

    void ParseBuildLine(const std::string& line) {
        static const std::string marker = "==> stage ";
        if (line.rfind(marker, 0) == 0) {
            const size_t colon = line.find(':', marker.size());
            stage_ = line.substr(marker.size(), colon == std::string::npos ? std::string::npos : colon - marker.size());
            stageMessage = colon == std::string::npos ? "" : line.substr(colon + 2) + "…";
            percent = stage_ == "compile" ? 0.f : -1.f;
        } else if (stage_ == "compile" && line.size() > 3 && line[0] == '[') {
            unsigned done = 0, total = 0;
            if (sscanf(line.c_str(), "[%u/%u]", &done, &total) == 2 && total > 0) {
                percent = 100.f * done / total;
                stageMessage = "Compiling " + std::to_string(done) + " of " + std::to_string(total);
            }
        }
    }

    void PollBuild() {
        std::string out = child_->Read();
        if (preflight_) {
            childOutput_ += out;
        } else {
            AppendLog(out);
            pendingLine_ += out;
            size_t newline;
            while ((newline = pendingLine_.find('\n')) != std::string::npos) {
                ParseBuildLine(pendingLine_.substr(0, newline));
                pendingLine_.erase(0, newline + 1);
            }
        }
        if (cancelled_ && child_->Running() && Now() - cancelSent_ > 10.0) child_->Signal(SIGKILL);
        const auto status = child_->Poll();
        if (!status) return;
        if (preflight_) {
            childOutput_ += child_->Read();
            child_.reset();
            if (cancelled_) { BuildEnded(false, "The build was cancelled."); return; }
            if (!ExitedCleanly(*status)) {
                std::string missing;
                std::istringstream lines(childOutput_);
                for (std::string line; std::getline(lines, line);) {
                    if (line.find("MISSING") != std::string::npos || line.find("not ready") != std::string::npos) {
                        missing += line + "\n";
                    }
                }
                toolsMessage = "Building the game needs these tools, found missing by tools/linux_preflight.py:\n\n" +
                               missing + "\nInstall them with your distribution's package manager (see "
                               "docs/dev/linux-port.md), then choose Check Again.";
                BuildEnded(false, "");
                Open(PanelKind::Tools, building_);
                return;
            }
            StartLinuxBuild();
            return;
        }
        AppendLog(child_->Read());
        child_.reset();
        buildLog_.close();
        Game& game = games[building_];
        const fs::path base = game.BuildBase(), staging = base / "staging";
        std::error_code error;
        if (cancelled_) {
            fs::remove_all(staging, error);
            BuildEnded(false, "The build was cancelled.");
            return;
        }
        if (!ExitedCleanly(*status) || !fs::is_regular_file(staging / "translated" / "ps4_app", error)) {
            std::string reason;
            std::istringstream lines(logText);
            for (std::string line; std::getline(lines, line);) {
                if (line.find("build failed") != std::string::npos || line.find("error:") != std::string::npos ||
                    line.rfind("FAILED:", 0) == 0) {
                    if (reason.empty() || line.find("build failed") != std::string::npos) reason = line;
                }
            }
            if (reason.empty()) reason = "tools/linux_build.py ended with " + DescribeExit(*status) + ".";
            fs::remove_all(staging, error);
            BuildEnded(true, "Failed while " + StageName(stage_) + ": " + reason +
                                 "\nRun python3 tools/linux_preflight.py --stage audio to list missing prerequisites.");
            return;
        }
        // Swap the new build in; a failed or cancelled build leaves the previous one in place.
        const long seconds = static_cast<long>(Now() - buildStarted_);
        std::string stamp = "{\n  \"game_folder\" : " + JsonQuote(game.folder) + ",\n  \"source\" : " +
                            JsonQuote(SourceRevision()) + ",\n  \"other_game\" : " + JsonQuote(builtOtherGame_) +
                            ",\n  \"persona4\" : " + JsonQuote(builtPersona4_) + ",\n  \"seconds\" : " +
                            std::to_string(seconds) + ",\n  \"title_id\" : " + JsonQuote(game.id) + "\n}\n";
        WriteFileAtomic(staging / "stamp.json", stamp);
        fs::copy_file(base / "build.log", staging / "build.log", fs::copy_options::overwrite_existing, error);
        const fs::path current = base / "current", previous = base / "previous";
        fs::remove_all(previous, error);
        if (fs::exists(current, error)) fs::rename(current, previous, error);
        fs::rename(staging, current, error);
        if (error) {
            BuildEnded(true, "The build finished but could not be moved into place: " + error.message());
            return;
        }
        fs::remove_all(previous, error);
        char text[64];
        snprintf(text, sizeof text, "Built in %ld min %02ld s.", seconds / 60, seconds % 60);
        BuildEnded(false, text);
    }

    void StartLinuxBuild() {
        const Game& game = games[building_];
        const fs::path base = game.BuildBase(), staging = base / "staging";
        std::error_code error;
        fs::remove_all(staging, error);
        fs::create_directories(base, error);
        buildLog_.open(base / "build.log", std::ios::trunc);
        const unsigned jobs = std::thread::hardware_concurrency() ? std::thread::hardware_concurrency() : 4;
        std::string failure;
        child_ = std::make_unique<Child>();
        pendingLine_.clear();
        std::vector<std::string> command = {Python(), "-u", "tools/linux_build.py", "--game", game.folder,
                                            "--output", staging.string(), "--jobs", std::to_string(jobs)};
        builtOtherGame_ = game.settings.otherGame;
        builtPersona4_ = game.settings.persona4;
        if (!builtPersona4_.empty()) command.insert(command.end(), {"--persona4", builtPersona4_});
        if (!builtOtherGame_.empty()) command.insert(command.end(), {"--other-game", builtOtherGame_});
        if (!child_->Start(command, repo.string(), ToolEnv(), "", &failure)) {
            child_.reset();
            BuildEnded(true, "tools/linux_build.py could not be started: " + failure);
            return;
        }
        preflight_ = false;
        stage_ = "prepare";
        stageMessage = "Starting…";
    }

    void BuildEnded(bool error, const std::string& text) {
        Game& game = games[building_];
        game.state = State::Unbuilt;
        game.notice = {text, error, error ? logText : ""};
        if (error) autoplay = false;
        Look(building_);
        Connect();
        if (panel == PanelKind::Log) panel = PanelKind::None;
    }

    void PollGame() {
        if (stopRequested_ && game_->Running() && Now() - cancelSent_ > 5.0) game_->Signal(SIGKILL);
        const auto status = game_->Poll();
        if (!status) return;
        game_.reset();
        Game& game = games[playing_];
        game.state = State::Unbuilt;
        // CONFIG in the game writes the same settings file.
        Look(playing_);
        Connect();
        SDL_RaiseWindow(window);
        if (!stopRequested_ && !ExitedCleanly(*status))
            game.notice = {"The game ended with " + DescribeExit(*status) + ".", true, Tail(ReadFile(gameLog_), 200)};
    }
};

// MARK: - Views

void Text(const std::string& text, unsigned rgb, float size = ui::kBody, ImFont* font = nullptr) {
    ImGui::PushFont(font ? font : ui::fonts.body, size);
    ImGui::PushStyleColor(ImGuiCol_Text, Color(rgb));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// The main action of a screen also answers Return, unless keyboard focus is on another control.
bool DefaultAction() {
    return !ImGui::GetIO().NavVisible && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
}
bool BackAction() {
    return ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
}

// Text on the backdrop. Persona 5's half is busy, so it gets a dark plate.
void OnBackdrop(ui::Look look, const std::string& text, bool warning = false) {
    const std::string shown = warning ? "!  " + text : text;
    const float width = 340.f;
    if (look == ui::Look::P3) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        Text(shown, PS4_UI_WHITE, ui::kBody, ui::fonts.bold);
        ImGui::PopTextWrapPos();
        return;
    }
    ui::Panel plate;
    plate.Begin(width, PS4_UI_SPACE_L);
    Text(shown, PS4_UI_WHITE, ui::kBody, ui::fonts.bold);
    plate.End(look, ui::Col(PS4_UI_P5_BLACK), 0, 0.f, true);
}

void NoticeView(Launcher& model, int i) {
    const Notice& notice = model.games[i].notice;
    if (notice.text.empty()) return;
    ui::Panel box;
    box.Begin(340.f, PS4_UI_SPACE_M);
    ui::MarkedText(notice.error ? ui::Mark::Error : ui::Mark::Info, notice.error ? PS4_UI_DANGER : PS4_UI_INK, notice.text);
    if (!notice.log.empty() && ui::Button("Show Log", model.games[i].look)) model.Open(PanelKind::Log, i);
    box.End(ui::Look::P3, ui::Col(PS4_UI_PAPER));
}

// What is in this game, as in its song list: short white lines on the plate.
void Facts(const Game& game) {
    const bool joined = !game.settings.otherGame.empty();
    const std::string all = joined ? "all three games" : game.name + " and 4";
    std::string text = !game.settings.persona4.empty() ? "Songs and dancers of " + all : joined ? "Songs and dancers of both games" : "Songs of " + game.name;
    text += game.settings.dlc.empty() ? "\nNo DLC folder" : joined && !game.settings.otherDlc.empty() ? "\nDLC of both games" : "\nDLC added";
    text += game.settings.menus == "p3" ? "\nMenus of Persona 3" : game.settings.menus == "p5" ? "\nMenus of Persona 5" : "\nIts own menus";
    OnBackdrop(game.look, text);
}

// One game: its name, what it is ready for and one main button.
void GameSide(Launcher& model, int i, ImVec2 pos) {
    Game& game = model.games[i];
    ImGui::PushID(i);
    ImGui::SetCursorScreenPos(pos);
    ImGui::BeginGroup();
    ui::GameTitle(game.look, game.name, game.subtitle);
    const bool idle = !model.Busy() && !model.Choosing();
    const auto big = [&](const char* label) {
        const bool pressed = ui::Button(label, game.look, ui::Kind::Big, idle);
        ImGui::Dummy(ImVec2(0.f, 2.f));
        return pressed;
    };
    switch (game.state) {
    case State::None:
        if (big("Add game")) model.ChooseGame(i);
        OnBackdrop(game.look, "Choose your decrypted game folder, or drop it here. It contains eboot.bin and sce_sys.");
        break;
    case State::Checking:
        OnBackdrop(game.look, "Checking the game files…");
        break;
    case State::Invalid:
        OnBackdrop(game.look, game.note, true);
        if (ui::Button("Choose Folder…", game.look, ui::Kind::Main, idle)) model.ChooseGame(i);
        ImGui::SameLine();
        if (ui::Button("Remove", game.look, ui::Kind::Plain, idle)) model.Remove(i);
        break;
    case State::Unbuilt:
        if (big("Build")) model.Build(i);
        OnBackdrop(game.look, "Takes a few minutes and about 2 GB of free space. The game is made on this computer, from your files.");
        break;
    case State::Stale:
        if (big("Update")) model.Build(i);
        OnBackdrop(game.look, game.note);
        break;
    case State::Ready:
        if (big("Play")) model.Play(i);
        break;
    case State::Building:
        ui::ShadowText(ImGui::GetWindowDrawList(), ui::fonts.heavy, ui::kBig, ImGui::GetCursorScreenPos(), "BUILDING", ui::Shadow(game.look));
        ImGui::Dummy(ImVec2(0.f, ui::kBig + PS4_UI_SPACE_XS));
        ui::ProgressBar(game.look, model.percent / 100.f, 330.f);
        OnBackdrop(game.look, model.stageMessage.empty() ? "Working…" : model.stageMessage);
        if (ui::Button("Details", game.look)) model.Open(PanelKind::Log, i);
        ImGui::SameLine();
        if (ui::Button("Cancel", game.look) || (model.panel == PanelKind::None && BackAction())) model.Cancel();
        break;
    case State::Running:
        OnBackdrop(game.look, Now() - model.runStarted < 3.0 ? "Starting the game…" : "The game is running in its own window.");
        if (ui::Button("Stop Game", game.look)) model.StopGame();
        break;
    }
    NoticeView(model, i);
    if (game.Usable() && game.state != State::Building) {
        Facts(game);
        if (ui::Button("Folders & options…", game.look, ui::Kind::Plain, idle)) model.Open(PanelKind::Settings, i);
    }
    ImGui::EndGroup();
    ImGui::PopID();
}

// Along the bottom, over both halves: whether the games share their songs.
constexpr float kBarHeight = 62.f;
void TogetherBar(Launcher& model, ImVec2 size) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float top = size.y - kBarHeight;
    draw->AddRectFilled(ImVec2(0.f, top), size, ui::Col(PS4_UI_P5_BLACK));
    draw->AddRectFilled(ImVec2(0.f, top), ImVec2(size.x, top + 3.f), ui::Col(PS4_UI_WHITE));
    float x = 34.f;
    const float middle = top + 1.5f + kBarHeight / 2.f;
    if (model.Both()) {
        ImGui::SetCursorScreenPos(ImVec2(x, middle - 12.f));
        if (ui::Switch("together", model.together, !model.Busy())) model.SetTogether(!model.together);
        x += 84.f + PS4_UI_SPACE_L;
    }
    const std::string title = "BOTH IN ONE";
    const ImVec2 t = ui::TextSize(ui::fonts.heavy, ui::kHeading, title);
    draw->AddText(ui::fonts.heavy, ui::kHeading, ImVec2(x, middle - t.y / 2.f), ui::Col(PS4_UI_WHITE), title.c_str());
    x += t.x + PS4_UI_SPACE_L;
    const std::string text = model.Both()
        ? "Songs, dancers, outfits and SOCIAL of both games in either one. Each keeps its own look and progress."
        : "Add both games to have the songs, dancers and SOCIAL of both in either one.";
    const float wrap = size.x - x - 34.f;
    const ImVec2 b = ui::TextSize(ui::fonts.body, ui::kCaption, text, wrap);
    draw->AddText(ui::fonts.body, ui::kCaption, ImVec2(x, middle - b.y / 2.f), ui::Col(PS4_UI_P5_MUTED), text.c_str(), nullptr, wrap);
}

// Buttons at the right edge of a panel's row, right to left; they stay in reading order for the keyboard.
float RightOf(float left, float width, std::initializer_list<std::string> labels) {
    float total = -PS4_UI_SPACE_S;
    for (const std::string& label : labels) total += ui::ButtonSize(label).x + PS4_UI_SPACE_S;
    return left + width - total;
}

void Line(float width) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + 1.f), ui::Col(PS4_UI_PAPER_LINE));
    ImGui::Dummy(ImVec2(width, 1.f));
}

// The text shortened in the middle to fit, for a path.
std::string Fit(const std::string& text, float width) {
    if (ui::TextSize(ui::fonts.body, ui::kBody, text).x <= width) return text;
    for (size_t keep = text.size() / 2; keep > 4; --keep) {
        size_t a = keep, b = text.size() - keep;
        while (a > 0 && (text[a] & 0xC0) == 0x80) --a; // whole characters
        while (b < text.size() && (text[b] & 0xC0) == 0x80) ++b;
        const std::string shorter = text.substr(0, a) + "…" + text.substr(b);
        if (ui::TextSize(ui::fonts.body, ui::kBody, shorter).x <= width) return shorter;
    }
    return text;
}

// One folder: its name, the path or what it is for, and its buttons.
enum class RowAction { None, Choose, Clear };
RowAction FolderRow(const Game& game, const char* label, const std::string& path, const std::string& detail,
                    const std::string& clear, float width) {
    ImGui::PushID(label);
    RowAction action = RowAction::None;
    const ImVec2 start = ImGui::GetCursorPos();
    const std::string choose = path.empty() ? "Choose…" : "Change…";
    const float right = path.empty() ? RightOf(start.x, width, {choose}) : RightOf(start.x, width, {clear, choose});
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.f, 1.f));
    Text(label, PS4_UI_INK, ui::kBody + 1.f, ui::fonts.bold);
    if (!path.empty()) Text(Fit(Pretty(path), right - start.x - PS4_UI_SPACE_L), PS4_UI_INK);
    if (path.empty() || &path == &game.folder) Text(detail, PS4_UI_INK_SOFT, ui::kCaption);
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    const ImVec2 after = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(right, start.y + 2.f));
    if (!path.empty()) {
        if (ui::Button(clear, game.look)) action = RowAction::Clear;
        ImGui::SameLine();
    }
    if (ui::Button(choose, game.look)) action = RowAction::Choose;
    ImGui::SetCursorPos(ImVec2(start.x, std::max(after.y, start.y + 36.f + static_cast<float>(PS4_UI_SPACE_S))));
    ImGui::Dummy(ImVec2(0.f, 0.f));
    ImGui::PopID();
    return action;
}

// A game's folders and options. A change is saved at once.
void SettingsPanel(Launcher& model, int i, float width) {
    const Game& game = model.games[i];
    const auto folder = [&](const char* label, const std::string& path, const std::string& detail,
                            std::optional<std::string> SettingsChange::*which) {
        const RowAction action = FolderRow(game, label, path, detail, "Clear", width);
        const auto change = [&model, i, which](const std::string& value) {
            SettingsChange out;
            out.*which = value;
            model.Change(i, out);
        };
        if (action == RowAction::Choose) model.Choose(path, change);
        if (action == RowAction::Clear) change("");
    };
    const RowAction action = FolderRow(game, "Game", game.folder, game.id + ", version " + game.version, "Remove", width);
    if (action == RowAction::Choose) model.ChooseGame(i);
    if (action == RowAction::Clear) { model.Remove(i); return; }
    Line(width);
    folder("DLC", game.settings.dlc, "One folder for each add-on. Optional.", &SettingsChange::dlc);
    folder("Saves", game.settings.saves, "In the launcher's own folder", &SettingsChange::saves);
    if (TakesPersona4(game.id)) {
        Line(width);
        folder("Persona 4", game.settings.persona4, "Dancing All Night (CUSA12112): adds its songs, dancers and outfits. Optional.",
               &SettingsChange::persona4);
        if (!game.settings.persona4.empty()) {
            folder("Persona 4 DLC", game.settings.persona4Dlc, "One folder for each add-on. Optional.", &SettingsChange::persona4Dlc);
            folder("Persona 4 in Japanese", game.settings.persona4Japanese, "A folder of the game with Japanese voices. Optional.",
                   &SettingsChange::persona4Japanese);
        }
    }
    Line(width);
    const ImVec2 start = ImGui::GetCursorPos();
    ImGui::SetCursorPosY(start.y + 8.f);
    Text("Menus", PS4_UI_INK, ui::kBody + 1.f, ui::fonts.bold);
    if (model.Both() && model.together) {
        ImGui::SetCursorPos(ImVec2(RightOf(start.x, width, {"Its own", "Persona 3", "Persona 5"}), start.y));
        const char* const values[][2] = {{"auto", "Its own"}, {"p3", "Persona 3"}, {"p5", "Persona 5"}};
        for (const auto& [value, label] : values) {
            const bool selected = game.settings.menus == value;
            if (ui::Button(label, game.look, selected ? ui::Kind::Main : ui::Kind::Plain) && !selected) {
                SettingsChange change;
                change.menus = value;
                model.Change(i, change);
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();
    } else {
        const std::string text = "Combine both games to choose";
        ImGui::SetCursorPos(ImVec2(start.x + width - ui::TextSize(ui::fonts.body, ui::kCaption, text).x, start.y + 9.f));
        Text(text, PS4_UI_INK_SOFT, ui::kCaption);
    }
    if (game.notice.error) ui::MarkedText(ui::Mark::Error, PS4_UI_DANGER, game.notice.text);
    Line(width);
    const float left = ImGui::GetCursorPosX();
    if (ui::Button("Build Again", game.look)) { model.panel = PanelKind::None; model.Build(i); }
    ImGui::SameLine();
    if (ui::Button("Show Files", game.look)) model.ShowFiles(i);
    ImGui::SameLine();
    ImGui::SetCursorPosX(RightOf(left, width, {"Done"}));
    if (ui::Button("Done", game.look, ui::Kind::Main) || DefaultAction()) model.panel = PanelKind::None;
}

void LogPanel(Launcher& model, int i, float width) {
    static unsigned seen = 0;
    const Game& game = model.games[i];
    const std::string& log = game.state == State::Building || game.notice.log.empty() ? model.logText : game.notice.log;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Color(PS4_UI_WHITE));
    ImGui::PushStyleColor(ImGuiCol_Border, Color(PS4_UI_PAPER_LINE));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(PS4_UI_SPACE_S, PS4_UI_SPACE_S));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
    ImGui::BeginChild("log", ImVec2(width, 300.f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushFont(ui::fonts.mono, ui::kCaption - 1.f);
    ImGui::PushStyleColor(ImGuiCol_Text, Color(PS4_UI_INK));
    ImGui::TextUnformatted(log.c_str(), log.c_str() + log.size());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (seen != model.logVersion || ImGui::IsWindowAppearing()) {
        ImGui::SetScrollHereY(1.f);
        seen = model.logVersion;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::SetCursorPosX(RightOf(ImGui::GetCursorPosX(), width, {"Done"}));
    if (ui::Button("Done", game.look, ui::Kind::Main) || DefaultAction()) model.panel = PanelKind::None;
}

void ToolsPanel(Launcher& model, int i, float width) {
    const Game& game = model.games[i];
    Text(model.toolsMessage, PS4_UI_INK);
    ImGui::SetCursorPosX(RightOf(ImGui::GetCursorPosX(), width, {"Cancel", "Check Again"}));
    if (ui::Button("Cancel", game.look)) model.panel = PanelKind::None;
    ImGui::SameLine();
    if (ui::Button("Check Again", game.look, ui::Kind::Main) || DefaultAction()) { model.panel = PanelKind::None; model.Build(i); }
}

constexpr ImGuiWindowFlags kScreenFlags =
    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
    ImGuiWindowFlags_NoSavedSettings;

void PanelScreen(Launcher& model, ImVec2 size) {
    const PanelKind kind = model.panel;
    const int i = model.panelGame;
    const Game& game = model.games[i];
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Color(0x000000, 0.6f));
    ImGui::Begin("panel", nullptr, kScreenFlags);
    ImGui::PopStyleColor();
    if (ImGui::IsWindowAppearing()) ImGui::SetWindowFocus();
    const float width = std::min(640.f, size.x - 48.f);
    static float height = 380.f; // of the last frame, to place the box in the middle
    const ImVec2 pos((size.x - width) / 2.f, std::max(12.f, (size.y - height) / 2.f));
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + ui::kTagOverlap));
    ui::Panel box;
    box.Begin(width, 22.f);
    ImGui::Dummy(ImVec2(0.f, 2.f));
    const float inner = width - 44.f;
    switch (kind) {
    case PanelKind::Settings: SettingsPanel(model, i, inner); break;
    case PanelKind::Log: LogPanel(model, i, inner); break;
    case PanelKind::Tools: ToolsPanel(model, i, inner); break;
    case PanelKind::None: break;
    }
    const ImVec2 end = box.End(game.look, ui::Col(PS4_UI_PAPER), ui::Col(game.look == ui::Look::P3 ? PS4_UI_CYAN : PS4_UI_P5_BLACK), 3.f);
    height = end.y - pos.y;
    ui::PanelTag(ImGui::GetWindowDrawList(), game.look,
                 kind == PanelKind::Settings ? game.name + " Dancing" : kind == PanelKind::Log ? "Log" : "Build tools needed", pos);
    if (BackAction() && !model.Choosing()) model.panel = PanelKind::None;
    ImGui::End();
}

void Screen(Launcher& model) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ui::Backdrop(ImGui::GetBackgroundDrawList(), size);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("launcher", nullptr, kScreenFlags | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);
    GameSide(model, 0, ImVec2(34.f, 34.f));
    GameSide(model, 1, ImVec2(size.x * 0.585f, 34.f));
    TogetherBar(model, size);
    ImGui::End();
    if (model.panel != PanelKind::None) PanelScreen(model, size);
}

volatile sig_atomic_t shotRequested = 0;

// MARK: - Fonts

std::string FontFile(const char* pattern) {
    const std::string command = std::string("fc-match -f '%{file}' '") + pattern + "' 2>/dev/null";
    std::string out;
    if (FILE* pipe = popen(command.c_str(), "r")) {
        char buffer[1024];
        while (fgets(buffer, sizeof buffer, pipe)) out += buffer;
        pclose(pipe);
    }
    std::error_code error;
    return !out.empty() && fs::is_regular_file(out, error) ? out : "";
}

// The upright system font through fontconfig, in the weights of the four roles. Nothing is bundled.
void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    auto load = [&](const char* pattern) -> ImFont* {
        const std::string file = FontFile(pattern);
        return file.empty() ? nullptr : io.Fonts->AddFontFromFileTTF(file.c_str(), ui::kBody);
    };
    ImFont* body = load("sans-serif:weight=medium");
    if (!body) body = io.Fonts->AddFontDefault();
    ui::fonts.body = body;
    ui::fonts.bold = load("sans-serif:bold");
    if (!ui::fonts.bold) ui::fonts.bold = body;
    ui::fonts.heavy = load("sans-serif:weight=black");
    if (!ui::fonts.heavy) ui::fonts.heavy = ui::fonts.bold;
    ui::fonts.mono = load("monospace");
    if (!ui::fonts.mono) ui::fonts.mono = body;
}

fs::path FindRepo(const char* argv0) {
    std::error_code error;
    fs::path exe = fs::read_symlink("/proc/self/exe", error);
    if (error) exe = fs::absolute(argv0, error);
    for (fs::path dir = exe.parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_regular_file(dir / "tools/linux_build.py", error)) return dir;
        if (dir == dir.root_path()) break;
    }
    return {};
}

// Development only: every screen with sample content, rendered offscreen to PNG files.
int Preview(SDL_Renderer* renderer, SDL_Window* window, Launcher& model, const fs::path& output, float scale) {
    std::error_code error;
    fs::create_directories(output, error);
    struct Shot { const char* name; std::function<void()> set; };
    const std::string games = "/home/player/Games/";
    const auto reset = [&model] {
        for (Game& game : model.games) {
            game.folder.clear(); game.state = State::None; game.note.clear(); game.notice = {}; game.settings = {};
        }
        model.panel = PanelKind::None; model.stageMessage.clear(); model.percent = -1.f; model.logText.clear();
    };
    const auto set = [&](int i, State state, const std::string& note = "") {
        Game& game = model.games[i];
        game.folder = games + game.id; game.version = "01.00"; game.state = state; game.note = note;
    };
    const auto join = [&] {
        for (int i = 0; i < 2; ++i) {
            model.games[i].settings.otherGame = model.games[1 - i].folder;
            model.games[i].settings.dlc = games + (i == 0 ? "DLC 3" : "DLC 5");
            model.games[1 - i].settings.otherDlc = model.games[i].settings.dlc;
        }
    };
    const std::vector<Shot> shots = {
        {"1-empty", [&] {}},
        {"2-one-game", [&] { set(0, State::Unbuilt); }},
        {"3-building", [&] {
            set(0, State::Ready); set(1, State::Building); join();
            model.stageMessage = "Compiling 1234 of 2938"; model.percent = 42.f;
        }},
        {"4-ready", [&] { set(0, State::Ready); set(1, State::Ready); join(); model.games[0].settings.menus = "p5"; }},
        {"5-update", [&] {
            set(0, State::Stale, "The other game was added or changed; the game is built again."); set(1, State::Ready); join();
            model.games[1].notice = {"Built in 6 min 12 s.", false, ""};
        }},
        {"6-errors", [&] {
            set(0, State::Invalid, "/home/player/Downloads is not an extracted game folder: eboot.bin is missing (choose the folder that contains eboot.bin and sce_sys)");
            set(1, State::Ready);
            model.games[1].notice = {"The game ended with signal 11.", true, "fatal: unsupported import sceExample (0x0000000000a1b2c0)\n"};
        }},
        {"7-settings-p3", [&] { set(0, State::Ready); set(1, State::Ready); join(); model.Open(PanelKind::Settings, 0); }},
        {"8-settings-p5", [&] { set(0, State::Ready); set(1, State::Ready); join(); model.games[1].settings.menus = "p5"; model.Open(PanelKind::Settings, 1); }},
        {"11-settings-persona4", [&] {
            set(0, State::Ready); set(1, State::Ready); join(); model.Open(PanelKind::Settings, 0);
            model.games[0].settings.persona4 = games + "CUSA12112"; model.games[0].settings.persona4Dlc = games + "DLC 4";
        }},
        {"9-tools", [&] {
            set(0, State::Unbuilt); model.Open(PanelKind::Tools, 0);
            model.toolsMessage = "Building the game needs these tools, found missing by tools/linux_preflight.py:\n\n  MISSING Go: go not found\ntranslator stage: not ready, missing: Go\n\nInstall them with your distribution's package manager (see docs/dev/linux-port.md), then choose Check Again.";
        }},
        {"10-log", [&] {
            set(0, State::Building); model.Open(PanelKind::Log, 0);
            for (int i = 1210; i <= 1234; ++i) model.logText += "[" + std::to_string(i) + "/2938] ./cc-linux -O2 -c src/func_" + std::to_string(i) + ".c -o src/func_" + std::to_string(i) + ".c.o\n";
            ++model.logVersion;
        }},
    };
    int width = 0, height = 0;
    SDL_GetWindowSize(window, &width, &height);
    // The window is hidden at scale 1; the PNG files use the scale given instead.
    ImGui::GetPlatformIO().Platform_GetWindowFramebufferScale = nullptr;
    SDL_Texture* target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                            static_cast<int>(width * scale), static_cast<int>(height * scale));
    for (const Shot& shot : shots) {
        reset();
        shot.set();
        // Some frames: the first lays out, the last draws with settled sizes and scrolling.
        for (int frame = 0; frame < 4; ++frame) {
            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::GetIO().DisplayFramebufferScale = ImVec2(scale, scale);
            ImGui::NewFrame();
            Screen(model);
            ImGui::Render();
            SDL_SetRenderTarget(renderer, target);
            SDL_SetRenderScale(renderer, scale, scale);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        }
        SDL_SetRenderScale(renderer, 1.f, 1.f);
        SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
        const fs::path file = output / (std::string(shot.name) + ".png");
        if (!surface || !SDL_SavePNG(surface, file.c_str())) {
            fprintf(stderr, "preview %s: %s\n", shot.name, SDL_GetError());
            return 1;
        }
        SDL_DestroySurface(surface);
        printf("%s\n", file.c_str());
    }
    SDL_SetRenderTarget(renderer, nullptr);
    SDL_DestroyTexture(target);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Launcher model;
    std::string preview;
    float scale = 2.f;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--repo" && i + 1 < argc) model.repo = fs::absolute(argv[++i]);
        else if (arg == "--preview" && i + 1 < argc) preview = argv[++i];
        else if (arg == "--scale" && i + 1 < argc) scale = std::strtof(argv[++i], nullptr);
        else {
            fprintf(stderr, "usage: %s [--repo CHECKOUT] [--preview DIR [--scale N]]\n", argv[0]);
            return 2;
        }
    }
    if (model.repo.empty()) model.repo = FindRepo(argv[0]);
    else if (!fs::is_regular_file(model.repo / "tools/linux_build.py")) model.repo.clear();
    // Development only (no UI): PS4RECOMP_LAUNCHER_AUTOPLAY=1 builds the first game when it has to and plays it, as on macOS.
    const char* autoplay = getenv("PS4RECOMP_LAUNCHER_AUTOPLAY");
    model.autoplay = autoplay && std::string(autoplay) == "1";
    signal(SIGPIPE, SIG_IGN);
    // Development only: PS4RECOMP_LAUNCHER_SHOTS=DIR saves the window's own frame as PNG when the screen
    // changes and on SIGUSR1, without capturing anything else on the desktop.
    const char* shots = getenv("PS4RECOMP_LAUNCHER_SHOTS");
    if (shots && shots[0]) signal(SIGUSR1, [](int) { shotRequested = 1; });

    SDL_SetHint(SDL_HINT_APP_ID, "persona-dancing-recomp-launcher");
    SDL_SetAppMetadata(kAppName, "1.0", "persona-dancing-recomp-launcher");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (preview.empty() ? 0 : SDL_WINDOW_HIDDEN);
    SDL_Window* window = SDL_CreateWindow(kAppName, 940, 580, flags);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 860, 560);
    SDL_SetRenderVSync(renderer, 1);
    model.window = window;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGuiStyle& style = ImGui::GetStyle();
    ps4gpu_theme::ApplyStyle(style);
    style.WindowBorderSize = 0.f;
    style.DisabledAlpha = 0.45f;
    style.ScrollbarSize = 12.f;
    style.ItemSpacing = ImVec2(PS4_UI_SPACE_S, PS4_UI_SPACE_M);
    style.Colors[ImGuiCol_ScrollbarBg] = Color(PS4_UI_INK, 0.f);
    style.Colors[ImGuiCol_ScrollbarGrab] = Color(PS4_UI_ROW, 0.55f);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = Color(PS4_UI_ROW, 0.75f);
    style.Colors[ImGuiCol_ScrollbarGrabActive] = Color(PS4_UI_ROW);
    style.Colors[ImGuiCol_NavCursor] = Color(PS4_UI_ORANGE);
    LoadFonts();
    style.FontSizeBase = ui::kBody;
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    int result = 0;
    if (!preview.empty()) {
        result = Preview(renderer, window, model, preview, scale > 0.f ? scale : 1.f);
    } else {
        model.Start();
        bool running = true;
        std::string shown = model.ScreenName();
        int settle = 3, shot = 0;
        while (running) {
            SDL_Event event;
            // Idle at 10 Hz for child output; input wakes the loop at once.
            if (SDL_WaitEventTimeout(&event, 100)) {
                do {
                    ImGui_ImplSDL3_ProcessEvent(&event);
                    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data && !model.Busy() && model.panel == PanelKind::None) {
                        int width = 0;
                        SDL_GetWindowSize(window, &width, nullptr);
                        model.Add(event.drop.data, event.drop.x < width / 2.f ? 0 : 1);
                    }
                    if (event.type == SDL_EVENT_QUIT ||
                        (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window))) {
                        running = false;
                    }
                } while (SDL_PollEvent(&event));
            }
            model.Update();
            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            Screen(model);
            ImGui::Render();
            // SDL scales the geometry to the window's pixels; Dear ImGui rasterizes text at that density.
            SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
            SDL_SetRenderDrawColor(renderer, 10, 47, 158, 255);
            SDL_RenderClear(renderer);
            ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
            if (shots && shots[0]) {
                if (model.ScreenName() != shown) { shown = model.ScreenName(); settle = 3; }
                if ((settle > 0 && --settle == 0) || shotRequested) {
                    shotRequested = 0;
                    if (SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr)) {
                        char name[64];
                        snprintf(name, sizeof name, "%02d-%s.png", ++shot, shown.c_str());
                        std::error_code error;
                        fs::create_directories(shots, error);
                        SDL_SavePNG(surface, (fs::path(shots) / name).c_str());
                        SDL_DestroySurface(surface);
                    }
                }
            }
            SDL_RenderPresent(renderer);
        }
        model.Shutdown();
    }
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
