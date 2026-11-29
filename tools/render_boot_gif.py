"""Render the OLED boot animation to a GIF, mirroring drawBootFrame() in
firmware/lib/oled_display/oled_display.cpp.
Usage: python tools/render_boot_gif.py .pio/libdeps/RP2350/U8g2/src/clib/u8g2_fonts.c media/boot_animation.gif"""
import math
import sys

import oled_sim
from oled_sim import Canvas, Font, W, H, render, save_gif, draw_status

oled_sim.init(sys.argv[1])
OUT = sys.argv[2]
MODE = 3
GAIN = 1.0

helvB12 = Font('u8g2_font_helvB12_tr')
helvB10 = Font('u8g2_font_helvB10_tr')
small = Font('u8g2_font_6x12_t_cyrillic')
logiso = Font('u8g2_font_logisoso32_tn')
tiny = Font('u8g2_font_4x6_tr')

# ---------------- animation (mirror of drawBootFrame) ----------------
kAnimTop, kAnimBottom, kCubeExtent = 16, 63, 2.06
kFrame = 33
kZoomEnd, kMoveStart, kMoveEnd = 700, 1300, 2000
kTitleStart, kTitleEnd = 1700, 2300
kLineStart, kLineEnd = 2000, 2600
kSubStart, kSubEnd = 2300, 2800
kFadeOutStart, kTotal, kFadeIn = 3300, 3600, 400


def progress(t, a, b):
    if t <= a:
        return 0.0
    if t >= b:
        return 1.0
    return (t - a) / (b - a)


def ease_out_cubic(p):
    return 1 - (1 - p) ** 3


def ease_in_out(p):
    return 4 * p ** 3 if p < 0.5 else 1 - (-2 * p + 2) ** 3 / 2


def cround(v):
    return int(math.floor(v + 0.5)) if v >= 0 else -int(math.floor(-v + 0.5))


def project(cx, cy, size, a, b):
    ca, sa, cb, sb = math.cos(a), math.sin(a), math.cos(b), math.sin(b)
    d = 3.2
    xs, ys = [], []
    for i in range(8):
        x = 1 if i & 1 else -1
        y = 1 if i & 2 else -1
        z = 1 if i & 4 else -1
        x1 = x * ca + z * sa
        z1 = -x * sa + z * ca
        y2 = y * cb - z1 * sb
        z2 = y * sb + z1 * cb
        k = d / (z2 + d)
        xs.append(cround(cx + x1 * size * k))
        ys.append(cround(cy + y2 * size * k))
    return xs, ys


def edges(c, xs, ys):
    for i in range(8):
        for bit in (1, 2, 4):
            j = i | bit
            if j != i:
                c.line(xs[i], ys[i], xs[j], ys[j])


def boot_frame(t):
    c = Canvas()
    ts = t * 0.001
    zoom = ease_out_cubic(progress(t, 0, kZoomEnd))
    move = ease_in_out(progress(t, kMoveStart, kMoveEnd))
    kCy = (kAnimTop + kAnimBottom) / 2
    big = ((kAnimBottom - kAnimTop) / 2 - 1) / kCubeExtent
    sm = 18 / kCubeExtent
    cx = 64 + (20 - 64) * move
    size = (big + (sm - big) * move) * zoom
    if size > 0.5:
        ox, oy = project(cx, kCy, size, ts * 1.6, ts * 1.1 + 0.5)
        ix, iy = project(cx, kCy, size * 0.45, -ts * 2.2, -ts * 1.4)
        edges(c, ox, oy)
        edges(c, ix, iy)
        for i in range(8):
            c.line(ox[i], oy[i], ix[i], iy[i])
    kTextX = 41
    tp = ease_out_cubic(progress(t, kTitleStart, kTitleEnd))
    if tp > 0:
        c.font = helvB12
        if c.width("CAD Mouse") > 127 - kTextX:
            c.font = helvB10
        w = c.width("CAD Mouse")
        x = kTextX + (127 - kTextX - w) // 2
        c.clip = (x, kAnimTop, x + int(w * tp) + 1, 63)
        c.text(x, 36, "CAD Mouse")
        c.clip = (0, 0, W - 1, H - 1)
    lp = ease_out_cubic(progress(t, kLineStart, kLineEnd))
    if lp > 0:
        mid = (kTextX + 127) // 2
        half = int((127 - kTextX) // 2 * lp)
        c.hline(mid - half, 41, half * 2)
    sp = progress(t, kSubStart, kSubEnd)
    if sp > 0:
        sub = "MK2 / 6DoF"
        n = int(len(sub) * sp + 0.5)
        c.font = small
        w = c.width(sub)
        x = kTextX + (127 - kTextX - w) // 2
        c.text(x, 56, sub[:n])
        if sp < 1 and ((t // 150) & 1) == 0:
            c.box(x + c.width(sub[:n]) + 1, 48, 5, 9)
    bright = 1.0
    if t >= kFadeOutStart:
        bright = 1 - progress(t, kFadeOutStart, kTotal)
    return c, bright


def status_frame():
    return draw_status(Canvas(), small, logiso, tiny, MODE, GAIN)


frames, durations = [], []
blank = Canvas()
frames.append(render(blank, 1))
durations.append(500)
t = 0
while t < kTotal:
    c, b = boot_frame(t)
    frames.append(render(c, b))
    durations.append(kFrame)
    t += kFrame
st = status_frame()
t = 0
while t < kFadeIn:
    frames.append(render(st, t / kFadeIn))
    durations.append(kFrame)
    t += kFrame
frames.append(render(st, 1))
durations.append(2000)

save_gif(OUT, frames, durations)
print(OUT, len(frames), 'frames')
