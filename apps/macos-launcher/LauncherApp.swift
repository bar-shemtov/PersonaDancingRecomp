// SPDX-License-Identifier: GPL-2.0-only
//
// Persona Dancing Recomp: the shared macOS launcher (docs/decisions/0010-distribution-without-game-code.md).
// It contains no game code. It asks for the user's decrypted game folder, runs the bundled
// recomp-builder to translate and compile the game on this Mac, then starts the built game as its
// own process. Everything game-derived lives under ~/Library/Application Support/PS4Recomp/<TITLE_ID>/.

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

struct LauncherSettings: Codable {
    var gameFolder: String?
    var dlcFolder: String?
    var savesFolder: String?
    /// The other game's folder and its DLC: its songs, dancers and outfits are added to this game.
    var otherGameFolder: String?
    var otherDLCFolder: String?

    /// Forget everything but the game folder; the rest lives in the game's own settings file.
    mutating func clearExtras() {
        dlcFolder = nil
        savesFolder = nil
        otherGameFolder = nil
        otherDLCFolder = nil
    }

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

enum Phase: Equatable {
    case setup          // validate the game folder
    case extras         // optional folders
    case tools          // compiler missing
    case checking
    case building       // macOS build
    case buildingIOS
    case ready
    case running
}

final class LauncherModel: ObservableObject {
    @Published var phase: Phase = .checking {
        // Development only (no UI): PS4RECOMP_LAUNCHER_AUTOPLAY=1 plays once the game is ready, so the
        // first-launch path can be exercised without clicking (docs/dev/testing.md, launcher).
        didSet {
            if phase == .ready && !executable.isEmpty && autoplay {
                autoplay = false
                DispatchQueue.main.async { self.play() }
            }
        }
    }
    private var autoplay = ProcessInfo.processInfo.environment["PS4RECOMP_LAUNCHER_AUTOPLAY"] == "1"
    @Published var settings = LauncherSettings.load()
    @Published var gameCheck: String = ""        // validation result for the chosen game folder
    @Published var gameValid = false
    @Published var title = ""
    @Published var titleID = ""
    /// The game whose songs can be added to the chosen one, named by its profile.
    @Published var otherGame = "Other game"
    @Published var stage = ""
    @Published var stageMessage = ""
    @Published var percent: Double? = nil
    @Published var logText = ""
    @Published var showDetails = false
    @Published var message = ""                  // last error or notice
    @Published var messageIsError = false
    @Published var toolsMessage = ""
    @Published var rebuildReason = ""
    @Published var executable = ""
    @Published var workingDir = ""
    @Published var lastIPA = ""

    private var run: BuilderRun?
    private var logURL: URL?
    private var logTimer: Timer?
    private var game: Process?

    var appVersion: String {
        let info = Bundle.main.infoDictionary ?? [:]
        return "\(info["CFBundleShortVersionString"] as? String ?? "0")+\(info["CFBundleVersion"] as? String ?? "0")"
    }

    var titleFolder: URL { LauncherSettings.supportRoot.appendingPathComponent(titleID) }

    /// macOS runs a downloaded (quarantined) app that was not moved by the user from a random read-only
    /// copy under /private/var/folders/.../AppTranslocation/ (App Translocation). It works, but the path
    /// changes on every start and the launch environment is not passed on; a one-line hint says how to stop it.
    static let translocated = Bundle.main.bundlePath.contains("/AppTranslocation/")

    // MARK: start

    func start() {
        // Older launchers remembered these selections even after the game
        // changed them. Only write folders explicitly chosen during this setup.
        settings.clearExtras()
        guard let folder = settings.gameFolder else { phase = .setup; return }
        refreshStatus(folder: folder, autoBuild: true)
    }

