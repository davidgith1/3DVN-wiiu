#!/usr/bin/env python3
"""The smooth font for English NScripter games (3DVN's `font smooth`; build_linux.sh runs this).

From M PLUS 1 Code (SIL OFL 1.1, no reserved font name; a monospaced font whose Latin is
half-width, the same cell as NScripter's 1-byte text) it makes a static TTF that replaces a game's
default.ttf without changing the layout:

- the weight instance (default 400) of the variable font; layout tables dropped (ONScripter draws
  glyph by glyph from the cmap);
- vertical metrics as the fonts these games ship (Sazanami Gothic: ascent 0.995 em, descent
  0.203 em, no line gap), so ONScripter puts the baseline where the game's font had it;
- what Tsukihime's default.ttf (mirror moon's English patch) draws differently from plain ASCII:
  '|' is its ellipsis (the script writes "Wha||" for "Wha……") -> the font's half-width "…";
  '-' fills its cell so that runs ("to----she", the script's dashes) join into one line, as
  they do in default.ttf -> the font's em dash, which is a whole cell wide at hyphen height;
- U+25A0 / U+25A1 (■ □: Tsukihime's save / load headings), which M PLUS 1 Code lacks, as plain
  full-width squares;
- anti-aliased at every size (gasp).

Usage: make_font.py MPLUS1Code[wght].ttf OUT.ttf [WEIGHT]
"""
import sys

from fontTools import subset
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont, newTable
from fontTools.varLib import instancer

FAMILY = "M PLUS 1 Code NS"   # renamed: a modified version (the OFL allows the name; no RFN)


def square(font, name, filled):
    """A full-width square, as Japanese fonts draw ■ / □, as tall as the capitals (on the baseline)."""
    pen = TTGlyphPen(None)
    left, right, bottom, top = 135, 865, 0, 730
    pen.moveTo((left, bottom)); pen.lineTo((left, top)); pen.lineTo((right, top))
    pen.lineTo((right, bottom)); pen.closePath()
    if not filled:   # the inner contour, the other way round
        w = 70
        pen.moveTo((left + w, bottom + w)); pen.lineTo((right - w, bottom + w))
        pen.lineTo((right - w, top - w)); pen.lineTo((left + w, top - w)); pen.closePath()
    font["glyf"][name] = pen.glyph()
    font["glyf"][name].recalcBounds(font["glyf"])
    font["hmtx"][name] = (1000, left)


def main():
    source, out = sys.argv[1], sys.argv[2]
    weight = float(sys.argv[3]) if len(sys.argv) > 3 else 400
    font = instancer.instantiateVariableFont(TTFont(source), {"wght": weight})

    options = subset.Options()   # every character; no OpenType layout, no vertical metrics
    options.unicodes = "*"
    options.layout_features = []
    options.drop_tables += ["GSUB", "GPOS", "GDEF", "BASE", "STAT", "vhea", "vmtx", "DSIG"]
    options.name_IDs = ["*"]
    options.notdef_outline = True
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=font.getBestCmap().keys())
    subsetter.subset(font)

    order = font.getGlyphOrder()
    for name, filled, code in (("uni25A0", True, 0x25A0), ("uni25A1", False, 0x25A1)):
        if code in font.getBestCmap():
            continue
        order.append(name)
        font.setGlyphOrder(order)
        square(font, name, filled)
    cmap = font.getBestCmap()
    remap = {0x7C: cmap[0x2026], 0x2D: cmap[0x2014], 0x25A0: "uni25A0", 0x25A1: "uni25A1"}
    for table in font["cmap"].tables:
        if table.isUnicode():
            table.cmap.update(remap)

    upm = font["head"].unitsPerEm
    ascent, descent = round(upm * 1019 / 1024), round(upm * 208 / 1024)
    hhea, os2 = font["hhea"], font["OS/2"]
    hhea.ascent, hhea.descent, hhea.lineGap = ascent, -descent, 0
    os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap = ascent, -descent, 0
    os2.usWinAscent, os2.usWinDescent = ascent, descent
    gasp = newTable("gasp")   # smoothed (grey, symmetric) at every size: default.ttf is not below 22 px
    gasp.version, gasp.gaspRange = 1, {0xFFFF: 0x0F}
    font["gasp"] = gasp

    names = font["name"]
    style = "Regular" if weight == 400 else str(int(weight))
    for record in list(names.names):
        if record.nameID in (1, 4, 16):
            names.setName(FAMILY if record.nameID != 4 else f"{FAMILY} {style}", record.nameID,
                          record.platformID, record.platEncID, record.langID)
        elif record.nameID in (3, 6):
            names.setName(FAMILY.replace(" ", "") + "-" + style, record.nameID,
                          record.platformID, record.platEncID, record.langID)
    names.setName("Modified by 3DVN (platform/onscripter/make_font.py) from M PLUS 1 Code: "
                  "'|' drawn as an ellipsis, '-' as a whole-cell dash, NScripter metrics.",
                  10, 3, 1, 0x409)
    font.save(out)


if __name__ == "__main__":
    main()
