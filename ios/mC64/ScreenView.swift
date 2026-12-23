// ScreenView.swift – the C64 picture and keyboard.
//
// Picture: on every display refresh (CADisplayLink) the newest finished frame,
// drawn with Metal and the chosen screen filter (ScreenRenderer). Without
// Metal: as the contents of a layer, without smoothing.
//
// Bluetooth keyboard (and the Mac keyboard in the simulator): pressesBegan/
// pressesEnded with real press and release events; mapping as
// on the Mac (Esc = RUN/STOP, Tab = CTRL, ctrl = Commodore key, Page Up =
// RESTORE, F1–F8, arrows = cursor or joystick).
//
// On-screen keyboard: an invisible UIKeyInput view; characters arrive
// via insertText and are passed on as a short key press.

import SwiftUI
import UIKit

final class ScreenView: UIView {
    private let emu: Emulator
    private let imageLayer = CALayer()
    private let metalLayer = CAMetalLayer()
    private let renderer: ScreenRenderer?
    private let frames: FrameSource
    private var needsRedraw = true

    /// Screen filter for scaling the picture
    var filter: ScreenFilter = .none {
        didSet { needsRedraw = true }
    }
    /// Dithered areas as mixed colors
    var mixDither = false {
        didSet {
            renderer?.mixDither = mixDither
            needsRedraw = true
        }
    }
    /// How much of the border is shown
    var border: ScreenBorder = .full {
        didSet { applyBorder() }
    }
    private var link: CADisplayLink?
    private let keyInput = KeyInputView()
    private var touchMouse: TouchMouse!
    private var controlDown = false
    private static let controlID: Int32 = 1000

    init(emulator: Emulator) {
        emu = emulator
        frames = FrameSource(host: emulator.host)
        renderer = ScreenRenderer(host: emulator.host)
        filter = emulator.screenFilter
        mixDither = emulator.mixDither
        renderer?.mixDither = mixDither
        super.init(frame: .zero)
        backgroundColor = .black
        if let r = renderer {
            metalLayer.device = r.device
            metalLayer.pixelFormat = .bgra8Unorm
            metalLayer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
            layer.addSublayer(metalLayer)
        } else {
            imageLayer.contentsGravity = .resizeAspect
            imageLayer.magnificationFilter = .nearest
            layer.addSublayer(imageLayer)
        }

        border = emulator.screenBorder
        renderer?.onAutoLevel = { [weak emulator] level in emulator?.autoBorderLevel = level }
        applyBorder()

        keyInput.frame = CGRect(x: 0, y: 0, width: 1, height: 1)
        keyInput.alpha = 0.01
        keyInput.onText = { [weak self] text in
            for u in text.unicodeScalars { self?.emu.tap(C64KeyMap.key(for: u)) }
        }
        keyInput.onDelete = { [weak self] in self?.emu.tap(Int32(C64K_DEL)) }
        keyInput.onPresses = { [weak self] presses, down in self?.handle(presses, down: down) ?? false }
        addSubview(keyInput)

        let tap = UITapGestureRecognizer(target: self, action: #selector(tapped))
        tap.cancelsTouchesInView = false
        tap.delaysTouchesEnded = false
        addGestureRecognizer(tap)
        isMultipleTouchEnabled = true
        touchMouse = TouchMouse(mouse: emulator.mouse, view: self)
        touchMouse.shown = border.rect
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) is not used")
    }

    override var canBecomeFirstResponder: Bool { true }

    /// Auto border: start again without border
    func resetAutoBorder() {
        renderer?.resetAuto()
    }

    private func applyBorder() {
        renderer?.border = border
        if let r = renderer { emu.autoBorderLevel = r.autoLevel }
        let r = border.rect
        touchMouse?.shown = r
        let w = CGFloat(FrameSource.width), h = CGFloat(FrameSource.height)
        imageLayer.contentsRect = CGRect(x: r.minX / w, y: r.minY / h, width: r.width / w, height: r.height / h)
        needsRedraw = true
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        imageLayer.frame = bounds
        metalLayer.frame = bounds
        let scale = window?.screen.scale ?? UIScreen.main.scale
        metalLayer.contentsScale = scale
        let size = CGSize(width: bounds.width * scale, height: bounds.height * scale)
        if size != metalLayer.drawableSize {
            metalLayer.drawableSize = size
            needsRedraw = true
        }
        CATransaction.commit()
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        if window != nil, link == nil {
            let l = CADisplayLink(target: self, selector: #selector(step))
            l.add(to: .main, forMode: .common)
            link = l
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.showKeyboard(self.emu.keyboardShown)   // laptop posture may have requested it already
            }
        } else if window == nil {
            link?.invalidate()
            link = nil
        }
    }

