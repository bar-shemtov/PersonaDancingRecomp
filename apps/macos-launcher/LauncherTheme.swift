// SPDX-License-Identifier: GPL-2.0-only
//
// The project's look for the launcher (docs/dev/ui-design.md): one window torn in two, Persona 3's blue discs
// and triangles beside Persona 5's red shards and stars. Colours and sizes come from
// runtime/gpu/ps4gpu/ui_theme.h through the bridging header. Every shape is drawn in code; no images or
// other game files.

import SwiftUI

extension Color {
    /// A PS4_UI_* colour of ui_theme.h.
    init(ps4 rgb: Int32) {
        self.init(.sRGB, red: Double(rgb >> 16 & 255) / 255, green: Double(rgb >> 8 & 255) / 255,
                  blue: Double(rgb & 255) / 255)
    }

    static let ink = Color(ps4: PS4_UI_INK)
    static let inkSoft = Color(ps4: PS4_UI_INK_SOFT)
    static let paper = Color(ps4: PS4_UI_PAPER)
    static let paperLine = Color(ps4: PS4_UI_PAPER_LINE)
    static let danger = Color(ps4: PS4_UI_DANGER)
    static let amber = Color(ps4: PS4_UI_ORANGE)
}

/// Whose style a part of the window has.
enum Look {
    case p3, p5

    var accent: Color { Color(ps4: self == .p3 ? PS4_UI_ROW : PS4_UI_P5_RED) }
    var plate: Color { Color(ps4: self == .p3 ? PS4_UI_ROW : PS4_UI_P5_BLACK) }
    var muted: Color { Color(ps4: self == .p3 ? PS4_UI_MUTED : PS4_UI_P5_MUTED) }
    var shadow: Color { self == .p3 ? .ink : Color(ps4: PS4_UI_P5_BLACK) }
    var switchOn: Color { self == .p3 ? .amber : Color(ps4: PS4_UI_P5_CYAN) }
}

extension Font {
    /// Heavy capitals of titles and buttons.
    static func heavy(_ size: CGFloat) -> Font { .system(size: size, weight: .black).width(.condensed) }
}

extension View {
    /// White with a hard drop shadow: a second copy behind, so every renderer draws it the same way.
    func titleStyle(_ shadow: Color = .ink, offset: CGFloat = 2) -> some View {
        foregroundStyle(.white)
            .background(foregroundStyle(shadow).offset(x: offset, y: offset).accessibilityHidden(true))
    }
}

// MARK: - Shapes

private func polygon(_ points: [CGPoint]) -> Path {
    var path = Path()
    path.addLines(points)
    path.closeSubpath()
    return path
}

private func star(_ center: CGPoint, _ radius: CGFloat, inner: CGFloat = 0.46, points: Int = 5, turn: CGFloat = -0.12) -> Path {
    polygon((0..<points * 2).map { i in
        let r = i % 2 == 0 ? radius : radius * inner
        let a = turn - .pi / 2 + CGFloat(i) * .pi / CGFloat(points)
        return CGPoint(x: center.x + cos(a) * r, y: center.y + sin(a) * r)
    })
}

private func sparkle(_ c: CGPoint, _ size: CGFloat) -> Path {
    var path = Path()
    path.move(to: CGPoint(x: c.x, y: c.y - size))
    for p in [CGPoint(x: c.x + size, y: c.y), CGPoint(x: c.x, y: c.y + size), CGPoint(x: c.x - size, y: c.y),
              CGPoint(x: c.x, y: c.y - size)] { path.addQuadCurve(to: p, control: c) }
    return path
}

/// The tear between the halves: x at a height, both from 0 to 1.
enum Tear {
    static let points: [(x: CGFloat, y: CGFloat)] =
        [(0.560, 0), (0.545, 0.14), (0.557, 0.17), (0.527, 0.38), (0.540, 0.41), (0.497, 0.63), (0.512, 0.66),
         (0.477, 0.86), (0.486, 0.89), (0.470, 1)]
}

