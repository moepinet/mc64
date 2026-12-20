// Joystick.swift – Joystick über Pfeiltasten (+ ⌥ als Feuer), ein Gamepad
// (GameController: Xbox, PlayStation, MFi) oder den Knüppel am Bildschirm
// (iPhone). Alle wirken auf denselben Port, wählbar 1 oder 2 (die meisten
// Spiele nutzen Port 2).

import GameController

final class JoystickInput {
    private let host: OpaquePointer
    private var keyBits: Int32 = 0
    private var padBits: Int32 = 0
    private var touchBits: Int32 = 0        // Joystick am Bildschirm (iPhone)
    private var autoBits: Int32 = 0         // Dauerfeuer
    private var autoTimer: DispatchSourceTimer?
    private var observers: [NSObjectProtocol] = []

    static let up = Int32(C64_JOY_UP), down = Int32(C64_JOY_DOWN)
    static let left = Int32(C64_JOY_LEFT), right = Int32(C64_JOY_RIGHT)
    static let fire = Int32(C64_JOY_FIRE)

    var port: Int32 = 2 {
        didSet {
            if oldValue != port { c64host_joystick(host, oldValue, 0) }
            send()
        }
    }

    /// Pfeiltasten und ⌥ steuern den Joystick statt der Tastatur
    var keyboardEnabled = false {
        didSet {
            keyBits = 0
            send()
        }
    }

    /// Name des ersten Gamepads oder nil
    var controllerName: String? { GCController.controllers().first?.vendorName }

    init(host: OpaquePointer) {
        self.host = host
        let nc = NotificationCenter.default
        observers.append(nc.addObserver(forName: .GCControllerDidConnect, object: nil,
                                        queue: .main) { [weak self] n in
            if let c = n.object as? GCController { self?.attach(c) }
        })
        observers.append(nc.addObserver(forName: .GCControllerDidDisconnect, object: nil,
                                        queue: .main) { [weak self] _ in
            self?.padBits = 0
            self?.send()
        })
        GCController.controllers().forEach(attach)
    }

    func setKey(_ bit: Int32, _ down: Bool) {
        if down { keyBits |= bit } else { keyBits &= ~bit }
        send()
    }

    func releaseKeys() {
        keyBits = 0
        send()
    }

    /// Richtung des Knüppels am Bildschirm (ohne Feuer)
    func setTouchDirection(_ bits: Int32) {
        touchBits = (touchBits & JoystickInput.fire) | (bits & ~JoystickInput.fire)
        send()
    }

    func setTouchFire(_ on: Bool) {
        if on { touchBits |= JoystickInput.fire } else { touchBits &= ~JoystickInput.fire }
        send()
    }

    func releaseTouch() {
        touchBits = 0
        setAutofire(false)
    }

    /// Dauerfeuer: Feuer etwa 8-mal pro Sekunde drücken und loslassen
    func setAutofire(_ on: Bool) {
        autoTimer?.cancel()
        autoTimer = nil
        autoBits = 0
        if on {
            let t = DispatchSource.makeTimerSource(queue: .main)
            t.schedule(deadline: .now(), repeating: .milliseconds(60))
            t.setEventHandler { [weak self] in
                guard let self else { return }
                self.autoBits ^= JoystickInput.fire
                self.send()
            }
            t.resume()
            autoTimer = t
        }
        send()
    }

    private func send() {
        c64host_joystick(host, port, keyBits | padBits | touchBits | autoBits)
    }

    private func attach(_ controller: GCController) {
        controller.handlerQueue = .main
        if let pad = controller.extendedGamepad {
            pad.valueChangedHandler = { [weak self] pad, _ in self?.update(pad) }
        } else if let pad = controller.microGamepad {
            pad.valueChangedHandler = { [weak self] pad, _ in self?.update(pad) }
        }
    }

    private func bits(dpad: GCControllerDirectionPad, stick: GCControllerDirectionPad?,
                      fire: Bool) -> Int32 {
        let x = stick?.xAxis.value ?? 0, y = stick?.yAxis.value ?? 0
        var b: Int32 = 0
        if dpad.up.isPressed || y > 0.5 { b |= JoystickInput.up }
        if dpad.down.isPressed || y < -0.5 { b |= JoystickInput.down }
        if dpad.left.isPressed || x < -0.5 { b |= JoystickInput.left }
        if dpad.right.isPressed || x > 0.5 { b |= JoystickInput.right }
        if fire { b |= JoystickInput.fire }
        return b
    }

    private func update(_ p: GCExtendedGamepad) {
        padBits = bits(dpad: p.dpad, stick: p.leftThumbstick,
                       fire: p.buttonA.isPressed || p.buttonB.isPressed || p.rightTrigger.isPressed)
        send()
    }

    private func update(_ p: GCMicroGamepad) {
        padBits = bits(dpad: p.dpad, stick: nil, fire: p.buttonA.isPressed || p.buttonX.isPressed)
        send()
    }
}