    func refreshStatus(folder: String, autoBuild: Bool) {
        phase = .checking
        stageMessage = "Checking the game files…"
        var status: [String: Any] = [:]
        var failure: [String: Any] = [:]
        run = BuilderRun(arguments: ["status", "--game", folder, "--app-version", appVersion], onEvent: { event in
            if event["event"] as? String == "status" { status = event }
            if event["event"] as? String == "error" { failure = event }
        }, onExit: { [weak self] _ in
            guard let self else { return }
            if !failure.isEmpty {
                self.show(failure["message"] as? String ?? "The game folder cannot be used.", error: true)
                self.gameCheck = self.message
                self.gameValid = false
                self.phase = .setup
                return
            }
            self.title = status["title"] as? String ?? ""
            self.titleID = status["title_id"] as? String ?? ""
            if let other = status["other_game"] as? String, !other.isEmpty { self.otherGame = other }
            if status["state"] as? String == "ready" {
                self.executable = status["executable"] as? String ?? ""
                self.workingDir = status["working_dir"] as? String ?? ""
                self.phase = .ready
            } else {
                self.rebuildReason = status["reason"] as? String ?? ""
                if autoBuild { self.build() } else { self.phase = .ready }
            }
        })
        launch(run!)
    }

    // MARK: setup

    func choose(_ which: WritableKeyPath<LauncherSettings, String?>, prompt: String) {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = which == \LauncherSettings.gameFolder // a .pkg gets a clear message
        panel.allowsMultipleSelection = false
        panel.message = prompt
        panel.prompt = "Choose"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        settings[keyPath: which] = url.path
        if which == \LauncherSettings.gameFolder { message = ""; validateGame() }
    }

    func validateGame() {
        guard let folder = settings.gameFolder else { return }
        gameValid = false
        gameCheck = "Checking…"
        var result = ""
        var valid = false
        var checkedTitle = ""
        var checkedID = ""
        var checkedOther = ""
        let check = BuilderRun(arguments: ["check-game", "--game", folder], onEvent: { event in
            if event["event"] as? String == "game" {
                valid = true
                checkedTitle = event["title"] as? String ?? ""
                checkedID = event["title_id"] as? String ?? ""
                checkedOther = event["other_game"] as? String ?? ""
                result = "\(event["title_id"] as? String ?? "")  /  Version \(event["app_ver"] as? String ?? "")"
            } else if event["event"] as? String == "error" {
                result = event["message"] as? String ?? "Not usable."
            }
        }, onExit: { [weak self] status in
            guard let self, self.settings.gameFolder == folder else { return }
            self.title = checkedTitle
            self.titleID = checkedID
            self.otherGame = checkedOther.isEmpty ? "Other game" : checkedOther
            self.gameCheck = result.isEmpty ? "The game check failed." : result
            self.gameValid = valid && status == 0
        })
        launch(check)
    }

    func continueSetup() {
        guard let folder = settings.gameFolder, gameValid else { return }
        message = ""
        for case let path? in [settings.dlcFolder, settings.savesFolder, settings.otherGameFolder, settings.otherDLCFolder] {
            if path.utf8.count >= 1024 || path.utf8.contains(where: { $0 < 0x20 }) {
                show("Choose a shorter folder path without control characters.", error: true)
                return
            }
        }
        var args = ["set-folders", "--game", folder]
        if let dlc = settings.dlcFolder, !dlc.isEmpty { args += ["--dlc", dlc] }
        if let saves = settings.savesFolder, !saves.isEmpty { args += ["--saves", saves] }
        if let other = settings.otherGameFolder, !other.isEmpty { args += ["--other-game", other] }
        if let dlc = settings.otherDLCFolder, !dlc.isEmpty { args += ["--other-dlc", dlc] }
        if args.count == 3 { finishSetup(folder); return }
        phase = .checking
        stageMessage = "Saving folders…"
        var failure = ""
        let set = BuilderRun(arguments: args, onEvent: { event in
            if event["event"] as? String == "error" { failure = event["message"] as? String ?? "" }
        }, onExit: { [weak self] status in
            guard let self else { return }
            if status != 0 || !failure.isEmpty {
                self.show(failure.isEmpty ? "Could not save the folders." : failure, error: true)
                self.phase = .extras
                return
            }
            self.finishSetup(folder)
        })
        launch(set)
    }

    private func finishSetup(_ folder: String) {
        settings.clearExtras()
        settings.save()
        refreshStatus(folder: folder, autoBuild: true)
    }

