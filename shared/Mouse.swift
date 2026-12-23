// Mouse.swift – mouse in one of the control ports (Commodore 1351).
//
// Programs with a driver for it only get the movement. In GEOS the emulator knows
// where the pointer is (core/geos.h): there it goes straight to a point of the
// picture, and no driver is needed.

import CoreGraphics
import Foundation

enum MousePort: Int, CaseIterable {
    case auto = -1, port1 = 1, port2 = 2

    /// Menu title
    var title: String {
        switch self {
        case .auto: return "Automatic (GEOS)"
        case .port1: return "Mouse in Port 1"
        case .port2: return "Mouse in Port 2"
        }
    }

    private static let key = "mousePort"
    static var saved: MousePort {
        get { UserDefaults.standard.object(forKey: key).flatMap { $0 as? Int }.flatMap(MousePort.init) ?? .auto }
        set { UserDefaults.standard.set(newValue.rawValue, forKey: key) }
    }
}

final class MouseInput {
    enum State {
        case none, moves, pointer
    }

    private let host: OpaquePointer

    init(host: OpaquePointer) {
        self.host = host
        port = .saved
        c64host_mouse(host, Int32(port.rawValue))
    }

    var port: MousePort {
        didSet {
            MousePort.saved = port
            c64host_mouse(host, Int32(port.rawValue))
        }
    }

    var state: State {
        switch Int(c64host_mouse_state(host, nil, nil)) {
        case C64HOST_MOUSE_POINTER: return .pointer
        case C64HOST_MOUSE_MOVES: return .moves
        default: return .none
        }
    }

    /// Where the pointer of GEOS is (0…319, 0…199), nil while it is hidden
    var pointer: CGPoint? {
        var x: Int32 = -1, y: Int32 = -1
        guard c64host_mouse_state(host, &x, &y) == C64HOST_MOUSE_POINTER, x >= 0 else { return nil }
        return CGPoint(x: Int(x), y: Int(y))
    }

    /// Movement in C64 pixels, y down
    func move(_ dx: CGFloat, _ dy: CGFloat) {
        c64host_mouse_move(host, Double(dx), Double(dy))
    }

    func go(to p: CGPoint) {
        c64host_mouse_to(host, Int32(p.x.rounded(.down)), Int32(p.y.rounded(.down)))
    }

    func left(_ down: Bool) { c64host_mouse_button(host, Int32(C64_MOUSE_LEFT), down ? 1 : 0) }
    func right(_ down: Bool) { c64host_mouse_button(host, Int32(C64_MOUSE_RIGHT), down ? 1 : 0) }

    // ---------- From the view to the C64 ----------

    static let screen = CGRect(x: 0, y: 0, width: 320, height: 200)

    /// Points of the view per C64 pixel; `shown` is the part of the frame that is shown
    static func scale(_ bounds: CGRect, shown: CGRect) -> CGFloat {
        max(0.01, min(bounds.width / shown.width, bounds.height / shown.height))
    }

    /// A point of the view (y down) in pixels of the C64's screen, which lies inside the border
    static func c64Point(_ p: CGPoint, in bounds: CGRect, shown: CGRect) -> CGPoint {
        let s = scale(bounds, shown: shown)
        return CGPoint(x: (p.x - bounds.midX) / s + shown.midX - CGFloat(C64HOST_SCREEN_X),
                       y: (p.y - bounds.midY) / s + shown.midY - CGFloat(C64HOST_SCREEN_Y))
    }
}
