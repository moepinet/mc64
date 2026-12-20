// KeyMap.swift – character -> C64 key, for the Mac keyboard, iPhone keyboard
// and Bluetooth keyboard.
//
// Whatever the host keyboard produces also appears on the C64: "/" comes with SHIFT+7 on the
// German keyboard, without SHIFT on the C64. So for characters the
// C64 SHIFT of the character applies (forced or suppressed), only for
// letters and space the host's SHIFT.

enum C64KeyMap {
    static let forceShift = Int32(C64_SHIFTED)
    static let noShift = Int32(C64HOST_NOSHIFT)

    static func key(_ code: Int) -> Int32 { Int32(code) }

    /// C64 key (with modifiers) for a character, -1 = none
    static func key(for scalar: Unicode.Scalar) -> Int32 {
        switch scalar.value {
        case 0xA3: return key(C64K_POUND) | noShift            // £
        case 0x2191: return key(C64K_UPARROW) | noShift        // ↑
        case 0x2190: return key(C64K_LEFTARROW) | noShift      // ←
        case 0x03C0: return key(C64K_UPARROW) | forceShift     // π
        case 0x0A, 0x0D: return key(C64K_RETURN)
        default: break
        }
        let v = scalar.value
        guard v < 128 else { return -1 }
        let k = c64_ascii_key(Int32(v))
        if k < 0 { return -1 }
        let letterOrSpace = (v >= 65 && v <= 90) || (v >= 97 && v <= 122) || v == 32
        if letterOrSpace { return k }                          // host's SHIFT applies
        return (k & forceShift) != 0 ? k : k | noShift
    }
}