    @objc private func step() {
        if let r = renderer {
            if r.update() || needsRedraw {
                r.draw(in: metalLayer, filter: filter)
                needsRedraw = false
            }
            return
        }
        guard let image = frames.nextImage() else { return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        imageLayer.contents = image
        CATransaction.commit()
    }

    /// Tap on the picture: shows or hides the iPhone keyboard. With the joystick
    /// on screen a tap only hides it (taps while playing must not open it);
    /// the keyboard key in the key bar still opens it.
    @objc private func tapped() {
        if touchMouse.active { return }             // it was a click
        if emu.joystickMode && !emu.keyboardShown { return }
        emu.toggleKeyboard()
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        if touchMouse.active { emu.hideKeyBarPeek() }
        touchMouse.began(touches, event)
    }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) { touchMouse.moved(touches) }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) { touchMouse.ended(touches) }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        touchMouse.ended(touches, cancelled: true)
    }

    func showKeyboard(_ show: Bool) {
        if show { _ = keyInput.becomeFirstResponder() } else { _ = becomeFirstResponder() }
    }

    func releaseAll() {
        controlDown = false
        emu.joystick.releaseKeys()
        c64host_release_all(emu.host)
    }

    // ---------- Bluetooth keyboard ----------

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !handle(presses, down: true) { super.pressesBegan(presses, with: event) }
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !handle(presses, down: false) { super.pressesEnded(presses, with: event) }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !handle(presses, down: false) { super.pressesCancelled(presses, with: event) }
    }

    /// true if all keys were handled
    func handle(_ presses: Set<UIPress>, down: Bool) -> Bool {
        var all = true
        for p in presses {
            guard let key = p.key, handle(key, down: down) else {
                all = false
                continue
            }
        }
        return all
    }

    private func special(_ code: UIKeyboardHIDUsage) -> Int32? {
        let s = C64KeyMap.forceShift
        switch code {
        case .keyboardReturnOrEnter, .keypadEnter: return Int32(C64K_RETURN)
        case .keyboardDeleteOrBackspace: return Int32(C64K_DEL)
        case .keyboardEscape: return Int32(C64K_RUNSTOP)
        case .keyboardTab: return Int32(C64K_CTRL)
        case .keyboardHome: return Int32(C64K_HOME)
        case .keyboardLeftArrow: return Int32(C64K_CRSR_RIGHT) | s
        case .keyboardRightArrow: return Int32(C64K_CRSR_RIGHT)
        case .keyboardDownArrow: return Int32(C64K_CRSR_DOWN)
        case .keyboardUpArrow: return Int32(C64K_CRSR_DOWN) | s
        case .keyboardF1: return Int32(C64K_F1)
        case .keyboardF2: return Int32(C64K_F1) | s
        case .keyboardF3: return Int32(C64K_F3)
        case .keyboardF4: return Int32(C64K_F3) | s
        case .keyboardF5: return Int32(C64K_F5)
        case .keyboardF6: return Int32(C64K_F5) | s
        case .keyboardF7: return Int32(C64K_F7)
        case .keyboardF8: return Int32(C64K_F7) | s
        default: return nil
        }
    }

    private func joystickBit(_ code: UIKeyboardHIDUsage) -> Int32? {
        guard emu.joystick.keyboardEnabled else { return nil }
        switch code {
        case .keyboardLeftArrow: return JoystickInput.left
        case .keyboardRightArrow: return JoystickInput.right
        case .keyboardDownArrow: return JoystickInput.down
        case .keyboardUpArrow: return JoystickInput.up
        default: return nil
        }
    }

    private func handle(_ key: UIKey, down: Bool) -> Bool {
        let code = key.keyCode
        let host = emu.host
        switch code {
        case .keyboardLeftShift, .keyboardRightShift:
            c64host_shift(host, down ? 1 : 0)
            return true
        case .keyboardLeftControl, .keyboardRightControl:
            controlDown = down
            c64host_key(host, ScreenView.controlID, Int32(C64K_CBM), down ? 1 : 0)
            return true
        case .keyboardLeftAlt, .keyboardRightAlt:
            if emu.joystick.keyboardEnabled { emu.joystick.setKey(JoystickInput.fire, down) }
            return true
        case .keyboardLeftGUI, .keyboardRightGUI:
            return false
        default:
            break
        }
        if key.modifierFlags.contains(.command) { return false }       // system shortcut
        if let bit = joystickBit(code) {
            emu.joystick.setKey(bit, down)
            return true
        }
        if code == .keyboardPageUp {
            emu.restore(down)
            return true
        }
        let id = Int32(code.rawValue)
        guard down else {
            c64host_key(host, id, 0, 0)
            return true
        }
        let chars = key.modifierFlags.contains(.control) ? key.charactersIgnoringModifiers : key.characters
        let k = special(code) ?? chars.unicodeScalars.first.map(C64KeyMap.key(for:)) ?? -1
        if k >= 0 { c64host_key(host, id, k, 1) }
        return true
    }
}

/// Invisible input for the on-screen keyboard
final class KeyInputView: UIView, UIKeyInput {
    var onText: ((String) -> Void)?
    var onDelete: (() -> Void)?
    var onPresses: ((Set<UIPress>, Bool) -> Bool)?

    override var canBecomeFirstResponder: Bool { true }
    var hasText: Bool { true }
    func insertText(_ text: String) { onText?(text) }
    func deleteBackward() { onDelete?() }

    var autocorrectionType: UITextAutocorrectionType = .no
    var autocapitalizationType: UITextAutocapitalizationType = .none
    var spellCheckingType: UITextSpellCheckingType = .no
    var smartQuotesType: UITextSmartQuotesType = .no
    var smartDashesType: UITextSmartDashesType = .no
    var smartInsertDeleteType: UITextSmartInsertDeleteType = .no
    var keyboardType: UIKeyboardType = .asciiCapable
    var inlinePredictionType: UITextInlinePredictionType = .no

    // Bluetooth keyboard with the on-screen keyboard open: like ScreenView
    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !(onPresses?(presses, true) ?? false) { super.pressesBegan(presses, with: event) }
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !(onPresses?(presses, false) ?? false) { super.pressesEnded(presses, with: event) }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !(onPresses?(presses, false) ?? false) { super.pressesCancelled(presses, with: event) }
    }
}

/// SwiftUI wrapper
struct ScreenRepresentable: UIViewRepresentable {
    let emulator: Emulator

    func makeUIView(context: Context) -> ScreenView {
        let v = ScreenView(emulator: emulator)
        emulator.screen = v
        return v
    }

    func updateUIView(_ uiView: ScreenView, context: Context) {}
}
