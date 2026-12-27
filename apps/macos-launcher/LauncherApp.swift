// SPDX-License-Identifier: GPL-2.0-only
//
// Persona Dancing Recomp: the shared macOS launcher (docs/decisions/0010-distribution-without-game-code.md).
// It contains no game code. It asks for the user's decrypted folders of Persona 3 Dancing and Persona 5
// Dancing, one or both, runs the bundled recomp-builder to translate and compile a game on this Mac, then
// starts it as its own process. With both, each game gets the songs, dancers and SOCIAL of the other. Everything game-derived lives under ~/Library/Application Support/PS4Recomp/<TITLE_ID>/.

import AppKit
import SwiftUI

// MARK: - Builder process

/// One run of Resources/builder/recomp-builder; its stdout is one JSON event per line.
final class BuilderRun {
    let process = Process()
    private var buffer = Data()

    init(arguments: [String], onEvent: @escaping ([String: Any]) -> Void, onExit: @escaping (Int32) -> Void) {
        let resources = Bundle.main.resourceURL!
        process.executableURL = resources.appendingPathComponent("builder/recomp-builder")
        process.arguments = arguments + ["--resources", resources.path]
        process.currentDirectoryURL = resources
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = FileHandle.nullDevice
        // The handlers hold the run strongly until the process ends: a caller may keep no reference
        // (validateGame), and a weak one dropped every event of the game check.
        let reader = pipe.fileHandleForReading
        reader.readabilityHandler = { handle in
            let data = handle.availableData
            if !data.isEmpty { self.consume(data, onEvent: onEvent) }
        }
        process.terminationHandler = { process in
            reader.readabilityHandler = nil
            // Output written just before exit may still be in the pipe; read it before reporting the exit.
            let rest = reader.readDataToEndOfFile()
            if !rest.isEmpty { self.consume(rest, onEvent: onEvent) }
            if !self.buffer.isEmpty { self.consume(Data([0x0a]), onEvent: onEvent) }
            let status = process.terminationStatus
            DispatchQueue.main.async { onExit(status) }
        }
    }

    private func consume(_ data: Data, onEvent: @escaping ([String: Any]) -> Void) {
        buffer.append(data)
        while let newline = buffer.firstIndex(of: 0x0a) {
            let line = buffer.subdata(in: buffer.startIndex..<newline)
            buffer.removeSubrange(buffer.startIndex...newline)
            if let object = try? JSONSerialization.jsonObject(with: line) as? [String: Any] {
                DispatchQueue.main.async { onEvent(object) }
            }
        }
    }

    func start() throws { try process.run() }
    func cancel() { if process.isRunning { process.terminate() } }
}

// MARK: - Settings of the launcher

/// launcher.json: the folders of the games. Everything else lives in each game's own config.toml.
struct LauncherSettings: Codable {
    var gameFolder: String?            // of launchers that knew one game
    var folders: [String: String]?     // title ID -> its folder
    var together: Bool?                // each game gets the other's songs; nil: not chosen, which is on

    /// ~/Library/Application Support/PS4Recomp, from $HOME like the builder (os.UserHomeDir) and the game
    /// (ps4_config_default_path), so all three use the same folder when HOME is set for a test run.
    static var supportRoot: URL {
        let home = ProcessInfo.processInfo.environment["HOME"] ?? ""
        let base = home.hasPrefix("/") ? URL(fileURLWithPath: home).appendingPathComponent("Library/Application Support")
                                       : FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return base.appendingPathComponent("PS4Recomp")
    }
    static var file: URL { supportRoot.appendingPathComponent("launcher.json") }

    static func load() -> LauncherSettings {
        guard let data = try? Data(contentsOf: file),
              let settings = try? JSONDecoder().decode(LauncherSettings.self, from: data) else { return LauncherSettings() }
        return settings
    }

    func save() {
        try? FileManager.default.createDirectory(at: Self.supportRoot, withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        if let data = try? encoder.encode(self) { try? data.write(to: Self.file, options: .atomic) }
    }
}

// MARK: - Model

/// One of the two games and what is known about it.
struct Game: Identifiable {
    enum State { case none, checking, invalid, unbuilt, stale, ready, building, running }

    let id: String          // title ID
    let look: Look
    let name: String
    let subtitle: String
    var folder: String?
    var state = State.none
    var note = ""           // why it is invalid, or has to be built
    var version = ""
    var executable = ""
    var workingDir = ""
    // From its config.toml.
    var dlc = "", saves = "", otherGame = "", otherDLC = "", menus = "auto"
    var persona4 = "", persona4DLC = "", persona4Japanese = ""

