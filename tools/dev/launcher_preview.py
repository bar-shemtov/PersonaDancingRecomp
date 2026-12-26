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
    model.title = "Your game title"
    model.titleID = "CUSA00000"
    prepare(model)
    let view = NSHostingView(rootView: LauncherScreen(model: model))
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 640, height: 440), styleMask: [.titled],
                          backing: .buffered, defer: false)
    window.appearance = NSAppearance(named: contrast ? .accessibilityHighContrastAqua : .aqua)
    window.contentView = view
    view.frame = NSRect(origin: .zero, size: CGSize(width: max(640, view.fittingSize.width),
                                                    height: max(440, view.fittingSize.height)))
    view.layoutSubtreeIfNeeded()
    RunLoop.main.run(until: Date().addingTimeInterval(0.3))
    let bitmap = view.bitmapImageRepForCachingDisplay(in: view.bounds)!
    view.cacheDisplay(in: view.bounds, to: bitmap)
    try! bitmap.representation(using: .png, properties: [:])!.write(to: output.appendingPathComponent("\(name).png"))
    print("\(name).png \(Int(view.bounds.width))x\(Int(view.bounds.height))")
}

render("setup") { $0.phase = .setup }
render("setup-checked") {
    $0.settings.gameFolder = "/Users/you/Games/CUSA00000"
    $0.gameCheck = "Your game title (CUSA00000, version 01.00): supported, decrypted."
    $0.gameValid = true
    $0.phase = .setup
}
render("setup-error") {
    $0.gameCheck = "This folder has no eboot.bin." // no folder set, so the screen starts no check
    $0.show($0.gameCheck, error: true)
    $0.phase = .setup
}
render("extras") {
    $0.otherGame = "Persona 5 Dancing"
    $0.settings.otherGameFolder = "/Users/you/Games/Persona 5 Dancing"
    $0.phase = .extras
}
render("tools") {
    $0.toolsMessage = "Apple's Command Line Tools are needed to compile the game."
    $0.phase = .tools
}
render("building") {
    $0.stageMessage = "Compiling 120 of 480: unit_0120.c"
    $0.percent = 25
    $0.logText = "[compile] unit_0118.c\n[compile] unit_0119.c\n[compile] unit_0120.c"
    $0.phase = .building
}
render("ready") {
    $0.executable = "/nonexistent"
    $0.show("Built in 4 min 05 s.", error: false)
    $0.phase = .ready
}
render("ready-increased-contrast", contrast: true) {
    $0.executable = "/nonexistent"
    $0.phase = .ready
}
render("running") { $0.phase = .running }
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
