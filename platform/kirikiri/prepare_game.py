#!/usr/bin/env python3
"""Lay out a KiriKiri game from its unpacked archives, for the KiriKiri engine in 3DVN.

usage: prepare_game.py UNPACKED OUT [--link]
       prepare_game.py UNPACKED_OR_PREPARED OUT --pack

UNPACKED  a folder with one subfolder per archive of the game, unpacked from your own copy
          (data/ from data.xp3, patch/ from patch.xp3, bgimage/ from arc/bgimage.xp3, ...)
OUT       the game folder to write: run it with  krkrsdl2 OUT/
--link    link the archives' folders (bgimage/, voice/, ...) instead of copying them (quick,
          same disk); the data and patch files are always copied (the engine skips linked files)

The game's data archive (data/) becomes the base; every other archive's folder goes in under
its own name (bgimage/, voice/, ...), where KAG games look for them (Storages.addAutoPath);
patch archives (patch*/) replace the base's files of the same name, wherever they are.

--pack    write the asset folders (bgimage/, voice/, ...) as plain XP3 archives where the game's
          own scripts look for them (G-Senjou: arc/voice.xp3, as in the original), so the
          engine opens a dozen files instead of searching folders of thousands; everything
          else, scenario/ and video/ stay loose files. The input can also be a game folder
          prepared before (with its startup.tjs): it is copied with its asset folders packed.
          The archives are not compressed (images and sounds already are) and not encrypted.

KiriKiri games whose archives are encrypted have to be unpacked with the game's own
decryption first (for example KrkrExtract under Wine); this tool works on the result.
"""

import argparse
import os
import re
import shutil
import struct
import sys
import zlib


def place(src, dst, link):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.lexists(dst):
        os.remove(dst)
    if link:
        os.symlink(os.path.abspath(src), dst)
    else:
        shutil.copy2(src, dst)


# --- --pack -----------------------------------------------------------------------------------

LOOSE = {"system", "scenario", "video"}   # never packed (3DVN reads scenario/*.ks; the movie)


