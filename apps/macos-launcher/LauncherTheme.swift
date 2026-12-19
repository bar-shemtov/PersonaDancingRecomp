// SPDX-License-Identifier: GPL-2.0-only
//
// The project's look for the launcher (docs/dev/ui-design.md): the blue backdrop, the dialogue box with
// its name tag and the buttons. Colours and sizes come from runtime/gpu/ps4gpu/ui_theme.h through the
// bridging header. Every shape is drawn in code; no images or other game files.

import SwiftUI

extension Color {
    /// A PS4_UI_* colour of ui_theme.h.
    init(ps4 rgb: Int32) {
        self.init(.sRGB, red: Double(rgb >> 16 & 255) / 255, green: Double(rgb >> 8 & 255) / 255,
                  blue: Double(rgb & 255) / 255)
    }

    static let deep = Color(ps4: PS4_UI_DEEP)
    static let sky = Color(ps4: PS4_UI_SKY)
    static let disc = Color(ps4: PS4_UI_DISC)
    static let row = Color(ps4: PS4_UI_ROW)
    static let cyan = Color(ps4: PS4_UI_CYAN)
    static let mutedOnBlue = Color(ps4: PS4_UI_MUTED)
    static let paper = Color(ps4: PS4_UI_PAPER)
    static let paperLine = Color(ps4: PS4_UI_PAPER_LINE)
    static let ink = Color(ps4: PS4_UI_INK)
    static let inkSoft = Color(ps4: PS4_UI_INK_SOFT)
    static let amber = Color(ps4: PS4_UI_ORANGE)
    static let amberText = Color(ps4: PS4_UI_AMBER_TEXT)
    static let yellowOnBlue = Color(ps4: PS4_UI_YELLOW)
    static let danger = Color(ps4: PS4_UI_DANGER)
}

extension View {
    /// White with the hard ink drop shadow of screen titles and name tags: a second copy behind, so it is
    /// drawn the same way by every renderer.
    func titleStyle() -> some View {
        foregroundStyle(.white)
            .background(foregroundStyle(Color.ink).offset(x: 2, y: 2).accessibilityHidden(true))
    }
}

/// The still backdrop: gradient, ringed disc off the trailing edge, one column of triangles down the
/// leading edge and a few sparkles. Only the gradient with Increase Contrast.
struct Backdrop: View {
    @Environment(\.colorSchemeContrast) private var contrast

    var body: some View {
        Canvas { context, size in
            context.fill(Path(CGRect(origin: .zero, size: size)),
                         with: .linearGradient(Gradient(colors: [.deep, .sky]), startPoint: .zero,
                                               endPoint: CGPoint(x: 0, y: size.height)))
            if contrast == .increased { return }

            let radius = max(size.height * 0.72, 160)
            let center = CGPoint(x: size.width + radius * 0.18, y: size.height * 0.55)
            let disc = CGRect(x: center.x - radius, y: center.y - radius, width: 2 * radius, height: 2 * radius)
            context.fill(Path(ellipseIn: disc), with: .color(.disc))
            context.stroke(Path(ellipseIn: disc), with: .color(.white.opacity(0.3)), lineWidth: 3)
            context.stroke(Path(ellipseIn: disc.insetBy(dx: 14, dy: 14)), with: .color(.cyan.opacity(0.35)),
                           style: StrokeStyle(lineWidth: 5, lineCap: .round, dash: [0, 13]))

            let tints: [Int32] = [PS4_UI_CYAN, PS4_UI_PURPLE, PS4_UI_CYAN, PS4_UI_PINK,
                                  PS4_UI_SKY, PS4_UI_LIME, PS4_UI_DISC, PS4_UI_WHITE]
            let side: CGFloat = 18
            var seed: UInt32 = 7
            var row = 0
            for y in stride(from: -side, to: size.height, by: side / 2) {
                seed = seed &* 1103515245 &+ 12345
                let left: CGFloat = row & 1 == 0 ? 0 : side * 0.86
                let right = side * 0.86 - left
                var triangle = Path()
                triangle.move(to: CGPoint(x: left, y: y))
                triangle.addLine(to: CGPoint(x: right, y: y + side / 2))
                triangle.addLine(to: CGPoint(x: left, y: y + side))
                triangle.closeSubpath()
                context.fill(triangle, with: .color(Color(ps4: tints[Int((seed >> 16) % 8)]).opacity(0.95)))
                row += 1
            }

            let sparkles: [(x: CGFloat, y: CGFloat, size: CGFloat)] =
                [(0.62, 0.05, 9), (0.90, 0.04, 16), (0.08, 0.93, 11), (0.55, 0.95, 13), (0.95, 0.82, 8)]
            for sparkle in sparkles {
                context.fill(Self.sparkle(CGRect(x: size.width * sparkle.x, y: size.height * sparkle.y,
                                                 width: sparkle.size, height: sparkle.size)),
                             with: .color(.white.opacity(0.55)))
            }
        }
        .accessibilityHidden(true)
    }

