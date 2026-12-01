#!/usr/bin/env python3
"""Convert Tsukihime (the 2006 mirror moon English patch, NScripter / ONScripter-EN) to 3DVN,
and carry the player's ONScripter saves and completion progress over.

usage: import_tsukihime.py GAME_DIR OUT_DIR [--script-only]

GAME_DIR  the folder with nscript.dat, arc.sar, arc.nsa, arc1.nsa and CD/track*.ogg
OUT_DIR   the 3DVN game folder to write (pack it with make_pack.py)
--script-only  only the scripts (pictures and sound already converted)

Saves and progress: tsukihime_saves.py, after this; or 3DVN's own Sync Saves of the
ONScripter game, through onscripter.map (written here too).

Output: bg/ (320x240, the 640x480 picture at half size) and hd/bg/ (640x480), sprites/ and
hd/sprites/ (characters, their NScripter masks turned into alpha), audio/ (music from CD/,
sound effects), ch/*.3vs (the story, translated line by line), main.3vs, game.3vc,
endings.txt, extras.3vs.

The translation keeps NScripter's own control flow: every *label becomes a 3DVN label,
gosub/return call/return, goto jump, `skip N` (a jump N lines on) a jump to a label put on
that line, `if` the rest of its line inside an if block. Variables keep their numbers
(%50 -> v50, $495 -> s495); %200 and up are kept across games, as with ONScripter's
`globalon`, as g_v200 and so on. The game's own title, option and gallery screens (NScripter
buttons) are replaced by 3DVN's menus; everything they start is still reachable.
"""

import argparse
import io
import os
import re
import shutil
import subprocess
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nscripter  # noqa: E402

SRC_W, SRC_H = 640, 480
SCALE = 0.5            # 640x480 -> 320x240 on the 400x240 top screen
SCREEN_X = 40          # left edge of the 320-wide picture
GLOBAL_FROM = 200      # globalon: variables from here on are kept across games

EFFECT_SECONDS = {"fst": 0.4, "mid": 0.8, "slw": 1.5}

# The story's own screens replaced by 3DVN's: these labels are not translated.
SKIP_LABELS = {"define", "start", "termsagreeclick", "termsdisagree", "termsagree", "title",
               "title_tochu", "title2", "gamestart_menu", "endinglist", "option", "debugleet",
               "regard_update", "regard_check", "checks", "next1", "next2", "next3"}
SKIP_LABEL_PREFIX = ("debugpage", "gallery", "option", "gameopt", "imagemode")


def skipped_label(name):
    """Labels not translated: the title / option / gallery screens and the debug scene menus
    (*2029, *100108, ...: numbers only)."""
    return (name in SKIP_LABELS or name.startswith(SKIP_LABEL_PREFIX) or name.isdigit()
            or name.endswith(("_gallery", "_gallery_check")))


def split_outside_quotes(text, sep):
    parts, current, quote = [], "", None
    for ch in text:
        if quote:
            current += ch
            if ch == quote:
                quote = None
        elif ch in "\"`":
            quote = ch
            current += ch
        elif ch == sep:
            parts.append(current)
            current = ""
        else:
            current += ch
    parts.append(current)
    return parts


def strip_comment(line):
    quote = None
    for i, ch in enumerate(line):
        if quote:
            if ch == quote:
                quote = None
        elif ch in "\"`":
            quote = ch
        elif ch == ";":
            return line[:i]
    return line


def label_name(name):
    return "L_" + re.sub(r"[^a-z0-9_]", "_", name.lower())


