#!/usr/bin/env python3
"""NScripter / ONScripter game files: archives (.sar, .nsa), the script (nscript.dat, 0.txt)
and saves (saveN.dat, gloval.sav). Shared by import_tsukihime.py.

Archives:
  .sar   big-endian: count (u16), data offset (u32), then per file: name (NUL-terminated,
         Shift-JIS), offset (u32), size (u32). No compression (".nbz" files are bzip2 with a
         4-byte size in front).
  .nsa   the same with a compression byte and two sizes per file: type (u8: 0 none, 1 SPB
         image, 2 LZSS, 4 NBZ), offset, compressed size, original size.
"""

import bz2
import os
import struct


class Entry:
    def __init__(self, archive, name, kind, offset, size, original):
        self.archive, self.name, self.kind = archive, name, kind
        self.offset, self.size, self.original = offset, size, original

    def read(self):
        with open(self.archive.path, "rb") as handle:
            handle.seek(self.archive.base + self.offset)
            data = handle.read(self.size)
        if self.kind == 0:
            return data
        if self.kind == 1:
            return decode_spb(data)
        if self.kind == 2:
            return decode_lzss(data, self.original)
        if self.kind == 4:
            return bz2.decompress(data[4:])
        raise ValueError("%s: compression %d not supported" % (self.name, self.kind))


class Archive:
    def __init__(self, path):
        self.path = path
        self.entries = []
        nsa = path.lower().endswith(".nsa")
        with open(path, "rb") as handle:
            count, self.base = struct.unpack(">HI", handle.read(6))
            for _ in range(count):
                raw = bytearray()
                while True:
                    byte = handle.read(1)
                    if not byte or byte == b"\0":
                        break
                    raw += byte
                name = raw.decode("cp932").replace("\\", "/")
                if nsa:
                    kind, offset, size, original = struct.unpack(">BIII", handle.read(13))
                else:
                    offset, size = struct.unpack(">II", handle.read(8))
                    kind, original = (4 if name.lower().endswith(".nbz") else 0), size
                self.entries.append(Entry(self, name, kind, offset, size, original))


def open_game(folder):
    """{lowercase path: Entry} for every file in the game's archives, the later archives
    winning (arc1.nsa patches arc.nsa, which patches arc.sar), as ONScripter reads them."""
    files = {}
    names = sorted(os.listdir(folder), key=str.lower)
    order = [n for n in names if n.lower() == "arc.sar"]
    order += [n for n in names if n.lower().endswith(".sar") and n.lower() != "arc.sar"]
    order += [n for n in names if n.lower() == "arc.nsa"]
    order += sorted((n for n in names if n.lower().startswith("arc") and n.lower().endswith(".nsa")
                     and n.lower() != "arc.nsa"), key=lambda n: (len(n), n.lower()))
    for name in order:
        for entry in Archive(os.path.join(folder, name)).entries:
            files[entry.name.lower()] = entry
    return files


# ---- compression ---------------------------------------------------------------------------

class _Bits:
    def __init__(self, data, start=0):
        self.data, self.pos, self.mask, self.byte = data, start, 0, 0

    def get(self, n):
        value = 0
        for _ in range(n):
            if self.mask == 0:
                if self.pos >= len(self.data):
                    return -1
                self.byte = self.data[self.pos]
                self.pos += 1
                self.mask = 0x80
            value = (value << 1) | (1 if self.byte & self.mask else 0)
            self.mask >>= 1
        return value


def decode_lzss(data, length):
    out = bytearray()
    ring = bytearray(256)
    r = 256 - 17
    bits = _Bits(data)
    while len(out) < length:
        flag = bits.get(1)
        if flag < 0:
            break
        if flag:
            c = bits.get(8)
            if c < 0:
                break
            out.append(c)
            ring[r] = c
            r = (r + 1) & 255
        else:
            i, j = bits.get(8), bits.get(4)
            if i < 0 or j < 0:
                break
            for k in range(j + 2):
                if len(out) >= length:
                    break
                c = ring[(i + k) & 255]
                out.append(c)
                ring[r] = c
                r = (r + 1) & 255
    return bytes(out)


def decode_spb(data):
    """SPB image -> a 24-bit BMP file."""
    width, height = struct.unpack(">HH", data[:4])
    bits = _Bits(data, 4)
    pad = (4 - (width * 3) % 4) % 4
    row = width * 3 + pad
    size = row * height + 54
    out = bytearray(size)
    out[0:2] = b"BM"
    struct.pack_into("<I", out, 2, size)
    out[10] = 54
    out[14] = 40
    struct.pack_into("<iiHH", out, 18, width, height, 1, 24)
    struct.pack_into("<I", out, 34, size - 54)
    total = width * height
    for ch in range(3):
        channel = [0] * total
        count = 0
        c = bits.get(8)
        channel[0] = c
        count = 1
        while count < total:
            n = bits.get(3)
            if n == 0:
                for _ in range(4):
                    if count < total:
                        channel[count] = c
                    count += 1
                continue
            m = bits.get(1) + 1 if n == 7 else n + 2
            for _ in range(4):
                if m == 8:
                    c = bits.get(8)
                else:
                    k = bits.get(m)
                    c = (c + (k >> 1) + 1) if k & 1 else (c - (k >> 1))
                    c &= 255
                if count < total:
                    channel[count] = c
                count += 1
        base = 54 + row * (height - 1) + ch
        index = 0
        for y in range(height):
            start = base - row * y
            if y & 1:
                right = start + (width - 1) * 3
                for x in range(width):
                    out[right - x * 3] = channel[index]
                    index += 1
            else:
                for x in range(width):
                    out[start + x * 3] = channel[index]
                    index += 1
    return bytes(out)


