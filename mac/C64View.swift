// C64View.swift – shows the picture and accepts keyboard and files.
//
// Picture: on every display refresh (CADisplayLink) the view fetches the
// newest finished frame and draws it with Metal and the chosen screen filter
// (ScreenRenderer). Without Metal: as the contents of a layer, without smoothing.
//
// Keyboard by character: whatever a key produces on the host keyboard
// also appears on the C64 ("/" on the German keyboard is SHIFT+7).
// Special keys: Esc = RUN/STOP, Tab = CTRL, ctrl = Commodore key,
// Home = CLR/HOME, Page Up = RESTORE, F1–F8, arrows = cursor.
// Joystick on keys (⌘J): the keys of a JoystickKeymap (JoystickKeys.swift)
// steer the joystick instead of typing; a modifier key as fire loses its
// SHIFT/CTRL meaning meanwhile.
//
// Mouse (Mouse.swift): in GEOS its pointer is where the Mac's one is, which hides
// over the C64's screen. Other programs only get the movement: a click into the
// picture catches the mouse, ⌘ lets it go.

import AppKit

final class C64View: NSView {
    let host: OpaquePointer
    var onOpenFile: ((URL) -> Void)?
    var joystick: JoystickInput?
    /// keys that steer the joystick while it is switched on (⌘J)
    var joyKeys = JoystickKeymap.load()
    var mouse: MouseInput?

    private let imageLayer = CALayer()
    private let metalLayer = CAMetalLayer()
    private let renderer: ScreenRenderer?
    private var link: CADisplayLink?
    private let frames: FrameSource
    private var controlDown = false
    private var needsRedraw = true

    /// Screen filter for scaling the picture
    var filter: ScreenFilter = .saved {
        didSet { needsRedraw = true }
    }
    /// Dithered areas as mixed colors
    var mixDither = MixDither.saved {
        didSet {
            renderer?.mixDither = mixDither
            needsRedraw = true
        }
    }

    static let width = FrameSource.width
    static let height = FrameSource.height

    private static let forceShift = C64KeyMap.forceShift
    private static let restoreKeyCode: UInt16 = 116     // Page Up (fn + ↑)
    private static let controlID: Int32 = 1000          // ctrl = Commodore key