    var short: String { look == .p3 ? "Persona 3" : "Persona 5" }
    var takesPersona4: Bool { look == .p3 } // the builder copies its functions into Persona 3 only
    var usable: Bool { [.unbuilt, .stale, .ready, .building, .running].contains(state) }
    var supportFolder: URL { LauncherSettings.supportRoot.appendingPathComponent(id) }
}

struct Notice: Equatable {
    var text: String
    var error = false
    var log = ""
}

final class LauncherModel: ObservableObject {
    /// What lies over the two games.
    enum Panel: Equatable { case settings(Int), log(Int), tools(Int, String) }

    @Published var games = [
        Game(id: "CUSA12636", look: .p3, name: "Persona 3", subtitle: "Dancing in Moonlight"),
        Game(id: "CUSA12380", look: .p5, name: "Persona 5", subtitle: "Dancing in Starlight"),
    ]
    @Published var notices: [Notice?] = [nil, nil]
    @Published var panel: Panel?
    @Published var together = true
    @Published var stageMessage = ""
    @Published var percent: Double?
    @Published var buildsIOS = false
    @Published var logText = ""
    @Published var lastIPA = ""

    // Development only (no UI): PS4RECOMP_LAUNCHER_AUTOPLAY=1 builds the game of launcher.json when it has to
    // and plays it, so the first launch can be exercised without clicking (docs/dev/testing.md, launcher).
    private var autoplay = ProcessInfo.processInfo.environment["PS4RECOMP_LAUNCHER_AUTOPLAY"] == "1"
    private var settings = LauncherSettings()
    private var run: BuilderRun?
    private var logURL: URL?
    private var logTimer: Timer?
    private var process: Process?

    var busy: Bool { games.contains { $0.state == .building || $0.state == .running } }
    var both: Bool { games.allSatisfy(\.usable) }

    var appVersion: String {
        let info = Bundle.main.infoDictionary ?? [:]
        return "\(info["CFBundleShortVersionString"] as? String ?? "0")+\(info["CFBundleVersion"] as? String ?? "0")"
    }

    /// macOS runs a downloaded (quarantined) app that was not moved by the user from a random read-only
    /// copy under /private/var/folders/.../AppTranslocation/ (App Translocation). It works, but the path
    /// changes on every start and the launch environment is not passed on; a one-line hint says how to stop it.
    static let translocated = Bundle.main.bundlePath.contains("/AppTranslocation/")

    // MARK: folders

    func start() {
        settings = .load()
        together = settings.together ?? true
        for i in games.indices { games[i].folder = settings.folders?[games[i].id] }
        if settings.folders == nil, let folder = settings.gameFolder { add(folder, to: 0, quietly: true) }
        for i in games.indices where games[i].folder != nil { refresh(i) }
    }

    private func save() {
        settings.folders = games.reduce(into: [:]) { $0[$1.id] = $1.folder }
        settings.together = together
        settings.gameFolder = nil
        settings.save()
    }

    /// Runs the builder and gives its events by name, then whether it succeeded.
    private func builder(_ arguments: [String], done: @escaping ([String: [String: Any]], Bool) -> Void) {
        var events: [String: [String: Any]] = [:]
        launch(BuilderRun(arguments: arguments, onEvent: { event in
            if let name = event["event"] as? String { events[name] = event }
        }, onExit: { status in done(events, status == 0 && events["error"] == nil) }))
    }

    private func failure(_ events: [String: [String: Any]], _ otherwise: String) -> String {
        events["error"]?["message"] as? String ?? otherwise
    }

    /// A folder was chosen or dropped: it goes to the game it holds, whichever side it was given to.
    func add(_ folder: String, to side: Int, quietly: Bool = false) {
        notices[side] = nil
        let before = games[side].state
        games[side].state = .checking
        builder(["check-game", "--game", folder]) { [self] events, valid in
            games[side].state = before
            guard valid, let id = events["game"]?["title_id"] as? String, let i = games.firstIndex(where: { $0.id == id }) else {
                notices[side] = Notice(text: failure(events, "This folder cannot be used."), error: true)
                return
            }
            if i != side && !quietly { notices[i] = Notice(text: "This is the folder of \(games[i].short) Dancing, so it was added here.") }
            games[i].folder = folder
            save()
            refresh(i)
        }
    }

    func chooseGame(_ side: Int) {
        if let folder = choose("Choose the decrypted folder of \(games[side].short) Dancing, with eboot.bin and sce_sys.", files: true) {
            add(folder, to: side)
        }
    }

    /// Forgets the folder. The build, the saves and the settings stay.
    func remove(_ i: Int) {
        games[i].folder = nil
        games[i].state = .none
        notices[i] = nil
        panel = nil
        save()
        connect(clear: true)
    }

