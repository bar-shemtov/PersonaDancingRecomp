// SPDX-License-Identifier: GPL-2.0-only
//
// Persona Dancing Recomp: the Linux launcher, after apps/macos-launcher (docs/dev/linux-port.md, Launcher).
// It contains no game code. It asks for the user's decrypted game folder, runs tools/linux_build.py from
// this repository checkout to translate and compile the game on this computer, then starts the built game
// as its own process. Everything game-derived lives under $XDG_DATA_HOME/PS4Recomp/<TITLE_ID>/ (by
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

// The executable/version profile tools/linux_build.py builds (runtime/boot/p3d-cusa12636-hooks.json).
std::string g_title_id = "CUSA12636"; // the chosen game; set when its folder was checked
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

fs::path TitleFolder() { return DataRoot() / g_title_id; }

// A path for display, with the home folder as ~.
std::string Pretty(const fs::path& path) {
    const char* home = getenv("HOME");
    const std::string text = path.string();
    if (home && home[0] == '/' && text.rfind(std::string(home) + "/", 0) == 0) return "~" + text.substr(strlen(home));
    return text;
}

struct Settings {
    std::string gameFolder, dlcFolder, savesFolder;
    // The other game's folder and its DLC: its songs, dancers and outfits are added to this game.
    std::string otherGameFolder, otherDlcFolder;

    static fs::path File() { return DataRoot() / "launcher.json"; }

    static Settings Load() {
        auto values = JsonFlat(ReadFile(File()));
        return Settings{values["gameFolder"], values["dlcFolder"], values["savesFolder"], {}, {}};
    }

