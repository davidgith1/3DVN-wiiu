#!/usr/bin/env python3
"""STEINS;GATE (Steam) SC3 disassembler with full expressions, for following the story's flow
(MAIN00's chapter order, the route branches and the phone triggers that pick them).

    python3 tools/sg_flow.py --steam "STEINS;GATE folder" SCRIPT [--patch SGPatch.zip] [--text]

Prints SCRIPT (e.g. MAIN00) block by block: each instruction with its arguments, expressions
written out (W[n] = ScrWork[n], F[n] = flag n, T[n] = thread work n). Messages are shown by
string number only, unless --text (then their text too: for your own reading, not to share).
Expressions follow Impacto's parser (src/vm/expression.cpp, ISC licence)."""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sg_sc3 as SC3   # noqa: E402

BINARY = {0x01: "*", 0x02: "/", 0x03: "+", 0x04: "-", 0x05: "%", 0x06: "<<", 0x07: ">>",
          0x08: "&", 0x09: "^", 0x0A: "|", 0x0C: "==", 0x0D: "!=", 0x0E: "<=", 0x0F: ">=",
          0x10: "<", 0x11: ">", 0x14: "=", 0x15: "*=", 0x16: "/=", 0x17: "+=", 0x18: "-=",
          0x19: "%=", 0x1A: "<<=", 0x1B: ">>=", 0x1C: "&=", 0x1D: "|=", 0x1E: "^="}
UNARY = {0x0B: "~", 0x28: "W", 0x29: "F", 0x2B: "label", 0x2D: "T", 0x33: "rand"}
TWO = {0x2A: "data", 0x2C: "farlabel"}


def tokens(d, i):
    """(type, value, precedence) tokens of the expression at i, and the offset after it"""
    out = []
    while d[i] != 0:
        b = d[i]
        if b < 0x80:
            out.append((b, 0, d[i + 1]))
            i += 2
            continue
        t = b & 0x60
        if t == 0:
            v, n = b & 0x1F, 1
            if b & 0x10:
                v |= ~0x1F
        elif t == 0x20:
            v, n = ((b & 0x1F) << 8) + d[i + 1], 2
            if b & 0x10:
                v |= ~0x1FFF
        elif t == 0x40:
            v, n = ((b & 0x1F) << 16) + (d[i + 2] << 8) + d[i + 1], 3
            if b & 0x10:
                v |= ~0x1FFFFF
        else:
            v, n = struct.unpack("<i", d[i + 1:i + 5])[0], 5
        out.append((0xFF, v, d[i + n]))
        i += n + 1
    return out, i + 1


class Parser:
    """Impacto's precedence parser, building text instead of a tree"""

    def __init__(self, toks):
        self.t, self.k = toks, 0

    def term(self):
        if self.k >= len(self.t):
            return None
        typ, val, prec = self.t[self.k]
        self.k += 1
        if typ == 0xFF:
            return str(val)
        if typ in UNARY:
            inner = self.sub(prec + 1)
            return f"~{inner}" if typ == 0x0B else f"{UNARY[typ]}[{inner}]"
        if typ in TWO:
            a = self.sub(prec + 1)
            b = self.sub(prec + 1)
            return f"{TWO[typ]}({a},{b})"
        if typ == 0x14 and self.k < len(self.t):   # "=43": a lone value
            self.k += 1
            return str(self.t[self.k - 1][1])
        return f"?{typ:02x}"

    def sub(self, minp):
        left = self.term()
        if left is None:
            return "?"
        while self.k < len(self.t):
            typ, _, prec = self.t[self.k]
            if typ in (0x20, 0x21) and prec >= minp:
                self.k += 1
                left = f"{left}{'++' if typ == 0x20 else '--'}"
                continue
            if typ in BINARY and prec >= minp:
                self.k += 1
                right = self.sub(prec + 1)
                left = f"({left} {BINARY[typ]} {right})"
                continue
            break
        return left


def expr_text(d, i):
    toks, end = tokens(d, i)
    p = Parser(toks)
    text = p.sub(0) if toks else ""
    if text.startswith("(") and text.endswith(")") and p.k == len(toks):
        text = text[1:-1]
    return text, end


def _expr(self):
    text, self.i = expr_text(self.d, self.i)
    try:
        return int(text)
    except ValueError:
        return text


SC3.Reader.expr = _expr   # the layouts in sg_sc3 now read expressions as text


def labels_raw(d):
    """label number -> address (the table in the header, in order)"""
    first = struct.unpack("<I", d[4:8])[0]
    out, i = [], 12
    lowest = None
    while i + 4 <= first:
        a = struct.unpack("<I", d[i:i + 4])[0]
        if a == 0 or a >= len(d) or (lowest is not None and i >= lowest):
            break
        out.append(a)
        lowest = a if lowest is None else min(lowest, a)
        i += 4
    return out


def decode(d, i):
    g, op = d[i], d[i + 1]
    if g == 0xFE:
        text, end = expr_text(d, i + 1)
        return "expr", [text], end
    key = (g & 0x7F, op)
    if key not in SC3.OPS:
        raise SC3.Bad(f"unknown {key[0]:02x}:{key[1]:02x}")
    r = SC3.Reader(d, i + 2)
    args = SC3.OPS[key](r)
    return SC3.NAMES.get(key, f"op{key[0]:02x}{key[1]:02x}"), args, r.i


def disassemble(d):
    """{label: [(address, name, args)]}, decoded from each label to the next one"""
    labels = labels_raw(d)
    starts = sorted(set(labels))
    end_all = struct.unpack("<I", d[4:8])[0]
    out = {}
    for n, a in enumerate(labels):
        later = [s for s in starts if s > a]
        end = later[0] if later else end_all
        i, ops = a, []
        try:
            while i < end:
                j = i
                name, args, i = decode(d, i)
                ops.append((j, name, args))
        except (SC3.Bad, IndexError) as e:
            ops.append((i, "BAD", [str(e)]))
        out[n] = ops
    return out


def main():
    import import_steinsgate as I
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--steam", required=True)
    ap.add_argument("--patch")
    ap.add_argument("--text", action="store_true", help="also print message text (yours only)")
    ap.add_argument("script")
    a = ap.parse_args()
    steam = a.steam if os.path.basename(a.steam.rstrip("/")) == "USRDIR" else os.path.join(a.steam, "USRDIR")
    mpk = I.script_archive(steam, a.patch)
    name = a.script.upper()
    if not name.endswith(".SCX"):
        name += ".SCX"
    d = mpk.read(mpk.by_name[name])
    strings = I.string_table(d)
    for n, ops in disassemble(d).items():
        print(f"label {n}:")
        for addr, op, args in ops:
            line = f"  {addr:06x} {op} {', '.join(str(x) for x in args)}"
            if a.text and op == "InstMes" and isinstance(args[-1], int) and args[-1] < len(strings):
                line += "   " + I.decode_string(d, strings[args[-1]])[:80]
            print(line)


if __name__ == "__main__":
    main()