    // MARK: build

    func build() {
        guard let folder = settings.gameFolder else { return }
        message = ""
        startBuild(arguments: ["build-macos", "--game", folder, "--app-version", appVersion], phase: .building) { [weak self] event in
            guard let self else { return }
            self.executable = event["executable"] as? String ?? ""
            self.workingDir = event["working_dir"] as? String ?? ""
            let seconds = (event["stage_seconds"] as? [String: Any] ?? [:]).values.compactMap { $0 as? Double }.reduce(0, +)
            self.show(String(format: "Built in %.0f min %02.0f s.", (seconds / 60).rounded(.down), seconds.truncatingRemainder(dividingBy: 60)), error: false)
            self.rebuildReason = ""
            self.phase = .ready
        }
    }

    func buildIOS() {
        guard let folder = settings.gameFolder else { return }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.canCreateDirectories = true
        panel.message = "Choose the folder for your personal iPhone/iPad app (.ipa)."
        panel.prompt = "Build Here"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        message = ""
        startBuild(arguments: ["build-ios", "--game", folder, "--output", url.path], phase: .buildingIOS) { [weak self] event in
            guard let self else { return }
            self.lastIPA = event["ipa"] as? String ?? ""
            self.show("Your iPhone/iPad app is ready: \(self.lastIPA). Install it with SideStore or AltStore (see the help).", error: false)
            self.phase = .ready
        }
    }

    private func startBuild(arguments: [String], phase newPhase: Phase, done: @escaping ([String: Any]) -> Void) {
        showDetails = false
        phase = newPhase
        stage = ""
        stageMessage = "Starting…"
        percent = nil
        logText = ""
        var finished: [String: Any]? = nil
        var failure: [String: Any]? = nil
        let build = BuilderRun(arguments: arguments, onEvent: { [weak self] event in
            guard let self else { return }
            switch event["event"] as? String {
            case "stage":
                self.stage = event["stage"] as? String ?? ""
                self.stageMessage = event["message"] as? String ?? ""
                self.percent = self.stage == "compile" ? 0 : nil
                if self.logURL == nil {
                    let base = event["stage"] as? String == "check" ? nil : self.buildLogCandidate(ios: newPhase == .buildingIOS)
                    self.logURL = base
                }
            case "progress":
                self.percent = (event["percent"] as? Double) ?? Double(event["percent"] as? Int ?? 0)
                self.stageMessage = "Compiling \(event["done"] ?? 0) of \(event["total"] ?? 0)"
            case "done": finished = event
            case "error": failure = event
            default: break
            }
        }, onExit: { [weak self] _ in
            guard let self else { return }
            self.stopLogTimer()
            self.run = nil
            if let finished { done(finished); return }
            let failure = failure ?? ["message": "The builder stopped unexpectedly."]
            if failure["kind"] as? String == "no-clt" || failure["kind"] as? String == "xcode-license" {
                self.toolsMessage = failure["message"] as? String ?? ""
                self.phase = .tools
                return
            }
            if let log = failure["log"] as? String, let text = try? String(contentsOfFile: log, encoding: .utf8) {
                self.logText = Self.tail(text, lines: 40)
            }
            var text = failure["message"] as? String ?? "Failed."
            if let stage = failure["stage"] as? String, failure["kind"] as? String != "cancelled" { text = "Failed while \(Self.stageName(stage)): " + text }
            if let log = failure["log"] as? String { text += "\nLog: \(log)" }
            self.show(text, error: failure["kind"] as? String != "cancelled")
            // A failed or cancelled rebuild leaves the previous build in place (the builder swaps only on success).
            if newPhase == .building && self.executable.isEmpty { self.rebuildReason = "The last build did not finish." }
            self.phase = .ready
        })
        run = build
        logURL = nil
        startLogTimer()
        launch(build)
    }

