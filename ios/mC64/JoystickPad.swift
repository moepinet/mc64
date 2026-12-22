// JoystickPad.swift – on-screen joystick: stick or swipe area (StickMode),
// two fire buttons stacked (FIRE and AUTO for autofire) and
// between them the keys games often need (SPACE, RETURN, F1–F8,
// RUN/STOP). Right-handed: fire on the left, stick on the right; left-handed
// mirrored. Stick and fire can be pressed at the same time.

import SwiftUI
import UIKit

/// How the finger moves the joystick. The C64 only knows pressed or not; the
/// gentle stick and swiping dose the time instead (see c64host.h).
enum StickMode: String, CaseIterable {
    case stick      // 8 directions, pressed as long as the finger is there
    case gentle     // the farther the stick, the larger the share of the time
    case swipe      // the way of the finger is the time: bats follow it

    var title: String {
        switch self {
        case .stick: return "Stick"
        case .gentle: return "Gentle Stick"
        case .swipe: return "Swipe"
        }
    }

    /// For games that were measured with it (file name without extension)
    static func suggested(for game: String) -> StickMode {
        // Krakout: the bat moves 3 pixels per frame. Wizball: full spin after 8 frames
        ["krakout", "wizball"].contains { game.contains($0) } ? .swipe : .stick
    }
}

/// How far a swipe goes. Normal: a bat with 3 pixels per frame moves on the
/// screen exactly as far as the finger.
enum SwipeSpeed: Int, CaseIterable {
    case slow = -1, normal = 0, fast = 1

    var title: String {
        switch self {
        case .slow: return "Slow"
        case .normal: return "Normal"
        case .fast: return "Fast"
        }
    }

    var factor: Double {
        switch self {
        case .slow: return 0.6
        case .normal: return 1
        case .fast: return 1.6
        }
    }
}

/// Stick or swipe area, whichever the game uses. The swipe area fills the space
/// it gets, the stick is a circle in it.
struct DirectionPad: View {
    @EnvironmentObject var emu: Emulator
    let size: CGFloat

    var body: some View {
        if emu.stickMode == .swipe { SwipePad() } else { StickView(size: size) }
    }
}

/// Swipe area: no center and no direction to hold, only the movement counts.
/// Lifting the finger and swiping again goes on from there, as on a trackpad.
struct SwipePad: View {
    @EnvironmentObject var emu: Emulator
    @State private var last: CGPoint?
    @State private var trend = CGSize.zero      // smoothed movement per axis
    @State private var used = false             // the hint fades after the first swipe

    var body: some View {
        RoundedRectangle(cornerRadius: 14)
            .strokeBorder(Color.white.opacity(used ? 0.08 : 0.35), lineWidth: 2)
            .overlay {
                Image(systemName: "arrow.up.and.down.and.arrow.left.and.right")
                    .font(.system(size: 30, weight: .semibold))
                    .foregroundStyle(.white.opacity(used ? 0.12 : 0.5))
            }
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { v in move(to: v.location, from: v.startLocation) }
                .onEnded { _ in
                    last = nil
                    trend = .zero
                })
            .animation(.easeOut(duration: 0.4), value: used)
            .accessibilityLabel("Joystick Swipe Area")
    }

    private func move(to p: CGPoint, from start: CGPoint) {
        if last == nil { emu.hideKeyBarPeek() }
        let q = last ?? start
        last = p
        var dx = Double(p.x - q.x), dy = Double(p.y - q.y)
        guard dx != 0 || dy != 0 else { return }
        if !used { used = true }
        // a finger never moves quite straight: only the main direction counts
        // unless the swipe is clearly diagonal
        trend.width = trend.width * 0.8 + abs(dx)
        trend.height = trend.height * 0.8 + abs(dy)
        if trend.width < trend.height * 0.4 { dx = 0 }
        if trend.height < trend.width * 0.4 { dy = 0 }
        let frames = emu.swipeSpeed.factor / (3 * emu.pictureScale)
        emu.joystick.slide(x: dx * frames, y: dy * frames)
    }
}

/// Stick: drag a finger, direction by angle (8 sectors), small
/// dead zone in the center
struct StickView: View {
    /// Large enough where there is plenty of space: a larger stick only means
    /// longer ways for the thumb
    static let comfortable: CGFloat = 120

    @EnvironmentObject var emu: Emulator
    let size: CGFloat
    @State private var knob = CGSize.zero
    @State private var bits: Int32 = 0
    @State private var origin: CGPoint?         // the stick's center for this touch

