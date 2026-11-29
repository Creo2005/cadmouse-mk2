"""Tiny U8g2 look-alike for rendering the firmware's OLED screens on the PC.
Uses the real U8g2 font data, so text is pixel-identical to the device.
Colors match the two-color module (rows 0..15 yellow, the rest white)."""
import math
import re
from PIL import Image

# ---------------- u8g2 font loading / decoding ----------------
src = ''


def init(fonts_c):
    """Load the U8g2 font source (u8g2_fonts.c from the PlatformIO lib copy)."""
    global src
    src = open(fonts_c, encoding='latin-1').read()


def load_font(name):
    m = re.search(r'const uint8_t ' + re.escape(name) + r'\[\d+\][^=]*=\s*((?:\s*"(?:[^"\\]|\\.)*")+)\s*;', src)
    lits = re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))
    out = bytearray()
    for lit in lits:
        i = 0
        while i < len(lit):
            c = lit[i]
            if c == '\\':
                n = lit[i + 1]
                if n in '01234567':
                    j = i + 1
                    while j < len(lit) and j < i + 4 and lit[j] in '01234567':
                        j += 1
                    out.append(int(lit[i + 1:j], 8))
                    i = j
                    continue
                out.append({'n': 10, 't': 9, 'r': 13, '"': 34, '\\': 92, "'": 39, '?': 63}[n])
                i += 2
            else:
                out.append(ord(c))
                i += 1
    return bytes(out)


class Font:
    def __init__(self, name):
        self.d = load_font(name)
        d = self.d
        self.bp0, self.bp1 = d[2], d[3]
        self.bw, self.bh, self.bx, self.by, self.bdx = d[4], d[5], d[6], d[7], d[8]
        self.ascent_A = d[13] if d[13] < 128 else d[13] - 256
        self.posA = (d[17] << 8) | d[18]
        self.pos_a = (d[19] << 8) | d[20]
        self.pos_u = (d[21] << 8) | d[22]

    def find(self, enc):
        d = self.d
        if enc <= 255:
            p = 23
            if enc >= ord('a'):
                p += self.pos_a
            elif enc >= ord('A'):
                p += self.posA
            while True:
                if d[p + 1] == 0:
                    return None
                if d[p] == enc:
                    return p + 2
                p += d[p + 1]
        p = 23 + self.pos_u
        lut = p
        while True:
            p += (d[lut] << 8) | d[lut + 1]
            e = (d[lut + 2] << 8) | d[lut + 3]
            lut += 4
            if e >= enc:
                break
        while True:
            e = (d[p] << 8) | d[p + 1]
            if e == 0:
                return None
            if e == enc:
                return p + 3
            p += d[p + 2]

    def glyph(self, enc):
        p = self.find(enc)
        if p is None:
            return None
        d = self.d
        state = {'pos': p, 'bit': 0}

        def bits(n):
            v = 0
            for k in range(n):
                byte = d[state['pos']]
                v |= ((byte >> state['bit']) & 1) << k
                state['bit'] += 1
                if state['bit'] == 8:
                    state['bit'] = 0
                    state['pos'] += 1
            return v

        def sbits(n):
            return bits(n) - (1 << (n - 1))

        w = bits(self.bw)
        h = bits(self.bh)
        x = sbits(self.bx)
        y = sbits(self.by)
        dx = sbits(self.bdx)
        pix = []
        if w and h:
            total = w * h
            while len(pix) < total:
                a = bits(self.bp0)
                b = bits(self.bp1)
                while True:
                    pix += [0] * a + [1] * b
                    if bits(1) == 0:
                        break
            pix = pix[:total]
        return w, h, x, y, dx, pix


# ---------------- tiny u8g2-like canvas ----------------
W, H = 128, 64


class Canvas:
    def __init__(self):
        self.buf = [[0] * W for _ in range(H)]
        self.clip = (0, 0, W - 1, H - 1)
        self.font = None

    def px(self, x, y, c=1):
        x0, y0, x1, y1 = self.clip
        if x0 <= x <= x1 and y0 <= y <= y1 and 0 <= x < W and 0 <= y < H:
            self.buf[y][x] = c

    def line(self, x0, y0, x1, y1):
        dx, dy = abs(x1 - x0), -abs(y1 - y0)
        sx, sy = (1 if x0 < x1 else -1), (1 if y0 < y1 else -1)
        err = dx + dy
        while True:
            self.px(x0, y0)
            if x0 == x1 and y0 == y1:
                break
            e2 = 2 * err
            if e2 >= dy:
                err += dy
                x0 += sx
            if e2 <= dx:
                err += dx
                y0 += sy

    def hline(self, x, y, w):
        for i in range(w):
            self.px(x + i, y)

    def box(self, x, y, w, h):
        for j in range(h):
            self.hline(x, y + j, w)

    def frame(self, x, y, w, h):
        self.hline(x, y, w)
        self.hline(x, y + h - 1, w)
        for j in range(h):
            self.px(x, y + j)
            self.px(x + w - 1, y + j)

    def width(self, text):
        return sum((self.font.glyph(ord(ch)) or (0, 0, 0, 0, 0, []))[4] for ch in text)

    def text(self, x, baseline, text):
        for ch in text:
            g = self.font.glyph(ord(ch))
            if not g:
                continue
            w, h, gx, gy, dx, pix = g
            ox = x + gx
            oy = baseline - (h + gy)
            for j in range(h):
                for i in range(w):
                    if pix[j * w + i]:
                        self.px(ox + i, oy + j)
            x += dx