/// The still backdrop. With Increase Contrast only the two colours and the tear.
struct Backdrop: View {
    @Environment(\.colorSchemeContrast) private var contrast

    var body: some View {
        Canvas { context, size in
            let ornaments = contrast != .increased
            drawP3(context, size, ornaments)
            var right = context
            let tear = Tear.points.map { CGPoint(x: $0.x * size.width, y: $0.y * size.height) }
            let corners = [CGPoint(x: size.width, y: size.height), CGPoint(x: size.width, y: 0)]
            // White paper under the red, torn a little differently.
            let paper = tear.enumerated().map { i, p in CGPoint(x: p.x - (i % 2 == 0 ? 9 : 17), y: p.y) }
            context.fill(polygon(paper + corners), with: .color(.white))
            right.clip(to: polygon(tear + corners))
            drawP5(right, size, ornaments)
        }
        .accessibilityHidden(true)
    }

    private func drawP3(_ context: GraphicsContext, _ size: CGSize, _ ornaments: Bool) {
        context.fill(Path(CGRect(origin: .zero, size: size)),
                     with: .linearGradient(Gradient(colors: [Color(ps4: PS4_UI_DEEP), Color(ps4: PS4_UI_SKY)]),
                                           startPoint: .zero, endPoint: CGPoint(x: 0, y: size.height)))
        guard ornaments else { return }
        // The song list's big disc with its dotted ring.
        let radius = size.height * 0.60
        let center = CGPoint(x: size.width * 0.20, y: size.height * 0.60)
        func ring(_ r: CGFloat) -> Path { Path(ellipseIn: CGRect(x: center.x - r, y: center.y - r, width: 2 * r, height: 2 * r)) }
        context.fill(ring(radius), with: .color(Color(ps4: PS4_UI_PANEL)))
        context.stroke(ring(radius), with: .color(.white), lineWidth: 4)
        context.stroke(ring(radius + 13), with: .color(.white.opacity(0.8)),
                       style: StrokeStyle(lineWidth: 4, lineCap: .round, dash: [0, 12]))
        // Triangles: a dense column at the edge, thinning out towards the disc.
        let tints: [Int32] = [PS4_UI_CYAN, PS4_UI_PURPLE, PS4_UI_CYAN, PS4_UI_PINK, PS4_UI_LIME, PS4_UI_YELLOW]
        let side: CGFloat = 26
        var seed: UInt32 = 11
        for row in -1..<Int(size.height / (side / 2)) + 1 {
            for column in 0..<Int(size.width * 0.6 / (side * 0.86)) {
                seed = seed &* 1103515245 &+ 12345
                let dice = Int(seed >> 16) % 100
                let x = CGFloat(column) * side * 0.86, y = CGFloat(row) * side / 2
                let inside = hypot(x + side / 2 - center.x, y + side / 2 - center.y) < radius + 34
                if inside || dice > (y < size.height * 0.2 ? 34 : 16) { continue }
                let flip = (row + column) & 1 == 0
                let left = flip ? x : x + side * 0.86, tip = flip ? x + side * 0.86 : x
                context.fill(polygon([CGPoint(x: left, y: y), CGPoint(x: tip, y: y + side / 2), CGPoint(x: left, y: y + side)]),
                             with: .color(Color(ps4: tints[dice % tints.count]).opacity(0.9)))
            }
        }
    }

