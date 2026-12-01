#!/usr/bin/env python3
"""Read KiriKiri XP3 archives in place: single files by name, without unpacking everything.

    import xp3
    archive = xp3.Archive("data.xp3")
    data = archive.read("scenario/g01.ks")        # bytes, decrypted and checked
    game = xp3.Game(STEAM_DIR)                    # a KiriKiri 2 game folder as installed
    data = game.read("g01.ks")                    # KiriKiri's lookup: patch2 > patch > data
    view = xp3.UnpackedView(STEAM_DIR)            # the files as gsenjou-tools/extract_steam.py lays them out
    view.listdir("data/scenario"), view.read("data/scenario/g01.ks")

usage: xp3.py ARCHIVE [NAME]         list an archive, or write one of its files to stdout
       xp3.py --check ARCHIVE ...    read every file of the archives (checksums)

The format (KiriKiri 2 / Z): an 11-byte signature, the index's offset (a version-2 header
points at 0x17, where a second offset is stored at 0x20), the file data, and the index,
usually zlib-compressed: "File" chunks, each with "info" (flags, sizes, the name in UTF-16),
"segm" (the data in segments, each stored or zlib-compressed) and "adlr" (the Adler-32
checksum of the plain file).

The Steam release of G-Senjou no Maou encrypts its archives (plugin/sys.tpm): every byte of
a file from offset 5 on is XORed with (adler32 >> 12) & 0xff, the adler32 being the file's
checksum from the index (of the plain file). Nothing is assumed per game: a file whose data
does not match its checksum is tried with this XOR, and must match then (else ValueError).

Text files (.ks, .tjs, ...) may be in KiriKiri's "FE FE" obfuscation: text() turns them into
a str (modes 0, 1 and 2).
"""
import os
import re
import struct
import sys
import threading
import zlib

MAGIC = b"XP3\r\n \n\x1a\x8b\x67\x01"
TEXT_EXTS = (".ks", ".tjs", ".txt", ".csv", ".ini", ".asd", ".func", ".sli")
IMAGE_EXTS = (".tlg", ".png", ".jpg", ".jpeg", ".bmp")


def adler32(data):
    return zlib.adler32(data) & 0xFFFFFFFF


def xor_tail(data, adler):
    """The Steam G-Senjou scheme (sys.tpm): bytes from offset 5 XORed with (adler >> 12) & 0xff."""
    key = (adler >> 12) & 0xFF
    if not key or len(data) <= 5:
        return bytes(data)
    table = bytes(b ^ key for b in range(256))
    return bytes(data[:5]) + bytes(data[5:]).translate(table)


class Entry:
    __slots__ = ("name", "flags", "size", "segments", "adler")

    def __init__(self, name, flags, size, segments, adler):
        self.name, self.flags, self.size, self.segments, self.adler = name, flags, size, segments, adler


def read_index(handle):
    handle.seek(0)
    if handle.read(11) != MAGIC:
        raise ValueError("not an XP3 archive")
    offset = struct.unpack("<Q", handle.read(8))[0]
    if offset == 0x17:   # version 2 header: the index offset is at 0x20
        handle.seek(0x20)
        offset = struct.unpack("<Q", handle.read(8))[0]
    while True:
        handle.seek(offset)
        flag = handle.read(1)[0]
        if flag & 0x80:   # continued at another offset
            offset = struct.unpack("<Q", handle.read(8))[0]
            continue
        break
    if flag & 7 == 1:
        packed, _size = struct.unpack("<QQ", handle.read(16))
        return zlib.decompress(handle.read(packed))
    size = struct.unpack("<Q", handle.read(8))[0]
    return handle.read(size)


def parse_index(index):
    pos = 0
    while pos + 12 <= len(index):
        tag = index[pos:pos + 4]
        size = struct.unpack_from("<Q", index, pos + 4)[0]
        body = index[pos + 12:pos + 12 + size]
        pos += 12 + size
        if tag != b"File":
            continue
        name, flags, length, segments, adler = None, 0, 0, [], None
        inner = 0
        while inner + 12 <= len(body):
            kind = body[inner:inner + 4]
            chunk_size = struct.unpack_from("<Q", body, inner + 4)[0]
            chunk = body[inner + 12:inner + 12 + chunk_size]
            inner += 12 + chunk_size
            if kind == b"info":
                flags, length, _packed, name_len = struct.unpack_from("<IQQH", chunk)
                name = chunk[22:22 + name_len * 2].decode("utf-16-le", "replace")
            elif kind == b"segm":
                segments = [struct.unpack_from("<IQQQ", chunk, i) for i in range(0, len(chunk) - 27, 28)]
            elif kind == b"adlr":
                adler = struct.unpack_from("<I", chunk)[0]
        if name is not None:
            yield Entry(name.replace("\\", "/"), flags, length, segments, adler)


