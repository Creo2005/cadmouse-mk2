"""Render the round LCD screenshots / GIFs for the README on the PC.

Builds tools/round_sim/sim.cpp together with the real firmware drawing code (lib/round_display,
Arduino_GFX, U8g2 font data) using the Zig C++ toolchain from PyPI (`pip install ziglang`), runs
the scripted scenes and writes media/round/*.gif + *.png.

    python tools/render_round_media.py            # build + render
    python tools/render_round_media.py --no-build # reuse the last build

Needs the PlatformIO libraries of env RP2350_round (`pio run -e RP2350_round` once) and Pillow.
"""
import os
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIBS = os.path.join(ROOT, '.pio', 'libdeps', 'RP2350_round')
GFX = os.path.join(LIBS, 'GFX Library for Arduino', 'src')
CLIB = os.path.join(LIBS, 'U8g2', 'src', 'clib')
RD = os.path.join(ROOT, 'firmware', 'lib', 'round_display')
WORK = os.path.join(tempfile.gettempdir(), 'cadmouse_round_sim')
EXE = os.path.join(WORK, 'sim.exe' if os.name == 'nt' else 'sim')
OUT = os.path.join(ROOT, 'media', 'round')

W = 240
PAD = 6           # bezel around the circle
FRAME_MS = 40     # sim.cpp captures every 40 ms

# scene -> GIF file (None = only used for the contact sheets)
GIFS = {
    'boot': 'boot.gif',
    'menu': 'menu.gif',
    'calibration': 'calibration.gif',
    'speed': 'speed_modes.gif',
    'sleep_crt': 'sleep_crt.gif',
    'sleep_iris': 'sleep_iris.gif',
    'wallpaper_editor': 'wallpaper_editor.gif',
    'home_bars': 'home_bars.gif',
    'home_cube': 'home_cube.gif',
    'home_radar': 'home_radar.gif',
    'saver_tesseract': 'saver_tesseract.gif',
    'saver_snow': 'saver_snow.gif',
    'saver_matrix': 'saver_matrix.gif',
}
HOME = ['bars', 'cube', 'joystick', 'minimal', 'graph', 'horizon', 'radar', 'gauges', 'equalizer']
SAVERS = ['cube', 'stars', 'rain', 'life', 'lissajous', 'text', 'matrix', 'snow', 'eyes', 'tesseract']
WALLPAPERS = ['Aurora', 'Sunset', 'Ocean', 'Nebula', 'Pastel', 'Lava', 'Forest', 'Ripples', 'Silk', 'Prism']


def build():
    os.makedirs(WORK, exist_ok=True)
    cxx = [sys.executable, '-m', 'ziglang']
    fonts_o = os.path.join(WORK, 'u8g2_fonts.o')
    if not os.path.exists(fonts_o):
        subprocess.check_call(cxx + ['cc', '-c', '-O2', '-I', CLIB, os.path.join(CLIB, 'u8g2_fonts.c'), '-o', fonts_o])
    srcs = [os.path.join(ROOT, 'tools', 'round_sim', 'sim.cpp')]
    srcs += [os.path.join(RD, f) for f in ('round_display.cpp', 'round_gfx.cpp', 'round_home.cpp', 'round_saver.cpp',
                                           'round_fonts.cpp', 'round_doom.cpp', 'round_wallpaper.cpp')]
    srcs += [os.path.join(GFX, 'Arduino_GFX.cpp'), os.path.join(GFX, 'Arduino_G.cpp')]
    inc = ['tools/round_sim/stubs', 'firmware/include', 'firmware/lib/round_display', 'firmware/lib/oled_display',
           'firmware/lib/games']
    cmd = cxx + ['c++', '-std=gnu++17', '-O2', '-w', '-DDISPLAY_TYPE=2', '-DBOARD_RP2350']
    for i in inc:
        cmd += ['-I', os.path.join(ROOT, i)]
    cmd += ['-I', GFX] + srcs + [fonts_o, '-o', EXE]
    print('building the renderer ...')
    subprocess.check_call(cmd)


def load(scene):
    data = open(os.path.join(WORK, scene + '.rgb565'), 'rb').read()
    n = len(data) // (W * W * 2)
    frames = []
    for k in range(n):
        raw = data[k * W * W * 2:(k + 1) * W * W * 2]
        rgb = bytearray(W * W * 3)
        for i in range(W * W):
            v = raw[2 * i] | raw[2 * i + 1] << 8
            r, g, b = v >> 11, (v >> 5) & 63, v & 31
            rgb[3 * i] = (r << 3) | (r >> 2)
            rgb[3 * i + 1] = (g << 2) | (g >> 4)
            rgb[3 * i + 2] = (b << 3) | (b >> 2)
        frames.append(Image.frombytes('RGB', (W, W), bytes(rgb)))
    return frames


