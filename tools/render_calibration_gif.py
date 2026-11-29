"""Render the OLED calibration screens to GIFs, mirroring drawMenu(),
drawCalibration() and showCalibrationResult() in
firmware/lib/oled_display/oled_display.cpp (Ukrainian UI).
Usage: python tools/render_calibration_gif.py <u8g2_fonts.c> <out_flow.gif> <out_results.gif>"""
import sys

import oled_sim
from oled_sim import Canvas, Font, W, render, save_gif, circle, triangle, draw_status

oled_sim.init(sys.argv[1])
OUT_FLOW, OUT_RESULTS = sys.argv[2], sys.argv[3]

small = Font('u8g2_font_6x12_t_cyrillic')
medium = Font('u8g2_font_7x13_t_cyrillic')
logiso = Font('u8g2_font_logisoso32_tn')
tiny = Font('u8g2_font_4x6_tr')

FRAME = 33
SETTLE_MS = 750           # CALIBRATION_SETTLE_DELAY_MS
SAMPLES, SAMPLE_MS = 100, 20
COUNTDOWN_MS = 3000


class C(Canvas):
    """Canvas with u8g2's draw color (0 = clear) for inverted menu rows."""

    def __init__(self):
        super().__init__()
        self.color = 1

    def px(self, x, y, c=None):
        super().px(x, y, self.color if c is None else c)


def centered(c, text, baseline):
    c.text((128 - c.width(text)) // 2, baseline, text)


def menu_frame(cursor_items, cursor):
    """drawMenu(): title, 4 rows of 12 px, inverted selection, scroll bar."""
    labels = ["Калібрування", "Швидкість", "Світлодіоди", "Яскравість екр.", "Заставка", "Сон через", "Автозакриття", "Мова", "Вихід"]
    values = ["", "3", ">", "3", "Увімк.", "1 хв", "30 с", "Українська", ""]
    count = len(labels)
    c = C()
    c.font = small
    c.text(0, 10, "Налаштування")
    c.hline(0, 13, 128)
    rows, row_h, top = 4, 12, 15
    first = cursor - rows + 1 if cursor >= rows else 0
    for row in range(rows):
        i = first + row
        if i >= count:
            break
        y = top + row * row_h
        sel = i == cursor
        if sel:
            c.color = 1
            c.box(0, y, 122, row_h)
            c.color = 0
        c.text(2, y + 10, labels[i])
        if values[i]:
            c.text(120 - c.width(values[i]), y + 10, values[i])
        c.color = 1
    track = rows * row_h
    bar = track * rows // count
    pos = (track - bar) * first // (count - rows)
    for j in range(track):
        c.px(126, top + j)
    c.box(125, top + pos, 3, bar)
    return c


def draw_check(c, x, y):
    c.line(x, y + 3, x + 2, y + 5)
    c.line(x + 2, y + 5, x + 7, y)
    c.line(x, y + 2, x + 2, y + 4)
    c.line(x + 2, y + 4, x + 7, y - 1)


def calib_frame(stage, percent, cancel_hint):
    """drawCalibration()."""
    percent = min(percent, 100) // 5 * 5
    stages = ["Відпустіть ручку", "Збір даних", "Обчислення"]
    c = C()
    c.font = small
    c.text(0, 10, "Калібрування")
    step = "%d/3" % (stage + 1)
    c.text(128 - c.width(step), 10, step)
    c.hline(0, 13, 128)
    for i in range(3):
        y = 16 + i * 12
        if i < stage:
            draw_check(c, 2, y + 3)
        elif i == stage:
            triangle(c, 3, y + 2, 3, y + 10, 8, y + 6)
        else:
            circle(c, 5, y + 6, 2)
        c.text(14, y + 10, stages[i])
        if i == stage:
            c.hline(14, y + 11, c.width(stages[i]))
    if cancel_hint:
        c.box(0, 52, 128 * percent // 100, 2)
        centered(c, "Права: скасувати", 63)
    else:
        c.frame(0, 54, 128, 10)
        c.box(2, 56, 124 * percent // 100, 6)
    return c


RESULTS = {
    'SUCCESS': (True, "Збережено", ""),
    'SUCCESS_NOT_SAVED': (True, "Не збережено", "(до вимкнення)"),
    'FAILED_KEPT_PREVIOUS': (False, "Попередня", "залишилась"),
    'FAILED_NO_CALIBRATION': (False, "Немає", "калібрування"),
    'TIMEOUT': (False, "Немає даних", "від сенсорів"),
}


def result_frame(kind):
    """showCalibrationResult()."""
    ok, l1, l2 = RESULTS[kind]
    c = C()
    c.font = small
    c.text(0, 10, "Калібрування")
    c.hline(0, 13, 128)
    cx, cy, r = 18, 40, 14
    circle(c, cx, cy, r)
    circle(c, cx, cy, r - 1)
    for d in range(2):
        if ok:
            c.line(cx - 7, cy + d, cx - 2, cy + 5 + d)
            c.line(cx - 2, cy + 5 + d, cx + 7, cy - 5 + d)
        else:
            c.line(cx - 6 + d, cy - 6, cx + 6 + d, cy + 6)
            c.line(cx + 6 + d, cy - 6, cx - 6 + d, cy + 6)
    c.font = medium
    c.text(38, 31, "Успішно" if ok else "Помилка")
    c.font = small
    c.text(38, 46, l1)
    c.text(38, 58, l2)
    return c


def status_frame(mode=3):
    return draw_status(C(), small, logiso, tiny, mode, 1.0)


# ---------------- calibration flow (from the settings menu) ----------------
frames, durations = [], []


def add(canvas, ms):
    frames.append(render(canvas, 1))
    durations.append(ms)


add(menu_frame(None, 0), 1500)   # menu opens on "Калібрування" (first item), left button
t = 0
while t < COUNTDOWN_MS:          # stage 1: 3 s hands-off countdown (cancel possible)
    add(calib_frame(0, 100 - (COUNTDOWN_MS - t) * 100 // COUNTDOWN_MS, True), FRAME)
    t += FRAME
t = 0
while t < SETTLE_MS:             # knob settles
    add(calib_frame(0, t * 100 // SETTLE_MS, False), FRAME)
    t += FRAME
t = 0
while t < SAMPLES * SAMPLE_MS:   # stage 2: 100 samples at 20 ms
    add(calib_frame(1, (t // SAMPLE_MS) * 100 // SAMPLES, False), FRAME)
    t += FRAME
add(calib_frame(2, 100, False), 400)   # stage 3: fit
add(result_frame('SUCCESS'), 4000)      # result shown for 4 s
add(status_frame(), 1500)
save_gif(OUT_FLOW, frames, durations)
print(OUT_FLOW, len(frames), 'frames')

# ---------------- all possible results ----------------
frames, durations = [], []
for kind in RESULTS:
    add(result_frame(kind), 1800)
save_gif(OUT_RESULTS, frames, durations)
print(OUT_RESULTS, len(frames), 'frames')