class Archive:
    """One .xp3 file. read(name) by its name in the archive (case-insensitive); thread-safe."""

    def __init__(self, path):
        self.path = path
        self.handle = open(path, "rb")
        self.lock = threading.Lock()   # one file position: reads from several threads take turns
        self.entries = {}
        for entry in parse_index(read_index(self.handle)):
            self.entries.setdefault(entry.name.lower(), entry)

    def names(self):
        return [entry.name for entry in self.entries.values()]

    def entry(self, name):
        return self.entries.get(name.replace("\\", "/").lower())

    def __contains__(self, name):
        return self.entry(name) is not None

    def read(self, name):
        entry = self.entry(name)
        if entry is None:
            raise KeyError(name)
        return self.read_entry(entry)

    def read_entry(self, entry):
        parts = []
        for flags, start, _size, packed in entry.segments:
            with self.lock:
                self.handle.seek(start)
                raw = self.handle.read(packed)
            parts.append(zlib.decompress(raw) if flags & 7 else raw)
        data = b"".join(parts)
        if entry.adler is None or adler32(data) == entry.adler:
            return data
        plain = xor_tail(data, entry.adler)
        if adler32(plain) != entry.adler:
            raise ValueError(f"{self.path}: {entry.name}: checksum mismatch (unknown encryption?)")
        return plain

    def close(self):
        self.handle.close()