    private func drawP5(_ context: GraphicsContext, _ size: CGSize, _ ornaments: Bool) {
        let w = size.width, h = size.height
        context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(Color(ps4: PS4_UI_P5_RED)))
        guard ornaments else { return }
        func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x * w, y: y * h) }
        // Shards: a few filled ones and thick black lines, like a broken window.
        let shards: [(Int32, [CGPoint])] = [
            (PS4_UI_P5_DEEP, [p(0.55, -0.02), p(0.74, -0.02), p(0.60, 0.30)]),
            (PS4_UI_P5_BLACK, [p(0.80, -0.02), p(1.02, -0.02), p(1.02, 0.30)]),
            (PS4_UI_P5_DEEP, [p(1.02, 0.36), p(1.02, 0.80), p(0.90, 0.58)]),
            (PS4_UI_P5_BLACK, [p(0.44, 1.02), p(0.62, 0.80), p(0.78, 1.02)]),
            (PS4_UI_P5_DEEP, [p(0.84, 1.02), p(1.02, 0.86), p(1.02, 1.02)]),
        ]
        for (tint, points) in shards { context.fill(polygon(points), with: .color(Color(ps4: tint))) }
        for (tint, points) in [(PS4_UI_P5_CYAN, [p(0.955, -0.02), p(1.02, -0.02), p(1.02, 0.12)]),
                               (PS4_UI_YELLOW, [p(0.955, 1.02), p(1.02, 0.93), p(1.02, 1.02)])] {
            context.fill(polygon(points), with: .color(Color(ps4: tint)))
        }
        for line in [[p(0.60, -0.02), p(0.72, 0.36), p(0.49, 0.72)], [p(0.72, 0.36), p(1.02, 0.20)],
                     [p(0.72, 0.36), p(0.90, 0.58), p(0.84, 1.02)], [p(0.90, 0.58), p(1.02, 0.62)]] {
            var path = Path()
            path.addLines(line)
            context.stroke(path, with: .color(Color(ps4: PS4_UI_P5_BLACK).opacity(0.85)),
                           style: StrokeStyle(lineWidth: 5, lineJoin: .miter))
        }
        // Stars inside each other, as on the song's combo mark.
        let center = p(0.83, 0.80)
        for i in 0..<5 {
            context.stroke(star(center, h * (0.13 + 0.075 * CGFloat(i))),
                           with: .color(Color(ps4: PS4_UI_P5_BLACK).opacity(0.55 - 0.09 * Double(i))), lineWidth: 5)
        }
        for (x, y, r) in [(0.66, 0.08, 7.0), (0.93, 0.44, 9.0), (0.56, 0.70, 6.0)] {
            context.fill(star(p(x, y), r, turn: 0.3), with: .color(.white))
        }
    }
}

/// A box whose edges do not meet at right angles, as Persona 5's menus have them.
struct Jagged: InsettableShape {
    var lean: CGFloat = 5
    var inset: CGFloat = 0
    func inset(by amount: CGFloat) -> Jagged { Jagged(lean: lean, inset: inset + amount) }
    func path(in full: CGRect) -> Path {
        let r = full.insetBy(dx: inset, dy: inset)
        return polygon([CGPoint(x: r.minX + lean, y: r.minY), CGPoint(x: r.maxX, y: r.minY + lean * 0.5),
                        CGPoint(x: r.maxX - lean * 1.2, y: r.maxY), CGPoint(x: r.minX, y: r.maxY - lean * 0.6)])
    }
}

/// The slanted plate behind Persona 3's name tags.
struct NameTag: InsettableShape {
    var inset: CGFloat = 0
    func inset(by amount: CGFloat) -> NameTag { NameTag(inset: inset + amount) }
    func path(in full: CGRect) -> Path {
        let r = full.insetBy(dx: inset, dy: inset), lean = r.height * PS4_UI_SLANT
        return polygon([CGPoint(x: r.minX + lean, y: r.minY), CGPoint(x: r.maxX, y: r.minY),
                        CGPoint(x: r.maxX - lean, y: r.maxY), CGPoint(x: r.minX, y: r.maxY)])
    }
}

func plate(_ look: Look, corner: CGFloat = PS4_UI_CORNER) -> AnyInsettableShape {
    look == .p3 ? AnyInsettableShape(RoundedRectangle(cornerRadius: corner)) : AnyInsettableShape(Jagged())
}

