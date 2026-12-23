"""chargen.py - our own character set for the C64 (4 KB): the characters of the
demo (demo/font.txt), the ones below and the graphics characters, which are
simple shapes and get drawn here. Own drawings, no data of the original."""

# 8 rows from top to bottom as hex digits
EXTRA = {
    "#": "006CFE6C6CFE6C00", "$": "187CC07C067C1800", "%": "C6CC183066C60000", "&": "386C3876CC760000",
    ";": "0018180018183000", "<": "0C18306030180C00", ">": "6030180C18306000", "[": "7860606060607800",
    "]": "1E06060606061E00", 0x1C: "1C36307C3032FC00", 0x1E: "00183C7E18181800", 0x1F: "0010307FFF301000",
}
LOWER = {
    "a": "00007C067EC67E00", "b": "C0C0FCC6C6C6FC00", "c": "00007EC0C0C07E00", "d": "06067EC6C6C67E00",
    "e": "00007CC6FEC07C00", "f": "1E307C3030303000", "g": "00007EC6C67E067C", "h": "C0C0FCC6C6C6C600",
    "i": "1800381818183C00", "j": "0C001C0C0C0C0C78", "k": "C0C6CCF8CCC6C600", "l": "3818181818183C00",
    "m": "0000ECFED6D6D600", "n": "0000FCC6C6C6C600", "o": "00007CC6C6C67C00", "p": "0000FCC6C6FCC0C0",
    "q": "00007EC6C67E0606", "r": "0000DCE6C0C0C000", "s": "00007EC07C06FC00", "t": "30307C3030301E00",
    "u": "0000C6C6C6C67E00", "v": "0000C6C6C66C3800", "w": "0000D6D6D6FE6C00", "x": "0000C66C386CC600",
    "y": "0000C6C6C67E067C", "z": "0000FE1C3870FE00",
}


def shape(inside):
    """bitmap of all points (x, y), 0..7, for which the function is true"""
    return bytes(sum(128 >> x for x in range(8) if inside(x, y)) for y in range(8))


def ring(cx, cy, quarter):
    """round corner between the middle of two edges, two points wide"""
    def f(x, y):
        dx, dy = x - cx, y - cy
        return quarter(x, y) and 3.0 <= (dx * dx + dy * dy) ** .5 <= 4.7
    return f