    var body: some View {
        ZStack {
            Circle().fill(Color(white: 0.2))
            Circle().stroke(Color(white: 0.35), lineWidth: 2)
            ForEach(0..<4, id: \.self) { i in
                Image(systemName: "arrowtriangle.up.fill")
                    .font(.system(size: size * 0.09))
                    .foregroundStyle(Color(white: 0.45))
                    .offset(y: -size * 0.4)
                    .rotationEffect(.degrees(Double(i) * 90))
            }
            Circle()
                .fill(bits != 0 ? Color.orange : Color(white: 0.45))
                .frame(width: size * 0.42, height: size * 0.42)
                .offset(knob)
        }
        .frame(width: size, height: size)
        .contentShape(Circle())
        .gesture(DragGesture(minimumDistance: 0)
            .onChanged { v in
                emu.hideKeyBarPeek()
                if emu.stickMode == .gentle { updateGentle(v) } else { update(v) }
            }
            .onEnded { _ in
                knob = .zero
                bits = 0
                origin = nil
                emu.joystick.setTouchDirection(0)
                emu.joystick.setTouchStick(x: 0, y: 0)
            })
        .accessibilityLabel("Joystick")
    }

    /// The way of the finger from the center, at most `limit`: a finger that
    /// goes farther pulls the center along, so the way back to the other
    /// direction stays short
    private func pull(_ p: CGPoint, from start: CGPoint, limit: CGFloat) -> CGVector {
        var o = origin ?? start
        let dx = p.x - o.x, dy = p.y - o.y, len = hypot(dx, dy)
        let part = len > limit ? limit / len : 1
        o.x += dx * (1 - part)
        o.y += dy * (1 - part)
        origin = o
        return CGVector(dx: dx * part, dy: dy * part)
    }

    /// The knob stays inside the drawn circle
    private func showKnob(_ x: CGFloat, _ y: CGFloat) {
        let len = hypot(x, y), maxLen = size / 2 * 0.58
        let part = len > maxLen ? maxLen / len : 1
        knob = CGSize(width: x * part, height: y * part)
    }

    private func update(_ v: DragGesture.Value) {
        let r = size / 2
        let d = pull(v.location, from: CGPoint(x: r, y: r), limit: r * 0.6)
        showKnob(d.dx, d.dy)
        let b = hypot(d.dx, d.dy) > r * 0.18 ? direction(d.dx, d.dy) : 0
        if b != bits {
            if b != 0 { UISelectionFeedbackGenerator().selectionChanged() }
            bits = b
            emu.joystick.setTouchDirection(b)
        }
    }

    /// One of 8 directions by angle
    private func direction(_ dx: CGFloat, _ dy: CGFloat) -> Int32 {
        let angle = atan2(-Double(dy), Double(dx))      // 0 = right, 90° = up
        let dirs: [Int32] = [
            JoystickInput.right, JoystickInput.up | JoystickInput.right, JoystickInput.up,
            JoystickInput.up | JoystickInput.left, JoystickInput.left,
            JoystickInput.down | JoystickInput.left, JoystickInput.down,
            JoystickInput.down | JoystickInput.right,
        ]
        return dirs[(Int((angle / (.pi / 4)).rounded()) + 8) % 8]
    }

    /// Gentle stick: 8 directions as well, but the deflection counts. The center
    /// is where the finger lands (if it lands near the middle), so touching the
    /// stick does nothing yet.
    private func updateGentle(_ v: DragGesture.Value) {
        let r = size / 2, s = v.startLocation, maxLen = r * 0.7
        let near = hypot(s.x - r, s.y - r) < r * 0.5
        let d = pull(v.location, from: near ? s : CGPoint(x: r, y: r), limit: maxLen)
        showKnob(d.dx, d.dy)
        let push = Double(hypot(d.dx, d.dy) / maxLen)   // 0…1
        let b = push > 0.15 ? direction(d.dx, d.dy) : 0
        // 15 % push = 1/8 of the time, from 90 % on all the time
        let share = b == 0 ? 0 : min(1, 0.125 + (push - 0.15) / 0.75 * 0.875)
        func axis(_ minus: Int32, _ plus: Int32) -> Double {
            b & minus != 0 ? -share : b & plus != 0 ? share : 0
        }
        bits = b
        emu.joystick.setTouchStick(x: axis(JoystickInput.left, JoystickInput.right),
                                   y: axis(JoystickInput.up, JoystickInput.down))
    }
}