    private func choose(_ message: String, files: Bool = false) -> String? {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = files // a .pkg gets a clear message
        panel.allowsMultipleSelection = false
        panel.message = message
        panel.prompt = "Choose"
        return panel.runModal() == .OK ? panel.url?.path : nil
    }

    /// Asks the builder what is in the folder, whether it is built and what the game's settings say.
    func refresh(_ i: Int) {
        guard let folder = games[i].folder, games[i].state != .running else { return }
        if !games[i].usable { games[i].state = .checking }
        builder(["status", "--game", folder, "--app-version", appVersion]) { [self] events, valid in
            guard games[i].folder == folder else { return }
            guard valid, let status = events["status"], status["title_id"] as? String == games[i].id else {
                games[i].state = .invalid
                games[i].note = failure(events, "This folder cannot be used.")
                return
            }
            func text(_ key: String) -> String { status[key] as? String ?? "" }
            games[i].version = text("app_ver")
            (games[i].dlc, games[i].saves) = (text("dlc"), text("saves"))
            (games[i].otherGame, games[i].otherDLC) = (text("other-game"), text("other-dlc"))
            (games[i].persona4, games[i].persona4DLC) = (text("persona4"), text("persona4-dlc"))
            games[i].persona4Japanese = text("persona4-japanese")
            games[i].menus = text("menus").isEmpty ? "auto" : text("menus")
            games[i].executable = text("executable")
            games[i].workingDir = text("working_dir")
            games[i].note = text("reason")
            games[i].state = ["ready": .ready, "stale": .stale][text("state")] ?? .unbuilt
            adoptOther(of: i)
            connect()
            guard autoplay else { return }
            if games[i].state == .ready { autoplay = false; play(i) } else if !busy { build(i) }
        }
    }

    /// The other game's folder in this game's settings, from the earlier launcher or CONFIG, is that game's.
    private func adoptOther(of i: Int) {
        let other = 1 - i
        guard together, games[other].folder == nil, !games[i].otherGame.isEmpty else { return }
        let dlc = games[i].otherDLC
        add(games[i].otherGame, to: other, quietly: true)
        adoptedDLC = dlc.isEmpty ? nil : (other, dlc)
    }
    private var adoptedDLC: (game: Int, folder: String)?

    /// Writes each game's folders into the other's settings, or takes them out.
    private func connect(clear: Bool = false) {
        if let (game, dlc) = adoptedDLC, games[game].usable {
            adoptedDLC = nil
            if games[game].dlc.isEmpty { set(game, ["--dlc", dlc]); return }
        }
        for i in games.indices where games[i].usable && games[i].state != .building {
            let other = games[1 - i]
            if together && other.usable {
                var arguments: [String] = []
                if games[i].otherGame != other.folder { arguments += ["--other-game", other.folder ?? ""] }
                if games[i].otherDLC != other.dlc {
                    arguments += other.dlc.isEmpty ? ["--clear", "other-dlc"] : ["--other-dlc", other.dlc]
                }
                if !arguments.isEmpty { set(i, arguments) }
            } else if clear && !(games[i].otherGame + games[i].otherDLC).isEmpty {
                set(i, ["--clear", "other-game,other-dlc"])
            }
        }
    }

    func setTogether(_ on: Bool) {
        together = on
        save()
        connect(clear: true)
    }

    /// Changes a game's settings file (set-folders) and reads it again.
    func set(_ i: Int, _ arguments: [String]) {
        guard let folder = games[i].folder else { return }
        builder(["set-folders", "--game", folder] + arguments) { [self] events, valid in
            notices[i] = valid ? nil : Notice(text: failure(events, "The settings could not be saved."), error: true)
            // After a failure too: it shows what the file says, but must not start over by itself.
            if valid { refresh(i) }
        }
    }

    func chooseDLC(_ i: Int) {
        if let folder = choose("Choose the folder that contains the DLC folders of \(games[i].short) Dancing.") { set(i, ["--dlc", folder]) }
    }
    func chooseSaves(_ i: Int) {
        if let folder = choose("Choose the folder with your save data of \(games[i].short) Dancing.") { set(i, ["--saves", folder]) }
    }

    func choosePersona4(_ i: Int, _ option: String, _ what: String) {
        if let folder = choose("Choose \(what).") { set(i, [option, folder]) }
    }

    // MARK: build

    func build(_ i: Int) {
        guard let folder = games[i].folder, !busy else { return }
        start(i, ["build-macos", "--game", folder, "--app-version", appVersion], ios: false) { [self] event in
            let seconds = (event["stage_seconds"] as? [String: Any] ?? [:]).values.compactMap { $0 as? Double }.reduce(0, +)
            notices[i] = Notice(text: String(format: "Built in %.0f min %02.0f s.", (seconds / 60).rounded(.down),
                                             seconds.truncatingRemainder(dividingBy: 60)))
        }
    }