def circle(c, x0, y0, rad):
    """u8g2 drawCircle (midpoint, all quadrants)."""
    f = 1 - rad
    ddx, ddy = 1, -2 * rad
    x, y = 0, rad

    def plot(x, y):
        for px, py in ((x0 + x, y0 + y), (x0 - x, y0 + y), (x0 + x, y0 - y), (x0 - x, y0 - y),
                       (x0 + y, y0 + x), (x0 - y, y0 + x), (x0 + y, y0 - x), (x0 - y, y0 - x)):
            c.px(px, py)
    plot(x, y)
    while x < y:
        if f >= 0:
            y -= 1
            ddy += 2
            f += ddy
        x += 1
        ddx += 2
        f += ddx
        plot(x, y)


def triangle(c, x0, y0, x1, y1, x2, y2):
    """Filled triangle."""
    def side(ax, ay, bx, by, px, py):
        return (bx - ax) * (py - ay) - (by - ay) * (px - ax)
    for y in range(min(y0, y1, y2), max(y0, y1, y2) + 1):
        for x in range(min(x0, x1, x2), max(x0, x1, x2) + 1):
            a = side(x0, y0, x1, y1, x, y)
            b = side(x1, y1, x2, y2, x, y)
            d = side(x2, y2, x0, y0, x, y)
            if (a >= 0 and b >= 0 and d >= 0) or (a <= 0 and b <= 0 and d <= 0):
                c.px(x, y)


# ---------------- rendering ----------------
S = 5      # pixel scale
GAP = 1    # dark gap between pixels (OLED look)
PAD = 14   # bezel
YELLOW = (255, 214, 10)
WHITE = (235, 245, 255)
BG = (6, 8, 10)
BEZEL = (24, 26, 30)


def render(canvas, bright):
    img = Image.new('RGB', (W * S + 2 * PAD, H * S + 2 * PAD), BEZEL)
    px = img.load()
    for y in range(H):
        base = YELLOW if y < 16 else WHITE
        for x in range(W):
            if canvas.buf[y][x]:
                col = tuple(int(BG[k] + (base[k] - BG[k]) * bright) for k in range(3))
            else:
                col = BG
            for j in range(S - GAP):
                for i in range(S - GAP):
                    px[PAD + x * S + i, PAD + y * S + j] = col
            for j in range(S):
                for i in range(S):
                    if i >= S - GAP or j >= S - GAP:
                        px[PAD + x * S + i, PAD + y * S + j] = BG
    return img




def save_gif(path, frames, durations):
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=durations, loop=0, optimize=True, disposal=1)


# ---- Status screen (port of OledDisplay::draw / drawAxisRow) ----
AXIS_LABELS = ["X", "Y", "Z", "RX", "RY", "RZ"]


def draw_status(c, small, logiso, tiny, mode, gain=1.0, axes=(0, 0, 0, 0, 0, 0)):
    c.font = small
    c.text(0, 9, "CAD Mouse")
    g = "%d.%02dx" % (int(gain), int(gain * 100 + 0.5) % 100)
    c.text(128 - c.width(g), 9, g)
    c.hline(0, 12, 128)
    c.font = logiso
    c.text(8, 52, str(mode))
    for i in range(3):
        x, h = 2 + i * 11, 3 + i * 3
        (c.box if i < mode else c.frame)(x, 64 - h, 9, h)
    ax, left, right = 40, 50, 127
    center = (left + right + 1) // 2
    half = right - center
    c.font = tiny
    for i in range(6):
        top = 16 + i * 8
        c.text(ax, top + 6, AXIS_LABELS[i])
        for y in range(top + 2, top + 6):
            c.px(left, y)
            c.px(right, y)
            c.px(center, y)
        c.px(center, top)
        c.px(center, top + 7)
        for x in range(left + 4, right, 4):
            c.px(x, top + 4)
        v = max(-1.0, min(1.0, axes[i]))
        p = int(round(v * half))
        if p > 0:
            c.box(center, top + 2, p + 1, 4)
        elif p < 0:
            c.box(center + p, top + 2, -p + 1, 4)
    return c
