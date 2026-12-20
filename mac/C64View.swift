// C64View.swift – zeigt das Bild und nimmt Tastatur und Dateien an.
//
// Bild: Bei jedem Bildschirmtakt (CADisplayLink) holt die Ansicht das
// neueste fertige Bild und setzt es als Inhalt einer Ebene, ohne Glättung.
//
// Tastatur nach Zeichen: Was die Taste auf der eigenen Tastatur erzeugt,
// erscheint auch am C64 ("/" auf der deutschen Tastatur liegt auf SHIFT+7).
// Sondertasten: Esc = RUN/STOP, Tab = CTRL, ctrl = Commodore-Taste,
// Pos1 = CLR/HOME, Bild auf = RESTORE, F1–F8, Pfeile = Cursor.

import AppKit

final class C64View: NSView {
    let host: OpaquePointer
    var onOpenFile: ((URL) -> Void)?
    var joystick: JoystickInput?

    private let imageLayer = CALayer()
    private var link: CADisplayLink?
    private let frames: FrameSource
    private var controlDown = false

    static let width = FrameSource.width
    static let height = FrameSource.height

    private static let forceShift = C64KeyMap.forceShift
    private static let restoreKeyCode: UInt16 = 116     // Bild auf (fn + ↑)
    private static let controlID: Int32 = 1000          // ctrl = Commodore-Taste

    init(frame: NSRect, host: OpaquePointer) {
        self.host = host
        self.frames = FrameSource(host: host)
        super.init(frame: frame)
        wantsLayer = true
        layer?.backgroundColor = NSColor.black.cgColor
        imageLayer.contentsGravity = .resizeAspect
        imageLayer.magnificationFilter = .nearest
        imageLayer.frame = bounds
        layer?.addSublayer(imageLayer)
        registerForDraggedTypes([.fileURL])
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) wird nicht verwendet")
    }

    override var acceptsFirstResponder: Bool { true }

    override func layout() {
        super.layout()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        imageLayer.frame = bounds
        CATransaction.commit()
    }

    // ---------- Bild ----------

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window != nil, link == nil {
            let l = displayLink(target: self, selector: #selector(step(_:)))
            l.add(to: .main, forMode: .common)
            link = l
        } else if window == nil {
            link?.invalidate()
            link = nil
        }
    }

    @objc private func step(_ sender: CADisplayLink) {
        showLatestFrame()
    }

    func showLatestFrame() {
        guard let image = frames.nextImage() else { return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        imageLayer.contents = image
        CATransaction.commit()
    }

    // ---------- Tastatur ----------

    private func specialKey(_ code: UInt16) -> Int32? {
        let s = C64View.forceShift
        switch code {
        case 36, 76: return Int32(C64K_RETURN)                 // Return, Enter
        case 51: return Int32(C64K_DEL)                        // ⌫ (mit SHIFT: INST)
        case 53: return Int32(C64K_RUNSTOP)                    // Esc
        case 48: return Int32(C64K_CTRL)                       // Tab
        case 115: return Int32(C64K_HOME)                      // Pos1 (mit SHIFT: CLR)
        case 123: return Int32(C64K_CRSR_RIGHT) | s            // ←
        case 124: return Int32(C64K_CRSR_RIGHT)                // →
        case 125: return Int32(C64K_CRSR_DOWN)                 // ↓
        case 126: return Int32(C64K_CRSR_DOWN) | s             // ↑
        case 122: return Int32(C64K_F1)
        case 120: return Int32(C64K_F1) | s                    // F2
        case 99: return Int32(C64K_F3)
        case 118: return Int32(C64K_F3) | s                    // F4
        case 96: return Int32(C64K_F5)
        case 97: return Int32(C64K_F5) | s                     // F6
        case 98: return Int32(C64K_F7)
        case 100: return Int32(C64K_F7) | s                    // F8
        default: return nil
        }
    }

    /// C64-Taste für ein Tastenereignis, -1 = keine
    func c64Key(for event: NSEvent) -> Int32 {
        if let k = specialKey(event.keyCode) { return k }
        // Mit ctrl (Commodore-Taste) zählt die Taste selbst, nicht das Steuerzeichen
        let chars = event.modifierFlags.contains(.control) ? event.charactersIgnoringModifiers
                                                           : event.characters
        guard let u = chars?.unicodeScalars.first else { return -1 }
        return C64KeyMap.key(for: u)
    }

    private func joystickBit(_ code: UInt16) -> Int32? {
        guard let j = joystick, j.keyboardEnabled else { return nil }
        switch code {
        case 123: return JoystickInput.left
        case 124: return JoystickInput.right
        case 125: return JoystickInput.down
        case 126: return JoystickInput.up
        default: return nil
        }
    }

    override func keyDown(with event: NSEvent) {
        if event.modifierFlags.contains(.command) || event.isARepeat { return }
        if let bit = joystickBit(event.keyCode) {
            joystick?.setKey(bit, true)
            return
        }
        if event.keyCode == C64View.restoreKeyCode {
            c64host_restore(host, 1)
            return
        }
        let k = c64Key(for: event)
        if k >= 0 { c64host_key(host, Int32(event.keyCode), k, 1) }
    }

    override func keyUp(with event: NSEvent) {
        if let bit = joystickBit(event.keyCode) {
            joystick?.setKey(bit, false)
            return
        }
        if event.keyCode == C64View.restoreKeyCode {
            c64host_restore(host, 0)
            return
        }
        c64host_key(host, Int32(event.keyCode), 0, 0)
    }

    override func flagsChanged(with event: NSEvent) {
        let flags = event.modifierFlags
        if let j = joystick, j.keyboardEnabled {
            j.setKey(JoystickInput.fire, flags.contains(.option))      // ⌥ = Feuer
        }
        c64host_shift(host, flags.contains(.shift) ? 1 : 0)
        let control = flags.contains(.control)
        if control != controlDown {
            controlDown = control
            c64host_key(host, C64View.controlID, Int32(C64K_CBM), control ? 1 : 0)
        }
    }

    func releaseAll() {
        controlDown = false
        joystick?.releaseKeys()
        c64host_release_all(host)
    }

    @objc func paste(_ sender: Any?) {
        if let text = NSPasteboard.general.string(forType: .string) {
            c64host_paste(host, text)
        }
    }

    // ---------- Dateien ziehen ----------

    private func fileURL(_ info: NSDraggingInfo) -> URL? {
        let urls = info.draggingPasteboard.readObjects(
            forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL]
        return urls?.first
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        fileURL(sender) != nil ? .copy : []
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        guard let url = fileURL(sender) else { return false }
        onOpenFile?(url)
        return true
    }

    // ---------- Bildschirmfoto (Selbsttest) ----------

    func snapshotPNG() -> Data? {
        guard let window = window, let layer = layer else { return nil }
        let scale = window.backingScaleFactor
        let w = Int(bounds.width * scale), h = Int(bounds.height * scale)
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8,
                                  bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        ctx.interpolationQuality = .none
        ctx.scaleBy(x: scale, y: scale)
        layer.render(in: ctx)
        guard let image = ctx.makeImage() else { return nil }
        return NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
    }
}