    func buildIOS(_ i: Int) {
        guard let folder = games[i].folder, !busy else { return }
        guard let output = choose("Choose the folder for your personal iPhone and iPad app (.ipa).") else { return }
        panel = nil
        start(i, ["build-ios", "--game", folder, "--output", output], ios: true) { [self] event in
            lastIPA = event["ipa"] as? String ?? ""
            notices[i] = Notice(text: "Your iPhone and iPad app is ready. Install it with SideStore or AltStore (see the help).")
        }
    }

    private func start(_ i: Int, _ arguments: [String], ios: Bool, done: @escaping ([String: Any]) -> Void) {
        notices[i] = nil
        let before = games[i].state
        games[i].state = .building
        buildsIOS = ios
        stageMessage = "Starting…"
        percent = nil
        logText = ""
        logURL = nil
        var finished: [String: Any]?, failed: [String: Any]?
        let build = BuilderRun(arguments: arguments, onEvent: { [self] event in
            switch event["event"] as? String {
            case "stage":
                stageMessage = event["message"] as? String ?? ""
                percent = event["stage"] as? String == "compile" ? 0 : nil
                if event["stage"] as? String != "check" {
                    logURL = games[i].supportFolder.appendingPathComponent(ios ? "ios-build/build.log" : "app-build/staging/build.log")
                }
            case "progress":
                percent = (event["percent"] as? Double) ?? Double(event["percent"] as? Int ?? 0)
                stageMessage = "Compiling \(event["done"] ?? 0) of \(event["total"] ?? 0)"
            case "done": finished = event
            case "error": failed = event
            default: break
            }
        }, onExit: { [self] _ in
            stopLogTimer()
            run = nil
            games[i].state = before
            if let finished {
                done(finished)
                refresh(i)
                return
            }
            let failure = failed ?? ["message": "The builder stopped unexpectedly."]
            let kind = failure["kind"] as? String
            var text = failure["message"] as? String ?? "Failed."
            if kind == "no-clt" || kind == "xcode-license" { panel = .tools(i, text); return }
            // A failed or cancelled rebuild leaves the previous build in place (the builder swaps only on success).
            if kind == "cancelled" { notices[i] = Notice(text: text); return }
            if let stage = failure["stage"] as? String { text = "Failed while \(Self.stageName(stage)): " + text }
            let log = (failure["log"] as? String).flatMap { try? String(contentsOfFile: $0, encoding: .utf8) } ?? ""
            notices[i] = Notice(text: text, error: true, log: Self.tail(log, lines: 200))
        })
        run = build
        startLogTimer()
        launch(build)
    }

    static func stageName(_ stage: String) -> String {
        ["check": "checking", "prepare": "preparing the executable", "translate": "translating", "configure": "configuring",
         "compile": "compiling", "link": "linking", "package": "packaging"][stage] ?? stage
    }

    static func tail(_ text: String, lines: Int) -> String {
        text.split(separator: "\n", omittingEmptySubsequences: false).suffix(lines).joined(separator: "\n")
    }

    private func startLogTimer() {
        logTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            guard let self, let url = self.logURL, let handle = try? FileHandle(forReadingFrom: url) else { return }
            defer { try? handle.close() }
            let size = (try? handle.seekToEnd()) ?? 0
            try? handle.seek(toOffset: size > 32768 ? size - 32768 : 0)
            if let data = try? handle.readToEnd(), let text = String(data: data, encoding: .utf8) {
                self.logText = Self.tail(text, lines: 200)
            }
        }
    }

    private func stopLogTimer() { logTimer?.invalidate(); logTimer = nil }

    func cancel() { run?.cancel() }

    func installTools(_ i: Int) {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/xcode-select")
        process.arguments = ["--install"]
        try? process.run()
        panel = .tools(i, "Follow the installer that macOS opened, then click Check Again.")
    }

    // MARK: play

