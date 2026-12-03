"""Generate the anti-aliased fonts of the round LCD (firmware/lib/round_display/round_fonts.cpp).

Each U8g2 font the round UI uses gets a smooth twin rendered from DejaVu Sans (free license,
shipped with matplotlib): same glyph set, cap height matched to the U8g2 font, narrowed when
DejaVu is wider (logisoso digits are condensed). 4 bits of coverage per pixel, glyphs cropped to
their ink. rgfx::text() picks the twin by the U8g2 font pointer, so call sites stay unchanged.

usage: python tools/gen_round_fonts.py <u8g2_fonts.c> [preview.png]
  u8g2_fonts.c = .pio/libdeps/RP2350_round/U8g2/src/clib/u8g2_fonts.c
"""
import os
import sys

import matplotlib
from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import oled_sim  # noqa: E402  (U8g2 font decoder)

TTF_DIR = os.path.join(os.path.dirname(matplotlib.__file__), 'mpl-data', 'fonts', 'ttf')
REGULAR = os.path.join(TTF_DIR, 'DejaVuSans.ttf')
BOLD = os.path.join(TTF_DIR, 'DejaVuSans-Bold.ttf')
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'firmware', 'lib', 'round_display', 'round_fonts.cpp')

S = 8  # supersampling

# (u8g2 name, ttf, reference glyph for the height, gamma applied to the coverage)
FONTS = [
    ('u8g2_font_6x12_t_cyrillic', REGULAR, 'H', 0.80),
    ('u8g2_font_7x13_t_cyrillic', REGULAR, 'H', 0.80),
    ('u8g2_font_9x15_t_cyrillic', REGULAR, 'H', 0.85),
    ('u8g2_font_10x20_t_cyrillic', REGULAR, 'H', 0.90),
    ('u8g2_font_inr24_t_cyrillic', REGULAR, 'H', 0.95),
    ('u8g2_font_logisoso20_tr', REGULAR, '0', 0.95),
    ('u8g2_font_logisoso32_tn', REGULAR, '0', 1.0),
    ('u8g2_font_logisoso32_tr', REGULAR, '0', 1.0),
    ('u8g2_font_logisoso42_tn', REGULAR, '0', 1.0),
    ('u8g2_font_logisoso58_tn', REGULAR, '0', 1.0),
]

CANDIDATES = list(range(0x20, 0x100)) + list(range(0x400, 0x460)) + list(range(0x2010, 0x2040))
DIGITS = '0123456789'
SAMPLE = 'abcdefghijklmnopqrstuvwxyzабвгдежзийклмнопрстуфхцчшщюя'


def u8g2_glyphs(font, is_unicode):
    out = {}
    for cp in CANDIDATES:
        if cp > 255 and not is_unicode:
            break
        try:
            g = font.glyph(cp)
        except Exception:
            g = None
        if g is not None:
            out[cp] = g
    return out


def render_font(name, ttf, ref, gamma):
    uf = oled_sim.Font(name)
    glyphs = u8g2_glyphs(uf, name.endswith('cyrillic'))
    cap_u8 = glyphs[ord(ref)][1]
    cmap = TTFont(ttf).getBestCmap()

    # Size: cap height of the reference glyph matches the U8g2 font
    probe = ImageFont.truetype(ttf, 1000)
    bb = probe.getbbox(ref, anchor='ls')
    cap_em = (bb[3] - bb[1]) / 1000.0
    size = cap_u8 / cap_em

    # Narrow when DejaVu is wider than the U8g2 font (sample of the glyphs both have)
    fnt = ImageFont.truetype(ttf, round(size * S))
    sample = [c for c in (DIGITS if ref == '0' else SAMPLE) if ord(c) in glyphs and ord(c) in cmap]
    u8w = sum(glyphs[ord(c)][4] for c in sample)
    djw = sum(fnt.getlength(c) / S for c in sample)
    sx = min(1.0, u8w / djw)
    sx = max(sx, 0.72)

    entries = []
    for cp, g in sorted(glyphs.items()):
        ch = chr(cp)
        adv = max(1, round(fnt.getlength(ch) * sx / S)) if cp in cmap else g[4]
        if cp not in cmap or ch.isspace():
            entries.append((cp, 0, 0, 0, 0, adv, b''))
            continue
        pad = 4
        box = fnt.getbbox(ch, anchor='ls')
        # High-res canvas with the origin on an output-pixel boundary
        ox_out = pad + max(0, -int(box[0] * sx / S) + 1)
        oy_out = pad + int(-box[1] / S) + 1
        w_out = ox_out + int(box[2] * sx / S) + pad + 2
        h_out = oy_out + int(box[3] / S) + pad + 2
        hr = Image.new('L', (int(round(w_out * S / sx)) + S, h_out * S), 0)
        ImageDraw.Draw(hr).text((ox_out * S / sx, oy_out * S), ch, font=fnt, fill=255, anchor='ls')
        lo = hr.resize((round(hr.width * sx / S), h_out), Image.BOX)
        px = lo.load()
        cov = [[0] * lo.width for _ in range(lo.height)]
        for y in range(lo.height):
            for x in range(lo.width):
                v = px[x, y] / 255.0
                cov[y][x] = round((v ** gamma) * 15) if v > 0 else 0
        xs = [x for y in range(lo.height) for x in range(lo.width) if cov[y][x]]
        ys = [y for y in range(lo.height) for x in range(lo.width) if cov[y][x]]
        if not xs:
            entries.append((cp, 0, 0, 0, 0, adv, b''))
            continue
        x0, x1, y0, y1 = min(xs), max(xs) + 1, min(ys), max(ys) + 1
        nib = [cov[y][x] for y in range(y0, y1) for x in range(x0, x1)]
        if len(nib) % 2:
            nib.append(0)
        data = bytes((nib[i] << 4) | nib[i + 1] for i in range(0, len(nib), 2))
        entries.append((cp, x1 - x0, y1 - y0, x0 - ox_out, y0 - oy_out, adv, data))
    ascent = -min(e[4] for e in entries if e[1])
    descent = max(e[4] + e[2] for e in entries if e[1])
    return {'name': name, 'entries': entries, 'size': size, 'sx': sx, 'ascent': ascent, 'descent': descent}


