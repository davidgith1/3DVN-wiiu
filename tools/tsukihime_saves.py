#!/usr/bin/env python3
"""Carry Tsukihime's ONScripter saves (saveN.dat) and progress (gloval.sav) over to 3DVN.

usage: tsukihime_saves.py GAME_DIR CONVERTED_DIR 3DVN_ROOT [--game NAME]

GAME_DIR        the original game (nscript.dat, saveN.dat, gloval.sav)
CONVERTED_DIR   import_tsukihime.py's output (the scripts must be exactly those of the pack
                you play: a save names instructions by number)
3DVN_ROOT       where saves/ is written (an SD card's 3ds/3dvn, a PC's 3dvn folder, ...)
--game          the game's name in 3DVN (its pack or folder name), default tsukihime

Save N becomes slot N (1-15; others are listed and skipped); the newest is also where
"Continue" resumes, unless 3DVN already has a place to continue from. Each one resumes at the same
click, with the same variables, calls in progress, picture, characters, music and page of
text. The endings seen and the other global flags (variables 200 and up) go into
saves/<game>.3vglobal, merged with what is there (the larger value wins).

Needs gs_lines and make_3vsav (tools/*.c), built next to this script or on PATH:
  cc -O1 -Isource -o tools/gs_lines tools/gs_lines.c -lm
  cc -O1 -Isource -o tools/make_3vsav tools/make_3vsav.c source/savefile.c source/nvl_page.c source/gs.c -lm
"""

import argparse
import bisect
import glob
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import import_tsukihime as conv  # noqa: E402
import nscripter  # noqa: E402

OP_SAY, OP_CALL = 0, 11
SLOTS = 15


def tool(name):
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), name)
    return here if os.path.exists(here) else shutil.which(name) or name


def program(converted, script=None):
    """(fingerprint, [(op, line, text)]) of main.3vs or a part of the story."""
    command = [tool("gs_lines"), converted] + ([script + ".3vs"] if script else [])
    out = subprocess.run(command, check=True, capture_output=True,
                         text=True, encoding="utf-8", errors="replace").stdout.split("\n")
    script_hash = int(out[0].split("\t")[1], 16)
    code = []
    for row in out[1:]:
        if row:
            index, op, line, text = row.split("\t", 3)
            text = re.sub(r"\\(.)", lambda m: "\n" if m.group(1) == "n" else m.group(1), text)
            code.append((int(op), int(line), text))
    return script_hash, code


def escape(text):
    return text.replace("\\", "\\\\").replace("\n", "\\n")