    private static func sparkle(_ box: CGRect) -> Path {
        var path = Path()
        let c = CGPoint(x: box.midX, y: box.midY)
        path.move(to: CGPoint(x: c.x, y: box.minY))
        path.addQuadCurve(to: CGPoint(x: box.maxX, y: c.y), control: c)
        path.addQuadCurve(to: CGPoint(x: c.x, y: box.maxY), control: c)
        path.addQuadCurve(to: CGPoint(x: box.minX, y: c.y), control: c)
        path.addQuadCurve(to: CGPoint(x: c.x, y: box.minY), control: c)
        return path
    }
}

/// Setup status, with a thick underline identifying the current step.
struct SetupProgress: View {
    let current: Int
    private let steps = ["Game", "Extras", "Build", "Play"]

    var body: some View {
        HStack(spacing: PS4_UI_SPACE_S) {
            ForEach(steps.indices, id: \.self) { i in
                VStack(alignment: .leading, spacing: PS4_UI_SPACE_XS) {
                    Text("0\(i + 1)  \(steps[i])").textCase(.uppercase).font(.headline.weight(.heavy))
                        .foregroundStyle(i == current ? Color.white : Color.mutedOnBlue)
                    Rectangle().fill(i == current ? Color.amber : Color.cyan)
                        .frame(height: i == current ? 4 : 1).frame(height: 4, alignment: .bottom)
                }
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("Step \(current + 1) of \(steps.count), \(steps[current])")
    }
}

/// The slanted blue plate behind a dialogue box's title.
private struct NameTag: Shape {
    func path(in rect: CGRect) -> Path {
        let lean = rect.height * PS4_UI_SLANT
        var path = Path()
        path.move(to: CGPoint(x: rect.minX + lean, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX - lean, y: rect.maxY))
        path.addLine(to: CGPoint(x: rect.minX, y: rect.maxY))
        path.closeSubpath()
        return path
    }
}

/// A light dialogue box with a name tag, holding what the launcher is asking or doing.
struct DialogueBox<Content: View>: View {
    let title: String
    @ViewBuilder let content: Content

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title).textCase(.uppercase).font(.headline.weight(.heavy)).titleStyle()
                .padding(.horizontal, PS4_UI_SPACE_L).padding(.vertical, PS4_UI_SPACE_S)
                .background(NameTag().fill(Color.row))
                .overlay(NameTag().stroke(Color.white, lineWidth: 2))
                .padding(.leading, PS4_UI_SPACE_M)
                .accessibilityAddTraits(.isHeader)
                .zIndex(1)
            VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) { content }
                .padding(PS4_UI_SPACE_L).padding(.top, PS4_UI_SPACE_S)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.paper, in: RoundedRectangle(cornerRadius: PS4_UI_CORNER))
                .padding(.top, -PS4_UI_SPACE_S)
        }
        // The box is light in either system appearance, and so are the controls inside it.
        .environment(\.colorScheme, .light)
        .foregroundStyle(Color.ink)
    }
}

/// Primary: amber with ink text, one per screen. Otherwise white with blue text.
struct ThemeButtonStyle: ButtonStyle {
    var primary = false

    func makeBody(configuration: Configuration) -> some View {
        Face(configuration: configuration, primary: primary)
    }

    private struct Face: View {
        let configuration: Configuration
        let primary: Bool
        @Environment(\.isEnabled) private var enabled
        @State private var hovered = false

        var body: some View {
            let box = RoundedRectangle(cornerRadius: PS4_UI_CORNER)
            configuration.label
                .font(.body.weight(primary ? .bold : .medium))
                .foregroundStyle(primary ? Color.ink : Color.row)
                .padding(.horizontal, PS4_UI_SPACE_L).padding(.vertical, PS4_UI_SPACE_S - 1)
                .background(primary ? Color.amber : Color.white, in: box)
                // The pointer and a press change the outline's width, not only a colour.
                .overlay(box.strokeBorder(primary ? Color.ink : Color.row,
                                          lineWidth: configuration.isPressed ? 3 : hovered && enabled ? 2 : 1))
                .opacity(enabled ? 1 : 0.45)
                .contentShape(box)
                .onHover { hovered = $0 }
        }
    }
}

extension ButtonStyle where Self == ThemeButtonStyle {
    static var themePrimary: ThemeButtonStyle { ThemeButtonStyle(primary: true) }
    static var theme: ThemeButtonStyle { ThemeButtonStyle() }
}
