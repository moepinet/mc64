// KeyBar.swift – Sondertasten des C64, die die iPhone-Tastatur nicht hat.
// Tasten lassen sich gedrückt halten (Cursor wiederholt, RUN/STOP + RESTORE).
// SHIFT, C= und CTRL rasten ein und lösen sich nach der nächsten Taste.

import SwiftUI
import UIKit

/// Höhe der Tasten (größer neben dem Knick des iPhone Duo)
private struct KeyHeightKey: EnvironmentKey {
    static let defaultValue: CGFloat = 40
}

extension EnvironmentValues {
    var keyHeight: CGFloat {
        get { self[KeyHeightKey.self] }
        set { self[KeyHeightKey.self] = newValue }
    }
}

struct KeyBar: View {
    @EnvironmentObject var emu: Emulator
    @State private var width: CGFloat = 0

    /// 15 Tasten gleichmäßig verteilt: 8 + 7, 5 × 3, 4 × 4 oder 3 × 5
    private var columnCount: Int {
        let fit = Int((width - 12 + 6) / (40 + 6))
        return fit >= 8 ? 8 : fit >= 5 ? 5 : fit >= 4 ? 4 : 3
    }

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: columnCount),
                  spacing: 6) {
            KeyCap("RUN\nSTOP", key: C64K_RUNSTOP)
            RestoreCap()
            KeyCap("CLR\nHOME", key: C64K_HOME)
            KeyCap("F1", key: C64K_F1)
            KeyCap("F3", key: C64K_F3)
            KeyCap("F5", key: C64K_F5)
            KeyCap("F7", key: C64K_F7)
            LatchCap(label: "SHIFT", isOn: $emu.shiftLatched)
            LatchCap(label: "C=", isOn: $emu.cbmLatched)
            LatchCap(label: "CTRL", isOn: $emu.ctrlLatched)
            KeyCap("←", key: C64K_CRSR_RIGHT, shifted: true)
            KeyCap("↑", key: C64K_CRSR_DOWN, shifted: true)
            KeyCap("↓", key: C64K_CRSR_DOWN)
            KeyCap("→", key: C64K_CRSR_RIGHT)
            KeyboardToggleCap()
        }
        .padding(6)
        .background(Color(white: 0.12))
        .background(GeometryReader { g in
            Color.clear
                .onAppear { width = g.size.width }
                .onChange(of: g.size.width) { _, w in width = w }
        })
    }
}

/// Bildschirmtastatur ein- und ausblenden
struct KeyboardToggleCap: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.keyHeight) private var height

    var body: some View {
        Button {
            emu.toggleKeyboard()
        } label: {
            Image(systemName: emu.keyboardShown ? "keyboard.chevron.compact.down" : "keyboard")
                .frame(maxWidth: .infinity, minHeight: height)
                .background(RoundedRectangle(cornerRadius: 6).fill(Color(white: 0.28)))
                .foregroundStyle(.white)
        }
        .accessibilityLabel(emu.keyboardShown ? "Tastatur ausblenden" : "Tastatur zeigen")
    }
}

private func keyFace(_ label: String, pressed: Bool, highlighted: Bool = false,
                     height: CGFloat = 40) -> some View {
    Text(label)
        .font(.system(size: 12, weight: .semibold, design: .monospaced))
        .multilineTextAlignment(.center)
        .lineLimit(2)
        .minimumScaleFactor(0.6)
        .frame(maxWidth: .infinity, minHeight: height)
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
                    down = false
                    emu.press(id, key, false)
                })
            .accessibilityLabel(label.replacingOccurrences(of: "\n", with: " "))
            .accessibilityAddTraits(.isButton)
    }
}

/// RESTORE hängt nicht an der Tastaturmatrix, sondern löst einen NMI aus
struct RestoreCap: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.keyHeight) private var height
    @State private var down = false

    var body: some View {
        keyFace("RE-\nSTORE", pressed: down, height: height)
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { _ in
                    guard !down else { return }
                    down = true
                    UIImpactFeedbackGenerator(style: .light).impactOccurred()
                    emu.restore(true)
                }
                .onEnded { _ in
                    down = false
                    emu.restore(false)
                })
            .accessibilityLabel("RESTORE")
            .accessibilityAddTraits(.isButton)
    }
}

/// Einrastende Umschalttaste
struct LatchCap: View {
    let label: String
    @Binding var isOn: Bool
    @Environment(\.keyHeight) private var height

    var body: some View {
        keyFace(label, pressed: false, highlighted: isOn, height: height)
            .onTapGesture {
                UIImpactFeedbackGenerator(style: .light).impactOccurred()
                isOn.toggle()
            }
            .accessibilityLabel(label)
            .accessibilityAddTraits(isOn ? [.isButton, .isSelected] : .isButton)
    }
}
