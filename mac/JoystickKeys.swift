// JoystickKeys.swift – keyboard as joystick on the Mac: which keys stand for
// up, down, left, right and fire. Presets (arrow keys + ⌥, WASD + space,
// keypad 8/2/4/6 + 0) or an own assignment, recorded key by key in a small
// dialog. Fire may also be a modifier key (⌥, ⇧, ⌃, ⌘). Saved in
// UserDefaults ("joystickKeymap").

import AppKit

struct JoystickKeymap: Codable, Equatable {
    /// key codes (virtual keys of the Mac keyboard) and names for the menu
    var codes: [UInt16]                 // up, down, left, right, fire
    var names: [String]
    var preset: String                  // "arrows", "wasd", "keypad" or "custom"

    static let directions = ["up", "down", "left", "right", "fire"]

    static let arrows = JoystickKeymap(codes: [126, 125, 123, 124, 58],
                                       names: ["↑", "↓", "←", "→", "⌥"], preset: "arrows")
    static let wasd = JoystickKeymap(codes: [13, 1, 0, 2, 49],
                                     names: ["W", "S", "A", "D", "Space"], preset: "wasd")
    static let keypad = JoystickKeymap(codes: [91, 84, 86, 88, 82],
                                       names: ["8", "2", "4", "6", "0"], preset: "keypad")
    static let presets = [arrows, wasd, keypad]

    var up: UInt16 { codes[0] }
    var down: UInt16 { codes[1] }
    var left: UInt16 { codes[2] }
    var right: UInt16 { codes[3] }
    var fire: UInt16 { codes[4] }

    /// Menu title of a preset or the own assignment
    var title: String {
        switch preset {
        case "arrows": return "Arrow Keys and ⌥"
        case "wasd": return "W A S D and Space"
        case "keypad": return "Keypad 8 2 4 6 and 0"
        default: return "Custom: " + names.joined(separator: " ")
        }
    }

    /// Joystick bit for a key code, nil if the key is not part of the map
    func bit(for code: UInt16) -> Int32? {
        switch code {
        case up: return JoystickInput.up
        case down: return JoystickInput.down
        case left: return JoystickInput.left
        case right: return JoystickInput.right
        case fire: return JoystickInput.fire
        default: return nil
        }
    }

    /// Modifier flag of a modifier key code (fire on ⌥, ⇧, ⌃ or ⌘)
    static func modifier(for code: UInt16) -> NSEvent.ModifierFlags? {
        switch code {
        case 56, 60: return .shift
        case 59, 62: return .control
        case 58, 61: return .option
        case 55, 54: return .command
        default: return nil
        }
    }

    /// Readable name of a key from its event
    static func name(of event: NSEvent) -> String {
        switch event.keyCode {
        case 123: return "←"
        case 124: return "→"
        case 125: return "↓"
        case 126: return "↑"
        case 49: return "Space"
        case 36: return "Return"
        case 48: return "Tab"
        case 56, 60: return "⇧"
        case 59, 62: return "⌃"
        case 58, 61: return "⌥"
        case 55, 54: return "⌘"
        case 82, 83, 84, 85, 86, 87, 88, 89, 91, 92:
            return "Keypad " + (event.charactersIgnoringModifiers ?? "?")
        default:
            let c = event.charactersIgnoringModifiers?.uppercased() ?? ""
            return c.isEmpty ? "Key \(event.keyCode)" : c
        }
    }

    static func load() -> JoystickKeymap {
        guard let data = UserDefaults.standard.data(forKey: "joystickKeymap"),
              let map = try? JSONDecoder().decode(JoystickKeymap.self, from: data),
              map.codes.count == 5, map.names.count == 5 else { return .arrows }
        // presets come from the code, so their key names follow the app's language
        return presets.first { $0.preset == map.preset } ?? map
    }

    func save() {
        if let data = try? JSONEncoder().encode(self) {
            UserDefaults.standard.set(data, forKey: "joystickKeymap")
        }
    }
}

