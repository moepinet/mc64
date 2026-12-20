// KeyMap.swift – Zeichen -> C64-Taste, für Mac-Tastatur, iPhone-Tastatur
// und Bluetooth-Tastatur.
//
// Was die eigene Tastatur erzeugt, erscheint auch am C64: "/" kommt auf der
// deutschen Tastatur mit SHIFT+7, am C64 ohne SHIFT. Darum gilt bei Zeichen
// das C64-SHIFT des Zeichens (erzwungen oder unterdrückt), nur bei
// Buchstaben und Leertaste das SHIFT des Rechners.

enum C64KeyMap {
    static let forceShift = Int32(C64_SHIFTED)
    static let noShift = Int32(C64HOST_NOSHIFT)

    static func key(_ code: Int) -> Int32 { Int32(code) }

    /// C64-Taste (mit Zusätzen) für ein Zeichen, -1 = keine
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
        if letterOrSpace { return k }                          // SHIFT des Rechners gilt
        return (k & forceShift) != 0 ? k : k | noShift
    }
}