    func play(_ i: Int) {
        let game = games[i]
        guard let folder = game.folder, !game.executable.isEmpty, !busy else { return }
        notices[i] = nil
        let logs = game.supportFolder.appendingPathComponent("logs")
        try? FileManager.default.createDirectory(at: logs, withIntermediateDirectories: true)
        let logFile = logs.appendingPathComponent("game.log")
        // Keep the previous run's log (one generation) for a bug report about the run before.
        let previous = logs.appendingPathComponent("game.previous.log")
        if FileManager.default.fileExists(atPath: logFile.path) {
            try? FileManager.default.removeItem(at: previous)
            try? FileManager.default.moveItem(at: logFile, to: previous)
        }
        FileManager.default.createFile(atPath: logFile.path, contents: nil)
        let process = Process()
        process.executableURL = URL(fileURLWithPath: game.executable)
        process.currentDirectoryURL = URL(fileURLWithPath: game.workingDir)
        var environment = ProcessInfo.processInfo.environment
        environment["PS4_APP_DIR"] = folder
        process.environment = environment
        if let handle = try? FileHandle(forWritingTo: logFile) {
            process.standardOutput = handle
            process.standardError = handle
        }
        process.terminationHandler = { [weak self] process in
            DispatchQueue.main.async {
                guard let self else { return }
                self.stopQuitWatch()
                self.process = nil
                self.games[i].state = game.state
                NSApp.unhide(nil)
                NSApp.activate(ignoringOtherApps: true)
                let status = process.terminationStatus
                if process.terminationReason == .uncaughtSignal || status != 0 {
                    let log = (try? String(contentsOf: logFile, encoding: .utf8)) ?? ""
                    self.notices[i] = Notice(text: "The game ended with \(process.terminationReason == .uncaughtSignal ? "signal" : "status") \(status).",
                                             error: true, log: Self.tail(log, lines: 200))
                }
            }
        }
        do {
            try process.run()
            self.process = process
            games[i].state = .running
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { if self.process != nil { NSApp.hide(nil) } }
            startQuitWatch(process)
        } catch {
            notices[i] = Notice(text: "The game could not be started: \(error.localizedDescription)", error: true)
        }
    }

    func stopGame() { process?.terminate() }

    // MARK: quit once the game runs

    /// The launcher's job ends when the game is up: it quits once the game process has shown a window
    /// and is still running windowSettle seconds later, or after quitGrace seconds without exiting even if
    /// no window was seen. A game that ends before that brings the launcher back with its log (the
    /// termination handler). The game keeps running on its own and keeps writing logs/game.log.
    static let windowSettle: TimeInterval = 2
    static let quitGrace: TimeInterval = 20
    private var quitWatch: Timer?

    private func startQuitWatch(_ process: Process) {
        let started = Date()
        var windowSeen: Date? = nil
        let pid = process.processIdentifier
        quitWatch = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            guard let self, process.isRunning, self.process === process else { return }
            if windowSeen == nil && Self.hasWindow(pid: pid) { windowSeen = Date() }
            let settled = windowSeen.map { Date().timeIntervalSince($0) >= Self.windowSettle } ?? false
            if settled || Date().timeIntervalSince(started) >= Self.quitGrace {
                self.stopQuitWatch()
                NSApp.terminate(nil)
            }
        }
    }

    private func stopQuitWatch() { quitWatch?.invalidate(); quitWatch = nil }

    /// Whether the process owns an on-screen window at the normal level (owner PIDs need no screen
    /// recording permission).
    static func hasWindow(pid: pid_t) -> Bool {
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID)
                as? [[String: Any]] else { return false }
        return list.contains { ($0[kCGWindowOwnerPID as String] as? pid_t) == pid && ($0[kCGWindowLayer as String] as? Int) == 0 }
    }

    private func launch(_ run: BuilderRun) {
        do { try run.start() } catch {
            let text = "The app's build tool could not be started: \(error.localizedDescription). If macOS blocked it, "
                + "run `xattr -dr com.apple.quarantine \"\(Bundle.main.bundlePath)\"` in Terminal and open the app again."
            for i in games.indices where games[i].state == .checking || games[i].state == .building {
                games[i].state = .invalid
                games[i].note = text
            }
        }
    }

    func reveal(_ url: URL) { NSWorkspace.shared.activateFileViewerSelecting([url]) }
}

// MARK: - Views

struct ContentView: View {
    @StateObject var model = LauncherModel()

    var body: some View {
        LauncherScreen(model: model).onAppear { model.start() }
    }
}

struct LauncherScreen: View {
    @ObservedObject var model: LauncherModel

    var body: some View {
        ZStack {
            VStack(spacing: 0) {
                HStack(alignment: .top, spacing: 0) {
                    GameSide(model: model, i: 0).padding(.trailing, 70)
                    GameSide(model: model, i: 1).padding(.leading, 78)
                }
                .padding(.horizontal, 34).padding(.top, 34)
                Spacer(minLength: 0)
                TogetherBar(model: model)
            }
            .disabled(model.panel != nil)
            .accessibilityHidden(model.panel != nil)
            if let panel = model.panel { overlay(panel) }
        }
        .frame(minWidth: 940, minHeight: 580)
        .background(Backdrop().ignoresSafeArea())
    }