struct AnyInsettableShape: InsettableShape {
    private let make: @Sendable (CGRect, CGFloat) -> Path
    private var amount: CGFloat = 0
    init<S: InsettableShape>(_ shape: S) { make = { rect, inset in Path(shape.inset(by: inset).path(in: rect).cgPath) } }
    func inset(by more: CGFloat) -> AnyInsettableShape { var copy = self; copy.amount += more; return copy }
    func path(in rect: CGRect) -> Path { make(rect, amount) }
}

// MARK: - Titles

/// A game's name: Persona 3's upright with a shadow, Persona 5's in cut-out letters.
struct GameTitle: View {
    let look: Look
    let name: String
    let subtitle: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            if look == .p3 {
                Text(name).font(.heavy(46)).titleStyle(offset: 3)
            } else {
                HStack(spacing: 1) {
                    ForEach(Array(name.enumerated()), id: \.offset) { i, letter in cutOut(i, letter) }
                }
            }
            Text(subtitle).font(.system(size: 15, weight: .heavy)).foregroundStyle(.white)
                .padding(.horizontal, look == .p3 ? 0 : 8).padding(.vertical, look == .p3 ? 0 : 3)
                .background { if look == .p5 { Jagged(lean: 4).fill(Color(ps4: PS4_UI_P5_BLACK)) } }
        }
        .textCase(.uppercase)
        .lineLimit(1).minimumScaleFactor(0.6)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("\(name) \(subtitle)").accessibilityAddTraits(.isHeader)
    }

    @ViewBuilder private func cutOut(_ i: Int, _ letter: Character) -> some View {
        if letter == " " {
            Color.clear.frame(width: 8, height: 1)
        } else {
            let dark = [1, 4, 6].contains(i % 8), size: CGFloat = [40, 46, 38, 43][i % 4]
            Text(String(letter)).font(.heavy(size))
                .foregroundStyle(dark ? Color.white : Color(ps4: PS4_UI_P5_BLACK))
                .padding(.horizontal, 5)
                .background(Jagged(lean: 3).fill(dark ? Color(ps4: PS4_UI_P5_BLACK) : .white))
                .rotationEffect(.degrees([-5, 3, -2, 5, -3][i % 5]))
                .offset(y: [0, -3, 2][i % 3])
        }
    }
}

// MARK: - Boxes and controls

/// A box with a name tag, holding what the launcher asks or shows, in a game's style or in both.
struct DialogueBox<Content: View>: View {
    let title: String
    let look: Look
    @ViewBuilder let content: Content

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title).textCase(.uppercase).font(.heavy(18)).foregroundStyle(.white)
                .padding(.horizontal, PS4_UI_SPACE_L).padding(.vertical, PS4_UI_SPACE_S - 1)
                .background { if look == .p3 { NameTag().fill(look.plate) } else { Jagged().fill(look.accent) } }
                .overlay { if look == .p3 { NameTag().strokeBorder(.white, lineWidth: 2) } else { Jagged().strokeBorder(.white, lineWidth: 2) } }
                .rotationEffect(.degrees(look == .p5 ? -2 : 0))
                .padding(.leading, PS4_UI_SPACE_M)
                .accessibilityAddTraits(.isHeader)
                .zIndex(1)
            VStack(alignment: .leading, spacing: PS4_UI_SPACE_M) { content }
                .padding(PS4_UI_SPACE_L).padding(.top, PS4_UI_SPACE_S)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.paper, in: plate(look))
                .overlay(plate(look).strokeBorder(look == .p3 ? Color(ps4: PS4_UI_CYAN) : Color(ps4: PS4_UI_P5_BLACK), lineWidth: 3))
                .padding(.top, -PS4_UI_SPACE_S)
        }
        // The box is light in either system appearance, and so are the controls inside it.
        .environment(\.colorScheme, .light)
        .foregroundStyle(Color.ink)
    }
}