class Converter:
    def __init__(self, game, converted):
        self.game = game
        files = nscripter.open_game(game)
        self.assets = conv.Assets(files, converted)
        script = nscripter.read_script(game)
        self.t = conv.Translator(script, self.assets)
        conv.translate(game, converted, self.assets, log=lambda *a: None, translator=self.t)
        raw = open(os.path.join(game, "nscript.dat"), "rb").read()
        decoded = bytes(b ^ 0x84 for b in raw)
        self.newlines = [i for i, b in enumerate(decoded) if b == 0x0A]
        self.decoded = decoded
        self.hash = program(converted)[0]       # main.3vs's: saves carry it
        self.converted = converted
        self.programs = {}
        self.placed = sorted(self.t.part_lines)

    def part(self, name):
        if name not in self.programs:
            code = program(self.converted, name)[1]
            self.programs[name] = (code, [line for _, line, _ in code])
        return self.programs[name]

    def instr_at(self, ns_line):
        """(part, index of the first instruction from NScripter line ns_line (1-based) on)."""
        index = self.t.line_map[ns_line]
        at = bisect.bisect_left(self.placed, index)
        name, line = self.t.part_lines[self.placed[at]]
        code, lines = self.part(name)
        return name, bisect.bisect_left(lines, line + 1)   # gs_lines numbers lines from 1

    def line_of(self, offset):
        return bisect.bisect_left(self.newlines, offset) + 1

    def return_point(self, offset, part):
        line = self.line_of(offset)
        mid_line = offset > 0 and self.decoded[offset - 1] != 0x0A
        name, limit = self.instr_at(line + 1 if mid_line else line)
        if name != part:
            raise ValueError("return point in %s, save in %s" % (name, part))
        code = self.part(name)[0]
        for index in range(limit - 1, -1, -1):
            if code[index][0] == OP_CALL:
                return index + 1
        raise ValueError("no call before line %d" % line)

    def picture(self, spec, kind, tint):
        if not spec:
            return None
        if kind == "bg" and spec.startswith("#"):
            return {"#000000": "black", "#ffffff": "white"}.get(spec.lower(), "black")
        return self.assets.name(spec, kind, tint)[0]

    def describe(self, path, globals_):
        s = nscripter.read_save(path)
        line = s.line + 1
        part, target = self.instr_at(line)
        code = self.part(part)[0]
        say = next(i for i in range(target - 1, -1, -1) if code[i][0] == OP_SAY)
        tint = "%02x%02x%02x" % tuple(s.monocro_colour) if s.monocro else None
        out = ["hash 0x%08x" % self.hash, "time %d" % int(os.path.getmtime(path)),
               "pc %d" % (say + 1)]
        for offset in s.returns:
            out.append("call %d" % self.return_point(offset, part))
        out.append("str _script " + part)
        for number, value in enumerate(s.nums):
            if value:
                out.append("num v%d %d" % (number, value))
        for number, text in enumerate(s.strs):
            if text:
                value = self.t.convert_string(text) if re.match(r"(:[a-z][^;]*;)?image[\\\\/]", text, re.I) else text
                out.append("str s%d %s" % (number, escape(value)))
        for number, value in sorted(globals_.items()):
            if value:
                out.append("num g_v%d %d" % (number, value))
        bg = self.picture(s.bg, "bg", tint)
        if bg:
            out.append("bg " + bg)
        for slot, spec in zip("lcr", s.tachi):
            if spec:
                name, path_, masked = self.assets.name(spec, "sprite", tint)
                spot = self.t.place(slot, self.assets.size(path_, masked))
                pos = "%d,%d" % spot if isinstance(spot, tuple) else spot
                out.append("sprite %s %s %s" % (slot, name, pos))
        if s.cd_track > 0:
            out.append("music track%02d" % s.cd_track)
        text = code[say][2]
        out.append("say " + escape(text))
        out.append("preview " + escape(text.strip()[:70]))
        # the page on screen: the 3DVN lines from the page's start to the save point
        first = say
        while first - 1 >= 0 and code[first - 1][0] not in (17,) and say - first < 40:
            first -= 1
        for index in range(first, say + 1):
            if code[index][0] == OP_SAY:
                out.append("page " + escape(code[index][2]))
        # the backlog: the lines before it in the converted script
        said = [i for i in range(max(0, say - 400), say + 1) if code[i][0] == OP_SAY]
        for index in said[-40:]:
            if code[index][2].strip():
                out.append("log " + escape(code[index][2].strip()))
        return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("game")
    parser.add_argument("converted")
    parser.add_argument("root")
    parser.add_argument("--game", dest="name", default="tsukihime")
    args = parser.parse_args()
    c = Converter(args.game, args.converted)
    saves_dir = os.path.join(args.root, "saves")
    os.makedirs(saves_dir, exist_ok=True)
    gpath = os.path.join(args.game, "gloval.sav")
    globals_ = nscripter.read_globals(gpath) if os.path.exists(gpath) else {}
    target = os.path.join(saves_dir, args.name + ".3vglobal")
    merged = {}
    if os.path.exists(target):
        for row in open(target, encoding="utf-8"):
            parts = row.split()
            if len(parts) == 2 and parts[1].lstrip("-").isdigit():
                merged[parts[0]] = int(parts[1])
    for number, value in globals_.items():
        if value:
            name = "g_v%d" % number
            merged[name] = max(merged.get(name, 0), value)
    with open(target + ".new", "w", encoding="utf-8") as handle:
        for name in sorted(merged):
            handle.write("%s %d\n" % (name, merged[name]))
    os.replace(target + ".new", target)
    print("progress: %d flags -> %s" % (len(merged), target))
    newest = []
    for path in sorted(glob.glob(os.path.join(args.game, "save*.dat")),
                       key=lambda p: int(re.search(r"(\d+)", os.path.basename(p)).group(1))):
        number = int(re.search(r"save(\d+)\.dat$", path).group(1))
        if not 1 <= number <= SLOTS:
            print("save%d.dat: 3DVN has slots 1-%d; skipped" % (number, SLOTS))
            continue
        try:
            description = c.describe(path, globals_)
        except (ValueError, StopIteration, KeyError) as error:
            print("save%d.dat: not converted (%s)" % (number, error))
            continue
        out = os.path.join(saves_dir, "%s_%d.3vsav" % (args.name, number))
        subprocess.run([tool("make_3vsav"), out], input="\n".join(description) + "\n",
                       check=True, text=True, encoding="utf-8")
        newest.append((os.path.getmtime(path), out))
        say = next(d for d in description if d.startswith("say "))[4:]
        print("save%d.dat -> slot %d: %s" % (number, number, say[:70]))


    resume = os.path.join(saves_dir, args.name + "_resume.3vsav")
    if newest and not os.path.exists(resume):
        shutil.copyfile(max(newest)[1], resume)    # "Continue" picks up the newest save
        print("continue: from %s" % os.path.basename(max(newest)[1]))


if __name__ == "__main__":
    main()
