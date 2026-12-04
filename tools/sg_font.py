"""A TrueType font from a MAGES. glyph atlas (STEINS;GATE's FONT.PNG, or Committee of Zero's
redrawn one), for 3DVN's ui/<name>.ttf.

    build_font(atlas_png_bytes, charset, chars, out_path, family="SG")

The atlas is 64 cells a row; a cell holds one white, anti-aliased glyph, left-aligned on a
baseline at 37/48 of the cell. Each glyph needed (chars) is cut out, enlarged, traced with
potrace and drawn into a TrueType font with fontTools. Latin letters, digits and punctuation
come from the full-width cells the English script uses. Advance widths are measured from the
ink. Needs Pillow, fontTools and the potrace program. Nothing of the game is stored here.
"""
import io
import os
import re
import subprocess
import tempfile
import unicodedata

UPM = 1000
UP = 4                    # the glyphs are enlarged this much before tracing


def _cell_of(charset, ch):
    """the atlas cell for a character: its full-width form (what the English script uses), or itself"""
    if 0x21 <= ord(ch) <= 0x7E:
        wide = chr(ord(ch) + 0xFEE0)
        if wide in charset:
            return charset.index(wide)
    if ch in charset:
        return charset.index(ch)
    stand_in = {'"': "\u201d", "'": "\u2019"}.get(ch)    # no straight quotes in the atlas
    return charset.index(stand_in) if stand_in in charset else None


def _trace(image):
    """a 1-bit PIL image -> SVG path data and the potrace page height (potrace's own units)"""
    with tempfile.TemporaryDirectory() as tmp:
        pbm = os.path.join(tmp, "g.pbm")
        image.save(pbm)
        svg = subprocess.run(["potrace", "-s", "-o", "-", "--turdsize", "2", "--alphamax", "1.0", pbm],
                             check=True, capture_output=True).stdout.decode()
    paths = re.findall(r'<path d="([^"]+)"', svg)
    return " ".join(paths)


def build_font(atlas_png, charset, chars, out_path, family="SG"):
    from PIL import Image
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.transformPen import TransformPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.pens.cu2quPen import Cu2QuPen
    from fontTools.svgLib.path import parse_path

    atlas = Image.open(io.BytesIO(atlas_png)).convert("RGBA")
    cell = atlas.width // 64
    scale = UPM / cell                       # font units per atlas pixel
    baseline = cell * 37 / 48
    ascent, descent = round(baseline * scale), round((cell - baseline) * scale)

    order, glyphs, cmap, advances = [".notdef", "space"], {}, {32: "space"}, {}
    pen = TTGlyphPen(None)
    glyphs[".notdef"] = pen.glyph()
    glyphs["space"] = TTGlyphPen(None).glyph()
    advances[".notdef"] = (round(cell * 0.5 * scale), 0)
    advances["space"] = (round(cell * 0.28 * scale), 0)

    wanted = sorted(set(c for c in chars if c.isprintable() and not c.isspace()) |
                    set(chr(c) for c in range(0x21, 0x7F)))
    for ch in wanted:
        index = _cell_of(charset, unicodedata.normalize("NFC", ch))
        if index is None:
            continue
        x, y = (index % 64) * cell, (index // 64) * cell
        alpha = atlas.crop((x, y, x + cell, y + cell)).getchannel("A")
        # bleed from a neighbouring cell (a descender touching the edge): a separate run of ink
        # columns that touches the cell's left or right edge is cut away (an ellipsis's dots stay)
        inked = [c for c in range(cell) if alpha.crop((c, 0, c + 1, cell)).getextrema()[1] > 40]
        if not inked:
            continue
        runs, gap = [[inked[0]]], max(3, cell // 8)
        for c in inked[1:]:
            if c - runs[-1][-1] > gap:
                runs.append([c])
            else:
                runs[-1].append(c)
        if len(runs) > 1:
            for run in runs:
                if run[-1] >= cell - 2 or run[0] <= 1:
                    alpha.paste(0, (run[0], 0, run[-1] + 1, cell))
        box = alpha.getbbox()
        if box is None:
            continue
        big = alpha.resize((cell * UP, cell * UP), Image.LANCZOS).point(lambda v: 0 if v >= 110 else 255, "1")
        data = _trace(big)
        name = f"uni{ord(ch):04X}"
        pen = TTGlyphPen(None)
        # potrace's SVG: units of 0.1 pixel of the enlarged cell, y up from the cell's bottom
        k = scale / UP / 10.0
        transform = TransformPen(Cu2QuPen(pen, 1.0, reverse_direction=True),
                                 (k, 0, 0, k, 0, -(cell - baseline) * scale))
        parse_path(data, transform)
        glyphs[name] = pen.glyph()
        order.append(name)
        cmap[ord(ch)] = name
        right = box[2] + max(1, cell * 0.03)
        advances[name] = (round(right * scale), 0)

    fb = FontBuilder(UPM, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics(advances)
    fb.setupHorizontalHeader(ascent=ascent, descent=-descent)
    fb.setupNameTable({"familyName": family, "styleName": "Regular"})
    fb.setupOS2(sTypoAscender=ascent, sTypoDescender=-descent, usWinAscent=ascent, usWinDescent=descent)
    fb.setupPost()
    fb.save(out_path)
    return len(cmap)