    private func overlay(_ panel: LauncherModel.Panel) -> some View {
        ZStack {
            Color.black.opacity(0.6).ignoresSafeArea().onTapGesture { model.panel = nil }
            Group {
                switch panel {
                case .settings(let i): SettingsPanel(model: model, i: i)
                case .log(let i): LogPanel(model: model, i: i)
                case .tools(let i, let text): ToolsPanel(model: model, i: i, text: text)
                }
            }
            .frame(maxWidth: 640)
            .padding(PS4_UI_SPACE_XL)
        }
    }
}

/// One game: its name, what it is ready for and one main button.
struct GameSide: View {
    @ObservedObject var model: LauncherModel
    let i: Int
    @State private var dropping = false
    private var game: Game { model.games[i] }

    var body: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_L) {
            GameTitle(look: game.look, name: game.name, subtitle: game.subtitle)
            action.padding(.top, PS4_UI_SPACE_M)
            if let notice = model.notices[i] { note(notice) }
            if game.usable && game.state != .building { facts; options }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .frame(minHeight: 420, alignment: .top)
        .contentShape(Rectangle())
        .overlay { if dropping { Rectangle().strokeBorder(.white, style: StrokeStyle(lineWidth: 3, dash: [10, 8])).padding(-12) } }
        .dropDestination(for: URL.self) { urls, _ in
            guard let url = urls.first, !model.busy else { return false }
            model.add(url.path, to: i)
            return true
        } isTargeted: { dropping = $0 }
        .accessibilityElement(children: .contain)
        .accessibilityLabel(game.short)
    }

    @ViewBuilder private var action: some View {
        switch game.state {
        case .none:
            big("Add game", "plus") { model.chooseGame(i) }
            text("Choose your decrypted game folder, or drop it here. It contains eboot.bin and sce_sys.")
        case .checking:
            HStack { ProgressView().controlSize(.small).environment(\.colorScheme, .dark); text("Checking the game files…") }
        case .invalid:
            text(game.note, warning: true)
            HStack {
                Button("Choose Folder…") { model.chooseGame(i) }.buttonStyle(ThemeButtonStyle(look: game.look, kind: .main))
                Button("Remove") { model.remove(i) }.buttonStyle(ThemeButtonStyle(look: game.look))
            }
        case .unbuilt:
            big("Build", "hammer.fill") { model.build(i) }
            text("Takes a few minutes and about 2 GB of free space. The game is made on this Mac, from your files.")
        case .stale:
            big("Update", "arrow.triangle.2.circlepath") { model.build(i) }
            text(game.note)
        case .ready:
            big("Play", "play.fill") { model.play(i) }
        case .building:
            VStack(alignment: .leading, spacing: PS4_UI_SPACE_S) {
                Text(model.buildsIOS ? "Building the iPhone app" : "Building").font(.heavy(26)).titleStyle(game.look.shadow)
                ThemeProgress(look: game.look, percent: model.percent)
                text(model.stageMessage)
            }
            HStack {
                Button("Details") { model.panel = .log(i) }.buttonStyle(ThemeButtonStyle(look: game.look))
                Button("Cancel") { model.cancel() }.buttonStyle(ThemeButtonStyle(look: game.look)).keyboardShortcut(.cancelAction)
            }
        case .running:
            HStack { ProgressView().controlSize(.small).environment(\.colorScheme, .dark); text("Starting the game…") }
            Button("Stop Game") { model.stopGame() }.buttonStyle(ThemeButtonStyle(look: game.look))
        }
    }

    private func big(_ label: String, _ symbol: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) { Label(label, systemImage: symbol).textCase(.uppercase).frame(minWidth: 150) }
            .buttonStyle(ThemeButtonStyle(look: game.look, kind: .big))
            .disabled(model.busy)
    }

    private func text(_ string: String, warning: Bool = false) -> some View {
        Group { if warning { Label(string, systemImage: "exclamationmark.triangle.fill") } else { Text(string) } }
            .font(.callout.weight(.semibold)).foregroundStyle(.white)
            .fixedSize(horizontal: false, vertical: true)
            .modifier(OnPlate(look: game.look)).frame(maxWidth: 350, alignment: .leading)
    }

    private func note(_ notice: Notice) -> some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_S) {
            // The symbol tells an error from a notice, not only the colour.
            Label(notice.text, systemImage: notice.error ? "exclamationmark.octagon.fill" : "info.circle.fill")
                .font(.callout.weight(.medium)).foregroundStyle(notice.error ? Color.danger : Color.ink)
                .textSelection(.enabled).fixedSize(horizontal: false, vertical: true)
            if !notice.log.isEmpty { Button("Show Log") { model.panel = .log(i) }.buttonStyle(ThemeButtonStyle(look: game.look)) }
            if !notice.error && !model.lastIPA.isEmpty {
                Button("Show in Finder") { model.reveal(URL(fileURLWithPath: model.lastIPA)) }.buttonStyle(ThemeButtonStyle(look: game.look))
            }
        }
        .padding(PS4_UI_SPACE_M).background(Color.paper).frame(maxWidth: 340, alignment: .leading)
    }

    /// What is in this game, as in its song list: short white lines on the plate.
    private var facts: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_S) {
            let joined = !game.otherGame.isEmpty
            fact("music.note.list", !game.persona4.isEmpty ? "Songs and dancers of \(joined ? "all three games" : "\(game.short) and 4")"
                                    : joined ? "Songs and dancers of both games" : "Songs of \(game.short)")
            fact("bag.fill", game.dlc.isEmpty ? "No DLC folder" : joined && !game.otherDLC.isEmpty ? "DLC of both games" : "DLC added")
            fact("paintpalette.fill", menusName)
        }
        .modifier(OnPlate(look: game.look))
        .padding(.bottom, -PS4_UI_SPACE_S)
    }

    private var options: some View {
        Button("Folders & options…") { model.panel = .settings(i) }
                .buttonStyle(ThemeButtonStyle(look: game.look)).disabled(model.busy)
    }

    private var menusName: String {
        switch game.menus {
        case "p3": "Menus of Persona 3"
        case "p5": "Menus of Persona 5"
        default: "Its own menus"
        }
    }

    private func fact(_ symbol: String, _ string: String) -> some View {
        Label { Text(string) } icon: { Image(systemName: symbol).frame(width: 20) }
            .font(.callout.weight(.semibold)).foregroundStyle(.white)
    }
}

