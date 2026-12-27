#!/usr/bin/env python3
"""Render the macOS launcher's screens to PNG files (development only).

Compiles apps/macos-launcher (without its entry point) with a renderer that sets each phase on a made-up
model and draws it into an offscreen window. No window is shown, the builder and the game are never run
and no game data is read. It shows layout and drawing only, not buttons, focus or file panels.

  python3 tools/dev/launcher_preview.py --output generated/macos/launcher-preview
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
LAUNCHER = ROOT / "apps/macos-launcher"

RENDERER = r'''
import AppKit
import SwiftUI

let output = URL(fileURLWithPath: CommandLine.arguments[1])
_ = NSApplication.shared

func render(_ name: String, contrast: Bool = false, _ prepare: (LauncherModel) -> Void) {
    let model = LauncherModel()
    prepare(model)
    let view = NSHostingView(rootView: LauncherScreen(model: model))
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 940, height: 580), styleMask: [.titled],
                          backing: .buffered, defer: false)
    window.appearance = NSAppearance(named: contrast ? .accessibilityHighContrastAqua : .aqua)
    window.contentView = view
    view.frame = NSRect(origin: .zero, size: CGSize(width: max(940, view.fittingSize.width),
                                                    height: max(580, view.fittingSize.height)))
    view.layoutSubtreeIfNeeded()
    RunLoop.main.run(until: Date().addingTimeInterval(0.3))
    let bitmap = view.bitmapImageRepForCachingDisplay(in: view.bounds)!
    view.cacheDisplay(in: view.bounds, to: bitmap)
    try! bitmap.representation(using: .png, properties: [:])!.write(to: output.appendingPathComponent("\(name).png"))
    print("\(name).png \(Int(view.bounds.width))x\(Int(view.bounds.height))")
}

func game(_ model: LauncherModel, _ i: Int, _ state: Game.State, note: String = "") {
    model.games[i].state = state
    model.games[i].note = note
    if state == .none { return }
    model.games[i].folder = "/Users/you/Games/\(model.games[i].id)"
    model.games[i].version = "01.00"
}
func join(_ model: LauncherModel) {
    for i in 0..<2 {
        model.games[i].otherGame = model.games[1 - i].folder ?? ""
        model.games[i].dlc = "/Users/you/Games/DLC \(i == 0 ? 3 : 5)"
        model.games[1 - i].otherDLC = model.games[i].dlc
    }
}

render("1-empty") { _ in }
render("2-one-game") { game($0, 0, .unbuilt); game($0, 1, .none) }
render("3-building") {
    game($0, 0, .ready); game($0, 1, .building); join($0)
    $0.stageMessage = "Compiling 1240 of 2938"
    $0.percent = 42
}
render("4-ready") { game($0, 0, .ready); game($0, 1, .ready); join($0); $0.games[0].menus = "p5" }
render("5-update") {
    game($0, 0, .stale, note: "The other game was added or changed; the game is built again."); game($0, 1, .ready); join($0)
    $0.notices[1] = Notice(text: "Built in 4 min 05 s.")
}
render("6-errors") {
    game($0, 0, .invalid, note: "This folder is not an extracted PS4 game: eboot.bin missing.")
    game($0, 1, .ready)
    $0.notices[1] = Notice(text: "The game ended with signal 11.", error: true, log: "last line")
}
render("7-settings-p3") { game($0, 0, .ready); game($0, 1, .ready); join($0); $0.panel = .settings(0) }
render("8-settings-p5") { game($0, 0, .ready); game($0, 1, .ready); join($0); $0.games[1].menus = "p5"; $0.panel = .settings(1) }
func addFour(_ model: LauncherModel) {
    model.games[0].persona4 = "/Users/you/Games/CUSA12112"
    model.games[0].persona4DLC = "/Users/you/Games/DLC 4"
}
render("10-ready-persona4") { game($0, 0, .ready); game($0, 1, .ready); join($0); addFour($0) }
render("11-settings-persona4") { game($0, 0, .ready); game($0, 1, .ready); join($0); addFour($0); $0.panel = .settings(0) }
render("9-tools") { game($0, 0, .unbuilt); $0.panel = .tools(0, "Apple's Command Line Tools are needed to compile the game.") }
render("ready-increased-contrast", contrast: true) { game($0, 0, .ready); game($0, 1, .ready); join($0) }
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        (temp / "main.swift").write_text(RENDERER)
        sources = sorted(p for p in LAUNCHER.glob("*.swift") if p.name != "LauncherMain.swift")
        subprocess.run(["xcrun", "--sdk", "macosx", "swiftc", "-swift-version", "5", "-target", "arm64-apple-macos26.0",
                        "-import-objc-header", str(ROOT / "runtime/gpu/ps4gpu/ui_theme.h"),
                        *map(str, sources), str(temp / "main.swift"), "-o", str(temp / "preview")], check=True)
        # An empty home: the model reads no settings of this machine.
        subprocess.run([str(temp / "preview"), str(output)], env={**os.environ, "HOME": str(temp)}, check=True)


if __name__ == "__main__":
    main()
