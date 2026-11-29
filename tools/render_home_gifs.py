"""Renders one demo GIF per home screen view (Display -> Home view) with a scripted
knob motion. Python ports of OledDisplay::drawHome / drawAxisRow / drawRightView
(firmware/lib/oled_display/oled_display.cpp) using the real U8g2 fonts.

Usage: python tools/render_home_gifs.py <u8g2_fonts.c> <output dir>
"""
import math
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import oled_sim as sim  # noqa: E402

FPS = 20
SEG_S = 0.6  # one motion segment

# Knob motion, in the HID signs passed to OledDisplay::setAxes:
# tx right, ty toward the user, tz down, rx / ry / rz
MOTIONS = [
    (1, 0, 0, 0, 0, 0), (-1, 0, 0, 0, 0, 0),   # push right / left
    (0, -1, 0, 0, 0, 0), (0, 1, 0, 0, 0, 0),   # push forward / back
    (0, 0, 1, 0, 0, 0), (0, 0, -1, 0, 0, 0),   # push down / pull up
    (0, 0, 0, 1, 0, 0), (0, 0, 0, -1, 0, 0),   # tilt forward / back
    (0, 0, 0, 0, 1, 0), (0, 0, 0, 0, -1, 0),   # tilt sideways
    (0, 0, 0, 0, 0, 1), (0, 0, 0, 0, 0, -1),   # twist
    (0.6, -0.5, 0.2, 0.4, 0.3, -0.3),          # everything at once
]

LAYOUTS = ["bars", "cube", "joystick", "minimal", "graph", "horizon", "radar", "gauges", "equalizer"]
AXIS_LABELS = ["X", "Y", "Z", "RX", "RY", "RZ"]


def lround(v):
    return int(math.copysign(math.floor(abs(v) + 0.5), v))


def motion_frames():
    frames = []
    n = int(SEG_S * FPS)
    for target in MOTIONS:
        for k in range(n):
            p = k / (n - 1)
            env = math.sin(math.pi * p) ** 2  # smooth up and down
            frames.append(tuple(0.9 * v * env for v in target))
    frames += [(0,) * 6] * int(1.0 * FPS)  # rest at the end (graph / peaks settle)
    return frames


# ---------------- extra u8g2 primitives ----------------
def disc(c, x0, y0, rad):
    f = 1 - rad
    ddx, ddy = 1, -2 * rad
    x, y = 0, rad

    def spans(x, y):
        for yy in range(y0 - y, y0 + y + 1):
            c.px(x0 + x, yy)
            c.px(x0 - x, yy)
        for yy in range(y0 - x, y0 + x + 1):
            c.px(x0 + y, yy)
            c.px(x0 - y, yy)
    spans(x, y)
    while x < y:
        if f >= 0:
            y -= 1
            ddy += 2
            f += ddy
        x += 1
        ddx += 2
        f += ddx
        spans(x, y)


def clear_box(c, x, y, w, h):
    for j in range(h):
        for i in range(w):
            c.px(x + i, y + j, 0)


def step_bars(c, x0, bottom, bw, pitch, h0, hstep, mode):
    for i in range(3):
        x, h = x0 + i * pitch, h0 + i * hstep
        c.frame(x, bottom - h, bw, h)
        if i < mode:
            c.box(x, bottom - h, bw, h)