    init(frame: NSRect, host: OpaquePointer) {
        self.host = host
        self.frames = FrameSource(host: host)
        self.renderer = ScreenRenderer(host: host)
        super.init(frame: frame)
        renderer?.mixDither = mixDither
        wantsLayer = true
        layer?.backgroundColor = NSColor.black.cgColor
        if let r = renderer {
            metalLayer.device = r.device
            metalLayer.pixelFormat = .bgra8Unorm
            metalLayer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
            metalLayer.frame = bounds
            layer?.addSublayer(metalLayer)
        } else {
            imageLayer.contentsGravity = .resizeAspect
            imageLayer.magnificationFilter = .nearest
            imageLayer.frame = bounds
            layer?.addSublayer(imageLayer)
        }
        registerForDraggedTypes([.fileURL])
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) is not used")
    }

    override var acceptsFirstResponder: Bool { true }

    override func layout() {
        super.layout()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        imageLayer.frame = bounds
        metalLayer.frame = bounds
        updateDrawableSize()
        CATransaction.commit()
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        updateDrawableSize()
    }

    private func updateDrawableSize() {
        let scale = window?.backingScaleFactor ?? 2
        metalLayer.contentsScale = scale
        let size = CGSize(width: bounds.width * scale, height: bounds.height * scale)
        if size != metalLayer.drawableSize {
            metalLayer.drawableSize = size
            needsRedraw = true
        }
    }

    // ---------- Picture ----------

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

    // ---------- Keyboard ----------

    private func specialKey(_ code: UInt16) -> Int32? {
        let s = C64View.forceShift
        switch code {
        case 36, 76: return Int32(C64K_RETURN)                 // Return, Enter
        case 51: return Int32(C64K_DEL)                        // ⌫ (with SHIFT: INST)
        case 53: return Int32(C64K_RUNSTOP)                    // Esc
        case 48: return Int32(C64K_CTRL)                       // Tab
        case 115: return Int32(C64K_HOME)                      // Home (with SHIFT: CLR)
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

    /// C64 key for a key event, -1 = none
    func c64Key(for event: NSEvent) -> Int32 {
        if let k = specialKey(event.keyCode) { return k }
        // With ctrl (Commodore key) the key itself counts, not the control character
        let chars = event.modifierFlags.contains(.control) ? event.charactersIgnoringModifiers
                                                           : event.characters
        guard let u = chars?.unicodeScalars.first else { return -1 }
        return C64KeyMap.key(for: u)
    }

    private func joystickBit(_ code: UInt16) -> Int32? {
        guard let j = joystick, j.keyboardEnabled else { return nil }
        return joyKeys.bit(for: code)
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
        var flags = event.modifierFlags
        if flags.contains(.command) { releaseMouse() }
        if let j = joystick, j.keyboardEnabled, let fire = JoystickKeymap.modifier(for: joyKeys.fire) {
            // a modifier key as fire button: it no longer acts as SHIFT or CTRL
            if JoystickKeymap.modifier(for: event.keyCode) == fire {
                j.setKey(JoystickInput.fire, flags.contains(fire))
            }
            flags.remove(fire)
        }
        c64host_shift(host, flags.contains(.shift) ? 1 : 0)
        let control = flags.contains(.control)
        if control != controlDown {
            controlDown = control
            c64host_key(host, C64View.controlID, Int32(C64K_CBM), control ? 1 : 0)
        }
    }

    // ---------- Mouse ----------

    /// The mouse belongs to the C64, the Mac's pointer stands still
    private(set) var mouseCaught = false
    private static let noPointer = NSCursor(image: NSImage(size: NSSize(width: 16, height: 16)), hotSpot: .zero)

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                                       owner: self))
    }

    private static let frameRect = CGRect(x: 0, y: 0, width: width, height: height)

    private func c64Point(_ event: NSEvent) -> CGPoint {
        let p = convert(event.locationInWindow, from: nil)
        return MouseInput.c64Point(CGPoint(x: p.x, y: bounds.height - p.y), in: bounds, shown: C64View.frameRect)
    }

    private func catchMouse(_ on: Bool) {
        guard on != mouseCaught else { return }
        mouseCaught = on
        CGAssociateMouseAndMouseCursorPosition(on ? 0 : 1)
        if on { NSCursor.hide() } else { NSCursor.unhide() }
        if !on {
            mouse?.left(false)
            mouse?.right(false)
        }
    }

    func releaseMouse() {
        catchMouse(false)
    }

    /// Lets the mouse go when the program that used it has ended
    func checkMouse() {
        if mouseCaught && mouse?.state != .moves { releaseMouse() }
    }

    private func mouseMovement(_ event: NSEvent) {
        guard let mouse else { return }
        if mouseCaught {
            let s = MouseInput.scale(bounds, shown: C64View.frameRect)
            mouse.move(event.deltaX / s, event.deltaY / s)
        } else if mouse.state == .pointer {
            let p = c64Point(event)
            mouse.go(to: p)
            (MouseInput.screen.contains(p) ? C64View.noPointer : NSCursor.arrow).set()
        }
    }

    override func mouseMoved(with event: NSEvent) { mouseMovement(event) }
    override func mouseDragged(with event: NSEvent) { mouseMovement(event) }
    override func rightMouseDragged(with event: NSEvent) { mouseMovement(event) }
    override func mouseExited(with event: NSEvent) { if !mouseCaught { NSCursor.arrow.set() } }

    /// true if the program gets the button
    private func mousePressed(_ event: NSEvent) -> Bool {
        guard let mouse, !event.modifierFlags.contains(.command) else { return false }
        if !mouseCaught && mouse.state == .moves {
            catchMouse(true)
            return false
        }
        if mouse.state == .pointer { mouse.go(to: c64Point(event)) }
        return mouse.state != .none
    }

    override func mouseDown(with event: NSEvent) {
        if mousePressed(event) { mouse?.left(true) }
    }

    override func mouseUp(with event: NSEvent) { mouse?.left(false) }

    override func rightMouseDown(with event: NSEvent) {
        if mousePressed(event) { mouse?.right(true) }
    }

    override func rightMouseUp(with event: NSEvent) { mouse?.right(false) }

    func releaseAll() {
        controlDown = false
        releaseMouse()
        joystick?.releaseKeys()
        c64host_release_all(host)
    }

    @objc func paste(_ sender: Any?) {
        if let text = NSPasteboard.general.string(forType: .string) {
            c64host_paste(host, text)
        }
    }

    // ---------- Drag and drop files ----------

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

    // ---------- Screenshot (self-test) ----------

    /// The picture as the view shows it, in its pixel size
    func snapshotPNG() -> Data? {
        guard let window = window, let layer = layer else { return nil }
        let scale = window.backingScaleFactor
        let w = Int(bounds.width * scale), h = Int(bounds.height * scale)
        if let r = renderer {
            guard let image = r.image(width: w, height: h, filter: filter) else { return nil }
            return NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
        }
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

    /// The picture in any pixel size and with any filter (self-test)
    func filteredPNG(width: Int, height: Int, filter: ScreenFilter) -> Data? {
        guard let image = renderer?.image(width: width, height: height, filter: filter) else { return nil }
        return NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
    }
}
