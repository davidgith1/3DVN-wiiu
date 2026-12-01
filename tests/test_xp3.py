"""tools/xp3.py and import_gsenjou.py's ArchiveFiles on a small game folder built here: data.xp3
(a compressed, XOR-encrypted script as in G-Senjou's Steam release), patch.xp3 replacing it,
arc/bgimage.xp3 with a PNG.   python3 -m unittest tests.test_xp3"""
import io
import os
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import xp3  # noqa: E402
import import_gsenjou  # noqa: E402


def write_xp3(path, files, encrypt=True):
    """files: [(name, data, compressed)]"""
    out = bytearray(xp3.MAGIC + struct.pack("<Q", 0))
    index = bytearray()
    for name, plain, packed in files:
        adler = xp3.adler32(plain)
        data = xp3.xor_tail(plain, adler) if encrypt else plain
        stored = zlib.compress(data) if packed else data
        start = len(out)
        out += stored
        uname = name.encode("utf-16-le")
        info = struct.pack("<IQQH", 0x80000000 if encrypt else 0, len(plain), len(stored), len(uname) // 2) + uname
        segm = struct.pack("<IQQQ", 1 if packed else 0, start, len(plain), len(stored))
        body = b"".join(t + struct.pack("<Q", len(d)) + d
                        for t, d in ((b"info", info), (b"segm", segm), (b"adlr", struct.pack("<I", adler))))
        index += b"File" + struct.pack("<Q", len(body)) + body
    at = len(out)
    packed_index = zlib.compress(bytes(index))
    out += struct.pack("<BQQ", 1, len(packed_index), len(index)) + packed_index
    out[11:19] = struct.pack("<Q", at)
    Path(path).write_bytes(bytes(out))


def utf16(text):
    return ("﻿" + text).encode("utf-16-le")


class Xp3Tests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.game = Path(self.temp.name) / "game"
        (self.game / "arc").mkdir(parents=True)
        long_line = "It's only late October, yet one can already feel the brisk northern wind.[l]\n"
        write_xp3(self.game / "data.xp3", [
            ("scenario/g01.ks", utf16("*p1|\n" + long_line), True),
            ("scenario/g02.ks", utf16("*p1|\nold\n" + long_line), True),
            ("alter/character_pos.tjs", utf16('%[ "st_haru_a" => [ -100, 20 ] ]\n'), False),
        ])
        write_xp3(self.game / "patch.xp3", [("g02.ks", utf16("*p1|\nnew\n" + long_line), False)])
        picture = io.BytesIO()
        Image.new("RGB", (8, 4), (10, 20, 30)).save(picture, "PNG")
        write_xp3(self.game / "arc" / "bgimage.xp3", [("bg_room.png", picture.getvalue(), False)])

    def tearDown(self):
        self.temp.cleanup()

    def test_archive_reads_encrypted_and_checks(self):
        archive = xp3.Archive(str(self.game / "data.xp3"))
        data = archive.read("SCENARIO/G01.KS")
        self.assertTrue(xp3.text(data).startswith("*p1|"))
        entry = archive.entry("scenario/g01.ks")
        self.assertNotEqual(xp3.xor_tail(data, entry.adler), data)   # stored encrypted, really
        entry.adler ^= 1   # a wrong checksum: not silently wrong data
        with self.assertRaises(ValueError):
            archive.read_entry(entry)

    def test_game_patch_precedence(self):
        game = xp3.Game(str(self.game))
        self.assertIn("new", xp3.text(game.read("scenario/g02.ks")))
        self.assertIn("late October", xp3.text(game.read("g01.ks")))

    def test_unpacked_view_and_archive_files(self):
        files = import_gsenjou.ArchiveFiles(str(self.game))
        root = str(self.game)
        self.assertTrue(files.isdir(os.path.join(root, "data", "scenario")))
        self.assertEqual(files.listdir(os.path.join(root, "data", "scenario")), ["g01.ks", "g02.ks"])
        self.assertIn(b"new", files.read(os.path.join(root, "data", "scenario", "g02.ks")))   # UTF-8, patched
        self.assertTrue(files.read(os.path.join(root, "data", "alter", "character_pos.tjs")).startswith(b"%["))
        self.assertEqual(files.listdir(os.path.join(root, "bgimage")), ["bg_room.png"])
        self.assertEqual(files.image(os.path.join(root, "bgimage", "bg_room.png")).size, (8, 4))
        self.assertTrue(files.isdir(os.path.join(root, "png")))
        self.assertFalse(files.isdir(os.path.join(root, "png", "voice")))
        with files.local(os.path.join(root, "bgimage", "bg_room.png")) as local:
            self.assertEqual(Image.open(local).size, (8, 4))


if __name__ == "__main__":
    unittest.main()
