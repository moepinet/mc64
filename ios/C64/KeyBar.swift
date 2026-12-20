// KeyBar.swift – Sondertasten des C64, die die iPhone-Tastatur nicht hat.
//
// Einzeilig, wenn der Platz reicht (12 Tasten): RUN/STOP, F1–F8 (Menü),
// SHIFT, C=, CTRL (rasten ein und lösen sich nach der nächsten Taste),
// CLR/HOME, vier Cursortasten, Umschalten auf den Joystick und am Ende
// das App-Menü. Tasten lassen sich
// gedrückt halten (Cursor wiederholt). RESTORE und „Tastatur zeigen“ stehen
// im App-Menü; Antippen des Bildes öffnet die Tastatur ebenfalls.

import SwiftUI
import UIKit

/// Höhe der Tasten (je nach Anordnung)
private struct KeyHeightKey: EnvironmentKey {
    static let defaultValue: CGFloat = 38
}

extension EnvironmentValues {
    var keyHeight: CGFloat {
        get { self[KeyHeightKey.self] }
        set { self[KeyHeightKey.self] = newValue }
    }
}

struct KeyBar<Trailing: View>: View {
    @EnvironmentObject var emu: Emulator
    var twoRows = false
    @ViewBuilder var trailing: () -> Trailing
    @State private var width: CGFloat = 0

    static var minKeyWidth: CGFloat { 28 }
    static var spacing: CGFloat { 3 }

    /// Breite, ab der alle 12 Tasten in eine Reihe passen
    static var oneRowWidth: CGFloat { 12 * (minKeyWidth + spacing) + spacing }

    private var columnCount: Int {
        twoRows || width < KeyBar.oneRowWidth ? 6 : 12
    }

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: KeyBar.spacing),
                                 count: columnCount),
                  spacing: KeyBar.spacing) {
            KeyCap("RUN\nSTOP", key: C64K_RUNSTOP)
            FunctionKeysCap()
            LatchCap(label: "SHIFT", isOn: $emu.shiftLatched)
            LatchCap(label: "C=", isOn: $emu.cbmLatched)
            LatchCap(label: "CTRL", isOn: $emu.ctrlLatched)
            KeyCap("CLR\nHOME", key: C64K_HOME)
            KeyCap("←", key: C64K_CRSR_RIGHT, shifted: true)
            KeyCap("↑", key: C64K_CRSR_DOWN, shifted: true)
            KeyCap("↓", key: C64K_CRSR_DOWN)
            KeyCap("→", key: C64K_CRSR_RIGHT)
            ModeToggleCap()
            trailing()
        }
        .padding(KeyBar.spacing)
        .background(Color(white: 0.12))
        .background(GeometryReader { g in
            Color.clear
                .onAppear { width = g.size.width }
                .onChange(of: g.size.width) { _, w in width = w }
        })
    }
}

func keyFace(_ label: String, pressed: Bool = false, highlighted: Bool = false,
             height: CGFloat) -> some View {
    Text(label)
        .font(.system(size: height >= 50 ? 14 : 11, weight: .semibold, design: .monospaced))
        .multilineTextAlignment(.center)
        .lineLimit(2)
        .minimumScaleFactor(0.5)
        .padding(.horizontal, 1)
        .frame(maxWidth: .infinity, minHeight: height, maxHeight: height)
        .background(RoundedRectangle(cornerRadius: 6)
            .fill(pressed ? Color.gray : highlighted ? Color.orange : Color(white: 0.28)))
        .foregroundStyle(highlighted ? .black : .white)
}

/// Taste mit Drücken und Loslassen
struct KeyCap: View {
    let label: String
    let key: Int32
    let id: Int32
    @EnvironmentObject var emu: Emulator
    @Environment(\.keyHeight) private var height
    @State private var down = false

    init(_ label: String, key: Int, shifted: Bool = false) {
        self.label = label
        self.key = Int32(key) | (shifted ? C64KeyMap.forceShift : 0)
        self.id = 4000 + Int32(key) * 2 + (shifted ? 1 : 0)
    }

    var body: some View {
        keyFace(label, pressed: down, height: height)
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { _ in
                    guard !down else { return }
                    down = true
                    UIImpactFeedbackGenerator(style: .light).impactOccurred()
                    emu.press(id, key, true)
                }
                .onEnded { _ in
                    if down {
                        down = false
                        emu.press(id, key, false)
                    } else {
                        emu.tap(key)        // sehr kurzer Tipp ohne onChanged
                    }
                })
            .accessibilityLabel(label.replacingOccurrences(of: "\n", with: " "))
            .accessibilityAddTraits(.isButton)
    }
}

/// F1–F8 als Menü (eine Taste statt acht)
struct FunctionKeysCap: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.keyHeight) private var height

    var body: some View {
        Menu {
            ForEach([(1, C64K_F1), (3, C64K_F3), (5, C64K_F5), (7, C64K_F7)], id: \.0) { n, key in
                Button("F\(n)") { emu.tap(Int32(key)) }
                Button("F\(n + 1)") { emu.tap(Int32(key) | C64KeyMap.forceShift) }
            }
        } label: {
            keyFace("F1–\nF8", height: height)
        }
        .menuIndicator(.hidden)
        .accessibilityLabel("Funktionstasten F1 bis F8")
    }
}

/// Einrastende Umschalttaste
struct LatchCap: View {
    let label: String
    @Binding var isOn: Bool
    @Environment(\.keyHeight) private var height

    var body: some View {
        keyFace(label, highlighted: isOn, height: height)
            .onTapGesture {
                UIImpactFeedbackGenerator(style: .light).impactOccurred()
                isOn.toggle()
            }
            .accessibilityLabel(label)
            .accessibilityAddTraits(isOn ? [.isButton, .isSelected] : .isButton)
    }
}

/// Umschalten zwischen Tastenleiste und Joystick am Bildschirm
struct ModeToggleCap: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.keyHeight) private var height

    var body: some View {
        Button {
            UIImpactFeedbackGenerator(style: .light).impactOccurred()
            emu.joystickMode.toggle()
        } label: {
            Image(systemName: emu.joystickMode ? "keyboard" : "gamecontroller.fill")
                .font(.system(size: height >= 50 ? 18 : 14, weight: .semibold))
                .frame(maxWidth: .infinity, minHeight: height, maxHeight: height)
                .background(RoundedRectangle(cornerRadius: 6).fill(Color(red: 0.2, green: 0.45, blue: 0.25)))
                .foregroundStyle(.white)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(emu.joystickMode ? "Zur Tastenleiste" : "Zum Joystick")
    }
}

/// Aussehen der Menü-Taste am Ende der Leiste
struct MenuCapLabel: View {
    @Environment(\.keyHeight) private var height

    var body: some View {
        Image(systemName: "ellipsis")
            .font(.system(size: height >= 50 ? 18 : 15, weight: .bold))
            .frame(maxWidth: .infinity, minHeight: height, maxHeight: height)
            .background(RoundedRectangle(cornerRadius: 6).fill(Color.accentColor.opacity(0.85)))
            .foregroundStyle(.white)
    }
}