/// Two gray buttons stacked: large FIRE at the bottom, slightly smaller
/// AUTO (autofire, while held) on top. Touches just beside them count as well.
struct FireButtons: View {
    let size: CGFloat           // diameter of the large button

    var body: some View {
        VStack(spacing: size * 0.12) {
            RoundFireButton(label: "AUTO", size: size * 0.78, autofire: true)
            RoundFireButton(label: "FIRE", size: size, autofire: false)
        }
    }
}

struct RoundFireButton: View {
    @EnvironmentObject var emu: Emulator
    let label: String
    let size: CGFloat
    let autofire: Bool
    @State private var down = false
    @State private var pressedAt = Date.distantPast

    /// Touch area beyond the circle, away from the other button
    private var margin: EdgeInsets {
        EdgeInsets(top: autofire ? 14 : 0, leading: 14, bottom: autofire ? 0 : 14, trailing: 14)
    }

    private func press() {
        pressedAt = Date()
        emu.hideKeyBarPeek()
        UIImpactFeedbackGenerator(style: .medium).impactOccurred()
        if autofire { emu.joystick.setAutofire(true) } else { emu.joystick.setTouchFire(true) }
    }

    /// Games often poll the joystick only once per frame: hold for at least 60 ms
    private func release() {
        let wait = max(0, 0.06 - Date().timeIntervalSince(pressedAt))
        let auto = autofire
        DispatchQueue.main.asyncAfter(deadline: .now() + wait) { [emu] in
            if auto { emu.joystick.setAutofire(false) } else { emu.joystick.setTouchFire(false) }
        }
    }

    var body: some View {
        Circle()
            .fill(down ? Color(white: 0.62) : Color(white: 0.4))
            .overlay(Circle().stroke(Color(white: 0.18), lineWidth: 3))
            .overlay(Text(label)
                .font(.system(size: size * 0.17, weight: .heavy, design: .monospaced))
                .foregroundStyle(.white))
            .frame(width: size, height: size)
            .padding(margin)
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { _ in
                    guard !down else { return }
                    down = true
                    press()
                }
                .onEnded { _ in
                    if !down { press() }        // very short tap
                    down = false
                    release()
                })
            .padding(EdgeInsets(top: -margin.top, leading: -margin.leading,
                                bottom: -margin.bottom, trailing: -margin.trailing))
            .accessibilityLabel(autofire ? "Autofire" : "Fire")
            .accessibilityAddTraits(.isButton)
    }
}

/// The keys between stick and fire (6 of them)
struct JoystickKeys<Menu: View>: View {
    let columns: Int
    @ViewBuilder var menu: () -> Menu

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 4), count: columns),
                  spacing: 4) {
            KeyCap("SPACE", key: C64K_SPACE)
            KeyCap("RETURN", key: C64K_RETURN)
            FunctionKeysCap()
            KeyCap("RUN\nSTOP", key: C64K_RUNSTOP)
            ModeToggleCap()
            menu()
        }
    }
}

/// Row below the picture: fire | keys | stick (right-handed) or
/// mirrored; stick and fire buttons each centered in their side
struct JoystickRow<Menu: View>: View {
    @EnvironmentObject var emu: Emulator
    let height: CGFloat
    let maxStick: CGFloat
    @ViewBuilder var menu: () -> Menu

    var body: some View {
        GeometryReader { g in
            let innerW = g.size.width - 16, innerH = g.size.height - 16
            let keysW = min(innerW * 0.34, 156)
            let side = max(60, (innerW - keysW - 16) / 2)
            let stick = min(side, innerH, maxStick)
            let big = min(side * 0.8, innerH / 1.9)          // two buttons stacked
            let keyHeight = min(50, max(30, (innerH - 8) / 3))
            HStack(spacing: 8) {
                Group {
                    if emu.fireOnLeft { FireButtons(size: big) } else { DirectionPad(size: stick) }
                }
                .frame(width: side, height: innerH)
                JoystickKeys(columns: 2, menu: menu)
                    .environment(\.keyHeight, keyHeight)
                    .frame(width: keysW, height: innerH)
                Group {
                    if emu.fireOnLeft { DirectionPad(size: stick) } else { FireButtons(size: big) }
                }
                .frame(width: side, height: innerH)
            }
            .padding(8)
            .frame(width: g.size.width, height: g.size.height)
        }
        .frame(height: height)
        .background(Color(white: 0.12))
    }
}