# ---------------- home screen ports ----------------
class Home:
    def __init__(self, fonts):
        self.f = fonts
        self.hist_t = [0] * 88
        self.hist_r = [0] * 88
        self.hist_pos = 0
        self.peaks = [0.0] * 6

    def left_column(self, c, mode, pct):
        c.font = self.f['logiso38']
        num = str(mode)
        c.text((36 - c.width(num)) // 2, 41, num)
        step_bars(c, 2, 52, 9, 11, 3, 3, mode)
        c.font = self.f['5x7']
        t = "%d%%" % pct
        c.text((36 - c.width(t)) // 2, 62, t)

    def axis_rows(self, c, a):
        x0, left, right = 40, 52, 127
        center = (left + right + 1) // 2
        half = right - center
        c.font = self.f['5x7']
        for i in range(6):
            top = 2 + i * 10
            bar_y = top + 2
            c.text(x0, top + 8, AXIS_LABELS[i])
            for y in range(bar_y, bar_y + 6):
                c.px(left, y)
                c.px(right, y)
                c.px(center, y)
            c.px(center, top)
            c.px(center, top + 9)
            for x in range(left + 4, right, 4):
                c.px(x, bar_y + 3)
            p = lround(max(-1.0, min(1.0, a[i])) * half)
            if p > 0:
                c.box(center, bar_y, p + 1, 6)
            elif p < 0:
                c.box(center + p, bar_y, -p + 1, 6)

    def cube(self, c, a, cx=84.0, cy=30.0):
        s = 10.0
        tx, ty, tz = a[0] * 9.0, -a[2] * 9.0, a[1] * 9.0
        ax, az, ay = a[3] * 0.6, a[4] * 0.6, -a[5] * 0.6
        cxr, sxr, cyr, syr, czr, szr = math.cos(ax), math.sin(ax), math.cos(ay), math.sin(ay), math.cos(az), math.sin(az)
        cam = 0.38
        cc, cs = math.cos(cam), math.sin(cam)
        px, py = [0] * 8, [0] * 8
        for i in range(8):
            x = s if i & 1 else -s
            y = s if i & 2 else -s
            z = s if i & 4 else -s
            x1, y1, z1 = x * czr - y * szr, x * szr + y * czr, z
            y2, z2, x2 = y1 * cxr - z1 * sxr, y1 * sxr + z1 * cxr, x1
            x3, z3, y3 = x2 * cyr + z2 * syr, -x2 * syr + z2 * cyr, y2
            x3 += tx
            y3 += ty
            z3 += tz
            yc, zc = y3 * cc - z3 * cs, y3 * cs + z3 * cc
            k = 70.0 / (70.0 - zc)
            px[i] = lround(cx + x3 * k)
            py[i] = lround(cy - yc * k)
        for i in range(8):
            for bit in (1, 2, 4):
                j = i | bit
                if j != i:
                    c.line(px[i], py[i], px[j], py[j])
        c.line(px[0], py[0], px[5], py[5])  # bottom face cross
        c.line(px[1], py[1], px[4], py[4])
        for x in range(int(cx) - 20, int(cx) + 21, 3):
            c.px(x, int(cy) + 22)

    def joystick(self, c, a):
        x0, y0, size = 41, 6, 51
        cx, cy = x0 + size // 2, y0 + size // 2
        c.frame(x0, y0, size, size)
        for i in range(2, size - 2, 4):
            c.px(x0 + i, cy)
            c.px(cx, y0 + i)
        dx = cx + lround(a[0] * (size // 2 - 3))
        dy = cy + lround(a[1] * (size // 2 - 3))
        c.line(cx, cy, dx, dy)
        disc(c, dx, dy, 2)
        zx = 96
        c.frame(zx, y0, 7, size)
        c.hline(zx - 1, cy, 9)
        zl = lround(a[2] * (size // 2 - 2))
        if zl > 0:
            c.box(zx + 2, cy, 3, zl)
        elif zl < 0:
            c.box(zx + 2, cy + zl, 3, -zl)
        c.font = self.f['4x6']
        for i, name in enumerate(("X", "Y", "Z")):
            dcx, dcy = 120, 13 + i * 19
            c.text(106, dcy + 3, name)
            sim.circle(c, dcx, dcy, 7)
            ang = a[3 + i] * 2.36
            c.line(dcx, dcy, dcx + lround(math.sin(ang) * 6), dcy - lround(math.cos(ang) * 6))

    def graph(self, c, a):
        mt = min(1.0, math.sqrt(a[0] ** 2 + a[1] ** 2 + a[2] ** 2))
        mr = min(1.0, math.sqrt(a[3] ** 2 + a[4] ** 2 + a[5] ** 2))
        self.hist_t[self.hist_pos] = lround(mt * 255)
        self.hist_r[self.hist_pos] = lround(mr * 255)
        self.hist_pos = (self.hist_pos + 1) % 88
        x0, bottom, h = 40, 61, 52
        for x in range(x0, x0 + 88, 4):
            c.px(x, bottom)
        c.font = self.f['4x6']
        c.text(x0, 6, "PUSH")
        c.text(x0 + 22, 6, "- - TILT")
        prev, prev_r = -1, -1
        for i in range(88):
            k = (self.hist_pos + i) % 88
            yt = bottom - self.hist_t[k] * h // 255
            yr = bottom - self.hist_r[k] * h // 255
            if prev >= 0:
                c.line(x0 + i - 1, prev, x0 + i, yt)
            if prev_r >= 0 and ((i >> 1) & 1) == 0:
                c.line(x0 + i - 1, prev_r, x0 + i, yr)
            prev, prev_r = yt, yr

    def horizon(self, c, a, cx=84, cy=32):
        R = 28
        roll, pitch = a[4] * 0.8, a[3] * 18.0
        cr, sr = math.cos(roll), math.sin(roll)
        for y in range(-R, R + 1, 3):
            for x in range(-R, R + 1, 3):
                if x * x + y * y > (R - 1) ** 2:
                    continue
                if -x * sr + y * cr > pitch:
                    c.px(cx + x, cy + y)
        if abs(pitch) < R:
            half = math.sqrt(R * R - pitch * pitch)
            x1, y1 = -half * cr - pitch * sr, -half * sr + pitch * cr
            x2, y2 = half * cr - pitch * sr, half * sr + pitch * cr
            c.line(cx + lround(x1), cy + lround(y1), cx + lround(x2), cy + lround(y2))
        sim.circle(c, cx, cy, R)
        clear_box(c, cx - 14, cy - 1, 29, 4)
        c.hline(cx - 14, cy, 9)
        c.hline(cx + 6, cy, 9)
        c.line(cx - 5, cy, cx, cy + 3)
        c.line(cx + 5, cy, cx, cy + 3)
        hd = a[5] * 2.0
        disc(c, cx + lround(math.sin(hd) * (R + 3)), cy - lround(math.cos(hd) * (R + 3)), 2)

    def radar(self, c, a, cx=84, cy=32):
        R = 29
        sim.circle(c, cx, cy, R)
        for ang in range(0, 360, 15):
            rad = ang * 0.0174533
            c.px(cx + lround(math.cos(rad) * 10), cy + lround(math.sin(rad) * 10))
            c.px(cx + lround(math.cos(rad) * 20), cy + lround(math.sin(rad) * 20))
        c.hline(cx - 2, cy, 5)
        for y in range(cy - 2, cy + 3):
            c.px(cx, y)
        tw = a[5] * 2.36
        c.line(cx, cy, cx + lround(math.sin(tw) * R), cy - lround(math.cos(tw) * R))
        rx = cx + lround(a[4] * (R - 4))
        ry = cy - lround(a[3] * (R - 4))
        c.line(rx - 3, ry - 3, rx + 3, ry + 3)
        c.line(rx - 3, ry + 3, rx + 3, ry - 3)
        px = cx + lround(a[0] * (R - 4))
        py = cy + lround(a[1] * (R - 4))
        pr = 2 + lround(abs(a[2]) * 3)
        if a[2] >= 0:
            disc(c, px, py, pr)
        else:
            sim.circle(c, px, py, pr)

    def gauge(self, c, cx, cy, r, value, label):
        for k in range(7):
            ang = math.pi * (1.0 - k / 6.0)
            co, si = math.cos(ang), math.sin(ang)
            c.line(cx + lround(co * (r - 3)), cy - lround(si * (r - 3)), cx + lround(co * r), cy - lround(si * r))
        for deg in range(0, 181, 6):
            ang = deg * 0.0174533
            c.px(cx + lround(math.cos(ang) * r), cy - lround(math.sin(ang) * r))
        ang = math.pi * (1.0 - value)
        c.line(cx, cy, cx + lround(math.cos(ang) * (r - 4)), cy - lround(math.sin(ang) * (r - 4)))
        disc(c, cx, cy, 2)
        c.font = self.f['4x6']
        c.text(cx - c.width(label) // 2, cy + 9, label)
        t = str(lround(value * 100))
        c.text(cx - c.width(t) // 2, cy + 16, t)

    def gauges(self, c, a):
        mt = min(1.0, math.sqrt(a[0] ** 2 + a[1] ** 2 + a[2] ** 2))
        mr = min(1.0, math.sqrt(a[3] ** 2 + a[4] ** 2 + a[5] ** 2))
        self.gauge(c, 61, 34, 20, mt, "PUSH")
        self.gauge(c, 105, 34, 20, mr, "TILT")

    def equalizer(self, c, a):
        for i in range(6):
            v = abs(a[i])
            self.peaks[i] = v if v > self.peaks[i] else (self.peaks[i] - 0.02 if self.peaks[i] > 0.02 else 0.0)
        bottom, h = 55, 52
        c.font = self.f['4x6']
        for i in range(6):
            x = 42 + i * 14
            bh = lround(abs(a[i]) * h)
            for y in range(0, bh, 3):
                c.hline(x, bottom - y - 1, 10)
            ph = lround(self.peaks[i] * h)
            if ph > 0:
                c.hline(x, bottom - ph - 1, 10)
                c.hline(x, bottom - ph - 2, 10)
            c.text(x + 5 - c.width(AXIS_LABELS[i]) // 2, 63, AXIS_LABELS[i])

    def minimal(self, c, mode, pct):
        num = str(pct)
        c.font = self.f['logiso32']
        nw = c.width(num)
        c.font = self.f['helvB14']
        pw = c.width("%")
        x, y = (128 - nw - pw - 2) // 2, 38
        c.font = self.f['logiso32']
        c.text(x, y, num)
        c.font = self.f['helvB14']
        c.text(x + nw + 2, y, "%")
        step_bars(c, 39, 62, 14, 18, 4, 4, mode)

    def frame(self, layout, a, mode=2, pct=100):
        c = sim.Canvas()
        if layout == "minimal":
            self.minimal(c, mode, pct)
            return c
        self.left_column(c, mode, pct)
        getattr(self, {"bars": "axis_rows", "cube": "cube", "joystick": "joystick", "graph": "graph", "horizon": "horizon",
                       "radar": "radar", "gauges": "gauges", "equalizer": "equalizer"}[layout])(c, a)
        return c


# ---------------- fast renderer (single-color white panel) ----------------
S, GAP, PAD = 4, 1, 12
WHITE, BG, BEZEL = (235, 245, 255), (6, 8, 10), (24, 26, 30)


def make_grid_mask():
    mask = Image.new('L', (128 * S, 64 * S), 255)
    px = mask.load()
    for y in range(64 * S):
        for x in range(128 * S):
            if x % S >= S - GAP or y % S >= S - GAP:
                px[x, y] = 0
    return mask


def render(c, mask, bg_img):
    small = Image.new('RGB', (128, 64), BG)
    sp = small.load()
    for y in range(64):
        row = c.buf[y]
        for x in range(128):
            if row[x]:
                sp[x, y] = WHITE
    big = small.resize((128 * S, 64 * S), Image.NEAREST)
    screen = Image.new('RGB', big.size, BG)
    screen.paste(big, (0, 0), mask)
    out = bg_img.copy()
    out.paste(screen, (PAD, PAD))
    return out.convert('P', palette=Image.ADAPTIVE, colors=8)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    sim.init(sys.argv[1])
    out_dir = sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    fonts = {
        'logiso38': sim.Font('u8g2_font_logisoso38_tn'),
        'logiso32': sim.Font('u8g2_font_logisoso32_tn'),
        'helvB14': sim.Font('u8g2_font_helvB14_tr'),
        '5x7': sim.Font('u8g2_font_5x7_tr'),
        '4x6': sim.Font('u8g2_font_4x6_tr'),
    }
    mask = make_grid_mask()
    bg_img = Image.new('RGB', (128 * S + 2 * PAD, 64 * S + 2 * PAD), BEZEL)
    motion = motion_frames()
    for layout in LAYOUTS:
        home = Home(fonts)
        frames = [render(home.frame(layout, a), mask, bg_img) for a in motion]
        path = os.path.join(out_dir, "home_%s.gif" % layout)
        frames[0].save(path, save_all=True, append_images=frames[1:], duration=1000 // FPS, loop=0, optimize=True)
        print("%s: %d frames, %d KB" % (path, len(frames), os.path.getsize(path) // 1024))


if __name__ == '__main__':
    main()