    private func buildLogCandidate(ios: Bool) -> URL? {
        guard !titleID.isEmpty else { return nil }
        return ios ? titleFolder.appendingPathComponent("ios-build/build.log")
                   : titleFolder.appendingPathComponent("app-build/staging/build.log")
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

    // MARK: tools

    func installTools() {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/xcode-select")
        process.arguments = ["--install"]
        try? process.run()
        toolsMessage = "Follow the installer that macOS opened, then click Check Again."
    }

    // MARK: play

    func play() {
        guard let folder = settings.gameFolder, !executable.isEmpty else { return }
        showDetails = false
        logText = ""
        let logs = titleFolder.appendingPathComponent("logs")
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
        process.executableURL = URL(fileURLWithPath: executable)
        process.currentDirectoryURL = URL(fileURLWithPath: workingDir)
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
                self.game = nil
                self.phase = .ready
                NSApp.unhide(nil)
                NSApp.activate(ignoringOtherApps: true)
                let status = process.terminationStatus
                if process.terminationReason == .uncaughtSignal || status != 0 {
                    let text = (try? String(contentsOf: logFile, encoding: .utf8)).map { Self.tail($0, lines: 30) } ?? ""
                    self.logText = text
                    self.show("The game ended with \(process.terminationReason == .uncaughtSignal ? "signal" : "status") \(status). Log: \(logFile.path)", error: true)
                } else {
                    self.show("", error: false)
                }
            }
        }
        do {
            try process.run()
            game = process
            phase = .running
            message = ""
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { if self.game != nil { NSApp.hide(nil) } }
            startQuitWatch(process)
        } catch {
            show("The game could not be started: \(error.localizedDescription)", error: true)
        }
    }

    func stopGame() { game?.terminate() }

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
            guard let self, process.isRunning, self.game === process else { return }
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

    func show(_ text: String, error: Bool) {
        message = text
        messageIsError = error
    }

    private func launch(_ run: BuilderRun) {
        do { try run.start() } catch {
            show("The app's build tool could not be started: \(error.localizedDescription). If macOS blocked it, "
                 + "run `xattr -dr com.apple.quarantine \"\(Bundle.main.bundlePath)\"` in Terminal and open the app again.", error: true)
            phase = .setup
        }
    }

    func reveal(_ url: URL) { NSWorkspace.shared.activateFileViewerSelecting([url]) }
}

// MARK: - Views

struct FolderRow: View {
    let label: String
    let detail: String
    let path: String?
    let choose: () -> Void
    let clear: (() -> Void)?

    var body: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_XS) {
            HStack {
                Text(label).font(.headline.weight(.heavy))
                Spacer()
                if let clear, path != nil { Button("Clear", action: clear).buttonStyle(.theme) }
                Button("Choose…", action: choose).buttonStyle(.theme)
            }
            Text(path ?? detail).font(.callout).foregroundStyle(path == nil ? Color.inkSoft : Color.ink)
                .lineLimit(2).truncationMode(.middle).textSelection(.enabled)
        }
    }
}

struct ContentView: View {
    @StateObject var model = LauncherModel()

    var body: some View {
        LauncherScreen(model: model).onAppear { model.start() }
    }
}

struct LauncherScreen: View {
    @ObservedObject var model: LauncherModel