    bool Save() const {
        return WriteFileAtomic(File(), "{\n  \"gameFolder\" : " + JsonQuote(gameFolder) + "\n}\n");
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

enum class Phase { Setup, Extras, Tools, Checking, Building, Ready, Running };

class Launcher {
public:
    SDL_Window* window = nullptr;
    fs::path repo; // the checkout with tools/linux_build.py
    Phase phase = Phase::Checking;
    Settings settings = Settings::Load();
    std::string gameCheck;
    bool gameValid = false;
    std::string title;
    std::string stage, stageMessage;
    float percent = -1.f;
    std::string logText;
    unsigned logVersion = 0;
    std::string message;
    bool messageIsError = false;
    std::string toolsMessage;
    std::string rebuildReason;
    std::string executable, workingDir;
    double runStarted = 0.0;
    bool autoplay = false;
    bool showDetails = false;
    bool Choosing() const { return pendingTarget_ != nullptr; }

    fs::path BuildBase() const { return TitleFolder() / "app-build"; }

    fs::path ConfigPath() const {
        const char* path = getenv("PS4_CONFIG_PATH");
        return path && *path ? fs::absolute(path) : TitleFolder() / "config.toml";
    }

    // MARK: start

    void Start() {
        if (repo.empty()) {
            Show("The project folder with tools/linux_build.py was not found. Start the launcher from its build "
                 "folder inside the repository, or pass --repo /path/to/PersonaDancingRecomp.", true);
        }
        if (settings.gameFolder.empty()) { phase = Phase::Setup; return; }
        // Old launchers overrode the game every time. Confirm those paths
        // once before moving them into the same settings file as CONFIG.
        if (!settings.dlcFolder.empty() || !settings.savesFolder.empty()) {
            phase = Phase::Setup;
            ValidateGame();
            return;
        }
        RefreshStatus(true);
    }

    // Validate the game folder, then look at the last build: build it when there is none.
    void RefreshStatus(bool auto_build) {
        phase = Phase::Checking;
        stageMessage = "Checking the game files…";
        CheckGame([this, auto_build](bool valid) {
            if (!valid) {
                Show(gameCheck, true);
                phase = Phase::Setup;
                return;
            }
            LoadBuildState();
            if (executable.empty() && auto_build && !repo.empty()) Build();
            else phase = Phase::Ready;
        });
    }

    // executable/workingDir of app-build/current, and why it should be rebuilt.
    void LoadBuildState() {
        executable.clear();
        workingDir.clear();
        const fs::path current = BuildBase() / "current";
        const fs::path app = current / "translated" / "ps4_app";
        auto stamp = JsonFlat(ReadFile(current / "stamp.json"));
        std::error_code error;
        if (!fs::is_regular_file(app, error) || stamp.empty()) {
            rebuildReason = fs::exists(current, error) ? "The built game is incomplete." : "The game has not been built yet.";
            return;
        }
        executable = app.string();
        workingDir = app.parent_path().string();
        rebuildReason.clear();
        if (stamp["game_folder"] != settings.gameFolder) {
            // The executable is the same pinned version, but the build read this folder's modules.
            rebuildReason = "The game folder changed since the last build. Rebuild to use the new folder.";
        } else if (stamp["other_game"] != SavedOtherGame(ConfigPath())) {
            // Its songs and events bring their own display, which is code of its executable.
            rebuildReason = "The other game was added or changed. Rebuild to give its songs and events their own display.";
        } else if (const std::string source = SourceRevision(); !source.empty() && stamp["source"] != source) {
            rebuildReason = "The project source changed since the last build (" + stamp["source"] + " → " + source +
                            "). Rebuild to use it.";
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

    // MARK: setup

    void Choose(std::string Settings::*which) {
        if (Choosing()) return;
        pendingTarget_ = which;
        const std::string& current = settings.*which;
        SDL_ShowOpenFolderDialog(&Launcher::FolderChosen, this, window, current.empty() ? nullptr : current.c_str(), false);
    }

    void ValidateGame() {
        CheckGame([](bool) {});
    }

    void ContinueSetup() {
        if (settings.gameFolder.empty() || !gameValid || Choosing()) return;
        const auto error = SaveFolders(ConfigPath(), g_title_id,
            {settings.dlcFolder, settings.savesFolder, settings.otherGameFolder, settings.otherDlcFolder});
        if (!error.empty()) { Show(error, true); return; }
        settings.dlcFolder.clear();
        settings.savesFolder.clear();
        settings.otherGameFolder.clear();
        settings.otherDlcFolder.clear();
        if (!settings.Save()) { Show("Could not save " + Pretty(Settings::File()), true); return; }
        Show("", false);
        RefreshStatus(true);
    }

    // MARK: build

    void Build() {
        if (settings.gameFolder.empty() || repo.empty()) return;
        Show("", false);
        showDetails = false;
        phase = Phase::Building;
        stage = "check";
        stageMessage = "Checking the build tools…";
        percent = -1.f;
        logText.clear();
        ++logVersion;
        cancelled_ = false;
        buildStarted_ = Now();
        std::string error;
        child_ = std::make_unique<Child>();
        if (!child_->Start({Python(), "tools/linux_preflight.py", "--stage", "translator"}, repo.string(), ToolEnv(), "",
                           &error)) {
            Show("python3 could not be started: " + error, true);
            phase = Phase::Ready;
            child_.reset();
            return;
        }
        childKind_ = ChildKind::Preflight;
        childOutput_.clear();
    }

    void Cancel() {
        if (child_ && (childKind_ == ChildKind::Build || childKind_ == ChildKind::Preflight)) {
            cancelled_ = true;
            child_->Signal(SIGTERM);
            cancelSent_ = Now();
        }
    }

    // MARK: play

    void Play() {
        if (settings.gameFolder.empty() || executable.empty() || game_) return;
        const fs::path logs = TitleFolder() / "logs";
        std::error_code error;
        fs::create_directories(logs, error);
        const fs::path log = logs / "game.log";
        // Keep the previous run's log (one generation) for a bug report about the run before.
        if (fs::exists(log, error)) fs::rename(log, logs / "game.previous.log", error);
        // A relative override must resolve to the same file after changing the child's working directory.
        std::map<std::string, std::string> env = {{"PS4_APP_DIR", settings.gameFolder}};
        if (getenv("PS4_CONFIG_PATH")) env["PS4_CONFIG_PATH"] = ConfigPath().string();
        std::string failure;
        auto child = std::make_unique<Child>();
        if (!child->Start({executable}, workingDir, env, log.string(), &failure)) {
            Show("The game could not be started: " + failure, true);
            return;
        }
        game_ = std::move(child);
        gameLog_ = log;
        stopRequested_ = false;
        showDetails = false;
        phase = Phase::Running;
        runStarted = Now();
        logText.clear();
        Show("", false);
    }

    void StopGame() {
        if (game_) { stopRequested_ = true; game_->Signal(SIGTERM); cancelSent_ = Now(); }
    }

    void ShowFiles() {
        std::error_code error;
        fs::create_directories(TitleFolder(), error);
        SDL_OpenURL(("file://" + TitleFolder().string()).c_str());
    }

    void Show(const std::string& text, bool error) {
        message = text;
        messageIsError = error;
    }

    // Called every frame: child output, exits and folder-dialog results.
    void Update() {
        {
            std::lock_guard<std::mutex> lock(chosenMutex_);
            if (chosen_) {
                if (pendingTarget_ && !chosen_->empty()) {
                    settings.*pendingTarget_ = *chosen_;
                    Show("", false);
                    if (pendingTarget_ == &Settings::gameFolder) ValidateGame();
                }
                pendingTarget_ = nullptr;
                chosen_.reset();
            }
        }
        if (check_) PollCheck();
        if (child_) PollBuild();
        if (game_) PollGame();
        if (phase == Phase::Ready && autoplay && !executable.empty()) {
            autoplay = false;
            Play();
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
    enum class ChildKind { Preflight, Build };
    std::unique_ptr<Child> child_, check_, game_;
    ChildKind childKind_ = ChildKind::Build;
    std::string childOutput_, checkOutput_;
    std::function<void(bool)> checkDone_;
    fs::path gameLog_;
    bool cancelled_ = false, stopRequested_ = false;
    double cancelSent_ = 0.0, buildStarted_ = 0.0;
    std::string builtOtherGame_; // the other game of the build that runs
    std::string Settings::*pendingTarget_ = nullptr;
    std::mutex chosenMutex_;
    std::optional<std::string> chosen_;
    std::string pendingLine_;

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

    void CheckGame(std::function<void(bool)> done) {
        gameValid = false;
        gameCheck = "Checking…";
        if (repo.empty()) {
            gameCheck = "The game cannot be checked without the project folder.";
            done(false);
            return;
        }
        if (check_) { check_->Signal(SIGTERM); check_.reset(); }
        check_ = std::make_unique<Child>();
        checkOutput_.clear();
        checkDone_ = std::move(done);
        std::string error;
        if (!check_->Start({Python(), "tools/linux_build.py", "--check", "--game", settings.gameFolder}, repo.string(),
                           ToolEnv(), "", &error)) {
            check_.reset();
            gameCheck = "python3 could not be started: " + error;
            auto callback = std::move(checkDone_);
            callback(false);
        }
    }

    void PollCheck() {
        checkOutput_ += check_->Read();
        const auto status = check_->Poll();
        if (!status) return;
        checkOutput_ += check_->Read();
        check_.reset();
        std::string json;
        std::istringstream lines(checkOutput_);
        for (std::string line; std::getline(lines, line);) {
            if (!line.empty() && line[0] == '{') json = line;
        }
        if (ExitedCleanly(*status) && !json.empty()) {
            auto game = JsonFlat(json);
            title = game["title"];
            g_title_id = game["title_id"];
            gameCheck = game["title_id"] + "  /  Version " + game["app_ver"];
            gameValid = true;
        } else {
            std::string text = Tail(checkOutput_, 1);
            while (!text.empty() && text.back() == '\n') text.pop_back();
            if (text.rfind("usage:", 0) == 0 || text.empty()) text = "The game folder cannot be used.";
            gameCheck = text;
            gameValid = false;
        }
        auto callback = std::move(checkDone_);
        if (callback) callback(gameValid);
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

    std::ofstream buildLog_;

    void ParseBuildLine(const std::string& line) {
        static const std::string marker = "==> stage ";
        if (line.rfind(marker, 0) == 0) {
            const size_t colon = line.find(':', marker.size());
            stage = line.substr(marker.size(), colon == std::string::npos ? std::string::npos : colon - marker.size());
            stageMessage = colon == std::string::npos ? "" : line.substr(colon + 2) + "…";
            percent = stage == "compile" ? 0.f : -1.f;
        } else if (stage == "compile" && line.size() > 3 && line[0] == '[') {
            unsigned done = 0, total = 0;
            if (sscanf(line.c_str(), "[%u/%u]", &done, &total) == 2 && total > 0) {
                percent = 100.f * done / total;
                stageMessage = "Compiling " + std::to_string(done) + " of " + std::to_string(total);
            }
        }
    }

    void PollBuild() {
        std::string out = child_->Read();
        if (childKind_ == ChildKind::Preflight) {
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
        if (childKind_ == ChildKind::Preflight) {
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
                phase = Phase::Tools;
                return;
            }
            StartLinuxBuild();
            return;
        }
        AppendLog(child_->Read());
        child_.reset();
        buildLog_.close();
        const fs::path base = BuildBase(), staging = base / "staging";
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
            BuildEnded(true, "Failed while " + StageName(stage) + ": " + reason + "\nLog: " + Pretty(base / "build.log") +
                                 "\nRun python3 tools/linux_preflight.py --stage audio to list missing prerequisites.");
            return;
        }
        // Swap the new build in; a failed or cancelled build leaves the previous one in place.
        const double seconds = Now() - buildStarted_;
        std::string stamp = "{\n  \"game_folder\" : " + JsonQuote(settings.gameFolder) + ",\n  \"source\" : " +
                            JsonQuote(SourceRevision()) + ",\n  \"other_game\" : " + JsonQuote(builtOtherGame_) + ",\n  \"seconds\" : " +
                            std::to_string(static_cast<long>(seconds)) + ",\n  \"title_id\" : " + JsonQuote(g_title_id) + "\n}\n";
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
        LoadBuildState();
        char text[64];
        snprintf(text, sizeof text, "Built in %ld min %02ld s.", static_cast<long>(seconds) / 60, static_cast<long>(seconds) % 60);
        Show(text, false);
        phase = Phase::Ready;
    }

    void StartLinuxBuild() {
        const fs::path base = BuildBase(), staging = base / "staging";
        std::error_code error;
        fs::remove_all(staging, error);
        fs::create_directories(base, error);
        buildLog_.open(base / "build.log", std::ios::trunc);
        const unsigned jobs = std::thread::hardware_concurrency() ? std::thread::hardware_concurrency() : 4;
        std::string failure;
        child_ = std::make_unique<Child>();
        pendingLine_.clear();
        std::vector<std::string> command = {Python(), "-u", "tools/linux_build.py", "--game", settings.gameFolder,
                                            "--output", staging.string(), "--jobs", std::to_string(jobs)};
        builtOtherGame_ = SavedOtherGame(ConfigPath());
        if (!builtOtherGame_.empty()) command.insert(command.end(), {"--other-game", builtOtherGame_});
        if (!child_->Start(command,
                           repo.string(), ToolEnv(), "", &failure)) {
            child_.reset();
            BuildEnded(true, "tools/linux_build.py could not be started: " + failure);
            return;
        }
        childKind_ = ChildKind::Build;
        stage = "prepare";
        stageMessage = "Starting…";
    }

    void BuildEnded(bool error, const std::string& text) {
        Show(text, error);
        LoadBuildState();
        if (executable.empty()) rebuildReason = "The last build did not finish.";
        phase = Phase::Ready;
    }

    void PollGame() {
        if (stopRequested_ && game_->Running() && Now() - cancelSent_ > 5.0) game_->Signal(SIGKILL);
        const auto status = game_->Poll();
        if (!status) return;
        game_.reset();
        phase = Phase::Ready;
        SDL_RaiseWindow(window);
        if (stopRequested_) {
            Show("The game was stopped.", false);
        } else if (!ExitedCleanly(*status)) {
            logText = Tail(ReadFile(gameLog_), 30);
            ++logVersion;
            Show("The game ended with " + DescribeExit(*status) + ". Log: " + Pretty(gameLog_), true);
        } else {
            Show("", false);
        }
    }
};

// MARK: - Views

void Caption(const std::string& text, unsigned rgb = PS4_UI_INK_SOFT) {
    ImGui::PushFont(ui::fonts.body, ui::kCaption);
    ImGui::PushStyleColor(ImGuiCol_Text, Color(rgb));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Body(const std::string& text, unsigned rgb = PS4_UI_INK) {
    ImGui::PushStyleColor(ImGuiCol_Text, Color(rgb));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// Buttons placed left to right, wrapping to a new line where the row is full.
class ButtonFlow {
public:
    explicit ButtonFlow(float width) : left_(ImGui::GetCursorPosX()), right_(left_ + width) {}
    bool Add(const std::string& label, bool primary = false, bool enabled = true) {
        const float w = ui::ButtonSize(label).x;
        if (count_++ > 0) {
            ImGui::SameLine(0.f, PS4_UI_SPACE_S);
            if (ImGui::GetCursorPosX() + w > right_) ImGui::NewLine();
        }
        return ui::Button(label, primary, enabled);
    }

private:
    float left_, right_;
    int count_ = 0;
};

// The primary action of a screen also answers Return, unless keyboard focus is on another control.
bool DefaultAction() {
    return !ImGui::GetIO().NavVisible && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
}

void FolderRow(Launcher& model, const char* label, const char* detail, std::string Settings::*which,
               float width) {
    ImGui::PushID(label);
    const std::string& path = model.settings.*which;
    const float choose_w = ui::ButtonSize("Choose…").x, clear_w = ui::ButtonSize("Clear").x;
    const float buttons = choose_w + (!path.empty() ? clear_w + PS4_UI_SPACE_S : 0.f);
    const float row_y = ImGui::GetCursorPosY(), left = ImGui::GetCursorPosX();
    ImGui::PushFont(ui::fonts.heading, ui::kHeading);
    ImGui::SetCursorPosY(row_y + (PS4_UI_TOUCH_MIN - ImGui::GetTextLineHeight()) / 2.f);
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
    ImGui::SetCursorPos(ImVec2(left + width - buttons, row_y));
    if (!path.empty()) {
        if (ui::Button("Clear")) (model.settings.*which).clear();
        ImGui::SameLine(0.f, PS4_UI_SPACE_S);
    }
    if (ui::Button("Choose…")) model.Choose(which);
    if (path.empty()) Caption(detail);
    else Body(path);
    ImGui::PopID();
}

void SetupView(Launcher& model, float width) {
    Body("Choose your decrypted game folder containing eboot.bin and sce_sys/param.sfo.");
    if (!model.settings.gameFolder.empty()) Body(Pretty(model.settings.gameFolder));
    if (!model.gameCheck.empty()) {
        if (model.gameCheck == "Checking…") Caption(model.gameCheck);
        else ui::MarkedText(model.gameValid ? ui::Mark::Ok : ui::Mark::Warning,
                            model.gameValid ? PS4_UI_ROW : PS4_UI_AMBER_TEXT, model.gameCheck);
    }
    Caption("The first build needs about 1 GB of free space and a few minutes.");
    const bool valid = model.gameValid;
    const float left = ImGui::GetCursorPosX();
    if (ui::Button(valid ? "Change Folder…" : "Choose Game Folder…", !valid) || (!valid && DefaultAction()))
        model.Choose(&Settings::gameFolder);
    if (valid && !model.Choosing()) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(left + width - ui::ButtonSize("Continue").x);
        if (ui::Button("Continue", true) || DefaultAction()) model.phase = Phase::Extras;
    }
}

void ExtrasView(Launcher& model, float width) {
    Body("Optional. Leave a folder blank to keep its current setting.");
    FolderRow(model, "DLC folder", "One folder per add-on", &Settings::dlcFolder, width);
    FolderRow(model, "Save folder", "Existing save data", &Settings::savesFolder, width);
    const std::string other = OtherGameName(g_title_id);
    FolderRow(model, (other + " folder").c_str(), "Adds its songs, dancers and outfits to this game",
              &Settings::otherGameFolder, width);
    FolderRow(model, (other + " DLC").c_str(), "One folder per add-on", &Settings::otherDlcFolder, width);
    ImGui::Spacing();
    const float left = ImGui::GetCursorPosX();
    if (model.Choosing()) return;
    if (ui::Button("Back") || ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        model.Show("", false);
        model.phase = Phase::Setup;
        return;
    }
    const char* action = model.executable.empty() ? "Build Game" : "Save Changes";
    ImGui::SameLine();
    ImGui::SetCursorPosX(left + width - ui::ButtonSize(action).x);
    if (ui::Button(action, true) || DefaultAction()) model.ContinueSetup();
}

void ToolsView(Launcher& model) {
    Body(model.toolsMessage);
    ImGui::Spacing();
    if (ui::Button("Check Again", true) || DefaultAction()) model.Build();
}

void LogView(Launcher& model, float width) {
    static unsigned seen = 0;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Color(PS4_UI_WHITE));
    ImGui::PushStyleColor(ImGuiCol_Border, Color(PS4_UI_PAPER_LINE));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(PS4_UI_SPACE_S, PS4_UI_SPACE_S));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
    ImGui::BeginChild("log", ImVec2(width, 200.f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushFont(ui::fonts.mono, ui::kCaption - 1.f);
    ImGui::PushStyleColor(ImGuiCol_Text, Color(PS4_UI_INK));
    ImGui::TextUnformatted(model.logText.c_str(), model.logText.c_str() + model.logText.size());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (seen != model.logVersion) {
        ImGui::SetScrollHereY(1.f);
        seen = model.logVersion;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void BuildingView(Launcher& model, float width) {
    Body(model.stageMessage.empty() ? "Working…" : model.stageMessage);
    if (model.percent >= 0.f) ui::ProgressBar(model.percent / 100.f, width);
    const float left = ImGui::GetCursorPosX();
    if (ui::Button(model.showDetails ? "Hide Details" : "Show Details")) model.showDetails = !model.showDetails;
    ImGui::SameLine();
    ImGui::SetCursorPosX(left + width - ui::ButtonSize("Cancel").x);
    if (ui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) model.Cancel();
}

void ReadyView(Launcher& model, float width) {
    if (model.executable.empty()) {
        Body(model.rebuildReason.empty() ? "The game is not built yet." : model.rebuildReason);
        if (ui::Button("Build the Game", true, !model.repo.empty()) || (!model.repo.empty() && DefaultAction())) model.Build();
    } else {
        if (ui::Button("Play", true, true, 160.f) || DefaultAction()) model.Play();
        if (!model.rebuildReason.empty()) ui::MarkedText(ui::Mark::Info, PS4_UI_INK_SOFT, model.rebuildReason, ui::kCaption + 2.f);
    }
    ImGui::Spacing();
    const ImVec2 line = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(line, ImVec2(line.x + width, line.y + 1.f), ui::Col(PS4_UI_PAPER_LINE));
    ImGui::Dummy(ImVec2(width, 1.f));
    ImGui::Spacing();
    ButtonFlow flow(width);
    if (flow.Add("Change Folders…")) { model.Show("", false); model.phase = Phase::Setup; model.ValidateGame(); }
    if (!model.executable.empty() && flow.Add("Rebuild", false, !model.repo.empty())) model.Build();
    if (flow.Add("Show Files")) model.ShowFiles();
}

void RunningView(Launcher& model, float width) {
    const bool starting = Now() - model.runStarted < 3.0;
    Body(starting ? "Starting the game…" : "The game is running in its own window.");
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + width - ui::ButtonSize("Stop Game").x);
    if (ui::Button("Stop Game")) model.StopGame();
}

const char* PhaseName(Phase phase) {
    switch (phase) {
    case Phase::Setup: return "setup";
    case Phase::Extras: return "extras";
    case Phase::Tools: return "tools";
    case Phase::Checking: return "checking";
    case Phase::Building: return "building";
    case Phase::Ready: return "ready";
    case Phase::Running: return "running";
    }
    return "";
}

volatile sig_atomic_t shotRequested = 0;

const char* BoxTitle(const Launcher& model) {
    switch (model.phase) {
    case Phase::Setup: return "Game folder";
    case Phase::Extras: return "DLC, saves & songs";
    case Phase::Tools: return "Build tools needed";
    case Phase::Checking: return "Checking";
    case Phase::Building: return "Building";
    case Phase::Ready: return model.executable.empty() ? "Not built yet" : "Ready to play";
    case Phase::Running: return "Playing";
    }
    return "";
}

void Screen(Launcher& model) {
    ImGuiIO& io = ImGui::GetIO();
    ui::Backdrop(ImGui::GetBackgroundDrawList(), io.DisplaySize);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(PS4_UI_SPACE_XL, PS4_UI_SPACE_XL));
    ImGui::Begin("launcher", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    // The backdrop's triangles take the leading edge.
    ImGui::Indent(PS4_UI_SPACE_L);
    const float avail = ImGui::GetContentRegionAvail().x;
    const float width = avail < PS4_UI_PANEL_WIDTH ? avail : static_cast<float>(PS4_UI_PANEL_WIDTH);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);

    // Header and progress follow the native launcher.
    const std::string heading = ui::Upper(model.title.empty() ? kAppName : model.title);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float titleWidth = ui::TextSize(ui::fonts.display, ui::kDisplay, heading).x;
    const float size = ui::kDisplay * std::min(1.f, width / titleWidth);
    ui::ShadowText(ImGui::GetWindowDrawList(), ui::fonts.display, size, pos, heading);
    ImGui::Dummy(ImVec2(width, ui::kDisplay));
    int step = 2; // preflight, build and retry
    if (model.phase == Phase::Setup) step = 0;
    else if (model.phase == Phase::Extras) step = 1;
    else if (model.phase == Phase::Running || (model.phase == Phase::Ready && !model.executable.empty())) step = 3;
    ui::SetupProgress(step, width);
    ImGui::Dummy(ImVec2(0, PS4_UI_SPACE_S));

    ui::DialogueBox box;
    const float inner = box.Begin(BoxTitle(model), width);
    switch (model.phase) {
    case Phase::Setup: SetupView(model, inner); break;
    case Phase::Extras: ExtrasView(model, inner); break;
    case Phase::Tools: ToolsView(model); break;
    case Phase::Checking: Body(model.stageMessage); break;
    case Phase::Building: BuildingView(model, inner); break;
    case Phase::Ready: ReadyView(model, inner); break;
    case Phase::Running: RunningView(model, inner); break;
    }
    // A failed game check is already shown beside the folder.
    if (!model.message.empty() && !(model.phase == Phase::Setup && model.message == model.gameCheck)) {
        ImGui::Spacing();
        ui::MarkedText(model.messageIsError ? ui::Mark::Error : ui::Mark::Info,
                       model.messageIsError ? PS4_UI_DANGER : PS4_UI_INK_SOFT, model.message, ui::kCaption + 2.f);
    }
    if (model.phase == Phase::Ready && model.messageIsError && !model.logText.empty()) {
        if (ui::Button(model.showDetails ? "Hide Details" : "Show Details")) model.showDetails = !model.showDetails;
    }
    if (model.showDetails && (model.phase == Phase::Building || (model.phase == Phase::Ready && model.messageIsError)))
        LogView(model, inner);
    box.End();
    ImGui::Dummy(ImVec2(0, PS4_UI_SPACE_XL));
    ImGui::PopTextWrapPos();
    ImGui::End();
}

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
    ui::fonts.heading = load("sans-serif:weight=heavy");
    if (!ui::fonts.heading) ui::fonts.heading = load("sans-serif:bold");
    if (!ui::fonts.heading) ui::fonts.heading = body;
    ui::fonts.display = load("sans-serif:weight=black");
    if (!ui::fonts.display) ui::fonts.display = ui::fonts.heading;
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
    const std::string game = "/home/player/Games/CUSA12636";
    const std::vector<Shot> shots = {
        {"setup-empty", [&] { model.settings = {}; model.phase = Phase::Setup; model.title.clear(); model.gameCheck.clear(); model.gameValid = false; model.message.clear(); model.logText.clear(); }},
        {"setup-valid", [&] { model.settings.gameFolder = game; model.gameValid = true; model.title = "Persona 3: Dancing in Moonlight";
                              model.gameCheck = "CUSA12636  /  Version 01.00"; }},
        {"extras", [&] { model.phase = Phase::Extras; }},
        {"extras-selected", [&] { model.settings.dlcFolder = "/home/player/Games/addcont";
                                  model.settings.otherGameFolder = "/home/player/Games/CUSA12380"; }},
        {"setup-invalid", [&] { model.phase = Phase::Setup; model.settings.gameFolder = "/home/player/Downloads"; model.gameValid = false; model.title.clear();
                                model.gameCheck = "/home/player/Downloads is not an extracted game folder: eboot.bin is missing (choose the folder that contains eboot.bin and sce_sys)"; }},
        {"tools", [&] { model.settings.gameFolder = game; model.title = "Persona 3: Dancing in Moonlight"; model.phase = Phase::Tools;
                        model.toolsMessage = "Building the game needs these tools, found missing by tools/linux_preflight.py:\n\n  MISSING Go: go not found\ntranslator stage: not ready, missing: Go\n\nInstall them with your distribution's package manager (see docs/dev/linux-port.md), then choose Check Again."; }},
        {"checking", [&] { model.phase = Phase::Checking; model.stageMessage = "Checking the game files…"; }},
        {"building", [&] { model.phase = Phase::Building; model.stage = "compile"; model.percent = 42.f; model.rebuildReason = "The game has not been built yet.";
                           model.stageMessage = "Compiling 1234 of 2938";
                           model.logText.clear();
                           for (int i = 1220; i <= 1234; ++i) model.logText += "[" + std::to_string(i) + "/2938] ./cc-linux -O2 -c src/func_" + std::to_string(i) + ".c -o src/func_" + std::to_string(i) + ".c.o\n";
                           ++model.logVersion; }},
        {"building-details", [&] { model.showDetails = true; }},
        {"ready", [&] { model.showDetails = false; model.phase = Phase::Ready; model.executable = "ps4_app"; model.rebuildReason.clear(); model.logText.clear(); model.Show("Built in 6 min 12 s.", false); }},
        {"ready-not-built", [&] { model.executable.clear(); model.rebuildReason = "The last build did not finish.";
                                  model.Show("Failed while compiling: FAILED: src/func_1234.c.o\nLog: ~/.local/share/PS4Recomp/CUSA12636/app-build/build.log", true); }},
        {"running", [&] { model.executable = "ps4_app"; model.message.clear(); model.phase = Phase::Running; model.runStarted = Now(); }},
        {"game-failed", [&] { model.rebuildReason.clear(); model.phase = Phase::Ready; model.Show("The game ended with signal 11. Log: ~/.local/share/PS4Recomp/CUSA12636/logs/game.log", true);
                              model.logText = "[ps4] boot: entry 0x0000000000401000\n[ps4] gpu: presenting 1920x1080\nfatal: unsupported import sceExample (0x0000000000a1b2c0)\n"; ++model.logVersion; }},
    };
    int width = 0, height = 0;
    SDL_GetWindowSize(window, &width, &height);
    // The window is hidden at scale 1; the PNG files use the scale given instead.
    ImGui::GetPlatformIO().Platform_GetWindowFramebufferScale = nullptr;
    SDL_Texture* target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                            static_cast<int>(width * scale), static_cast<int>(height * scale));
    for (const Shot& shot : shots) {
        shot.set();
        // Two frames: the first lays out, the second draws with settled sizes and scrolling.
        for (int frame = 0; frame < 3; ++frame) {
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
    // Development only (no UI): PS4RECOMP_LAUNCHER_AUTOPLAY=1 plays once the game is ready, as on macOS.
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
    SDL_Window* window = SDL_CreateWindow(kAppName, 660, 560, flags);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 560, 480);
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
        Phase shown = model.phase;
        int settle = 3, shot = 0;
        while (running) {
            SDL_Event event;
            // Idle at 10 Hz for child output; input wakes the loop at once.
            if (SDL_WaitEventTimeout(&event, 100)) {
                do {
                    ImGui_ImplSDL3_ProcessEvent(&event);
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
                if (model.phase != shown) { shown = model.phase; settle = 3; }
                if ((settle > 0 && --settle == 0) || shotRequested) {
                    shotRequested = 0;
                    if (SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr)) {
                        char name[64];
                        snprintf(name, sizeof name, "%02d-%s.png", ++shot, PhaseName(model.phase));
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