# ---- script --------------------------------------------------------------------------------

def read_script(folder):
    """The game's script as text (nscript.dat is the script XORed with 0x84; 0.txt plain)."""
    path = os.path.join(folder, "nscript.dat")
    if os.path.exists(path):
        data = bytes(b ^ 0x84 for b in open(path, "rb").read())
    else:
        data = open(os.path.join(folder, "0.txt"), "rb").read()
    return data.decode("cp932", "replace").replace("\r\n", "\n")


# ---- saves (ONScripter-EN, save file version 2.6) ----------------------------------------

class _Reader:
    def __init__(self, data, pos=0):
        self.data, self.pos = data, pos

    def int(self):
        value = struct.unpack_from("<i", self.data, self.pos)[0]
        self.pos += 4
        return value

    def char(self):
        value = self.data[self.pos]
        self.pos += 1
        return value

    def str(self):
        end = self.data.index(b"\0", self.pos)
        value = self.data[self.pos:end].decode("cp932", "replace")
        self.pos = end + 1
        return value


class Save:
    """What a saveN.dat holds that a converter needs: the scene, variables 0..199, the call
    stack (byte offsets of the return points), the text pages and where it stopped."""


def read_save(path, global_border=200, sprites=1000, sprites2=256, params=100):
    data = open(path, "rb").read()
    if data[:3] != b"ONS":
        raise ValueError("%s: not an ONScripter save" % path)
    version = data[3] * 100 + data[4]
    if version not in (206, 208):       # ONScripter-EN 2.6, Ogapee ONScripter 2.8: same fields
        raise ValueError("%s: save version %d.%d not supported" % (path, data[3], data[4]))
    r = _Reader(data, 5)
    s = Save()
    for _ in range(5):
        r.int()
    for _ in range(3):
        r.int()                     # text colour
    r.str(); r.str()                # cursors
    r.int(); r.int(); r.str()       # window effect
    for _ in range(8):
        r.int()                     # text position, size, pitch
    for _ in range(4):
        r.char()                    # window colour, transparency
    r.int()                         # wait time
    for _ in range(4):
        r.int()                     # window rectangle
    r.str()                         # window image
    for _ in range(6):
        r.int()                     # cursor positions
    s.bg = r.str()
    s.tachi = [r.str() for _ in range(3)]        # l, c, r
    s.tachi_x = [r.int() for _ in range(3)]
    s.tachi_y = [r.int() for _ in range(3)]
    for _ in range(6):
        r.int()
    s.sprites = []
    for _ in range(sprites):
        name = r.str()
        x, y, visible, cell, trans = r.int(), r.int(), r.int(), r.int(), r.int()
        s.sprites.append((name, x, y, visible))
    s.nums, s.strs = [], []
    for _ in range(global_border):
        s.nums.append(r.int())
        s.strs.append(r.str())
    nest = r.int()
    s.returns = []
    i = 0
    while i < nest:
        value = r.int()
        if value >= 0:
            s.returns.append(value)
            i += 1
        else:                       # a for loop: var, to, step were before it
            i += 1
    s.monocro = r.int()
    s.monocro_colour = [r.int() for _ in range(3)][::-1]
    r.int()                         # nega
    r.str()                         # midi
    s.wave = r.str()
    s.cd_track = r.int()
    for _ in range(5):
        r.int()
    s.music = r.str()
    r.int(); r.int()
    for _ in range(params):
        r.int(); r.int(); r.int(); r.int(); r.int(); r.int(); r.int()
    for _ in range(params):
        r.int(); r.int(); r.int(); r.int(); r.int(); r.int()
    r.int(); r.int(); r.int(); r.str()
    # array variables: none in Tsukihime
    r.int(); r.char(); r.char(); r.char(); r.char()
    r.str(); r.str()
    r.int(); r.int(); r.int(); r.str()
    r.int()
    for _ in range(sprites2):
        r.str()
        for _ in range(8):
            r.int()
    for _ in range(7):
        r.int()
    r.char()
    r.int()
    for _ in range(3):
        r.int()
    r.int()
    pages = r.int()
    s.pages = [r.str() for _ in range(pages)]
    tags = r.int()
    for _ in range(tags):
        r.str()
    # where it stopped (some saves have more data after it: not needed)
    s.line = r.int()
    s.colons = r.int()
    return s


def read_globals(path, border=200, count=4096):
    """gloval.sav: numbers and strings of variables border..count-1."""
    r = _Reader(open(path, "rb").read())
    nums = {}
    for number in range(border, count):
        if r.pos >= len(r.data):
            break
        nums[number] = r.int()
        r.str()
    return nums