def graphics():
    g = {}
    mid = (3, 4)
    for code, rows in ((0x40, mid), (0x43, mid), (0x44, (2, 3)), (0x45, (1, 2)), (0x46, (5, 6)), (0x52, (6,)),
                       (0x63, (0,)), (0x64, (7,)), (0x6F, (6, 7)), (0x77, (0, 1)), (0x78, (0, 1, 2)),
                       (0x79, (5, 6, 7)), (0x62, (4, 5, 6, 7))):
        g[code] = shape(lambda x, y, r=rows: y in r)
    for code, cols in ((0x42, mid), (0x5D, mid), (0x47, (2, 3)), (0x48, (5, 6)), (0x54, (1, 2)), (0x59, (6, 7)),
                       (0x65, (0,)), (0x67, (7,)), (0x6A, (6, 7)), (0x74, (0, 1)), (0x75, (0, 1, 2)),
                       (0x76, (5, 6, 7)), (0x61, (0, 1, 2, 3))):
        g[code] = shape(lambda x, y, c=cols: x in c)
    left, right = (lambda x, y: x <= 4), (lambda x, y: x >= 3)
    up, down = (lambda x, y: y <= 4), (lambda x, y: y >= 3)
    # lines from the middle to the edges
    for code, parts in ((0x5B, (left, right, up, down)), (0x6B, (right, up, down)), (0x73, (left, up, down)),
                        (0x71, (left, right, up)), (0x72, (left, right, down)), (0x6D, (right, up)),
                        (0x6E, (left, down)), (0x70, (right, down)), (0x7D, (left, up))):
        g[code] = shape(lambda x, y, p=parts: any(
            (y in mid if f in (left, right) else x in mid) and f(x, y) for f in p))
    g[0x49] = shape(ring(-0.5, 7.5, lambda x, y: x < 8 and y > 2))
    g[0x55] = shape(ring(7.5, 7.5, lambda x, y: y > 2))
    g[0x4A] = shape(ring(7.5, -0.5, lambda x, y: y < 5))
    g[0x4B] = shape(ring(-0.5, -0.5, lambda x, y: y < 5))
    # edges and diagonals
    g[0x4C] = shape(lambda x, y: x < 2 or y > 5)
    g[0x7A] = shape(lambda x, y: x > 5 or y > 5)
    g[0x4F] = shape(lambda x, y: x < 2 or y < 2)
    g[0x50] = shape(lambda x, y: x > 5 or y < 2)
    g[0x4D] = shape(lambda x, y: abs(x - y) < 2 and x >= y - 1)
    g[0x4E] = shape(lambda x, y: abs(7 - x - y) < 2)
    g[0x56] = shape(lambda x, y: abs(x - y) < 2 or abs(7 - x - y) < 2)
    g[0x5F] = shape(lambda x, y: x >= y)
    g[0x69] = shape(lambda x, y: x + y <= 7)
    # round and pointed shapes
    dist = lambda x, y: ((x - 3.5) ** 2 + (y - 3.5) ** 2) ** .5
    g[0x51] = shape(lambda x, y: dist(x, y) < 3.7)
    g[0x57] = shape(lambda x, y: 1.9 < dist(x, y) < 3.7)
    g[0x5A] = shape(lambda x, y: abs(x - 3.5) + abs(y - 3.5) <= 4)
    g[0x53] = bytes.fromhex("66FFFFFF7E3C1800")
    g[0x41] = bytes.fromhex("183C7EFFFF7E183C")
    g[0x58] = bytes.fromhex("183C18FFFF7E183C")
    g[0x5E] = bytes.fromhex("0000FE6C6C6C6600")
    # shades and quarters
    checker = lambda x, y: (x // 2 + y // 2) % 2 == 0
    g[0x66] = shape(checker)
    g[0x5C] = shape(lambda x, y: checker(x, y) and x < 4)
    g[0x68] = shape(lambda x, y: checker(x, y) and y > 3)
    for code, quarters in ((0x6C, ((1, 1),)), (0x7B, ((0, 1),)), (0x7C, ((1, 0),)), (0x7E, ((0, 0),)),
                           (0x7F, ((0, 0), (1, 1)))):
        g[code] = shape(lambda x, y, q=quarters: (x // 4, y // 4) in q)
    g[0x60] = bytes(8)
    return g


def chargen(font_txt):
    from mkdemo import read_font, screen_code
    chars = bytearray(read_font(font_txt)[:1024])
    for name, data in EXTRA.items():
        code = {"[": 0x1B, "]": 0x1D}.get(name, name) if not isinstance(name, int) else name
        code = code if isinstance(code, int) else screen_code(code)
        chars[code * 8:code * 8 + 8] = bytes.fromhex(data)
    for code, data in graphics().items():
        chars[code * 8:code * 8 + 8] = data
    second = bytearray(chars)           # the other set: lower case, capitals from $41
    for name, data in LOWER.items():
        code = ord(name) - 96
        second[(code + 64) * 8:(code + 64) * 8 + 8] = chars[code * 8:code * 8 + 8]
        second[code * 8:code * 8 + 8] = bytes.fromhex(data)
    stripes = lambda d: shape(lambda x, y: (x + d * y) % 4 < 2)
    second[0x5E * 8:0x5E * 8 + 8] = shape(lambda x, y: (x // 2 + y // 2) % 2 == 1)
    second[0x5F * 8:0x5F * 8 + 8] = stripes(1)
    second[0x69 * 8:0x69 * 8 + 8] = stripes(-1)
    second[0x7A * 8:0x7A * 8 + 8] = bytes.fromhex("0103066C78300000")
    return b"".join(bytes(s) + bytes(b ^ 255 for b in s) for s in (chars, second))