    var body: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_L) {
            header
            DialogueBox(title: boxTitle) {
                switch model.phase {
                case .setup: setup
                case .extras: extras
                case .tools: tools
                case .checking: ProgressView(model.stageMessage).frame(maxWidth: .infinity)
                case .building, .buildingIOS: building
                case .ready: ready
                case .running: running
                }
                // A failed game check is already shown beside the folder.
                if !model.message.isEmpty && !(model.phase == .setup && model.message == model.gameCheck) {
                    // The symbol tells an error from a notice, not only the colour.
                    Label(model.message, systemImage: model.messageIsError ? "exclamationmark.octagon.fill" : "info.circle")
                        .font(.callout).foregroundStyle(model.messageIsError ? Color.danger : Color.inkSoft)
                        .textSelection(.enabled).fixedSize(horizontal: false, vertical: true)
                }
                if model.phase == .ready && model.messageIsError && !model.logText.isEmpty {
                    detailsButton
                    if model.showDetails { logView }
                }
            }
            Spacer(minLength: 0)
        }
        .padding(PS4_UI_SPACE_XL)
        .padding(.leading, PS4_UI_SPACE_L) // the backdrop's triangles
        .frame(minWidth: 640, minHeight: 440)
        .background(Backdrop().ignoresSafeArea())
        .tint(.row)
    }

    var boxTitle: String {
        switch model.phase {
        case .setup: "Game folder"
        case .extras: "DLC, saves & songs"
        case .tools: "Developer tools needed"
        case .checking: "Checking"
        case .building: "Building"
        case .buildingIOS: "Building your iPhone/iPad app"
        case .ready: model.executable.isEmpty ? "Not built yet" : "Ready to play"
        case .running: "Starting"
        }
    }

    var currentStep: Int {
        switch model.phase {
        case .setup: 0
        case .extras: 1
        case .ready: model.executable.isEmpty ? 2 : 3
        case .running: 3
        default: 2
        }
    }

    var header: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) {
            Text(model.title.isEmpty ? "Persona Dancing Recomp" : model.title).textCase(.uppercase)
                .font(.title.weight(.black)).titleStyle()
                .accessibilityAddTraits(.isHeader)
            SetupProgress(current: currentStep)
            if LauncherModel.translocated {
                Label("macOS runs this app from a temporary copy (App Translocation). Quit, move the app to Applications with Finder and open it there, or run xattr -dr com.apple.quarantine on the app in Terminal.",
                      systemImage: "exclamationmark.triangle")
                    .font(.footnote).foregroundStyle(Color.yellowOnBlue).textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    var setup: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) {
            Text("Choose your decrypted game folder containing eboot.bin and sce_sys/param.sfo.")
            if let path = model.settings.gameFolder {
                Text(path).lineLimit(2).truncationMode(.middle).textSelection(.enabled)
            }
            if model.gameCheck == "Checking…" {
                Text(model.gameCheck).foregroundStyle(Color.inkSoft)
            } else if !model.gameCheck.isEmpty {
                Label(model.gameCheck, systemImage: model.gameValid ? "checkmark.circle.fill" : "exclamationmark.triangle.fill")
                    .foregroundStyle(model.gameValid ? Color.row : Color.amberText).font(.callout)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Text("The first build needs Apple’s Command Line Tools, about 2 GB of free space and a few minutes.")
                .font(.footnote).foregroundStyle(Color.inkSoft).fixedSize(horizontal: false, vertical: true)
            HStack {
                if model.gameValid {
                    Button("Change Folder…", action: chooseGame).buttonStyle(.theme)
                    Spacer()
                    Button("Continue") { model.phase = .extras }
                        .buttonStyle(.themePrimary).keyboardShortcut(.defaultAction)
                } else {
                    Button("Choose Game Folder…", action: chooseGame)
                        .buttonStyle(.themePrimary).keyboardShortcut(.defaultAction)
                }
            }
        }
    }

    private func chooseGame() {
        model.choose(\.gameFolder, prompt: "Choose the decrypted game folder containing eboot.bin and sce_sys.")
    }

    var extras: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) {
            Text("Optional. Leave a folder blank to keep its current setting.")
            FolderRow(label: "DLC folder", detail: "One folder per add-on", path: model.settings.dlcFolder,
                      choose: { model.choose(\.dlcFolder, prompt: "Choose the folder that contains your DLC folders.") },
                      clear: { model.settings.dlcFolder = nil })
            FolderRow(label: "Save folder", detail: "Existing save data", path: model.settings.savesFolder,
                      choose: { model.choose(\.savesFolder, prompt: "Choose your existing save-data folder.") },
                      clear: { model.settings.savesFolder = nil })
            FolderRow(label: "\(model.otherGame) folder", detail: "Adds its songs, dancers and outfits to this game",
                      path: model.settings.otherGameFolder,
                      choose: { model.choose(\.otherGameFolder, prompt: "Choose the decrypted folder of \(model.otherGame) containing eboot.bin and sce_sys.") },
                      clear: { model.settings.otherGameFolder = nil })
            FolderRow(label: "\(model.otherGame) DLC", detail: "One folder per add-on", path: model.settings.otherDLCFolder,
                      choose: { model.choose(\.otherDLCFolder, prompt: "Choose the folder that contains the DLC folders of \(model.otherGame).") },
                      clear: { model.settings.otherDLCFolder = nil })
            HStack {
                Button("Back") { model.message = ""; model.phase = .setup }
                    .buttonStyle(.theme).keyboardShortcut(.cancelAction)
                Spacer()
                Button(model.executable.isEmpty ? "Build Game" : "Save Changes") { model.continueSetup() }
                    .buttonStyle(.themePrimary).keyboardShortcut(.defaultAction)
            }
        }
    }

    var tools: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) {
            Text(model.toolsMessage).fixedSize(horizontal: false, vertical: true)
            HStack {
                Button("Install Command Line Tools") { model.installTools() }.buttonStyle(.theme)
                Button("Check Again") { model.build() }.buttonStyle(.themePrimary).keyboardShortcut(.defaultAction)
            }
        }
    }

    var building: some View {
        VStack(alignment: .leading, spacing: 10) {
            if let percent = model.percent {
                ProgressView(value: percent, total: 100) { Text(model.stageMessage).lineLimit(1).truncationMode(.middle) }
            } else {
                ProgressView { Text(model.stageMessage) }.progressViewStyle(.linear)
            }
            HStack {
                detailsButton
                Spacer()
                Button("Cancel") { model.cancel() }.buttonStyle(.theme).keyboardShortcut(.cancelAction)
            }
            if model.showDetails { logView }
        }
    }

    var detailsButton: some View {
        Button(model.showDetails ? "Hide Details" : "Show Details") { model.showDetails.toggle() }.buttonStyle(.theme)
    }

    var logView: some View {
        ScrollViewReader { proxy in
            ScrollView {
                Text(model.logText).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                    .padding(PS4_UI_SPACE_S)
                    .frame(maxWidth: .infinity, alignment: .leading).id("log")
            }
            .frame(minHeight: 140, maxHeight: 260)
            .background(Color.white)
            .overlay(Rectangle().stroke(Color.paperLine))
            .onChange(of: model.logText) { proxy.scrollTo("log", anchor: .bottom) }
        }
    }

    var ready: some View {
        VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) {
            if model.executable.isEmpty {
                Text(model.rebuildReason.isEmpty ? "The game is not built yet." : model.rebuildReason).font(.callout)
                Button("Build the Game") { model.build() }.buttonStyle(.themePrimary)
                    .keyboardShortcut(.defaultAction).controlSize(.large)
            } else {
                Button { model.play() } label: { Label("Play", systemImage: "play.fill").frame(minWidth: 120).padding(.vertical, PS4_UI_SPACE_XS) }
                    .buttonStyle(.themePrimary).keyboardShortcut(.defaultAction)
            }
            Divider()
            ViewThatFits(in: .horizontal) {
                HStack(spacing: 10) { fileButtons }
                VStack(alignment: .leading, spacing: PS4_UI_SPACE_S) { fileButtons }
            }
            if !model.lastIPA.isEmpty {
                Button("Show the .ipa in Finder") { model.reveal(URL(fileURLWithPath: model.lastIPA)) }.buttonStyle(.theme)
            }
        }
    }

    @ViewBuilder var fileButtons: some View {
        if !model.executable.isEmpty {
            Button("Build iPhone/iPad App…") { model.buildIOS() }.buttonStyle(.theme)
        }
        Button("Change Folders…") {
            model.message = ""
            model.phase = .setup
            model.validateGame()
        }.buttonStyle(.theme)
        if !model.executable.isEmpty { Button("Rebuild") { model.build() }.buttonStyle(.theme) }
        Button("Show Files") { model.reveal(model.titleFolder.appendingPathComponent("config.toml")) }.buttonStyle(.theme)
    }

    var running: some View {
        HStack(spacing: PS4_UI_SPACE_M) {
            ProgressView().controlSize(.small)
            Text("Starting the game…")
                .fixedSize(horizontal: false, vertical: true)
            Spacer()
            Button("Stop Game") { model.stopGame() }.buttonStyle(.theme)
        }
    }
}
