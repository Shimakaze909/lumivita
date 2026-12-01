#!/usr/bin/env python3
"""Generate LumiVita livearea PNGs - 8-bit indexed (VitaShell requires it).
Pure stdlib, no PIL."""
import zlib, struct, math, os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "livearea")
os.makedirs(OUT, exist_ok=True)

# uniform 3-3-2 palette -> 256 entries, index = (r>>5)<<5 | (g>>5)<<2 | (b>>6)
def quant(px):
    r, g, b = px
    return ((r >> 5) << 5) | ((g >> 5) << 2) | (b >> 6)

PALETTE = [(((i >> 5) & 7) << 5, ((i >> 2) & 7) << 5, (i & 3) << 6)
           for i in range(256)]

def png_indexed(path, w, h, px):
    """px(x,y) -> (r,g,b) opaque. Writes 8-bit palette PNG."""
    raw = bytearray()
    for y in range(h):
        raw.append(0)  # filter: none
        for x in range(w):
            raw.append(quant(px(x, y)))
    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0)  # color type 3 = palette
    plte = b"".join(bytes(c) for c in PALETTE)
    idat = zlib.compress(bytes(raw), 9)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"PLTE", plte))
        f.write(chunk(b"IDAT", idat))
        f.write(chunk(b"IEND", b""))
    print("wrote", path, w, "x", h, "indexed")

def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))

BG_TOP    = (7, 9, 16)
BG_BOT    = (13, 18, 32)
ACCENT    = (77, 163, 255)
ACCENT_HI = (160, 210, 255)
PANEL     = (17, 23, 38)
TEXT      = (228, 236, 255)
DIM       = (104, 120, 148)

def vgrad(w, h, top, bot):
    def px(x, y):
        return lerp(top, bot, y / max(1, h - 1))
    return px

# ---------- bg.png 840x500 ----------
def make_bg():
    base = vgrad(840, 500, BG_TOP, BG_BOT)
    def px(x, y):
        c = base(x, y)
        sheen = max(0.0, 1.0 - abs(x - y * 0.9 - 120) / 500.0) * 0.10
        c = tuple(min(255, int(c[i] + 255 * sheen * (0.4 if i == 2 else 0.15)))
                 for i in range(3))
        # faint dot grid
        gx = (x + 20) % 40
        gy = (y + ((x // 40) % 2) * 20) % 40
        if gx < 2 and gy < 2:
            c = lerp(c, DIM, 0.4)
        return c
    png_indexed(os.path.join(OUT, "bg.png"), 840, 500, px)

# ---------- icon (shared design, two sizes) ----------
def rounded_inside(x, y, S, m, r):
    """x,y in [0,S); margin m, corner radius r -> bool inside rounded rect"""
    if not (m <= x < S - m and m <= y < S - m):
        return False
    # distance outside each corner's inner square corner
    cx = S / 2
    for ccx, ccy in [(m + r, m + r), (S - m - r, m + r),
                     (m + r, S - m - r), (S - m - r, S - m - r)]:
        if ((x < m + r and y < m + r and ccx == m + r and ccy == m + r) or
            (x >= S - m - r and y < m + r) or
            (x < m + r and y >= S - m - r) or
            (x >= S - m - r and y >= S - m - r)):
            # only check the corner region this pixel belongs to
            pass
    # simpler per-corner check
    corners = [
        (x < m + r and y < m + r, m + r, m + r),
        (x >= S - m - r and y < m + r, S - m - r, m + r),
        (x < m + r and y >= S - m - r, m + r, S - m - r),
        (x >= S - m - r and y >= S - m - r, S - m - r, S - m - r),
    ]
    for incorner, ccx, ccy in corners:
        if incorner:
            if math.hypot(x - ccx, y - ccy) > r:
                return False
    return True

def make_icon(path, S):
    cx = cy = S / 2
    R = S * 0.30
    m = S * 0.07
    r = S * 0.18
    def px(x, y):
        if not rounded_inside(x, y, S, m, r):
            return BG_BOT   # opaque dark, no alpha in indexed mode
        c = lerp(PANEL, BG_BOT, y / S)
        d = math.hypot(x - cx, y - cy)
        if R * 1.55 < d < R * 1.9:
            c = lerp(c, ACCENT, 0.55)
        t = max(0.0, 1.0 - d / (R * 2.6))
        glow = lerp(DIM, ACCENT_HI, min(1.0, t * 1.6))
        c = lerp(c, glow, min(1.0, t * t * 1.4))
        if d < R * 0.45:
            c = lerp(c, (235, 245, 255), 0.85)
        return c
    png_indexed(path, S, S, px)

make_icon(os.path.join(OUT, "icon0.png"), 128)
make_icon(os.path.join(OUT, "icon0_small.png"), 64)

# ---------- startup.png 280x158 with pixel text ----------
FONT = {
 'L': ["10000","10000","10000","10000","10000","10000","11111"],
 'U': ["10001","10001","10001","10001","10001","10001","01110"],
 'M': ["10001","11011","10101","10001","10001","10001","10001"],
 'I': ["11111","00100","00100","00100","00100","00100","11111"],
 'V': ["10001","10001","10001","10001","10001","01010","00100"],
 'T': ["11111","00100","00100","00100","00100","00100","00100"],
 'A': ["01110","10001","10001","11111","10001","10001","10001"],
}

def make_startup():
    W, H = 280, 158
    word = "LUMIVITA"
    scale = 4
    gw = 5 * scale + scale // 2
    tw = len(word) * gw - scale // 2
    th = 7 * scale
    ox = (W - tw) // 2
    oy = (H - th) // 2 - 6
    base = vgrad(W, H, BG_TOP, BG_BOT)
    def px(x, y):
        c = base(x, y)
        d = math.hypot(x - W/2, y - (oy - 22))
        if d < 14:
            c = lerp(c, ACCENT_HI, 0.9)
        elif d < 26:
            c = lerp(c, ACCENT, 0.5 * (1 - d/26))
        for i, ch in enumerate(word):
            gx = ox + i * gw
            gy = oy
            col = (x - gx) // scale
            row = (y - gy) // scale
            if 0 <= col < 5 and 0 <= row < 7:
                if FONT[ch][row][col] == '1':
                    c = lerp(c, TEXT if (x // scale) % 2 else ACCENT_HI, 0.92)
        return c
    png_indexed(os.path.join(OUT, "startup.png"), W, H, px)

make_bg()
make_startup()
print("done ->", OUT)
