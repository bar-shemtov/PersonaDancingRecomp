// SPDX-License-Identifier: GPL-2.0-only
//
// The launcher's entry point, apart from LauncherApp.swift so tools/dev/launcher_preview.py can build the
// screens with its own.

import SwiftUI

@main
struct LauncherApp: App {
    var body: some Scene {
        Window("Persona Dancing Recomp", id: "main") { ContentView() }
            .windowResizability(.contentSize)
    }
}
