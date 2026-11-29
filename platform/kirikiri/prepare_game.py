#!/usr/bin/env python3
"""Lay out a KiriKiri game from its unpacked archives, for the KiriKiri engine in 3DVN.

usage: prepare_game.py UNPACKED OUT [--link]

UNPACKED  a folder with one subfolder per archive of the game, unpacked from your own copy
          (data/ from data.xp3, patch/ from patch.xp3, bgimage/ from arc/bgimage.xp3, ...)
OUT       the game folder to write: run it with  krkrsdl2 OUT/
--link    link the archives' folders (bgimage/, voice/, ...) instead of copying them (quick,
          same disk); the data and patch files are always copied (the engine skips linked files)

The game's data archive (data/) becomes the base; every other archive's folder goes in under
its own name (bgimage/, voice/, ...), where KAG games look for them (Storages.addAutoPath);
patch archives (patch*/) replace the base's files of the same name, wherever they are.

KiriKiri games whose archives are encrypted have to be unpacked with the game's own
decryption first (for example KrkrExtract under Wine); this tool works on the result.
"""

import argparse
import os
import shutil
import sys


def place(src, dst, link):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.lexists(dst):
        os.remove(dst)
    if link:
        os.symlink(os.path.abspath(src), dst)
    else:
        shutil.copy2(src, dst)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("unpacked")
    parser.add_argument("out")
    parser.add_argument("--link", action="store_true")
    args = parser.parse_args()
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