/// Text on a dark plate where the backdrop behind it is busy: Persona 5's half.
struct OnPlate: ViewModifier {
    let look: Look
    func body(content: Content) -> some View {
        if look == .p3 { content } else {
            content.padding(.horizontal, PS4_UI_SPACE_L).padding(.vertical, PS4_UI_SPACE_M)
                .background(plate(look).fill(look.plate)).padding(.leading, -4)
        }
    }
}

/// Along the bottom, over both halves: whether the games share their songs.
struct TogetherBar: View {
    @ObservedObject var model: LauncherModel

    var body: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_XS) {
            HStack(spacing: PS4_UI_SPACE_L) {
                if model.both {
                    ThemeSwitch(on: Binding(get: { model.together }, set: model.setTogether))
                        .disabled(model.busy).accessibilityLabel("Combine both games").accessibilityAddTraits(.isToggle)
                        .accessibilityValue(model.together ? "on" : "off")
                }
                Text("Both in one").textCase(.uppercase).font(.heavy(18)).foregroundStyle(.white)
                Text(model.both ? "Songs, dancers, outfits and SOCIAL of both games in either one. Each keeps its own look and progress."
                                : "Add both games to have the songs, dancers and SOCIAL of both in either one.")
                    .font(.callout.weight(.medium)).foregroundStyle(Color(ps4: PS4_UI_P5_MUTED))
                Spacer(minLength: 0)
            }
            if LauncherModel.translocated {
                Label("macOS runs this app from a temporary copy (App Translocation). Quit, move the app to Applications with Finder and open it there.",
                      systemImage: "exclamationmark.triangle")
                    .font(.footnote).foregroundStyle(Color(ps4: PS4_UI_YELLOW)).textSelection(.enabled)
            }
        }
        .padding(.horizontal, 34).padding(.vertical, PS4_UI_SPACE_L)
        .background(Color(ps4: PS4_UI_P5_BLACK))
        .overlay(alignment: .top) { Rectangle().fill(.white).frame(height: 3) }
    }
}

/// A game's folders and options. A change is saved at once.
struct SettingsPanel: View {
    @ObservedObject var model: LauncherModel
    let i: Int
    private var game: Game { model.games[i] }