_MASK = None


def framed(img):
    """The panel as a round screen in a thin dark bezel, transparent outside."""
    global _MASK
    S = W + 2 * PAD
    if _MASK is None:
        big = Image.new('L', (S * 4, S * 4), 0)
        ImageDraw.Draw(big).ellipse((0, 0, S * 4 - 1, S * 4 - 1), fill=255)
        _MASK = big.resize((S, S), Image.LANCZOS)
    out = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    bezel = Image.new('RGBA', (S, S), (38, 40, 46, 255))
    out.paste(bezel, (0, 0), _MASK)
    m = Image.new('L', (W * 4, W * 4), 0)
    ImageDraw.Draw(m).ellipse((0, 0, W * 4 - 1, W * 4 - 1), fill=255)
    out.paste(img, (PAD, PAD), m.resize((W, W), Image.LANCZOS))
    return out


def save_gif(frames, path, step=1):
    """Consecutive equal frames are merged into one longer frame."""
    seq, dur = [], []
    for f in frames[::step]:
        if seq and f.tobytes() == seq[-1].tobytes():
            dur[-1] += FRAME_MS * step
        else:
            seq.append(f)
            dur.append(FRAME_MS * step)
    S = W + 2 * PAD
    pal = []
    for f in seq:
        rgba = framed(f)
        flat = Image.new('RGB', (S, S), (13, 17, 23))  # outside the circle: GitHub dark gray
        flat.paste(rgba, (0, 0), rgba)
        pal.append(flat.quantize(colors=255, method=Image.MEDIANCUT, dither=Image.NONE))
    pal[0].save(path, save_all=True, append_images=pal[1:], duration=dur, loop=0, optimize=True, disposal=1)
    print('%s: %d frames, %d KB' % (os.path.relpath(path, ROOT), len(pal), os.path.getsize(path) // 1024))


def sheet(images, cols, path, labels):
    S = W + 2 * PAD
    gap, lab = 14, 22
    rows = (len(images) + cols - 1) // cols
    out = Image.new('RGBA', (cols * S + (cols - 1) * gap, rows * (S + lab) + (rows - 1) * gap), (0, 0, 0, 0))
    d = ImageDraw.Draw(out)
    for i, (img, name) in enumerate(zip(images, labels)):
        x, y = (i % cols) * (S + gap), (i // cols) * (S + lab + gap)
        f = framed(img)
        out.paste(f, (x, y), f)
        w = d.textlength(name)
        d.text((x + (S - w) / 2, y + S + 5), name, fill=(140, 145, 160, 255))
    out.save(path, optimize=True)
    print('%s: %d KB' % (os.path.relpath(path, ROOT), os.path.getsize(path) // 1024))


def main():
    if '--no-build' not in sys.argv:
        build()
    os.makedirs(OUT, exist_ok=True)
    subprocess.check_call([EXE, WORK])
    for scene, name in GIFS.items():
        save_gif(load(scene), os.path.join(OUT, name), step=2 if scene.startswith(('saver_', 'home_', 'wallpaper_')) else 1)
    # contact sheets: one representative frame of every home view / screensaver
    homes = [load('home_' + v)[95] for v in HOME]
    sheet(homes, 3, os.path.join(OUT, 'home_views.png'), [v.capitalize() for v in HOME])
    savers = [load('saver_' + s)[140] for s in SAVERS]
    sheet(savers, 5, os.path.join(OUT, 'screensavers.png'), [s.capitalize() for s in SAVERS])
    # wallpapers: 10 per theme, 400 ms (10 captured frames) each
    # toasts: glass pills over wallpapers (600 ms = 15 captured frames each)
    frames = load('toasts')
    sheet([frames[i * 15 + 12] for i in range(4)], 4, os.path.join(OUT, 'toasts.png'),
          ['Nebula, dark', 'Prism, dark', 'Pastel, light', 'Ripples, light'])
    for scene, name in (('wallpapers', 'wallpapers.png'), ('wallpapers_light', 'wallpapers_light.png')):
        frames = load(scene)
        sheet([frames[i * 10 + 8] for i in range(len(WALLPAPERS))], 5, os.path.join(OUT, name), WALLPAPERS)
    menu = load('menu')
    framed(menu[85]).save(os.path.join(OUT, 'menu.png'), optimize=True)


if __name__ == '__main__':
    main()