def write_cpp(fonts):
    lines = [
        '// Generated by tools/gen_round_fonts.py from DejaVu Sans (Bitstream Vera / DejaVu license,',
        '// free to use and redistribute) – do not edit. Anti-aliased twins of the U8g2 fonts used',
        '// by the round UI: 4-bit coverage, two pixels per byte (high nibble first), glyphs cropped.',
        '',
        '#include "round_fonts.h"',
        '#include "round_gfx.h" // the U8g2 font declarations',
        '',
        '#if ROUND_LCD_ENABLED',
        '',
        'namespace rgfx {',
    ]
    total = 0
    for i, f in enumerate(fonts):
        blob = bytearray()
        rows = []
        for cp, w, h, x, y, adv, data in f['entries']:
            rows.append(f'    {{0x{cp:04X}, {len(blob)}, {w}, {h}, {x}, {y}, {adv}}},')
            blob += data
        total += len(blob) + len(rows) * 12
        lines.append(f'// {f["name"]}: DejaVu {f["size"]:.1f} px, width x{f["sx"]:.2f}, {len(rows)} glyphs, {len(blob)} bytes')
        lines.append(f'static const uint8_t kBits{i}[] = {{')
        for j in range(0, len(blob), 24):
            lines.append('    ' + ','.join(str(b) for b in blob[j:j + 24]) + ',')
        lines.append('};')
        lines.append(f'static const AaGlyph kGlyphs{i}[] = {{')
        lines += rows
        lines.append('};')
        lines.append('')
    lines.append('const AaFont kAaFonts[] = {')
    for i, f in enumerate(fonts):
        lines.append(f'    {{{f["name"]}, kGlyphs{i}, kBits{i}, {len(f["entries"])}, {f["ascent"]}, {f["descent"]}}},')
    lines.append('};')
    lines.append(f'const int kAaFontCount = {len(fonts)};')
    lines.append('} // namespace rgfx')
    lines.append('')
    lines.append('#endif')
    open(OUT, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
    return total


def preview(fonts, path):
    texts = ['Швидкість 200% Калібрування', 'Speed Response Display 0123', 'ЄЇІ єїі 1234567890 %°±']
    img = Image.new('RGB', (520, sum(f['ascent'] + f['descent'] + 8 for f in fonts) + 10), (0, 0, 0))
    pix = img.load()
    y = 4
    for f in fonts:
        base = y + f['ascent']
        x = 4
        idx = {e[0]: e for e in f['entries']}
        for ch in texts[0] + '  ' + texts[2] if 'cyrillic' in f['name'] else '400% 0123456789 50%':
            e = idx.get(ord(ch))
            if not e:
                continue
            cp, w, h, gx, gy, adv, data = e
            for k in range(w * h):
                v = (data[k // 2] >> (4 if k % 2 == 0 else 0)) & 15
                px_, py_ = x + gx + k % w, base + gy + k // w
                if v and 0 <= px_ < img.width and 0 <= py_ < img.height:
                    c = v * 17
                    pix[px_, py_] = (c, c, c)
            x += adv
        y += f['ascent'] + f['descent'] + 8
    img = img.resize((img.width * 3, img.height * 3), Image.NEAREST)
    img.save(path)


def main():
    oled_sim.init(sys.argv[1])
    fonts = [render_font(*f) for f in FONTS]
    total = write_cpp(fonts)
    for f in fonts:
        print(f'{f["name"]}: size {f["size"]:.1f}, sx {f["sx"]:.2f}, ascent {f["ascent"]}, descent {f["descent"]}')
    print(f'~{total // 1024} KB flash -> {os.path.normpath(OUT)}')
    if len(sys.argv) > 2:
        preview(fonts, sys.argv[2])


if __name__ == '__main__':
    main()