def write_xp3(path, files):
    """An XP3 archive (KiriKiri 2 / Z) at path of files [(name in archive, source path)]: every
    file stored as one uncompressed segment, the index zlib-compressed at the end."""
    tmp = path + ".part"
    index = bytearray()
    with open(tmp, "wb") as out:
        out.write(b"XP3\r\n \n\x1a\x8b\x67\x01")
        out.write(struct.pack("<Q", 0))   # the index's offset, written at the end
        for name, src in sorted(files, key=lambda f: f[0].lower()):
            start = out.tell()
            adler = 1
            with open(src, "rb") as f:
                while True:
                    block = f.read(1 << 20)
                    if not block:
                        break
                    adler = zlib.adler32(block, adler)
                    out.write(block)
            size = out.tell() - start
            uname = name.encode("utf-16-le")
            info = struct.pack("<IQQH", 0, size, size, len(uname) // 2) + uname
            segm = struct.pack("<IQQQ", 0, start, size, size)   # 0: stored, not compressed
            adlr = struct.pack("<I", adler & 0xffffffff)
            body = b"".join(tag + struct.pack("<Q", len(data)) + data
                            for tag, data in ((b"info", info), (b"segm", segm), (b"adlr", adlr)))
            index += b"File" + struct.pack("<Q", len(body)) + body
        index_at = out.tell()
        packed = zlib.compress(bytes(index), 9)
        out.write(struct.pack("<BQQ", 1, len(packed), len(index)) + packed)   # 1: zlib
        out.seek(11)
        out.write(struct.pack("<Q", index_at))
    os.replace(tmp, path)


def read_script(path):
    raw = open(path, "rb").read()
    if raw[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return raw.decode("utf-16", "ignore")
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("cp932", "ignore")


def archive_places(scripts):
    """{folder name: where the game opens its archive, relative to the game folder}, from the
    names in the scripts: useArchiveIfExists("arc/voice.xp3") -> voice: arc/voice.xp3"""
    places = {}
    for path in scripts:
        for found in re.finditer(r'["\']([\w./-]*?)([\w-]+)\.xp3["\']', read_script(path), re.I):
            folder, place = found.group(2).lower(), found.group(1) + found.group(2) + ".xp3"
            if folder not in places or "/" in place:   # a folder (arc/) over the plain name
                places[folder] = place
    return places


def pack(args):
    folders = sorted(d for d in os.listdir(args.unpacked) if os.path.isdir(os.path.join(args.unpacked, d)))
    plan = {}   # game folder path -> source file
    if "data" in folders:   # unpacked archives, as without --pack
        roots = ["data"] + [f for f in folders if f != "data" and f != "dump" and not f.lower().startswith("patch")]
        for folder in roots:
            base = os.path.join(args.unpacked, folder)
            for root, _, files in os.walk(base, followlinks=True):
                for name in files:
                    rel = os.path.relpath(os.path.join(root, name), base)
                    plan[rel if folder == "data" else os.path.join(folder, rel)] = os.path.join(root, name)
        by_name = {}
        for rel in plan:
            by_name.setdefault(os.path.basename(rel).lower(), []).append(rel)
        for folder in sorted(f for f in folders if f.lower().startswith("patch")):
            base = os.path.join(args.unpacked, folder)
            for root, _, files in os.walk(base, followlinks=True):
                for name in files:
                    src = os.path.join(root, name)
                    for rel in by_name.get(name.lower(), [os.path.relpath(src, base)]):
                        plan[rel] = src
        # data.xp3's own folders (system/, rule/ ...) stay loose, as the original keeps them
        data_dirs = {rel.split(os.sep)[0] for rel in plan if os.sep in rel} - set(roots)
    elif os.path.isfile(os.path.join(args.unpacked, "startup.tjs")):   # a prepared game folder
        for root, _, files in os.walk(args.unpacked, followlinks=True):
            for name in files:
                src = os.path.join(root, name)
                plan[os.path.relpath(src, args.unpacked)] = src
        data_dirs = set()
    else:
        sys.exit("no data/ folder (the unpacked data.xp3) or startup.tjs in " + args.unpacked)
    places = archive_places(src for rel, src in plan.items() if rel.lower().endswith(".tjs"))
    archives = {}   # folder -> [(name in the archive, source)]
    loose = 0
    os.makedirs(args.out, exist_ok=True)
    for rel, src in sorted(plan.items()):
        top = rel.split(os.sep)[0]
        if (os.sep in rel and top.lower() in places and top.lower() not in LOOSE
                and top not in data_dirs and not rel.lower().endswith((".tjs", ".ks"))):
            archives.setdefault(top, []).append((os.path.relpath(rel, top).replace(os.sep, "/"), src))
        else:
            place(src, os.path.join(args.out, rel), False)
            loose += 1
    print("loose: %d files" % loose)
    for top, files in sorted(archives.items()):
        target = os.path.join(args.out, places[top.lower()])
        os.makedirs(os.path.dirname(target) or ".", exist_ok=True)
        write_xp3(target, files)
        print("%s: %d files, %d MB" % (places[top.lower()], len(files), os.path.getsize(target) >> 20))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("unpacked")
    parser.add_argument("out")
    parser.add_argument("--link", action="store_true")
    parser.add_argument("--pack", action="store_true")
    args = parser.parse_args()
    if args.pack:
        return pack(args)
    folders = sorted(d for d in os.listdir(args.unpacked) if os.path.isdir(os.path.join(args.unpacked, d)))
    if "data" not in folders:
        sys.exit("no data/ folder (the unpacked data.xp3) in " + args.unpacked)
    os.makedirs(args.out, exist_ok=True)
    base = os.path.join(args.unpacked, "data")
    by_name = {}
    count = 0
    for root, _, files in os.walk(base):
        for name in files:
            src = os.path.join(root, name)
            rel = os.path.relpath(src, base)
            place(src, os.path.join(args.out, rel), False)   # copied: the engine skips linked files
            by_name.setdefault(name.lower(), []).append(rel)
            count += 1
    print("data: %d files" % count)
    for folder in folders:
        if folder == "data" or folder.lower().startswith("patch") or folder == "dump":
            continue
        target = os.path.join(args.out, folder)
        if os.path.lexists(target) and not os.path.isdir(target):
            os.remove(target)
        if args.link and not os.path.exists(target):
            os.symlink(os.path.abspath(os.path.join(args.unpacked, folder)), target)
        else:
            shutil.copytree(os.path.join(args.unpacked, folder), target, dirs_exist_ok=True,
                            symlinks=True)
        print("%s/: %d files" % (folder, len(os.listdir(os.path.join(args.unpacked, folder)))))
    for folder in sorted(f for f in folders if f.lower().startswith("patch")):
        replaced = 0
        for root, _, files in os.walk(os.path.join(args.unpacked, folder)):
            for name in files:
                src = os.path.join(root, name)
                for rel in by_name.get(name.lower(), [os.path.relpath(src, os.path.join(args.unpacked, folder))]):
                    place(src, os.path.join(args.out, rel), False)
                    replaced += 1
        print("%s/: %d files replaced or added" % (folder, replaced))


if __name__ == "__main__":
    main()
