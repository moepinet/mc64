// KeyBar.swift – special C64 keys that the iPhone keyboard does not have.
//
// Single row if there is room (12 keys): RUN/STOP, F1–F8 (menu),
// SHIFT, C=, CTRL (latch and release after the next key),
// CLR/HOME, four cursor keys, switch to the joystick and at the end
// the app menu. With the joystick beside the picture, SPACE and RETURN
// come first (14 keys). Keys can be
// held down (cursor repeats). RESTORE and "Show Keyboard" (show keyboard) are
// in the app menu; tapping the picture also opens the keyboard.

import SwiftUI
import UIKit

/// Height of the keys (depending on layout)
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
    var gameKeys = false            // SPACE and RETURN first (joystick mode)
    @ViewBuilder var trailing: () -> Trailing
    @State private var width: CGFloat = 0

    static var minKeyWidth: CGFloat { 28 }
    static var spacing: CGFloat { 3 }

    /// Width from which all 12 keys fit in one row
    static var oneRowWidth: CGFloat { 12 * (minKeyWidth + spacing) + spacing }

    private var columnCount: Int {
        let keys = gameKeys ? 14 : 12
        let oneRow = CGFloat(keys) * (KeyBar.minKeyWidth + KeyBar.spacing) + KeyBar.spacing
        return twoRows || width < oneRow ? keys / 2 : keys
    }

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: KeyBar.spacing),
                                 count: columnCount),
                  spacing: KeyBar.spacing) {
            if gameKeys {
                KeyCap("SPACE", key: C64K_SPACE)
                KeyCap("RETURN", key: C64K_RETURN)
            }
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

/// Small handle above the key bar (joystick in landscape): swipe down or tap to
/// hide the bar, swipe up or tap to get it back until the game goes on
struct KeyBarHandle: View {
    @EnvironmentObject var emu: Emulator
    @State private var done = false

    private var shown: Bool { !emu.keyBarHidden || emu.keyBarPeek }

    private func show(_ on: Bool) {
        guard on != shown else { return }
        withAnimation(.easeOut(duration: 0.2)) { emu.showKeyBar(on) }
    }

    var body: some View {
        Image(systemName: shown ? "chevron.compact.down" : "chevron.compact.up")
            .font(.system(size: 24, weight: .bold))
            .foregroundStyle(.white.opacity(0.75))
            .shadow(color: .black, radius: 2)
            .frame(width: 180, height: 32)
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { v in
                    guard !done, abs(v.translation.height) > 12 else { return }
                    done = true
                    show(v.translation.height < 0)
                }
                .onEnded { v in
                    if !done && abs(v.translation.width) < 12 { show(!shown) }
                    done = false
                })
            .accessibilityLabel(shown ? "Hide Key Bar" : "Show Key Bar")
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { show(!shown) }
    }
}

/// Key with press and release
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
                        emu.tap(key)        // very short tap without onChanged
                    }
                })
            .accessibilityLabel(label.replacingOccurrences(of: "\n", with: " "))
            .accessibilityAddTraits(.isButton)
    }
}

/// F1–F8 as a menu (one key instead of eight)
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
        .accessibilityLabel("Function keys F1 to F8")
    }
}

/// Latching shift key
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

/// Switch between key bar and on-screen joystick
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
        .accessibilityLabel(emu.joystickMode ? "Switch to Key Bar" : "Switch to Joystick")
    }
}

/// Appearance of the menu key at the end of the bar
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
