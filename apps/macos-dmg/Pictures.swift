// SPDX-License-Identifier: GPL-2.0-only
//
// Draws the release's pictures with the launcher's shapes (tools/macos_dmg.py): the launcher's app icon, and
// the background of the disk image's window. In the window the app's icon lies on Persona 3's side, the Applications folder on Persona 5's, an arrow across the tear.
// Finder writes the icons' names in black on a picture, so both lie on something light.
// Finder's path bar, if someone has it on, covers the last 28 points.
// Arguments: the output folder. Writes background.png, background@2x.png and AppIcon.iconset.

import AppKit
import SwiftUI

/// The window's content and the icons' centres. tools/macos_dmg.py has the same numbers.
let size = CGSize(width: 660, height: 420)
let icons = [CGPoint(x: 170, y: 204), CGPoint(x: 490, y: 204)]

struct Arrow: Shape {
    func path(in r: CGRect) -> Path {
        let neck = r.width * 0.56, bar = r.height * 0.26
        var path = Path()
        path.addLines([CGPoint(x: r.minX + 5, y: r.midY - bar), CGPoint(x: r.minX + neck, y: r.midY - bar * 0.8),
                       CGPoint(x: r.minX + neck - 5, y: r.minY), CGPoint(x: r.maxX, y: r.midY - 2),
                       CGPoint(x: r.minX + neck, y: r.maxY), CGPoint(x: r.minX + neck + 3, y: r.midY + bar),
                       CGPoint(x: r.minX, y: r.midY + bar * 1.2)])
        path.closeSubpath()
        return path
    }
}

struct DiskImageBackground: View {
    var body: some View {
        ZStack {
            Backdrop()
            Circle().fill(.white).overlay(Circle().strokeBorder(Color(ps4: PS4_UI_CYAN), lineWidth: 5).padding(7))
                .background(Circle().fill(Color.ink.opacity(0.45)).offset(x: 6, y: 6))
                .frame(width: 214, height: 214)
                .position(x: icons[0].x, y: icons[0].y + 8)
            Jagged(lean: 12).fill(.white).overlay(Jagged(lean: 12).strokeBorder(Color(ps4: PS4_UI_P5_BLACK), lineWidth: 5))
                .frame(width: 204, height: 200).background(Jagged(lean: 12).fill(Color(ps4: PS4_UI_P5_BLACK)).offset(x: 7, y: 7))
                .rotationEffect(.degrees(-2)).position(x: icons[1].x, y: icons[1].y + 8)
            Arrow().fill(Color.amber).overlay(Arrow().stroke(.white, lineWidth: 4))
                .background(Arrow().fill(Color.ink).offset(x: 4, y: 4))
                .frame(width: 84, height: 62).position(x: 331, y: icons[0].y)
            HStack(alignment: .center, spacing: 14) {
                Text("PERSONA DANCING").font(.heavy(36)).foregroundStyle(.white).padding(.horizontal, 26).padding(.vertical, 2)
                    .background(NameTag().fill(Color(ps4: PS4_UI_ROW)))
                    .overlay(NameTag().strokeBorder(.white, lineWidth: 3))
                    .background(NameTag().fill(Color.ink).offset(x: 4, y: 4))
                Text("RECOMP").font(.heavy(26)).foregroundStyle(.white).padding(.horizontal, 12).padding(.vertical, 3)
                    .background(Jagged(lean: 5).fill(Color(ps4: PS4_UI_P5_BLACK))).rotationEffect(.degrees(-3))
            }
            .position(x: size.width / 2, y: 46)
            Text("Drag the app onto Applications, then open it from there").font(.system(size: 14, weight: .heavy))
                .foregroundStyle(.white).padding(.horizontal, 16).padding(.vertical, 6)
                .background(NameTag().fill(Color.ink)).position(x: size.width / 2, y: 354)
        }
        .frame(width: size.width, height: size.height).clipped()
        .environment(\.colorScheme, .light)
    }
}

/// The torn window with a star that is also a play button, in the system's icon shape (824 of 1024 points).
struct AppIcon: View {
    var body: some View {
        let shape = RoundedRectangle(cornerRadius: 186, style: .continuous)
        ZStack {
            Backdrop().frame(width: 412, height: 412).scaleEffect(2)
            Star().fill(Color.ink).frame(width: 640, height: 640).offset(x: 20, y: 24)
            Star().fill(.white).frame(width: 640, height: 640)
            Play().fill(Color.ink).frame(width: 190, height: 214).offset(x: 24, y: 14)
        }
        .frame(width: 824, height: 824).clipShape(shape)
        .overlay(shape.strokeBorder(.white.opacity(0.35), lineWidth: 6))
        .background(shape.fill(.black.opacity(0.28)).offset(y: 10).blur(radius: 12))
        .frame(width: 1024, height: 1024)
    }

    struct Star: Shape {
        func path(in r: CGRect) -> Path {
            var path = Path()
            path.addLines((0..<10).map { i in
                let radius = r.width / 2 * (i % 2 == 0 ? 1 : 0.52), a = -0.12 - .pi / 2 + CGFloat(i) * .pi / 5
                return CGPoint(x: r.midX + cos(a) * radius, y: r.midY + sin(a) * radius)
            })
            path.closeSubpath()
            return path
        }
    }

    struct Play: Shape {
        func path(in r: CGRect) -> Path {
            var path = Path()
            path.addLines([CGPoint(x: r.minX, y: r.minY + 8), CGPoint(x: r.maxX, y: r.midY), CGPoint(x: r.minX + 12, y: r.maxY)])
            path.closeSubpath()
            return path
        }
    }
}

@main struct Main {
    @MainActor static func main() throws {
        let output = URL(fileURLWithPath: CommandLine.arguments[1])
        // 72 and 144 dpi, as tiffutil -cathidpicheck wants them.
        try write(DiskImageBackground(), scale: 1, points: size, to: output.appendingPathComponent("background.png"))
        try write(DiskImageBackground(), scale: 2, points: size, to: output.appendingPathComponent("background@2x.png"))
        let icons = output.appendingPathComponent("AppIcon.iconset")
        try FileManager.default.createDirectory(at: icons, withIntermediateDirectories: true)
        for points in [16, 32, 128, 256, 512] {
            for (scale, suffix) in [(1, ""), (2, "@2x")] {
                try write(AppIcon(), scale: CGFloat(points * scale) / 1024, points: CGSize(width: points, height: points),
                          to: icons.appendingPathComponent("icon_\(points)x\(points)\(suffix).png"))
            }
        }
    }

    @MainActor static func write(_ view: some View, scale: CGFloat, points: CGSize, to file: URL) throws {
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        guard let image = renderer.cgImage else { fatalError("\(file.lastPathComponent) was not drawn") }
        let bitmap = NSBitmapImageRep(cgImage: image)
        bitmap.size = points
        try bitmap.representation(using: .png, properties: [:])!.write(to: file)
    }
}