/// Dialog: press the keys for up, down, left, right and fire one after the other
final class JoystickKeysDialog: NSObject, NSWindowDelegate {
    private let panel: NSPanel
    private let label = NSTextField(labelWithString: "")
    private let captured = NSTextField(labelWithString: "")
    private var codes: [UInt16] = []
    private var names: [String] = []
    private let done: (JoystickKeymap?) -> Void

    init(done: @escaping (JoystickKeymap?) -> Void) {
        self.done = done
        panel = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 360, height: 150),
                        styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init()
        panel.title = "Set Joystick Keys"
        panel.delegate = self
        let capture = KeyCaptureView(frame: panel.contentRect(forFrameRect: panel.frame))
        capture.onKey = { [weak self] event in self?.record(event) }
        label.font = .systemFont(ofSize: 15, weight: .semibold)
        captured.textColor = .secondaryLabelColor
        let cancel = NSButton(title: "Cancel", target: self, action: #selector(cancel(_:)))
        let restart = NSButton(title: "Start Over", target: self, action: #selector(restart(_:)))
        for v in [label, captured, cancel, restart] {
            v.translatesAutoresizingMaskIntoConstraints = false
            capture.addSubview(v)
        }
        NSLayoutConstraint.activate([
            label.topAnchor.constraint(equalTo: capture.topAnchor, constant: 22),
            label.centerXAnchor.constraint(equalTo: capture.centerXAnchor),
            captured.topAnchor.constraint(equalTo: label.bottomAnchor, constant: 10),
            captured.centerXAnchor.constraint(equalTo: capture.centerXAnchor),
            cancel.bottomAnchor.constraint(equalTo: capture.bottomAnchor, constant: -14),
            cancel.trailingAnchor.constraint(equalTo: capture.trailingAnchor, constant: -16),
            restart.bottomAnchor.constraint(equalTo: capture.bottomAnchor, constant: -14),
            restart.trailingAnchor.constraint(equalTo: cancel.leadingAnchor, constant: -8),
        ])
        panel.contentView = capture
        update()
    }

    func show(over window: NSWindow?) {
        if let w = window {
            let f = w.frame
            panel.setFrameOrigin(NSPoint(x: f.midX - 180, y: f.midY - 75))
        }
        panel.makeKeyAndOrderFront(nil)
        panel.makeFirstResponder(panel.contentView)
    }

    private func update() {
        let n = codes.count
        label.stringValue = n < 5 ? "Press the key for \(JoystickKeymap.directions[n])" : "Done"
        captured.stringValue = names.isEmpty ? "For fire, ⌥, ⇧, ⌃ or ⌘ work too."
            : zip(JoystickKeymap.directions, names).map { "\($0): \($1)" }.joined(separator: "  ")
    }

    private func record(_ event: NSEvent) {
        guard codes.count < 5, !codes.contains(event.keyCode) else { return }
        codes.append(event.keyCode)
        names.append(JoystickKeymap.name(of: event))
        update()
        if codes.count == 5 {
            let map = JoystickKeymap(codes: codes, names: names, preset: "custom")
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { [weak self] in
                self?.finish(map)
            }
        }
    }

    private func finish(_ map: JoystickKeymap?) {
        panel.delegate = nil
        panel.close()
        done(map)
    }

    @objc private func cancel(_ sender: Any?) { finish(nil) }

    @objc private func restart(_ sender: Any?) {
        codes = []
        names = []
        update()
        panel.makeFirstResponder(panel.contentView)
    }

    func windowWillClose(_ notification: Notification) {
        done(nil)
    }
}

/// Takes key presses (also modifier keys) for the dialog
private final class KeyCaptureView: NSView {
    var onKey: ((NSEvent) -> Void)?
    override var acceptsFirstResponder: Bool { true }

    override func keyDown(with event: NSEvent) {
        if !event.isARepeat { onKey?(event) }
    }

    override func flagsChanged(with event: NSEvent) {
        // only the press of a modifier key, not its release
        if let flag = JoystickKeymap.modifier(for: event.keyCode), event.modifierFlags.contains(flag) {
            onKey?(event)
        }
    }
}