    var body: some View {
        DialogueBox(title: "\(game.short) Dancing", look: game.look) {
            row("Game", game.folder ?? "", "\(game.id), version \(game.version)", clear: "Remove", { model.remove(i) }) { model.chooseGame(i) }
            Divider()
            row("DLC", game.dlc, "One folder for each add-on. Optional.", clear: "Clear", { model.set(i, ["--clear", "dlc"]) }) { model.chooseDLC(i) }
            row("Saves", game.saves, "In the app's own folder", clear: "Clear", { model.set(i, ["--clear", "saves"]) }) { model.chooseSaves(i) }
            if game.takesPersona4 {
                Divider()
                row("Persona 4", game.persona4, "Dancing All Night, US release: adds its songs, dancers and outfits. Optional.", clear: "Remove",
                    { model.set(i, ["--clear", "persona4"]) }) {
                    model.choosePersona4(i, "--persona4", "the decrypted folder of Persona 4: Dancing All Night, with eboot.bin and sce_sys")
                }
                if !game.persona4.isEmpty {
                    row("Persona 4 DLC", game.persona4DLC, "One folder for each add-on. Optional.", clear: "Clear",
                        { model.set(i, ["--clear", "persona4-dlc"]) }) {
                        model.choosePersona4(i, "--persona4-dlc", "the folder that contains the DLC folders of Persona 4")
                    }
                    row("Persona 4 in Japanese", game.persona4Japanese, "A folder of the game with Japanese voices. Optional.", clear: "Clear",
                        { model.set(i, ["--clear", "persona4-japanese"]) }) {
                        model.choosePersona4(i, "--persona4-japanese", "a folder of Persona 4: Dancing All Night with Japanese voices")
                    }
                }
            }
            Divider()
            HStack {
                Text("Menus").font(.headline.weight(.heavy))
                Spacer()
                if model.both && model.together {
                    ForEach([("auto", "Its own"), ("p3", "Persona 3"), ("p5", "Persona 5")], id: \.0) { value, label in
                        Button { model.set(i, ["--menus", value]) } label: {
                            Label(label, systemImage: game.menus == value ? "checkmark.circle.fill" : "circle")
                        }
                        .buttonStyle(ThemeButtonStyle(look: game.look, kind: game.menus == value ? .main : .plain))
                        .accessibilityAddTraits(game.menus == value ? .isSelected : [])
                    }
                } else {
                    Text("Combine both games to choose").font(.callout).foregroundStyle(Color.inkSoft)
                }
            }
            Divider()
            HStack {
                Button("Build iPhone/iPad App…") { model.buildIOS(i) }
                Button("Build Again") { model.panel = nil; model.build(i) }
                Button("Show Files") { model.reveal(game.supportFolder.appendingPathComponent("config.toml")) }
                Spacer()
                Button("Done") { model.panel = nil }.buttonStyle(ThemeButtonStyle(look: game.look, kind: .main))
                    .keyboardShortcut(.cancelAction)
            }
            .buttonStyle(ThemeButtonStyle(look: game.look))
        }
    }

    private func row(_ label: String, _ path: String, _ detail: String, clear: String, _ onClear: @escaping () -> Void,
                     choose: @escaping () -> Void) -> some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text(label).font(.headline.weight(.heavy))
                if !path.isEmpty {
                    Text((path as NSString).abbreviatingWithTildeInPath).font(.callout).lineLimit(1).truncationMode(.middle).textSelection(.enabled)
                }
                if path.isEmpty || label == "Game" { Text(detail).font(.callout).foregroundStyle(Color.inkSoft) }
            }
            Spacer()
            if !path.isEmpty { Button(clear, action: onClear) }
            Button(path.isEmpty ? "Choose…" : "Change…", action: choose)
        }
        .buttonStyle(ThemeButtonStyle(look: game.look))
        .accessibilityElement(children: .contain).accessibilityLabel(label)
    }
}

struct LogPanel: View {
    @ObservedObject var model: LauncherModel
    let i: Int

    var body: some View {
        let log = model.games[i].state == .building ? model.logText : model.notices[i]?.log ?? model.logText
        DialogueBox(title: "Log", look: model.games[i].look) {
            ScrollViewReader { proxy in
                ScrollView {
                    Text(log).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                        .padding(PS4_UI_SPACE_S)
                        .frame(maxWidth: .infinity, alignment: .leading).id("log")
                }
                .frame(height: 320)
                .background(Color.white)
                .overlay(Rectangle().stroke(Color.paperLine))
                .onChange(of: log, initial: true) { proxy.scrollTo("log", anchor: .bottom) }
            }
            HStack {
                Spacer()
                Button("Done") { model.panel = nil }.buttonStyle(ThemeButtonStyle(look: model.games[i].look, kind: .main))
                    .keyboardShortcut(.cancelAction)
            }
        }
    }
}

struct ToolsPanel: View {
    @ObservedObject var model: LauncherModel
    let i: Int
    let text: String

    var body: some View {
        DialogueBox(title: "Developer tools needed", look: model.games[i].look) {
            Text(text).fixedSize(horizontal: false, vertical: true)
            HStack {
                Button("Install Command Line Tools") { model.installTools(i) }.buttonStyle(ThemeButtonStyle(look: model.games[i].look))
                Spacer()
                Button("Cancel") { model.panel = nil }.buttonStyle(ThemeButtonStyle(look: model.games[i].look)).keyboardShortcut(.cancelAction)
                Button("Check Again") { model.panel = nil; model.build(i) }
                    .buttonStyle(ThemeButtonStyle(look: model.games[i].look, kind: .main)).keyboardShortcut(.defaultAction)
            }
        }
    }
}
