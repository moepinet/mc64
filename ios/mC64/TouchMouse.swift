// TouchMouse.swift – the picture as a trackpad for the mouse (Mouse.swift).
//
// Drag: moves the pointer. Tap: click; in GEOS where the finger is, but on or
// close to the pointer exactly where that is, so small things can be aimed at by
// dragging first. Hold, or tap and hold: the button stays down while the finger
// moves. Two fingers: right button. A real mouse or trackpad (iPad) moves the
// pointer of GEOS directly.

import UIKit

final class TouchMouse: NSObject, UIPointerInteractionDelegate {
    private let mouse: MouseInput
    private weak var view: UIView?
    /// Part of the C64's frame that the view shows
    var shown = CGRect(x: 0, y: 0, width: 384, height: 272)

    private static let slop: CGFloat = 8            // less than that is a tap
    private static let near: CGFloat = 22           // this close means the pointer itself
    private static let hold = 0.45                  // seconds

    private var start = CGPoint.zero, last = CGPoint.zero
    private var lastTap = Date.distantPast, lastTapAt = CGPoint.zero
    private var fingers = 0
    private var moving = false, pressed = false, second = false
    private var holdTimer: Timer?
    private var hoverAt: CGPoint?

    init(mouse: MouseInput, view: UIView) {
        self.mouse = mouse
        self.view = view
        super.init()
        view.addGestureRecognizer(UIHoverGestureRecognizer(target: self, action: #selector(hover(_:))))
        view.addInteraction(UIPointerInteraction(delegate: self))
    }

    var active: Bool { mouse.state != .none }

    private var scale: CGFloat { MouseInput.scale(view?.bounds ?? .zero, shown: shown) }
    private func c64(_ p: CGPoint) -> CGPoint { MouseInput.c64Point(p, in: view?.bounds ?? .zero, shown: shown) }

    // ---------- Fingers ----------

    func began(_ touches: Set<UITouch>, _ event: UIEvent?) {
        guard let view, let t = touches.first else { return }
        let p = t.location(in: view)
        if t.type == .indirectPointer { return pointerDown(p, event) }
        fingers += touches.count
        if fingers > 1 {                            // two fingers: no click, no movement
            second = true
            holdTimer?.invalidate()
            return
        }
        start = p
        last = p
        moving = false
        second = false
        if Date().timeIntervalSince(lastTap) < 0.35, distance(p, lastTapAt) < 2 * TouchMouse.near {
            press()                                 // second tap: double click, or drag
            return
        }
        holdTimer = Timer.scheduledTimer(withTimeInterval: TouchMouse.hold, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.aim(self.start)
            self.press()
            UIImpactFeedbackGenerator(style: .medium).impactOccurred()
        }
    }

    func moved(_ touches: Set<UITouch>) {
        guard let view, let t = touches.first else { return }
        let p = t.location(in: view)
        if t.type == .indirectPointer { return follow(p) }
        guard fingers == 1, !second else { return }
        if !moving {
            guard distance(p, start) > TouchMouse.slop else { return }
            moving = true
            holdTimer?.invalidate()
        }
        mouse.move((p.x - last.x) / scale, (p.y - last.y) / scale)
        last = p
    }

    func ended(_ touches: Set<UITouch>, cancelled: Bool = false) {
        guard let t = touches.first else { return }
        holdTimer?.invalidate()
        if t.type == .indirectPointer { return releaseButtons() }
        fingers = max(0, fingers - touches.count)
        if second {
            guard fingers == 0 else { return }
            second = false
            if !moving && !pressed && !cancelled {
                mouse.right(true)
                mouse.right(false)
            }
            releaseButtons()
        } else if pressed {
            releaseButtons()
            if !moving { tapped() }
        } else if !moving && !cancelled {
            aim(start)
            mouse.left(true)
            mouse.left(false)
            tapped()
        }
    }

    private func tapped() {
        lastTap = Date()
        lastTapAt = start
    }

    private func press() {
        pressed = true
        mouse.left(true)
    }

    private func releaseButtons() {
        pressed = false
        mouse.left(false)
        mouse.right(false)
    }

    private func distance(_ a: CGPoint, _ b: CGPoint) -> CGFloat { hypot(a.x - b.x, a.y - b.y) }

    /// GEOS: the pointer goes to the finger, unless that means the pointer itself
    private func aim(_ p: CGPoint) {
        guard mouse.state == .pointer else { return }
        let to = c64(p)
        if let now = mouse.pointer, distance(now, to) * scale < TouchMouse.near { return }
        mouse.go(to: to)
    }

    // ---------- Real mouse or trackpad ----------

    private func pointerDown(_ p: CGPoint, _ event: UIEvent?) {
        follow(p)
        if event?.buttonMask.contains(.secondary) == true { mouse.right(true) } else { mouse.left(true) }
    }

    private func follow(_ p: CGPoint) {
        if mouse.state == .pointer {
            mouse.go(to: c64(p))
        } else if let q = hoverAt {
            mouse.move((p.x - q.x) / scale, (p.y - q.y) / scale)
        }
        hoverAt = p
    }

    @objc private func hover(_ g: UIHoverGestureRecognizer) {
        guard active, let view else { return }
        switch g.state {
        case .began:
            hoverAt = nil
            follow(g.location(in: view))
        case .changed: follow(g.location(in: view))
        default: hoverAt = nil
        }
    }

    /// The iPad's pointer hides where the one of GEOS is
    func pointerInteraction(_ interaction: UIPointerInteraction, styleFor region: UIPointerRegion) -> UIPointerStyle? {
        mouse.state == .pointer ? .hidden() : nil
    }
}
