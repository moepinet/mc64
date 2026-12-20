// JoystickPad.swift – Joystick am Bildschirm: Knüppel mit 8 Richtungen,
// zwei Feuerknöpfe übereinander (FEUER und DAUER für Dauerfeuer) und
// dazwischen die Tasten, die Spiele oft brauchen (SPACE, RETURN, F1–F8,
// RUN/STOP). Rechtshänder: Feuer links, Knüppel rechts; Linkshänder
// gespiegelt. Knüppel und Feuer lassen sich gleichzeitig drücken.

import SwiftUI
import UIKit

/// Knüppel: Finger ziehen, Richtung nach Winkel (8 Sektoren), kleiner
/// Totbereich in der Mitte
struct StickView: View {
    @EnvironmentObject var emu: Emulator
    let size: CGFloat
    @State private var knob = CGSize.zero
    @State private var bits: Int32 = 0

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
            .onChanged { v in update(v.location) }
            .onEnded { _ in
                knob = .zero
                bits = 0
                emu.joystick.setTouchDirection(0)
            })
        .accessibilityLabel("Joystick")
    }

    private func update(_ p: CGPoint) {
        let r = size / 2
        var dx = p.x - r, dy = p.y - r
        let len = (dx * dx + dy * dy).squareRoot()
        let maxLen = r * 0.58
        if len > maxLen {
            dx *= maxLen / len
            dy *= maxLen / len
        }
        knob = CGSize(width: dx, height: dy)
        var b: Int32 = 0
        if len > r * 0.18 {
            let angle = atan2(-Double(p.y - r), Double(p.x - r))      // 0 = rechts, 90° = oben
            let sector = (Int((angle / (.pi / 4)).rounded()) + 8) % 8
            let dirs: [Int32] = [
                JoystickInput.right, JoystickInput.up | JoystickInput.right, JoystickInput.up,
                JoystickInput.up | JoystickInput.left, JoystickInput.left,
                JoystickInput.down | JoystickInput.left, JoystickInput.down,
                JoystickInput.down | JoystickInput.right,
            ]
            b = dirs[sector]
        }
        if b != bits {
            if b != 0 { UISelectionFeedbackGenerator().selectionChanged() }
            bits = b
            emu.joystick.setTouchDirection(b)
        }
    }
}

/// Zwei graue Knöpfe übereinander: unten groß FEUER, oben etwas kleiner
/// DAUER (Dauerfeuer, solange gedrückt)
struct FireButtons: View {
    let size: CGFloat           // Durchmesser des großen Knopfs

    var body: some View {
        VStack(spacing: size * 0.12) {
            RoundFireButton(label: "DAUER", size: size * 0.78, autofire: true)
            RoundFireButton(label: "FEUER", size: size, autofire: false)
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

    private func press() {
        pressedAt = Date()
        UIImpactFeedbackGenerator(style: .medium).impactOccurred()
        if autofire { emu.joystick.setAutofire(true) } else { emu.joystick.setTouchFire(true) }
    }

    /// Spiele fragen den Joystick oft nur einmal pro Bild ab: mindestens 60 ms halten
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
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { _ in
                    guard !down else { return }
                    down = true
                    press()
                }
                .onEnded { _ in
                    if !down { press() }        // sehr kurzer Tipp
                    down = false
                    release()
                })
            .accessibilityLabel(autofire ? "Dauerfeuer" : "Feuer")
            .accessibilityAddTraits(.isButton)
    }
}

/// Die Tasten zwischen Knüppel und Feuer (6 Stück)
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

/// Zeile für unter dem Bild: Feuer | Tasten | Knüppel (Rechtshänder) oder
/// gespiegelt; Knüppel und Feuerknöpfe jeweils mittig in ihrer Seite
struct JoystickRow<Menu: View>: View {
    @EnvironmentObject var emu: Emulator
    let height: CGFloat
    @ViewBuilder var menu: () -> Menu

    var body: some View {
        GeometryReader { g in
            let innerW = g.size.width - 16, innerH = g.size.height - 16
            let keysW = min(innerW * 0.34, 156)
            let side = max(60, (innerW - keysW - 16) / 2)
            let stick = min(side, innerH)
            let big = min(side * 0.8, innerH / 1.9)          // zwei Knöpfe übereinander
            let keyHeight = min(50, max(30, (innerH - 8) / 3))
            HStack(spacing: 8) {
                Group {
                    if emu.fireOnLeft { FireButtons(size: big) } else { StickView(size: stick) }
                }
                .frame(width: side, height: innerH)
                JoystickKeys(columns: 2, menu: menu)
                    .environment(\.keyHeight, keyHeight)
                    .frame(width: keysW, height: innerH)
                Group {
                    if emu.fireOnLeft { StickView(size: stick) } else { FireButtons(size: big) }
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
