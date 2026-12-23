"""keys.py - which key gives which character: the four tables of the keyboard
interrupt at $EB79, made from a list of the 64 keys in the order of the matrix
(core/c64.h). Alone, with SHIFT, with the Commodore key, with CTRL."""

NONE = 0xFF
SHIFT, COMMODORE, STOP, CTRL = 1, 2, 3, 4
CONTROL = {                             # keys that give control characters: alone, with SHIFT
    "DEL": (0x14, 0x94), "RETURN": (0x0D, 0x8D), "RIGHT": (0x1D, 0x9D), "DOWN": (0x11, 0x91), "HOME": (0x13, 0x93),
    "F1": (0x85, 0x89), "F3": (0x86, 0x8A), "F5": (0x87, 0x8B), "F7": (0x88, 0x8C), "STOP": (STOP, 0x83),
    "SPACE": (0x20, 0xA0),
}
MODIFIER = {"LSHIFT": SHIFT, "RSHIFT": SHIFT, "CBM": COMMODORE, "CTRL": CTRL}
SHIFTED = dict(zip("123456789", "!\"#$%&'()"), **{"0": "0", ",": "<", ".": ">", "/": "?", ":": "[", ";": "]", "=": "="})
# graphics on the front of the keys, right side with SHIFT and left side with the Commodore key
RIGHT = {"+": 0xDB, "-": 0xDD, "POUND": 0xA9, "@": 0xBA, "*": 0xC0, "UP": 0xDE, "LEFT": 0x5F}
LEFT = {"+": 0xA6, "-": 0xDC, "POUND": 0xA8, "@": 0xA4, "*": 0xDF, "UP": 0xDE, "LEFT": 0x5F}
LEFT.update(zip("ABCDEFGHIJKLMNOPQRSTUVWXYZ", bytes.fromhex(
    "B0BFBCACB1BBA5B4A2B5A1B6A7AAB9AFABB2AEA3B8BEB3BDB7AD")))
COLORS = [0x90, 0x05, 0x1C, 0x9F, 0x9C, 0x1E, 0x1F, 0x9E]       # CTRL + 1 to 8, on their fronts
MORE_COLORS = [0x81, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0x9B]  # Commodore key + 1 to 8
CTRL_CODES = {"9": 0x12, "0": 0x92, "CBM": COMMODORE, "RSHIFT": NONE, "LSHIFT": NONE, "CTRL": NONE,
              "@": 0x00, ":": 0x1B, ";": 0x1D, "=": 0x1F, "UP": 0x1E, "POUND": 0x1C, "LEFT": 0x06}
ALONE = {"POUND": 0x5C, "UP": 0x5E, "LEFT": 0x5F}

MATRIX = """
DEL RETURN RIGHT F7 F1 F3 F5 DOWN
3 W A 4 Z S E LSHIFT
5 R D 6 C F T X
7 Y G 8 B H U V
9 I J 0 M K O N
+ P L - . : @ ,
POUND * ; HOME RSHIFT = UP /
1 LEFT CTRL 2 SPACE CBM Q STOP""".split()


def codes(key):
    if key in MODIFIER:
        return [MODIFIER[key]] * 3 + [NONE]
    if key in CONTROL:
        a, b = CONTROL[key]
        return [a, b, b, NONE]
    alone = ALONE.get(key) or ord(key)
    letter = key.isalpha() and len(key) == 1
    shift = RIGHT.get(key) or (alone + 0x80 if letter else ord(SHIFTED[key]))
    left = LEFT.get(key, shift)
    ctrl = CTRL_CODES.get(key, alone & 0x1F if letter else NONE)
    if key in "12345678":
        left, ctrl = MORE_COLORS[int(key) - 1], COLORS[int(key) - 1]
    return [alone, shift, left, ctrl]


def tables(address):
    """[(address, bytes)]: four pointers, then the tables with one more byte for "no key" """
    rows = [codes(k) for k in MATRIX]
    starts = [address + 8, address + 73, address + 138, 0xEC78]
    parts = [(address, b"".join(a.to_bytes(2, "little") for a in starts))]
    return parts + [(a, bytes(r[i] for r in rows) + bytes([NONE])) for i, a in enumerate(starts)]