/// A button in a game's style: `.big` is a game's main action, `.main` a box's, `.plain` any other one.
struct ThemeButtonStyle: ButtonStyle {
    enum Kind { case big, main, plain }
    let look: Look
    var kind = Kind.plain

    func makeBody(configuration: Configuration) -> some View { Face(configuration: configuration, look: look, kind: kind) }

    private struct Face: View {
        let configuration: Configuration
        let look: Look
        let kind: Kind
        @Environment(\.isEnabled) private var enabled
        @State private var hovered = false

        var body: some View {
            let box = kind == .big && look == .p3 ? AnyInsettableShape(Capsule()) : plate(look)
            let fill: Color = kind == .plain ? .white : look == .p3 ? .amber : kind == .big ? look.plate : look.accent
            let text: Color = kind == .plain ? look == .p3 ? look.accent : Color(ps4: PS4_UI_P5_BLACK) : look == .p3 ? .ink : .white
            configuration.label
                .font(kind == .big ? .heavy(26) : .body.weight(kind == .main ? .bold : .semibold))
                .foregroundStyle(text)
                .padding(.horizontal, kind == .big ? 26 : PS4_UI_SPACE_L)
                .padding(.vertical, kind == .big ? PS4_UI_SPACE_M : PS4_UI_SPACE_S - 1)
                .background(fill, in: box)
                .overlay(box.strokeBorder(kind == .big ? .white : look.plate, lineWidth: kind == .big ? 3 : 1.5))
                .background(box.fill(kind == .big && look == .p5 ? Color(ps4: PS4_UI_P5_DEEP) : look.shadow).offset(x: lift, y: lift).opacity(enabled ? 1 : 0))
                // The pointer and a press move the button, so it is not colour alone.
                .offset(x: configuration.isPressed ? lift : 0, y: configuration.isPressed ? lift : hovered && enabled ? -1 : 0)
                .rotationEffect(.degrees(kind == .big && look == .p5 ? -3 : 0))
                .opacity(enabled ? 1 : 0.45)
                .contentShape(box)
                .onHover { hovered = $0 }
        }
        private var lift: CGFloat { kind == .big ? 4 : 2 }
    }
}

/// The games' two-part ON | OFF switch.
struct ThemeSwitch: View {
    @Binding var on: Bool
    var look = Look.p3

    var body: some View {
        Button { on.toggle() } label: {
            HStack(spacing: 0) {
                part("ON", active: on, tint: look.switchOn, text: .ink)
                part("OFF", active: !on, tint: Color(ps4: PS4_UI_P5_BLACK), text: .white)
            }
            .overlay(Rectangle().strokeBorder(.white, lineWidth: 2))
        }
        .buttonStyle(.plain)
    }

    private func part(_ label: String, active: Bool, tint: Color, text: Color) -> some View {
        Text(label).font(.heavy(14)).foregroundStyle(active ? text : Color(ps4: PS4_UI_P5_MUTED))
            .frame(width: 42, height: 24)
            .background(active ? tint : Color(ps4: PS4_UI_P5_SMOKE))
    }
}

/// A build's progress.
struct ThemeProgress: View {
    let look: Look
    let percent: Double?

    var body: some View {
        GeometryReader { box in
            ZStack(alignment: .leading) {
                plate(look, corner: 9).fill(look.shadow.opacity(0.55))
                if let percent {
                    plate(look, corner: 9).fill(look == .p3 ? Color.amber : .white)
                        .frame(width: max(18, box.size.width * percent / 100))
                }
                plate(look, corner: 9).strokeBorder(.white, lineWidth: 2)
            }
        }
        .frame(height: 18)
        .accessibilityElement().accessibilityLabel("Progress")
        .accessibilityValue(percent.map { "\(Int($0)) percent" } ?? "working")
    }
}