def text(data):
    """KiriKiri's obfuscated text ("FE FE mode FF FE ...") or plain text (UTF-16 with a byte
    order mark, UTF-8, else Shift_JIS), as a str."""
    if data[:2] == b"\xfe\xfe" and len(data) >= 5:
        mode, body = data[2], data[5:]
        if mode == 2:
            packed, _size = struct.unpack_from("<QQ", body)
            return zlib.decompress(body[16:16 + packed]).decode("utf-16le", "replace")
        units = struct.unpack("<%dH" % (len(body) // 2), body[:len(body) // 2 * 2])
        if mode == 1:
            units = [((u & 0xAAAA) >> 1) | ((u & 0x5555) << 1) for u in units]
        else:
            units = [u ^ (((u & 0xFE) << 8) ^ 1) if u >= 0x20 else u for u in units]
        return struct.pack("<%dH" % len(units), *units).decode("utf-16le", "replace")
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", "replace")
    try:
        return data.decode("utf-8-sig")
    except UnicodeDecodeError:
        return data.decode("cp932", "replace")


def _number(name):
    """patch.xp3 = 1, patch2.xp3 = 2, ...; evimage.xp3 = 1, evimage2.xp3 = 2"""
    digits = re.search(r"(\d*)\.xp3$", name, re.I).group(1)
    return int(digits) if digits else 1


def _find(folder, name):
    """name in folder, case-insensitively (None if not there)"""
    try:
        for found in os.listdir(folder):
            if found.lower() == name.lower():
                return os.path.join(folder, found)
    except OSError:
        pass
    return None


def _skip(name):
    # folders, and the "$$$ This is a protected archive $$$" notice entry
    return not name or name.endswith("/") or name.startswith("$$$") or len(name) > 200


class Game:
    """A KiriKiri 2 game folder as installed: data.xp3, patch.xp3, patch2.xp3 ... and arc/*.xp3.

    read(storage) finds a file as the game does: a patch archive's file of that name (the
    newest patch first; patches store files without folders), else data.xp3's by its path
    ("scenario/g01.ks"; a bare name is also looked up by its file name in data.xp3)."""

    def __init__(self, folder):
        self.folder = folder
        data = _find(folder, "data.xp3")
        if data is None:
            raise FileNotFoundError(f"{folder}: no data.xp3")
        self.data = Archive(data)
        names = sorted((n for n in os.listdir(folder) if re.fullmatch(r"patch\d*\.xp3", n, re.I)), key=_number)
        self.patches = [Archive(os.path.join(folder, n)) for n in names]   # oldest first
        self.arcs = {}   # "bgimage" -> [Archive, ...] (base first, then bgimage2.xp3 ...)
        arc = _find(folder, "arc")
        if arc is not None and os.path.isdir(arc):
            for name in sorted(os.listdir(arc), key=lambda n: (re.sub(r"\d+$", "", n[:-4].lower()), _number(n))):
                if name.lower().endswith(".xp3"):
                    self.arcs.setdefault(re.sub(r"\d+$", "", name[:-4]).lower(), []).append(Archive(os.path.join(arc, name)))
        self._base = None

    def locate(self, storage):
        """(archive, entry) for a storage name, or None"""
        storage = storage.replace("\\", "/")
        base = storage.rsplit("/", 1)[-1]
        for patch in reversed(self.patches):
            entry = patch.entry(storage) or patch.entry(base)
            if entry is not None:
                return patch, entry
        entry = self.data.entry(storage)
        if entry is not None:
            return self.data, entry
        if "/" not in storage:
            if self._base is None:
                self._base = {}
                for e in self.data.entries.values():
                    self._base.setdefault(e.name.rsplit("/", 1)[-1].lower(), e)
            entry = self._base.get(base.lower())
            if entry is not None:
                return self.data, entry
        return None

    def read(self, storage):
        found = self.locate(storage)
        if found is None:
            raise KeyError(storage)
        return found[0].read_entry(found[1])

    def archives(self):
        return [self.data] + self.patches + [a for group in self.arcs.values() for a in group]

    def close(self):
        for archive in self.archives():
            archive.close()


def is_game(folder):
    """a game folder as installed (its data.xp3 is here)"""
    return os.path.isdir(folder) and _find(folder, "data.xp3") is not None


class UnpackedView:
    """A game folder's archives seen as the folder gsenjou-tools/extract_steam.py writes from
    them, without writing it: paths relative to that folder, "/"-separated.

      data/...            data.xp3 (patch files with a folder in their name, or replacing one)
      <archive>/...       arc/<archive>.xp3 (and <archive>2.xp3 ... over it)
      patch/...           the patches' images (they take the place of the originals)
      data/scenario/X.ks  a patch's new scenario files

    Text files (.ks, .tjs, ...) read as UTF-8, as extract_steam.py writes them; everything
    else as stored. (Decoded TLG images, extract_steam.py's png/, are the caller's.)"""

    def __init__(self, folder):
        self.game = Game(folder)
        self.files = {}   # path -> (archive, entry)
        for entry in self.game.data.entries.values():
            if not _skip(entry.name):
                self.files["data/" + entry.name.lstrip("/")] = (self.game.data, entry)
        for folder_name, group in sorted(self.game.arcs.items()):
            for archive in group:
                for entry in archive.entries.values():
                    if not _skip(entry.name):
                        self.files[folder_name + "/" + entry.name.lstrip("/")] = (archive, entry)
        existing = {}
        for path in self.files:
            existing.setdefault(path.rsplit("/", 1)[-1].lower(), path)
        for archive in self.game.patches:
            for entry in archive.entries.values():
                name = entry.name.lstrip("/")
                if _skip(name):
                    continue
                if "/" in name:
                    path = "data/" + name
                elif name.lower().endswith(IMAGE_EXTS):
                    path = "patch/" + name
                elif name.lower() in existing:
                    path = existing[name.lower()]
                elif name.lower().endswith(".ks"):
                    path = "data/scenario/" + name
                else:
                    path = "data/" + name
                self.files[path] = (archive, entry)
        self.dirs = {}   # folder -> {names}
        for path in self.files:
            parts = path.split("/")
            for depth in range(len(parts)):
                self.dirs.setdefault("/".join(parts[:depth]), set()).add(parts[depth])
        self.lower = {path.lower(): path for path in self.files}

    @staticmethod
    def _norm(path):
        path = path.replace(os.sep, "/").strip("/")
        while path.startswith("./"):
            path = path[2:]
        return "" if path == "." else path

    def isdir(self, path):
        return self._norm(path) in self.dirs

    def isfile(self, path):
        return self._norm(path) in self.files

    def exists(self, path):
        return self.isfile(path) or self.isdir(path)

    def listdir(self, path):
        names = self.dirs.get(self._norm(path))
        if names is None:
            raise FileNotFoundError(path)
        return sorted(names)

    def read(self, path):
        archive, entry = self.files[self._norm(path)]
        data = archive.read_entry(entry)
        if entry.name.lower().endswith(TEXT_EXTS):
            return text(data).encode("utf-8")
        return data


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    if args[0] == "--check":
        bad = 0
        for path in args[1:]:
            archive = Archive(path)
            for entry in archive.entries.values():
                if _skip(entry.name):
                    continue
                try:
                    archive.read_entry(entry)
                except ValueError as error:
                    print(error)
                    bad += 1
            print(f"{path}: {len(archive.entries)} files")
        return 1 if bad else 0
    archive = Archive(args[0])
    if len(args) == 1:
        for entry in sorted(archive.entries.values(), key=lambda e: e.name.lower()):
            if not entry.name.startswith("$$$"):
                print(f"{entry.size:10d}  {entry.name}")
        return 0
    sys.stdout.buffer.write(archive.read(args[1]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