def quote(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("{", "\\{") + '"'


class Assets:
    """Pictures the story uses, converted on demand: (archive path, kind, tint) -> name."""

    def __init__(self, files, out):
        self.files, self.out = files, out
        self.wanted = {}          # (path, kind, tint) -> name
        self.sizes = {}

    def entry(self, path):
        return self.files.get(path.lower().replace("\\", "/"))

    def size(self, path, masked):
        key = (path.lower(), masked)
        if key not in self.sizes:
            entry = self.entry(path)
            if entry is None:
                self.sizes[key] = None
            else:
                with Image.open(io.BytesIO(entry.read())) as image:
                    w, h = image.size
                self.sizes[key] = ((w // 2) if masked else w, h)
        return self.sizes[key]

    def name(self, spec, kind, tint=None):
        """3DVN asset name for an NScripter image spec (":a;image\\bg\\x.jpg", "image\\x.jpg")."""
        masked = False
        m = re.match(r":([a-z])(?:/[^;]*)?;(.*)", spec)
        path = spec
        if m:
            masked = m.group(1) == "a"
            path = m.group(2)
        path = path.replace("\\", "/")
        stem = re.sub(r"^image/", "", path.lower())
        stem = re.sub(r"\.[a-z0-9]+$", "", stem).replace("/", "_")
        stem = re.sub(r"[^a-z0-9_]", "_", stem)
        if tint:
            stem += "_m" + tint
        self.wanted[(path, kind, masked, tint)] = stem
        return stem, path, masked

    def convert(self, log=print):
        missing = 0
        done = 0
        for (path, kind, masked, tint), stem in sorted(self.wanted.items(), key=lambda kv: kv[1]):
            folder = "bg" if kind == "bg" else "sprites"
            small = os.path.join(self.out, folder, stem + (".jpg" if kind == "bg" else ".png"))
            large = os.path.join(self.out, "hd", folder, stem + ".png")
            if os.path.exists(small) and os.path.exists(large):
                continue
            entry = self.entry(path)
            if entry is None:
                missing += 1
                log("missing picture: %s" % path)
                continue
            image = Image.open(io.BytesIO(entry.read()))
            image.load()
            if masked:
                w = image.width // 2
                rgb = image.convert("RGB")
                colour = rgb.crop((0, 0, w, image.height))
                mask = rgb.crop((w, 0, 2 * w, image.height)).convert("L")
                alpha = mask.point(lambda v: 255 - v)       # NScripter masks: black is opaque
                image = colour.convert("RGBA")
                image.putalpha(alpha)
            elif kind == "sprite":
                image = image.convert("RGBA")
            else:
                image = image.convert("RGB")
            if tint:
                image = monochrome(image, tint)
            os.makedirs(os.path.dirname(small), exist_ok=True)
            os.makedirs(os.path.dirname(large), exist_ok=True)
            sized = image.resize((max(1, round(image.width * SCALE)), max(1, round(image.height * SCALE))),
                                 Image.LANCZOS)
            if kind == "bg":
                if image.size != (SRC_W, SRC_H):
                    canvas = Image.new("RGB", (SRC_W, SRC_H))
                    canvas.paste(image, ((SRC_W - image.width) // 2, (SRC_H - image.height) // 2))
                    image = canvas
                    sized = image.resize((SRC_W // 2, SRC_H // 2), Image.LANCZOS)
                sized.convert("RGB").save(small, quality=90)
                image.convert("RGB").save(large, optimize=True)
            else:
                sized.save(small, optimize=True)
                image.save(large, optimize=True)
            done += 1
        return done, missing


def monochrome(image, tint):
    """NScripter `monocro #rrggbb`: the picture in shades of that colour."""
    r, g, b = int(tint[0:2], 16), int(tint[2:4], 16), int(tint[4:6], 16)
    alpha = image.getchannel("A") if image.mode == "RGBA" else None
    grey = image.convert("L")
    out = Image.merge("RGB", [grey.point(lambda v, c=c: v * c // 255) for c in (r, g, b)])
    if alpha is not None:
        out = out.convert("RGBA")
        out.putalpha(alpha)
    return out


class Translator:
    def __init__(self, script, assets):
        self.lines = script.split("\n")
        self.assets = assets
        self.numalias, self.stralias = {}, {}
        self.effect_names = {}       # effect number -> numalias name (crossfade_mid, ...)
        self.out = []
        self.text = ""               # text waiting for its click
        self.prefix = ""             # line breaks before the next text
        self.mono = None             # monocro tint, or None
        self.skip_targets = set()
        self.unknown = {}
        self.vars = set()
        self.labels = set()
        self.sounds = set()
        self.page_empty = True
        self.line_map = {}           # NScripter line (1-based) -> index of its first output line
        self.read_aliases()

    # ---- definitions ---------------------------------------------------------------------

    def read_aliases(self):
        for line in self.lines:
            stripped = strip_comment(line).strip()
            m = re.match(r"numalias\s+(\w+)\s*,\s*(-?\d+)", stripped)
            if m:
                self.numalias[m.group(1).lower()] = int(m.group(2))
                continue
            m = re.match(r'stralias\s+(\w+)\s*,\s*"([^"]*)"', stripped)
            if m:
                self.stralias[m.group(1).lower()] = m.group(2)
        for name, number in self.numalias.items():
            if re.match(r"[lrtb]?(shutter|cartain|scroll|maskcross|crossfade)\w*_(fst|mid|slw)$", name) \
                    or name in ("waitdisp", "nowaitdisp"):
                self.effect_names[number] = name

    # ---- values ----------------------------------------------------------------------------

    def var(self, token):
        """%N / %alias / $N / $alias -> a 3DVN variable name."""
        sigil, rest = token[0], token[1:].strip()
        if rest.isdigit():
            number = int(rest)
        elif rest.lower() in self.numalias:
            number = self.numalias[rest.lower()]
        else:
            raise ValueError("unknown variable " + token)
        if sigil == "$":
            name = "s%d" % number
        else:
            name = ("g_v%d" if number >= GLOBAL_FROM else "v%d") % number
        self.vars.add(name)
        return name

    def number(self, token):
        token = token.strip()
        if re.fullmatch(r"-?\d+", token):
            return token
        if token.startswith("%"):
            return self.var(token)
        if token.lower() in self.numalias:
            return str(self.numalias[token.lower()])
        raise ValueError("not a number: " + token)

    def string(self, token):
        """A string argument -> (literal text or None, variable or None)."""
        token = token.strip()
        if token[:1] in "\"`" and token[-1:] == token[:1]:
            return token[1:-1].strip("\"`"), None      # strip: one line has a doubled quote
        if token.startswith("$"):
            return None, self.var(token)
        if token.lower() in self.stralias:
            return self.stralias[token.lower()], None
        return token, None

    def expression(self, token):
        token = token.strip()
        if token.startswith("$") or token[:1] in "\"`":
            literal, variable = self.string(token)
            return variable if variable else quote(literal)
        return self.number(token)

    def condition(self, text):
        """`%a==1 && %b>=2` -> 3DVN expression."""
        parts = re.split(r"\s*(&&|\|\|)\s*", text.strip())
        out = []
        for part in parts:
            if part in ("&&", "||"):
                out.append("and" if part == "&&" else "or")
                continue
            m = re.match(r"(.+?)\s*(==|!=|<>|>=|<=|=|<|>)\s*(.+)$", part)
            if not m:
                out.append("%s != 0" % self.expression(part))
                continue
            op = {"=": "==", "<>": "!="}.get(m.group(2), m.group(2))
            out.append("%s %s %s" % (self.expression(m.group(1)), op, self.expression(m.group(3))))
        return " ".join(out)

    def fade(self, token):
        """An effect argument -> seconds (0 = at once)."""
        if token is None:
            return 0.0
        token = token.strip()
        name = None
        if token.startswith("%"):
            name = token[1:].lower()
            if name.startswith("type_"):
                name = name[5:]
        elif token.isdigit():
            name = self.effect_names.get(int(token), "")
        else:
            name = token.lower()
        m = re.search(r"_(fst|mid|slw)$", name or "")
        if m:
            return EFFECT_SECONDS[m.group(1)]
        return 0.0 if token in ("0", "1") or name in ("waitdisp", "nowaitdisp") else 0.5

    def image(self, token, kind):
        """bg / ld image argument -> 3DVN name (or {variable}), and its size."""
        literal, variable = self.string(token)
        if variable:
            return "{%s}" % variable, None
        if kind == "bg" and literal.startswith("#"):
            colour = literal.lower()
            return {"#000000": "black", "#ffffff": "white"}.get(colour, "black"), None
        stem, path, masked = self.assets.name(literal, kind, self.mono)
        return stem, self.assets.size(path, masked)

    # ---- output ----------------------------------------------------------------------------

    def emit(self, line, depth=0):
        self.out.append("  " * depth + line)

    def flush_text(self, depth=0):
        if self.text:
            self.emit(quote(self.text).replace("\n", "\\n") if False else self._say(self.text), depth)
            self.text = ""

    @staticmethod
    def _say(text):
        text = re.sub(r"[\x00-\x09\x0b-\x1f\x7f\x85\u2028\u2029]", "", text)
        body = text.replace("\\", "\\\\").replace('"', '\\"').replace("{", "\\{").replace("\n", "\\n")
        return '"' + body + '"'

    # ---- text ------------------------------------------------------------------------------

    def text_line(self, line):
        """One line of story text: `@` waits for a click, `\\` ends the page, a line without
        either runs on into the next on a new line."""
        body = line[1:] if line.startswith("`") else line
        i = 0
        while i < len(body):
            ch = body[i]
            if ch == "@" or ch == "\\":
                self.say_pending(ch == "\\")
                rest = body[i + 1:]
                if ch == "@" and not rest.strip():
                    self.prefix = "\n"
                i += 1
                continue
            if ch == "!" and re.match(r"!(sd|s\d+|w\d+|d\d+)", body[i:]):
                m = re.match(r"!(sd|s\d+|w\d+|d\d+)", body[i:])
                code = m.group(1)
                if code[0] in "wd" and int(code[1:]) >= 300:
                    self.say_pending(False, keep_line=True)
                    self.emit("wait %.2f" % (int(code[1:]) / 1000.0))
                i += len(m.group(0))
                continue
            if ch == "`":
                i += 1
                continue
            if ch == "|":
                ch = "\u2026"
            if not self.text and self.prefix:
                if self.page_empty:
                    # blank lines placing text on the original's 21-row page: 3DVN's has ~11
                    self.prefix = "\n" * (len(self.prefix) * 11 // 21)
                self.text = self.prefix
                self.prefix = ""
            self.text += ch
            i += 1
        if self.text and not self.text.endswith("\n"):
            self.text += "\n"

    def say_pending(self, page, keep_line=False):
        text = self.text.rstrip("\n") if not keep_line else self.text
        while len(text.encode("utf-8")) > 440:          # 3DVN dialogue holds 511 bytes
            cut = text.rfind("\n", 0, 400)
            if cut <= 0:
                cut = text.rfind(" ", 0, 400)
            if cut <= 0:
                cut = 400
            self.emit(self._say(text[:cut]))
            text = text[cut:]
        if text.strip():
            self.emit(self._say(text))
            self.page_empty = False
        self.text = ""
        if page:
            self.emit("page")
            self.prefix = ""
            self.page_empty = True

    def br(self):
        if self.text:
            self.text += "\n"
        else:
            self.prefix += "\n"

    # ---- commands --------------------------------------------------------------------------

    def command(self, stmt, depth):
        stmt = stmt.strip()
        if not stmt:
            return
        if stmt.startswith("`") or stmt.startswith("\\") or stmt.startswith("@"):
            self.text_line(stmt)
            return
        if stmt.startswith("!"):
            self.text_line(stmt)
            return
        m = re.match(r"([a-z_][a-z_0-9]*)\s*(.*)$", stmt, re.S)
        if not m:
            self.unknown[stmt[:20]] = self.unknown.get(stmt[:20], 0) + 1
            return
        name, rest = m.group(1), m.group(2).strip()
        args = [a.strip() for a in split_outside_quotes(rest, ",")] if rest else []
        handler = getattr(self, "c_" + name, None)
        if handler is None:
            if name not in IGNORED:
                self.unknown[name] = self.unknown.get(name, 0) + 1
            return
        if name not in ("br",):
            self.say_pending(False) if self.text.strip() and name in TEXT_BREAKING else None
        handler(args, depth, rest)

    def c_br(self, args, depth, rest):
        self.br()

    def c_mov(self, args, depth, rest):
        target = args[0]
        if target.startswith("$"):
            literal, variable = self.string(args[1])
            value = variable if variable else quote(self.convert_string(literal))
        else:
            value = self.number(args[1])
        self.emit("set %s = %s" % (self.var(target), value), depth)

    def convert_string(self, literal):
        """Strings the story stores are picture names: convert them like bg/ld arguments."""
        if re.match(r"(:[a-z][^;]*;)?image[\\/]", literal, re.I):
            kind = "sprite" if literal.startswith(":a") else "bg"
            return self.assets.name(literal, kind)[0]
        return literal

    def c_add(self, args, depth, rest):
        self.emit("set %s += %s" % (self.var(args[0]), self.number(args[1])), depth)

    def c_sub(self, args, depth, rest):
        self.emit("set %s -= %s" % (self.var(args[0]), self.number(args[1])), depth)

    def c_inc(self, args, depth, rest):
        self.emit("set %s += 1" % self.var(args[0]), depth)

    def c_dec(self, args, depth, rest):
        self.emit("set %s -= 1" % self.var(args[0]), depth)

    def c_cmp(self, args, depth, rest):
        a, b = self.expression(args[1]), self.expression(args[2])
        target = self.var(args[0])
        self.emit("if %s == %s" % (a, b), depth)
        self.emit("set %s = 0" % target, depth + 1)
        self.emit("else", depth)
        self.emit("set %s = 1" % target, depth + 1)
        self.emit("end", depth)

    def c_goto(self, args, depth, rest):
        self.say_pending(False)
        self.emit("jump " + label_name(rest.lstrip("*")), depth)

    def c_gosub(self, args, depth, rest):
        self.say_pending(False)
        self.emit("call " + label_name(rest.lstrip("*")), depth)

    def c_return(self, args, depth, rest):
        self.say_pending(False)
        self.emit("return", depth)

    def c_end(self, args, depth, rest):
        self.say_pending(False)
        self.emit("stop", depth)

    c_stop = None   # NScripter `stop` (title screen idle) is handled by the skipped labels

    def c_skip(self, args, depth, rest):
        self.say_pending(False)
        target = self.current_line + int(self.number(args[0]))
        self.skip_targets.add(target)
        self.emit("jump line_%d" % target, depth)

    def c_select(self, args, depth, rest, call=False):
        self.say_pending(False)
        self.emit("menu", depth)
        for i in range(0, len(args) - 1, 2):
            text, _ = self.string(args[i])
            text = text.replace("|", "\u2026")
            target = label_name(args[i + 1].lstrip("*"))
            self.emit("choice " + quote(text), depth + 1)
            self.emit(("call " if call else "jump ") + target, depth + 2)
        self.emit("end", depth)
        self.emit("page", depth)      # a choice clears the text window
        self.page_empty = True

    def c_selgosub(self, args, depth, rest):
        self.c_select(args, depth, rest, call=True)

    def c_bg(self, args, depth, rest):
        self.say_pending(False)
        name, _ = self.image(args[0], "bg")
        seconds = self.fade(args[1] if len(args) > 1 else None)
        self.emit("hide *", depth)          # bg takes the standing pictures away
        self.emit("bg %s%s" % ('"%s"' % name if "{" in name else name,
                                " fade %.2f" % seconds if seconds else ""), depth)

    @staticmethod
    def place(slot, size):
        """Where `ld SLOT` puts a picture of this size: (x, y) on the top screen, or a name."""
        centre = {"l": SRC_W // 4, "c": SRC_W // 2, "r": SRC_W * 3 // 4}.get(slot, SRC_W // 2)
        if not size:
            return {"l": "left", "r": "right"}.get(slot, "center")
        w, h = size
        return SCREEN_X + round((centre - w / 2) * SCALE), round((SRC_H - h) * SCALE)

    def c_ld(self, args, depth, rest):
        self.say_pending(False)
        slot = args[0].strip().lower()
        name, size = self.image(args[1], "sprite")
        seconds = self.fade(args[2] if len(args) > 2 else None)
        spot = self.place(slot, size)
        where = "at %d %d" % spot if isinstance(spot, tuple) else "at " + spot
        image = '"%s"' % name if "{" in name else name
        self.emit("show %s %s %s%s" % (slot, image, where, " fade %.2f" % seconds if seconds else ""), depth)

    def c_cl(self, args, depth, rest):
        self.say_pending(False)
        slot = args[0].strip().lower()
        seconds = self.fade(args[1] if len(args) > 1 else None)
        fade = " fade %.2f" % seconds if seconds else ""
        self.emit(("hide *" if slot == "a" else "hide " + slot) + fade, depth)

    def c_play(self, args, depth, rest):
        literal, _ = self.string(args[0])
        m = re.match(r"\*(\d+)$", literal)
        if m:
            self.emit("music track%02d" % int(m.group(1)), depth)

    def c_playstop(self, args, depth, rest):
        self.emit("music stop", depth)

    def sound(self, token):
        literal, variable = self.string(token)
        if variable:
            return "{%s}" % variable
        path = literal.replace("\\", "/")
        stem = re.sub(r"\.[a-z0-9]+$", "", path.split("/")[-1].lower())
        self.sounds.add(stem)
        return stem

    def c_wave(self, args, depth, rest):
        self.emit("sfx " + self.sound(args[0]), depth)

    def c_waveloop(self, args, depth, rest):
        self.emit("sfx %s loop" % self.sound(args[0]), depth)

    def c_wavestop(self, args, depth, rest):
        self.emit("sfx stop", depth)

    def c_wait(self, args, depth, rest):
        self.say_pending(False)
        value = self.number(args[0])
        if value.isdigit():
            self.emit("wait %.2f" % (int(value) / 1000.0), depth)

    c_delay = c_wait

    def c_waittimer(self, args, depth, rest):
        self.c_wait(args, depth, rest)

    def c_quakey(self, args, depth, rest):
        self.emit("shake %.2f %d" % (int(self.number(args[1])) / 1000.0, 2 + 2 * int(self.number(args[0]))), depth)

    c_quakex = c_quakey

    def c_monocro(self, args, depth, rest):
        value = args[0].strip().lower()
        self.mono = None if value == "off" else value.lstrip("#")

    def c_textclear(self, args, depth, rest):
        self.say_pending(False)
        self.emit("page", depth)

    # ---- lines -----------------------------------------------------------------------------

    def statement_line(self, line, depth=0):
        """A line of commands (`:`-separated); `if`/`notif` takes the rest of the line."""
        stmts = split_outside_quotes(line, ":")
        for index, stmt in enumerate(stmts):
            s = stmt.strip()
            m = re.match(r"(if|notif)\s+(.*)$", s)
            if m:
                cond, first = self.split_condition(m.group(2))
                expr = self.condition(cond)
                if m.group(1) == "notif":
                    expr = "not (%s)" % expr
                self.say_pending(False)
                self.emit("if " + expr, depth)
                self.statement_line(":".join([first] + stmts[index + 1:]), depth + 1)
                self.emit("end", depth)
                return
            self.command(s, depth)

    @staticmethod
    def split_condition(text):
        """`%a==1 && %b<2 goto *x` -> ('%a==1 && %b<2', 'goto *x')."""
        tokens = re.finditer(r'"[^"]*"|`[^`]*`|\S+', text)
        pos = 0
        expect_operand = True
        for t in tokens:
            word = t.group(0)
            if expect_operand:
                expect_operand = False
                if re.search(r"(==|!=|<>|>=|<=|=|<|>|&&|\|\|)$", word):
                    expect_operand = True
                pos = t.end()
                continue
            if re.match(r"(==|!=|<>|>=|<=|=|<|>|&&|\|\|)", word):
                expect_operand = not re.search(r"(==|!=|<>|>=|<=|=|<|>|&&|\|\|)[^=<>&|]+$", word)
                pos = t.end()
                continue
            return text[:pos].strip(), text[t.start():].strip()
        return text.strip(), ""

    def translate(self):
        # join continuation lines (a trailing comma, as in select lists)
        logical = []
        i = 0
        while i < len(self.lines):
            start = i
            line = strip_comment(self.lines[i]).rstrip()
            while line.endswith(",") and re.match(r"\s*[a-z]", line) and i + 1 < len(self.lines):
                i += 1
                line += " " + strip_comment(self.lines[i]).strip()
            logical.append((start + 1, line))
            i += 1
        # first pass: where `skip` lands
        for number, line in logical:
            for m in re.finditer(r"\bskip\s+(-?\d+)", line):
                self.skip_targets.add(number + int(m.group(1)))
        skipping = True
        for number, line in logical:
            self.current_line = number
            self.line_map[number] = len(self.out)
            stripped = line.strip()
            if number in self.skip_targets and not skipping:
                self.say_pending(False)
                self.emit("label line_%d" % number)
            if stripped.startswith("*"):
                name = stripped[1:].split()[0].lower()
                skipping = skipped_label(name)
                if name in HAND_WRITTEN:
                    self.say_pending(False)
                    self.out += HAND_WRITTEN[name]
                    self.labels.add(label_name(name))
                    skipping = True
                    continue
                if not skipping:
                    self.say_pending(False)
                    if self.out and self.out[-1].strip() not in ("return", "stop") \
                            and not self.out[-1].startswith("jump"):
                        pass
                    self.emit("label " + label_name(name))
                    self.labels.add(label_name(name))
                continue
            if skipping or not stripped or stripped.startswith("~"):
                continue
            try:
                if stripped.startswith("`") or stripped.startswith("\\") or stripped.startswith("@") \
                        or (stripped.startswith("!") and not re.match(r"!\w+\s*$", stripped)) \
                        or not re.match(r"[a-z_!]", stripped):
                    self.text_line(stripped)
                elif re.fullmatch(r"!(sd|s\d+|w\d+|d\d+)", stripped):
                    self.text_line(stripped)
                else:
                    self.statement_line(stripped)
            except (ValueError, IndexError) as error:
                self.unknown["line %d: %s" % (number, error)] = 1
        self.say_pending(False)
        return self.out


IGNORED = {"lsp", "csp", "msp", "print", "btn", "btndef", "btnwait", "setwindow", "windoweffect",
           "setcursor", "trap", "textoff", "texton", "click", "autoclick", "repaint", "resettimer",
           "effect", "date", "systemcall", "game", "numalias", "stralias", "notif", "for", "next",
           "stop", "rmenu", "savenumber", "savename", "lookbackbutton", "lookbackcolor",
           "globalon", "filelog", "caption", "versionstr", "nsa", "effectblank", "clickstr",
           "selectcolor", "menusetwindow", "menuselectcolor", "spi"}
TEXT_BREAKING = {"bg", "ld", "cl", "wait", "delay", "waittimer", "select", "selgosub", "goto",
                 "gosub", "return", "end", "skip"}


# The day title cards (NScripter sprite animation): the picture, the title, a pause.
# s495 the background, s496 the title (a masked picture), g_v489 whether there is one.
HAND_WRITTEN = {
    "right_phase": ["label L_right_phase", "hide *", 'bg "{s495}" fade 0.40',
                    'show title "{s496}" at 200 212 fade 0.40', "wait 2.5", "hide *",
                    "bg black fade 0.40", "page", "return"],
    "left_phase": ["label L_left_phase", "hide *", 'bg "{s495}" fade 0.40',
                   'if s496 != ""', '  show title "{s496}" at 40 24 fade 0.40', "end",
                   "wait 2.5", "hide *", "bg black fade 0.40", "page", "return"],
}

# Labels the story jumps to whose screens 3DVN replaces: what they do instead.
STUBS = {"regard_update": "return", "regard_check": "return", "endinglist": "return",
         "option": "return", "gallery": "return"}


def copy_audio(folder, files, out_dir, sounds, log=print):
    """Music: CD/trackNN.ogg as audio/trackNN.ogg (the CD audio the game plays with
    `play "*N"`). Sound effects: wave/NAME from the archives, as audio/NAME.(wav|ogg)."""
    audio = os.path.join(out_dir, "audio")
    os.makedirs(audio, exist_ok=True)
    cd = os.path.join(folder, "CD")
    for name in sorted(os.listdir(cd)) if os.path.isdir(cd) else []:
        m = re.match(r"track(\d+)\.ogg$", name.lower())
        if m:
            shutil.copyfile(os.path.join(cd, name), os.path.join(audio, "track%02d.ogg" % int(m.group(1))))
    found = 0
    for key, entry in files.items():
        if not key.startswith("wave/"):
            continue
        stem, ext = os.path.splitext(key.split("/")[-1])
        if stem in sounds:
            with open(os.path.join(audio, stem + ext), "wb") as handle:
                handle.write(entry.read())
            found += 1
    for stem in sorted(sounds - {os.path.splitext(k.split("/")[-1])[0] for k in files if k.startswith("wave/")}):
        if "{" not in stem:
            log("missing sound: " + stem)
    log("audio: %d sound effects" % found)


PART_BYTES = 300000    # a part's size: the PSP compiles one at a time (24 MB in all)


def split_story(lines, log=print):
    """The translated story as several files (ch/partNN.3vs) of about PART_BYTES, so that
    only one is in memory at a time. A label's code (to the next label) moves as a whole;
    code that calls each other stays in one file (3DVN calls do not cross files), and so does
    everything reached from inside a call. A jump to another file sets _entry and switches
    to it; each file starts with a list of the labels it can be entered at. Subroutines
    called from many places (the day title cards) are copied into every file using them.

    Returns ({file: [lines]}, {label: file}, place) where place[i] is (file, line number) of
    the story's line i."""
    regions, starts = [], []
    for index, line in enumerate(lines):
        m = re.match(r"label (\w+)$", line)     # every label (L_..., and line_N from skip)
        if m:
            regions.append(m.group(1))
            starts.append(index)
    head = lines[:starts[0]] if starts else []
    bodies = {}
    for n, name in enumerate(regions):
        end = starts[n + 1] if n + 1 < len(starts) else len(lines)
        bodies[name] = (starts[n], end)
    label_region = {}
    for name, (start, end) in bodies.items():
        for index in range(start, end):
            m = re.match(r"\s*label (\w+)$", lines[index])
            if m:
                label_region[m.group(1)] = name
    calls, jumps, size = {}, {}, {}
    for name, (start, end) in bodies.items():
        calls[name], jumps[name] = set(), set()
        size[name] = sum(len(lines[i]) + 1 for i in range(start, end))
        for index in range(start, end):
            m = re.match(r"\s*(call|jump) (\w+)$", lines[index])
            if m and m.group(2) in label_region:
                (calls if m.group(1) == "call" else jumps)[name].add(label_region[m.group(2)])
    order = {name: n for n, name in enumerate(regions)}

    def falls_through(name):
        start, end = bodies[name]
        last = next((lines[i].strip() for i in range(end - 1, start - 1, -1) if lines[i].strip()), "")
        return not (last in ("return", "stop") or last.startswith("jump "))

    nxt = {regions[n]: regions[n + 1] for n in range(len(regions) - 1)}
    callers = {}
    for name in regions:
        for target in calls[name]:
            callers.setdefault(target, set()).add(name)
    shared = {name for name, who in callers.items() if len(who) > 8}     # right_phase, ...
    # everything reached inside a call stays with its caller
    inside = set()
    todo = [t for name in regions for t in calls[name] if t not in shared]
    while todo:
        name = todo.pop()
        if name in inside:
            continue
        inside.add(name)
        todo += [t for t in jumps[name] | calls[name] if t not in shared]
        if falls_through(name) and name in nxt:
            todo.append(nxt[name])
    parent = {name: name for name in regions}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a, b):
        parent[find(a)] = find(b)
    for name in regions:
        for target in calls[name]:
            if target not in shared:
                union(name, target)
        if name in inside:
            for target in jumps[name]:
                if target not in shared:
                    union(name, target)
            if falls_through(name) and name in nxt:
                union(name, nxt[name])
    groups = {}
    for name in regions:
        if name not in shared:
            groups.setdefault(find(name), []).append(name)
    files, current, used = [], [], 0
    for members in sorted(groups.values(), key=lambda m: min(order[x] for x in m)):
        weight = sum(size[x] for x in members)
        if current and used + weight > PART_BYTES:
            files.append(current)
            current, used = [], 0
        current += members
        used += weight
    if current:
        files.append(current)
    file_of = {}
    for n, members in enumerate(files):
        for name in members:
            file_of[name] = "ch/part%02d" % (n + 1)
    label_file = {label: file_of.get(region) for label, region in label_region.items()}
    entries = {}            # file -> labels entered from elsewhere
    out, place = {}, {}
    for n, members in enumerate(files):
        name_of_file = "ch/part%02d" % (n + 1)
        members = sorted(members, key=order.get)
        need_shared = {t for x in members for t in calls[x] if t in shared}
        text = []
        for name in members + sorted(need_shared, key=order.get):
            start, end = bodies[name]
            for index in range(start, end):
                line = lines[index]
                m = re.match(r"(\s*)jump (\w+)$", line)
                target = label_file.get(m.group(2)) if m else None
                if name not in shared:
                    place.setdefault(index, (name_of_file, len(text)))
                if m and target and target != name_of_file:
                    entries.setdefault(target, set()).add(m.group(2))
                    text += ['%sset _entry = "%s"' % (m.group(1), m.group(2)),
                             '%sscript "%s"' % (m.group(1), target)]
                    continue
                m = re.match(r"\s*call (\w+)$", line)
                if m and m.group(1) in label_region and label_region[m.group(1)] not in shared \
                        and label_file.get(m.group(1)) != name_of_file:
                    raise ValueError("call across files: %s -> %s" % (name, m.group(1)))
                text.append(line)
            if falls_through(name) and name in nxt and name not in shared:
                target = nxt[name]
                if file_of.get(target, name_of_file) == name_of_file:
                    text.append("jump " + target)
                else:
                    entries.setdefault(file_of[target], set()).add(target)
                    text += ['set _entry = "%s"' % target, 'script "%s"' % file_of[target]]
        out[name_of_file] = text
    return out, label_file, place, entries, head


def write_parts(out_dir, parts, entries, head, extra_entries=()):
    """Writes ch/partNN.3vs, each opening with its entry list. Returns {file: header lines}."""
    offsets = {}
    for name, text in parts.items():
        wanted = sorted(entries.get(name, set()) | {e for e, f in extra_entries if f == name})
        header = ["# Tsukihime, part of the story translated from nscript.dat by import_tsukihime.py.",
                  "# Entered with _entry set to one of these labels (from another part or main.3vs)."]
        header += head
        for label in wanted:
            header += ['if _entry == "%s"' % label, "  jump " + label, "end"]
        header.append("stop")
        offsets[name] = len(header)
        with open(os.path.join(out_dir, name + ".3vs"), "w", encoding="utf-8") as handle:
            handle.write("\n".join(header + text) + "\n")
    return offsets


def translate(folder, out_dir, assets, log=print, translator=None):
    t = translator or Translator(nscripter.read_script(folder), assets)
    lines = t.translate()
    referenced = set(re.findall(r"^\s*(?:jump|call)\s+(L_\w+)", "\n".join(lines), re.M))
    for name in sorted(SKIP_LABELS):
        label = label_name(name)
        if label in referenced and label not in t.labels:
            lines += ["label " + label, STUBS.get(name, "stop")]
    for label in sorted(referenced - t.labels - {label_name(n) for n in SKIP_LABELS}):
        log("jump to a label that is not translated: " + label)
        lines += ["label " + label, "stop"]
    os.makedirs(os.path.join(out_dir, "ch"), exist_ok=True)
    old = os.path.join(out_dir, "ch", "story.3vs")
    if os.path.exists(old):
        os.remove(old)
    for name in os.listdir(os.path.join(out_dir, "ch")):
        if re.match(r"part\d+\.3vs$", name):
            os.remove(os.path.join(out_dir, "ch", name))
    parts, label_file, place, entries, head = split_story(lines, log)
    starts = [(label, label_file[label]) for label in ENTRY_LABELS]
    offsets = write_parts(out_dir, parts, entries, head, starts)
    t.parts = parts
    t.label_file = label_file
    t.part_lines = {i: (f, n + offsets[f]) for i, (f, n) in place.items()}   # 0-based line in the file
    log("story: %d files (%s)" % (len(parts), ", ".join("%s %d KB" % (f, sum(len(x) + 1 for x in parts[f]) // 1024)
                                                     for f in sorted(parts))))
    for key, count in sorted(t.unknown.items(), key=lambda kv: -kv[1])[:40]:
        log("not translated: %s (%d)" % (key, count))
    return t


def write_onscripter_map(game, out_dir, t, assets):
    """onscripter.map: what 3DVN's in-app save bridge (source/onscripter_bridge.c; the
    ONScripter game's Sync Saves, platform/onscripter/README.md "Save sync" (b)) needs to
    carry a saveN.dat to this conversion and back without the translator:
      onscripter-map 1
      script SIZE           nscript.dat's size (the map belongs to that script)
      place SRC_W SRC_H SCREEN_X SCALE   where `ld` puts a standing picture (Translator.place)
      L NS PART LINE        NScripter line NS (1-based) on (until the next L): the first 3DVN
                            line placed at or after it is line LINE (0-based) of ch/partPART.3vs
      I STEM KIND MASKED TINT W H PATH   a picture: its 3DVN name, bg / sprite, NScripter
                            mask (0/1), monocro tint (or -), size in the original (0 0 if not
                            known), archive path"""
    import bisect
    placed = sorted(t.part_lines)
    lines = ["onscripter-map 1",
             "script %d" % os.path.getsize(os.path.join(game, "nscript.dat")),
             "place %d %d %d %g" % (SRC_W, SRC_H, SCREEN_X, SCALE)]
    previous = None
    for number in sorted(t.line_map):
        at = bisect.bisect_left(placed, t.line_map[number])
        if at >= len(placed):
            break
        name, line = t.part_lines[placed[at]]
        value = (int(name[len("ch/part"):]), line)
        if value != previous:
            lines.append("L %d %d %d" % (number, value[0], value[1]))
            previous = value
    for (path, kind, masked, tint), stem in sorted(assets.wanted.items(), key=lambda kv: kv[1]):
        size = assets.sizes.get((path.lower(), masked)) if kind == "sprite" else None
        w, h = size if size else (0, 0)
        lines.append("I %s %s %d %s %d %d %s" % (stem, kind, 1 if masked else 0, tint or "-", w, h,
                                                path.replace("/", "\\")))
    with open(os.path.join(out_dir, "onscripter.map"), "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")
    return len(lines)


# Labels main.3vs and extras.3vs start the story at.
ENTRY_LABELS = ("L_f20", "L_openning", "L_eclipse", "L_mmstaffroom")


def go(label, label_file, indent="    "):
    return '%sset _entry = "%s"\n%sscript "%s"' % (indent, label, indent, label_file[label])


ALL_CLEAR = ("g_v216 >= 1 and g_v217 >= 1 and g_v218 >= 1 and g_v219 >= 1 and g_v220 >= 1 "
             "and g_v221 >= 1 and g_v222 >= 1 and g_v224 >= 1 and g_v225 >= 1")


def write_entry_files(out_dir, label_file):
    """main.3vs (the game-start menu), extras.3vs (what the title screens offered after
    clearing routes), endings.txt, game.3vc. The story is in ch/partNN.3vs: main.3vs and
    extras.3vs start it at a label by setting _entry and switching to that label's file
    (a part that returns with nothing to return to ends, back to the title menu)."""
    def write(name, text):
        with open(os.path.join(out_dir, name), "w", encoding="utf-8") as handle:
            handle.write(text)
    write("main.3vs", """# Tsukihime (mirror moon English v1.2), converted for 3DVN by import_tsukihime.py.
# The game-start menu. The story is ch/partNN.3vs, NScripter's own labels and variables.
# The first start shows the prologue, as the original does.
set g_v200 += 1
if g_v200 == 1
%s
end
menu
  choice "Begin the story"
    page
    music stop
%s
  choice "Prologue"
    page
    music stop
%s
end
""" % (go("L_openning", label_file, "  "), go("L_f20", label_file), go("L_openning", label_file)))
    write("extras.3vs", """# Tsukihime extras: what the original title screen unlocks.
music track08
set all_clear = g_v216 and g_v217 and g_v218 and g_v219 and g_v220
set all_clear = all_clear and g_v221 and g_v222 and g_v224 and g_v225
menu
  choice "Prologue"
    music stop
%s
  choice "Eclipse" if all_clear
    music stop
%s
  choice "Staff room" if g_v215 >= 1
    music stop
%s
  choice "Back"
    stop
end
""" % (go("L_openning", label_file), go("L_eclipse", label_file), go("L_mmstaffroom", label_file)))
    write("endings.txt", """# Tsukihime endings (the original's ending list): name = global flag
Arcueid - True End = g_v216
Arcueid - Good End = g_v217
Ciel - True End = g_v218
Ciel - Good End = g_v219
Akiha - True End = g_v220
Akiha - Good End = g_v221
Hisui - True End = g_v224
Hisui - Good End = g_v225
Kohaku - True End = g_v222
""")
    write("game.3vc", """# Tsukihime, converted for 3DVN.
title Tsukihime
menu_title Tsukihime
accent #B8A0D8
panel #0E0C14
text #EEEAF4
default_display nvl
nvl_accumulate 1
nvl_names 0
nvl_dim 120
nvl_border 0
nvl_margin_x 14
nvl_margin_y 12
text_size 46
""")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("game")
    parser.add_argument("out")
    parser.add_argument("--script-only", action="store_true")
    args = parser.parse_args()
    files = nscripter.open_game(args.game)
    assets = Assets(files, args.out)
    t = translate(args.game, args.out, assets)
    write_entry_files(args.out, t.label_file)
    print("onscripter.map: %d lines" % write_onscripter_map(args.game, args.out, t, assets))
    if not args.script_only:
        done, missing = assets.convert()
        print("pictures: %d converted, %d missing" % (done, missing))
        copy_audio(args.game, files, args.out, t.sounds)
    print("%d lines, %d labels, %d variables, %d pictures" % (len(t.out), len(t.labels), len(t.vars),
                                                             len(assets.wanted)))


if __name__ == "__main__":
    main()
