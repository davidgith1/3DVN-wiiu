#!/usr/bin/env python3
"""Converts scenes of the Steam STEINS;GATE (2016) into a 3DVN game folder.

    python3 tools/import_steinsgate.py --steam "STEINS;GATE folder" --out GAME_FOLDER
        [--patch SGPatch-v2.2.0-Setup.zip | enscript.mpk] [--all | --chapters N | --scenes SG00_01,...]

--all converts the whole game as MAIN00 plays it: every chapter, the routes and their six
endings (FLOW), a script file per scene (s/SGcc_nn.3vs). The player's phone decides, as in
the game: calls answered, mails opened in time or replied to, D-mails sent (see TRIGGERS).
--chapters N stops after chapter N; --scenes converts the scenes given into one main.3vs.

Reads your own copy at conversion time: nothing from the game is in this repository.
--patch takes Committee of Zero's Steam patch (its zip, or its enscript.mpk) for their
English script; without it the official English is used.

The scripts are MAGES. SC3 (tools/sg_sc3.py); their text is decoded with Committee of
Zero's sc3tools character table (tools/data/sghd_charset.utf8, MIT). Per scene: lines with
speakers and voices, backgrounds, music, sound effects and waits, characters; the game's
dialogue box with a free font like its own (Noto Sans). Blocks are put in story order by
their string numbers (the scripts run them as threads). Needs Pillow.
"""
import argparse
import datetime
import glob
import io
import os
import re
import struct
import sys
import unicodedata
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sg_sc3 as SC3   # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
STOP = {(0, 0x00), (0, 0x06), (0, 0x07), (0, 0x0C), (0, 0x0E)}   # End, Halt, Jump, JumpFar, Return
SD_BG = (427, 240)     # 1920x1080 / 4.5: fills the 427x240 wide screen (the 3DS crops the sides)
SD_SCALE = 1080 / 240
# the phone on screen: flag 2600 (Impacto's SF_Phone_Open) set / cleared by the scene itself or
# by a MACROSYS2 macro (buffer 7) the scene calls
PHONE_FLAG = 2600
# the @channel browser: phone macro 145 opens it at page ScrWork[1], ScrWork[6836] turns the
# page, 154 shows it, 141 closes it; page N is _ATCH.SCX's attachment N (SG01_08: 0-6, the
# playthrough's pages in order; SG02_02: 7, 8)
BBS_OPEN, BBS_PAGE_WORK, BBS_SHOW, BBS_CLOSE = 145, 6836, 154, 141
# picture buffers (MACROSYS): buffer 1 << k is shown while flag 2400 + k is set; macro 6 + k
# resets its settings (order 0); ScrWork[4500 + 40k + 8] is its place in the drawing order;
# macro 425 brings buffer 2's picture in as the scene's (buffer 1's)
LAYERS, LAYER_FLAG, LAYER_WORK, LAYER_STRIDE, LAYER_PRIO = 8, 2400, 4500, 40, 8
# field 11 = 16 with a colour: a tint over what is behind, field 10 / 256 strong (the game's
# darkened scenes: black at 128); macros 504 and 510 bring in the buffer just loaded
LAYER_LEVEL, LAYER_MODE, TINT_MODE = 10, 11, 16
# mode 22: the picture in grey and negative (once: SG01_07, the shop behind Suzuha as Okabe
# first sees her; measured from the playthrough: 255 - its brightness)
NEGATIVE_MODE = 22
# a colour buffer (mode 16) through mask.mpk's picture 17 (0 at the top and bottom edges, 255 in
# the middle): the colour where the mask is below its level, field 15 the soft edge. The game's
# letterbox, 122 times: black bands over the picture and the characters (SG07_02, measured
# from the playthrough). 3DVN: a picture of it in front of everything, sprite LETTERBOX_SPRITE
LETTERBOX_MASK, LETTERBOX_SPRITE = 17, "ch9"
TINT_SPRITE = "ch8"   # the screen's colour, when in front of the characters
# pictures over the whole screen (the screen's colour, dips, the letterbox): 431 wide from x -15,
# a little past the 426.7-wide background (at -13.3) on both sides: at -13 a 427-wide one left
# its first pixel column uncovered on a phone held upright (a line of the picture beside black)
FULL_X, FULL_SD, FULL_HD = -15, (431, 240), (1940, 1080)
# MACROSYS 503 + k (label 490) fades buffer k in: shown, its mode back to 0; 525 + k (label
# 511) fades it out: hidden, mode 0 (SG01_07: the shop back from negative behind Suzuha)
LAYER_FADE_IN = {503 + k: k for k in range(8)}
LAYER_FADE_OUT = {525 + k: k for k in range(8)}
# an inset picture (IBG..., cut out) over the scene is drawn in front of the characters, as
# a sprite in the last slot ("_b": 3DVN draws those after the others); field 0 / 32 is its
# shift right in 1920 pixels (the capsule toys: 8032, 251 px as in the playthrough)
INSET_SLOT, LAYER_X = 7, 0
# macro 395 moves the character loaded last to ScrWork[5100] (Mayuri beside the capsule toys)
CHA_MOVE, CHA_MOVE_X = 395, 5100
LAYER_FIELDS = {LAYER_PRIO: "prio", LAYER_LEVEL: "level", LAYER_MODE: "mode", LAYER_X: "x", 1: "y", 13: "bright", 14: "mask", 15: "soft",
                2: "rx", 3: "ry", 4: "zoom", 5: "rw", 6: "rh", 9: "view"}
# a buffer's view of its picture (1280x720 screen units): field 9 = 2: centred on (x, y) at
# zoom / 1000; field 9 = 1: the rectangle rx, ry, rw, rh. The cafe in chapter 1, the lab's
# close-ups: as in the playthrough
VIEW_FIELDS = ("x", "y", "rx", "ry", "zoom", "rw", "rh", "view")
LAYER_RESET = {6 + k: k for k in range(8)}
# the game's pans and zooms: a loop in the scene (ScrWork[1] counting up to ScrWork[2] frames)
# around opcode 01:05's eased step (sub 6; 5 straight) on slot 2400 + 10k + f, buffer k's view
# field f (0-6), then the end values written. 3DVN: the whole picture with "camera bg" eased
# from the first view to the last, then the cropped picture as before (saves keep that)
MOVE_SLOT, MOVE_FIELDS, MOVE_FRAMES_WORK = 2400, range(7), 2
LAYER_IN = 425
# a buffer in mode 15 fades through its mask (field 14, mask.mpk; field 15 its soft edge) over
# ScrWork[1022] frames: about 110 times (masks 18, 2, 6, 3, 10, 14; 8-64 frames). 3DVN: "bg ...
# rule maskNN soft S": a picture fading in comes through the mask's bright parts first
# ("reverse"); one fading out leaves through its dark parts first (the playthrough, mask 2 in
# SG01_01: in left to right, out right to left)
MASK_MODE, FADE_FRAMES_WORK = 15, 1022
SCREEN_ZOOM_LAYER = 7
# macro 760 (MACROSYS 889, which clears flags 2400 + k) takes the pictures off: chapter 1's
# title before its opening picture. Its relatives 763 / 774 keep buffer 1 (SG01_08: bg22a back
# after a black overlay), and a new scene picture clears the other buffers anyway
LAYERS_OUT = {760}
PHONE_MACROS = {47: "phone up", 209: "phone up", 18: "phone down", 220: "phone down",
                367: "phone down", 413: "phone down", 415: "phone down", 440: "phone down"}
# characters: CHAload (buffer, 1 << k, sheet) loads character buffer k; its ScrWork block is
# CHA_WORK + CHA_STRIDE * k with x (on a 1280-wide screen, 640 the centre) at CHA_X and the
# face (the .lay's 0x2000000N) at CHA_FACE, set by the scene after the load. MACROSYS macros
# (buffer 6) 63 + k reset buffer k (x 640, face 1); 163 and the like then show it (3DVN: at
# the next line); 29 and 336 take them all away
CHA_WORK, CHA_STRIDE, CHA_X, CHA_FACE = 5100, 40, 0, 12
# and its height (field 1; 360 the middle) and scale (5 / 6, per mille), reset to 360 / 1000
CHA_FIELDS = {CHA_X: "x", 1: "y", 5: "zx", 6: "zy", 7: "alpha", CHA_FACE: "face"}
# field 7: how opaque (256 as reset; 128 a ghost: SG06_24S, SG07_02's memories); a ghost set to
# 0 or faded out (N - a counter, in a loop) goes
# field 8: the character's colour, multiplied in (white as it is); MACROSYS 116 sets all eight to
# the light of the background ScrWork[1] (its table at label 126: night pictures 0xC7CFCF,
# evening ones 0xFFFBDB, the rest white), through 930, unless the table says 0
CHA_LIGHT, LIGHT_MACRO, LIGHT_TABLE_LABEL = 8, 116, 126
CHA_RESET = {63 + k: k for k in range(8)}
# characters leave: 29 releases them all, 336 takes them away (as the playthrough shows: e.g.
# before the explosion); 1142-1145 start the game's cut transition (label 1301) to another
# shot, as does BGswap
CHA_CLEAR = {29, 336}
CHA_CUT = {1142, 1143, 1144, 1145, 252}   # 252: the playthrough (Mayuri gone at the second
# capsule-toy inset; her first pose gone before the second as Okabe returns to the hall);
# 334 flashes the screen (a fade on buffer 2) and the characters go: the scream in the hall
CHA_FLASH = 334
# the game's cuts are 1142, a buffer loaded, 1144: 1144 brings in the buffer whose bit is the low
# byte of ScrWork[51] (2 mostly, 16; the high bits pick the transition)
CUT_WORK = 51
CUT_IN = 1144
# flag 2410 off: the characters on screen step aside (kept); on again: whoever came meanwhile
# goes and they are back (chapter 1: the intro's Mayuri gives way to the memory of her first
# day at the lab, then returns, as in the playthrough)
CHA_ASIDE_FLAGS = (2410, 2411)   # 2411: Daru gives way to the lab's homepage (SG01_03)
# the names on the name plate: off-white as in the game (3DVN tints them with its accent colour,
# orange, otherwise); measured from the playthrough
NAME_COLOR = "#e4e1dd"
# flag 2616: the date plate on every screen (the prologue: from Okabe's first mail; off for
# Kurisu's death until the hall; each chapter turns it on)
PLATE_FLAG = 2616
CHA_CUT.add(CHA_FLASH)


# ---------------------------------------------------------------------------- archives
def ogg_rate_samples(data):
    """an Ogg Vorbis file's sample rate and length in samples (the last page's granule)"""
    head = data.find(b"\x01vorbis")
    last = data.rfind(b"OggS")
    if head < 0 or last < 0:
        return 0, 0
    return struct.unpack_from("<I", data, head + 12)[0], struct.unpack_from("<q", data, last + 6)[0]


class Mpk:
    """A MAGES. MPK v2 archive: entries by id and by name."""

    def __init__(self, path=None, data=None):
        self.f = open(path, "rb") if path else io.BytesIO(data)
        head = self.f.read(16)
        if head[:4] != b"MPK\0":
            raise ValueError(f"not an MPK archive: {path}")
        count = struct.unpack("<Q", head[8:16])[0]
        self.f.seek(0x40)
        self.by_id, self.by_name = {}, {}
        for _ in range(count):
            e = self.f.read(256)
            _, eid, off, size, _ = struct.unpack("<IIQQQ", e[:32])
            name = e[32:].split(b"\0")[0].decode()
            self.by_id[eid] = (name, off, size)
            self.by_name[name.upper()] = (name, off, size)

    def read(self, entry):
        _, off, size = entry
        self.f.seek(off)
        return self.f.read(size)

    def name(self, eid):
        return self.by_id[eid][0] if eid in self.by_id else None


# ---------------------------------------------------------------------------- text
CHARSET = open(os.path.join(HERE, "data", "sghd_charset.utf8"), encoding="utf-8").read()


def string_table(d):
    st, rt = struct.unpack_from("<II", d, 4)
    return [struct.unpack_from("<I", d, o)[0] for o in range(st, rt, 4)]


def decode_string(d, o, breaks=False, styled=False):
    """an SC3 string -> (speaker, text). Control codes: 00 line break, 01 name start, 02 dialogue
    start, 04 colour (expression), 09/0A/0B ruby base / ruby / end (the ruby is dropped),
    0C, 11, 12, 13 with two bytes, 15 an expression; FF the end. 0x80 | glyph id otherwise.
    styled: colour 2 (the TIPS terms) as 3DVN's [h]...[/h], colour 5 (the patch's emphasis) as
    [i]...[/i], for dialogue lines"""
    name, text, cur, ruby = [], [], None, False
    span = ""   # the open [h] / [i]
    cur = text
    i = o
    while i < len(d) and d[i] != 0xFF:
        b = d[i]
        if b >= 0x80:
            g = ((b & 0x7F) << 8) | d[i + 1]
            if not ruby:
                cur.append(CHARSET[g] if g < len(CHARSET) else "?")
            i += 2
            continue
        i += 1
        if b == 0x00:
            cur.append("\n" if breaks else " ")
        elif b == 0x01:
            cur = name
        elif b == 0x02:
            cur = text
        elif b in (0x04, 0x15):
            j = i
            while d[i] != 0:
                i += 2 if d[i] < 0x80 else {0: 2, 0x20: 3, 0x40: 4}.get(d[i] & 0x60, 6)
            i += 1
            if b == 0x04 and styled:
                colour = expr_tokens(d, j)
                if span:
                    cur.append(f"[/{span}]")
                span = {2: "h", 5: "i"}.get(colour[0] if colour else 0, "")
                if span:
                    cur.append(f"[{span}]")
        elif b == 0x09 and breaks:
            cur.append("[[")      # a mail's highlighted (reply) word starts
        elif b == 0x0A:
            ruby = True
        elif b == 0x0B:
            if breaks and not ruby:
                cur.append("]]")
            ruby = False
        elif b in (0x0C, 0x11, 0x12, 0x13):
            i += 2
    if span:
        cur.append(f"[/{span}]")
    if breaks:   # keep the line breaks (mails)
        clean = lambda s: re.sub(r"[ \t]*\n[ \t]*", "\n", re.sub(r"[ \t]+", " ",
                                 unicodedata.normalize("NFKC", "".join(s)))).strip()
    else:
        clean = lambda s: re.sub(r"\s+", " ", unicodedata.normalize("NFKC", "".join(s))).strip()
    return clean(name), clean(text)


# ---------------------------------------------------------------------------- code
def labels_of(d):
    first = struct.unpack("<I", d[4:8])[0]
    out, i = [], 12
    while i + 4 <= first:
        a = struct.unpack("<I", d[i:i + 4])[0]
        if a == 0 or a >= len(d) or (out and i >= out[0]):
            break
        out.append(a)
        i += 4
    return sorted(set(out))


def decode_at(d, i):
    g, op = d[i], d[i + 1]
    if g == 0xFE:
        r = SC3.Reader(d, i + 1)
        r.expr()
        return ("expr",), [], r.i
    key = (g & 0x7F, op)
    if key not in SC3.OPS:
        raise SC3.Bad(f"unknown {key[0]:02x}:{key[1]:02x}")
    r = SC3.Reader(d, i + 2)
    args = SC3.OPS[key](r)
    return key, args, r.i


def expr_tokens(d, i):
    """an expression's tokens: numbers, and operators as 'opNN' (0x28 ScrWork[], 0x14 =)"""
    out = []
    while d[i] != 0:
        b = d[i]
        if b < 0x80:
            out.append(f"op{b:02x}")
            i += 2
            continue
        t = b & 0x60
        if t == 0:
            v, k = b & 0x1F, 2
        elif t == 0x20:
            v, k = ((b & 0x1F) << 8) + d[i + 1], 3
        elif t == 0x40:
            v, k = ((b & 0x1F) << 16) + (d[i + 2] << 8) + d[i + 1], 4
        else:
            v, k = struct.unpack("<i", d[i + 1:i + 5])[0], 6
        out.append(v)
        i += k
    return out


# The phone's five mail threads (MAIN00 at each chapter's start, ScrWork[6825 + k]): the first
# mail of each, ("read", A, B): B if mail A was read, else none (Kurisu's chain goes on only when
# her last mail was opened: the guide's True ending flags), ("unread", A, B): B if A was not read,
# ("if", CONDITION, B): B when the script condition holds. Kurisu's chain (mail
# 297) only starts once Mayuri's ending was seen: the first playthrough always ends there, and
# her route and the True ending open on a later one (the user's rule; the scripts do not check
# it, the game's program does)
KURISU_OPENS = "g_end_mayuri == 1"
SLOTS = 5
CHAPTER_SLOTS = {
    1: [None, 388, 473, None, 576], 2: [None, 401, 483, 527, 583], 3: [None, 418, 504, 545, 592],
    4: [("if", KURISU_OPENS, 297), 425, 518, 550, 614],
    5: [("read", 334, 335), ("unread", 334, 443), 522, 573, 628],
    7: [("read", 340, 341), ("unread", 334, 448), None, None, None],
    8: [("read", 371, 377), ("unread", 334, 460), None, None, None],
    9: [("read", 380, 381), ("unread", 334, 468), None, None, None],
    10: [("read", 385, 386), None, None, None, None],
}
THREAD_ROOTS = {x if isinstance(x, int) else x[2] for slots in CHAPTER_SLOTS.values() for x in slots if x}
THREAD_READ = {x[1] for slots in CHAPTER_SLOTS.values() for x in slots if isinstance(x, tuple) and x[0] != "if"}
# the story's date (ScrWork[1430] = month * 100 + day, as 728), shown on the phone's status
# plate; the story is set in 2010
DATE_WORK = 1430
# a colour over the whole screen: ScrWork[4410] its colour (0xRRGGBB), [4411] how much (0-256),
# [4412] its place among the buffers' priorities (field 8); the characters are between 1 and 11.
# Black at 128-192 dims the scene in hundreds of places (memories, the letterbox scenes);
# SG06_07's red. 3DVN: in front of the characters a picture of it, sprite TINT_SPRITE
TINT_FRONT = 10
# the screen dipping to a colour and back (ScrWork[4400-4402], in front of everything): MACROSYS
# 730-774 (label 775) fade it in to 256 over T[48] frames, white, red or black; 777-796 (label
# 797) fade it out; the scripts also set ScrWork[4401] to 0 or 256 - (a counter) themselves. 3DVN: the same picture as the screen's colour, sprite TINT_SPRITE
DIP_WORK = 4400
DIP_IN = {**{730 + i: (0xFFFFFF, f) for i, f in enumerate((8, 8, 4, 4, 0, 0))},
          **{736 + i: (0xFF0000, f) for i, f in enumerate((256, 256, 128, 128, 90, 64, 64, 60, 32, 32, 30, 16, 16,
                                                           8, 8, 4, 4, 0, 0))},
          **{755 + i: (0x000000, f) for i, f in enumerate((256, 256, 128, 128, 90, 64, 64, 60, 32, 32, 30, 16, 16,
                                                           16, 8, 8, 4, 4, 0, 0))}}
DIP_OUT = {777: 256, 778: 256, 779: 128, 780: 128, 781: 90, 782: 64, 783: 64, 784: 60, 785: 32, 786: 32, 787: 30, 788: 16, 789: 16, 790: 16, 791: 8, 792: 8,
           793: 4, 794: 4, 795: 0, 796: 0, 797: 0}
SCREEN_TINT_WORK = 4410
# how long the next music / sound stop fades out, in frames (60 a second): set before each
# InstBGMstop (ScrWork[2190]) and InstSEstop (ScrWork[2191]), 1 to 128
BGM_FADE_WORK, SE_FADE_WORK = 2190, 2191
# the mail the phone macros (MACROSYS2) work on: ScrWork[1422] = id, then 55 / 56 / 75 / 87 (a
# mail comes in or is read) or 110 (Okabe sends one)
MAIL_WORK = 1422
MAIL_MACROS = (55, 56, 75, 87, 110)
# optional mail threads: a received mail (box 2) whose highlighted words each lead to one of
# Okabe's replies (box 3, links 1..), each reply to the next mail (its link 1). A scene's
# checkpoint (PhoneSG 19) moves on the threads in the bit mask ScrWork[1421]; bit k is the
# k-th thread to start (by date and time), a thread taking one step per checkpoint.
THREAD_WORK = 1421
# the shown phone's screen: ScrWork[6802] picks it (0 receiving, 25 "you've got mail", 19 a
# video, 20 the address book, 9 sent, 99 and others dark); MACROSYS2 macros show a mail (55),
# its attachment (61), the address book's menu (65 + 16 call / 15 mail, the contact in
# ScrWork[1423]), a call going out (210), a mail Okabe sends (110: shown as written)
SCREEN_WORK, CONTACT_WORK = 6802, 1423
# the phone's sounds (MACROSYS2, buffer 7): a call coming in (121) plays the ringtone as the
# music (BGMplay 1, ScrWork[2011]; _MAIL sets it to 48), answering (123 / 124: 125) stops it at
# once with the pick-up sound, 126 / 127 (128) stop the music, 9 rings out (a loop on sound
# channel 2), 10 / 11 stop the music, 12 / 13 the pick-up sound; 117 (119) the hang-up sound
# if the phone was in a call (ScrWork[6802] not 0). Each sets ScrWork[6802] as the game does.
RINGTONE = 48
PICK_UP, HANG_UP, RING_OUT = 157, 156, 158
SCREENS = {0: "receiving", 25: "gotmail", 19: "video", 20: "address", 9: "sent"}
CONTACTS_FIRST = 83   # _MAIL.SCX strings: name, number, name, number ... (13 contacts)
DATE_YEAR = 2010
# the plate's pieces on Steam's PHONE.DDS: the plate, its large glyphs (0-9 # * X / :, 36 apart),
# the weekdays (SUN MON TUE on one row, WED THU FRI SAT below) and the brackets, battery, signal
PLATE = (580, 1120, 941, 1211)
BIG_X, BIG_Y, BIG_W, BIG_H = 505, 1367, 28, 44
DAYS = {"SUN": (506, 1237), "MON": (582, 1237), "TUE": (659, 1237), "WED": (429, 1264),
        "THU": (506, 1264), "FRI": (583, 1264), "SAT": (659, 1264)}
DAY_W, DAY_H = 52, 26
OPEN_BRACKET, CLOSE_BRACKET = (418, 1237, 427, 1263), (483, 1237, 492, 1263)
BATTERY, SIGNAL = (456, 1213, 493, 1235), (498, 1213, 530, 1235)
MAIL_ICON = (419, 1213, 451, 1235)


# ---------------------------------------------------------------------------- the story's flow
# The player decides in "trigger windows": a phone macro (MACROSYS2 28) opens one for a few
# lines, after each of which the scene jumps away (InstFlagOnJump 1, FLAG, label) once the
# player has done something with the phone. The phone itself (in the game's program, not the
# scripts) sets FLAG: 2606 a new mail (ScrWork[1422], MACROSYS2 56) opened, 2607 a call
# (ScrWork[1423], macro 121) answered, 2614 a call made, 2615 a mail or D-mail sent. 3DVN asks
# after the window instead (a call: phonecall; a D-mail: dmail; a call to make: a menu), or, for
# a mail, looks whether the player opened it in time ("phonemail ... read VAR").
TRIGGERS = {2606: "read", 2607: "call", 2614: "dial", 2615: "send"}
# the D-mail compose threads (MACROSYS2 212-215, started in the window) and the mail each sends
DMAIL_THREADS = {212: 233, 213: 253, 214: 279, 215: 286}
SEND_WORK = 6817   # the mail Okabe sends (MACROSYS2 109)
# A scene tells MAIN00 where the story goes on: ScrWork[1023] = the next script's id
NEXT_WORK = 1023
# InstPhoneSG 2, BIT, MAIL, label: jump when the mail's bit is set (MACROSYS2: bit 0 received,
# 3 came as a notice, 1 read, 4 replied to). 3DVN: read = "read mo<MAIL>", replied = mr<MAIL>
MAIL_BITS = {1: "mo{} == 1", 4: 'mr{} != ""'}
JUMPS = {"InstJump", "InstFlagOnJump", "InstIf", "InstKeyOnJump", "InstCase"}


def label_table(d):
    """label number -> address, in the header's order (jumps name labels by number)"""
    first = struct.unpack("<I", d[4:8])[0]
    out, i, lowest = [], 12, None
    while i + 4 <= first:
        a = struct.unpack("<I", d[i:i + 4])[0]
        if a == 0 or a >= len(d) or (lowest is not None and i >= lowest):
            break
        out.append(a)
        lowest = a if lowest is None else min(lowest, a)
        i += 4
    return out


PARTIAL_BLOCKS = set()   # blocks() of the last script: those that did not decode to their end


def blocks(d):
    """(label index, [(address, opcode, name, args)]) per code block; data after an End is left"""
    labels = labels_of(d)
    PARTIAL_BLOCKS.clear()
    end_all = struct.unpack("<I", d[4:8])[0]
    for k, a in enumerate(labels):
        end = labels[k + 1] if k + 1 < len(labels) else end_all
        i, ops = a, []
        try:
            while i < end:
                j = i
                key, args, i = decode_at(d, i)
                ops.append((j, key, SC3.NAMES.get(key, "expr"), args))
        except SC3.Bad:
            if not (ops and ops[-1][1] in STOP):
                print(f"  note: block {k} decoded only in part", file=sys.stderr)
                PARTIAL_BLOCKS.add(k)
        yield k, ops


# ---------------------------------------------------------------------------- the converter
def quote(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("{", "\\{") + '"'


class Converter:
    def __init__(self, steam, out, script_mpk):
        self.steam, self.out = steam, out
        self.scripts = script_mpk
        self.official = Mpk(os.path.join(steam, "script.mpk"))
        self.arc = {n: Mpk(os.path.join(steam, n + ".mpk")) for n in ("bg", "bgm", "se", "voice", "chara", "mask")}
        self.shown = {}      # character slot -> (sprite name, x, y) shown
        self.cha = {}        # character slot -> {"eid", "x", "face"} as the script set them
        self.cha_dirty = set()
        self.sprites = {}    # (sheet eid, face) -> (sprite name, left, top) or None
        self.loops = {}      # sound channel -> a looping sound playing on it
        self.oneshots = {}   # sound channel -> the one-shot sound last started on it
        self.fade_frames = 31   # ScrWork[1022]: the next fade's frames (the macros set 31 after)
        self.wipe = None        # (mask, soft, frames, reverse) for the next picture change
        self.bgm_fade = self.se_fade = 60
        self.done = set()
        self.speakers = {}
        self.done_mails = set()
        self.phone_shown = self.phone_flag = False
        self.last_when, self.popup = "", ""
        self.current_bg = self.scene_bg = ""
        # the game's picture buffers 1, 2, 4 ... 128 (k = 0 ... 7): what each holds (an archive
        # entry, a colour "#rrggbb" or None), whether it is shown (flag 2400 + k) and its place in
        # the drawing order (ScrWork[4500 + 40k + 8]; on a tie the lower buffer is in front)
        self.layers = [dict({"pic": None, "shown": False, "prio": 0 if k == 0 else 14, "level": 0, "mode": 0,
                             "mask": 0, "soft": 16, "bright": 256},
                            **{f: 0 for f in VIEW_FIELDS}) for k in range(LAYERS)]   # as reset
        self.screen_tint = {"colour": 0, "level": 0, "prio": 100}   # ScrWork[4410-4412]
        self.pan_from = {}    # buffer -> its view fields when an eased move began (pan_lines)
        self.pan_frames, self.pan_closed, self.work2 = 0, False, 0
        self.cha_light = {}   # character buffer -> its colour (field 8, MACROSYS 116 by background)
        self.inset_shown = None   # (sprite, x, y) of the inset in front, or None
        self.last_cha = None
        self.last_loaded = 0
        self.bg_shown = None     # the picture last put on screen (bg_flush)
        self.alpha = {}          # archive entry -> it has transparent parts
        self.screen_next = []    # phone screens waiting for the next line
        self.cha_reset = set()   # character slots reset by a macro since the last line   # the picture shown; the scene's own (layer 1)
        self.cg_up, self.cg_waiting = False, {}   # an event picture up; shows held back meanwhile
        self.prelude = []   # script lines that go before the story (thread variables)
        self.read_mails = set()   # mails whose opening a decision looks at ("read mo<id>")

    def media(self, kind, eid, write):
        """copies / converts an archive entry once; returns its name (no extension) or None"""
        name = self.arc[kind].name(eid)
        if name is None:
            return None
        base = os.path.splitext(name)[0].lower()
        if (kind, base) not in self.done:
            self.done.add((kind, base))
            write(base, self.arc[kind].read(self.arc[kind].by_id[eid]))
        return base

    def write_bg(self, base, data):
        from PIL import Image
        image = Image.open(io.BytesIO(data)).convert("RGB")
        os.makedirs(os.path.join(self.out, "hd", "bg"), exist_ok=True)
        os.makedirs(os.path.join(self.out, "bg"), exist_ok=True)
        image.save(os.path.join(self.out, "hd", "bg", base + ".jpg"), quality=92)
        image.resize(SD_BG, Image.LANCZOS).save(os.path.join(self.out, "bg", base + ".jpg"), quality=90)

    def bg_rgba(self, eid):
        from PIL import Image
        return Image.open(io.BytesIO(self.arc["bg"].read(self.arc["bg"].by_id[eid]))).convert("RGBA")

    def bg_has_alpha(self, eid):
        if eid not in self.alpha:
            # a cut-out (more than a few stray see-through pixels: scene pictures have some)
            hist = self.bg_rgba(eid).getchannel("A").histogram()
            self.alpha[eid] = sum(hist[:255]) > 0.005 * sum(hist)
        return self.alpha[eid]

    def bg_visible(self):
        """what the buffers show now: a picture name for `bg` (the front one; a composite of
        the shown buffers when the front one has transparent parts, e.g. a figure cut out over
        a room), or None when nothing is shown"""
        self.letterbox_want = None
        # buffer 128 shown after a reset without a picture loaded is the game's zoom of the whole
        # screen (Mayuri close at the station in chapter 1), not its old picture: not followed here
        order = sorted((k for k, layer in enumerate(self.layers) if layer["shown"] and layer["pic"] is not None
                        and not (k == SCREEN_ZOOM_LAYER and not layer.get("loaded", True))),
                       key=lambda k: (self.layers[k]["prio"], -k))
        if not order:
            return None
        # from the front back to the first buffer that covers everything behind it
        stack = []
        self.stack_layers = []   # the buffers in it (pan_lines)
        self.inset_want = None
        while order and isinstance(self.layers[order[-1]]["pic"], int) and self.layers[order[-1]]["mode"] != TINT_MODE \
                and self.arc["bg"].name(self.layers[order[-1]]["pic"]).upper().startswith("IBG") \
                and self.bg_has_alpha(self.layers[order[-1]]["pic"]) and len(order) > 1:
            k = order.pop()
            if self.inset_want is None:   # the front one (insets over insets: rare, the front kept)
                self.inset_want = self.inset(self.layers[k]["pic"], self.layers[k]["x"] if self.layers[k]["view"] != 2 else 0,
                                             self.layers[k]["y"] if self.layers[k]["view"] != 2 else 0)
        tint = self.screen_tint
        level = min(max(tint["level"], 0), 256)
        # the screen's colour: at priority 11 and up in front of the characters too, below that
        # (1, mostly) over the pictures behind them only (the playthroughs: SG02_10's Faris
        # undimmed over the dimmed cafe; at frames both conversions place alike, 9 of 14 at 11
        # best in front, 3 of 5 at 1 best behind the characters)
        self.tint_want = None
        colour = "#%06x" % (tint["colour"] & 0xFFFFFF)
        if getattr(self, "dip", None) is not None:
            self.tint_want = self.tint_sprite("#%06x" % self.dip, 256)
        if self.tint_want is not None:
            pass
        elif level > 0 and tint["prio"] >= TINT_FRONT:
            self.tint_want = self.tint_sprite(colour, level)
        elif level > 0 and getattr(self, "dip", None) is None:
            # in front of the buffers of its priority and below
            at = next((i for i, k in enumerate(order) if self.layers[k]["prio"] > tint["prio"]), len(order))
            order = order[:at] + ["tint"] + order[at:]
        for k in reversed(order):
            if k == "tint":
                stack.append(colour if level >= 256 else "%s%02x" % (colour, level * 255 // 256))
                if level >= 256:
                    break
                continue
            pic = self.layers[k]["pic"]
            if isinstance(pic, str) and self.layers[k]["mode"] == TINT_MODE \
                    and self.layers[k].get("mask") == LETTERBOX_MASK:
                level = min(max(self.layers[k]["level"], 0), 256)
                # the playthroughs show no band at 128 and below (112 times; the bands close in
                # from about 190: SG07_02's 210 measured)
                if level > 128 and self.letterbox_want is None:
                    self.letterbox_want = self.letterbox(pic, level, max(1, self.layers[k].get("soft") or 16))
                continue
            if isinstance(pic, str) and self.layers[k]["mode"] == TINT_MODE:
                level = min(max(self.layers[k]["level"], 0), 256)
                if level == 0:
                    continue
                if level < 256:
                    pic = "%s%02x" % (pic, level * 255 // 256)   # "#rrggbbaa": see-through
            if isinstance(pic, int):
                # field 13: its brightness (256 as it is; SG09_02's memories at 128, as the
                # playthrough shows): black in front of it, if it covers what is behind
                bright = min(max(self.layers[k].get("bright", 256), 0), 256)
                if bright < 256 and not self.bg_has_alpha(pic):
                    stack.append("#000000%02x" % ((256 - bright) * 255 // 256))
                box = self.view_box(self.layers[k])
                if self.layers[k]["mode"] == NEGATIVE_MODE:
                    pic = ("n", pic, box)
                elif box is not None:
                    pic = ("z", pic, box)
            stack.append(pic)
            self.stack_layers.append(k)
            if (isinstance(pic, str) and len(pic) == 7) or (isinstance(pic, int) and not self.bg_has_alpha(pic)) \
                    or (isinstance(pic, tuple) and not self.bg_has_alpha(pic[1])):
                break
        if not stack:
            return None
        stack.reverse()
        self.base_now = stack[0][1] if isinstance(stack[0], tuple) else stack[0]
        if len(stack) == 1 and isinstance(stack[0], str) and len(stack[0]) == 7:
            return self.colour(stack[0])
        if len(stack) == 1 and isinstance(stack[0], int) and not self.bg_has_alpha(stack[0]):
            return self.media("bg", stack[0], self.write_bg)

        def label(p):
            if isinstance(p, str):
                return p[1:]
            if isinstance(p, tuple):
                return os.path.splitext(self.arc["bg"].name(p[1]))[0].lower() \
                    + ("_v%d_%d_%d_%d" % p[2] if p[2] is not None else "") + ("_neg" if p[0] == "n" else "")
            return os.path.splitext(self.arc["bg"].name(p))[0].lower()
        names = [label(p) for p in stack]
        base = "__".join(reversed(names))   # named after the front picture (ev_... stays ev_...)
        if ("bg", base) not in self.done:
            from PIL import Image
            self.done.add(("bg", base))
            image = Image.new("RGBA", (1920, 1080), (0, 0, 0, 255))
            for p in stack:
                if isinstance(p, str):
                    part = Image.new("RGBA", image.size, p)
                elif isinstance(p, tuple):   # the buffer's view: that part, filling the screen
                    part = self.bg_rgba(p[1])
                    if p[2] is not None:
                        x0, y0, x1, y1 = p[2]
                        part = part.crop((round(x0 * 1.5), round(y0 * 1.5), round(x1 * 1.5),
                                          round(y1 * 1.5))).resize(image.size, Image.LANCZOS)
                    if p[0] == "n":   # mode 22: grey, negative (as the playthrough shows)
                        from PIL import ImageOps
                        grey = ImageOps.invert(part.convert("L"))
                        part = Image.merge("RGBA", (grey, grey, grey, part.getchannel("A")))
                else:
                    part = self.bg_rgba(p)
                image.alpha_composite(part.resize(image.size) if part.size != image.size else part)
            buf = io.BytesIO()
            image.convert("RGB").save(buf, "PNG")
            self.write_bg(base, buf.getvalue())
        return base

    def bg_units(self, eid):
        """a picture's size in the 1280x720 units of the screen (1920 pixels = 1280)"""
        if not hasattr(self, "_bg_units"):
            self._bg_units = {}
        if eid not in self._bg_units:
            from PIL import Image
            w, h = Image.open(io.BytesIO(self.arc["bg"].read(self.arc["bg"].by_id[eid]))).size
            self._bg_units[eid] = (w / 1.5, h / 1.5)
        return self._bg_units[eid]

    def oversized(self, pic):
        """a picture bigger than the screen (BG10A2, BG27A: tall buildings; wide streets), shown
        a screen's worth at a time, scrolled by the buffer's x / y"""
        if not isinstance(pic, int):
            return False
        w, h = self.bg_units(pic)
        return w > 1300 or h > 740

    def view_box(self, layer):
        """the part of its picture a buffer shows (1280x720 units), or None for all of it"""
        if layer["view"] not in (1, 2) and self.oversized(layer.get("pic")):
            # x / y: where the screen's top left is on the picture (0 0: its top left; the
            # prologue's Radio Kaikan from y 916 up to 80, as the opening shows it)
            w, h = self.bg_units(layer["pic"])
            x0 = min(max(layer["x"], 0), max(w - 1280, 0))
            y0 = min(max(layer["y"], 0), max(h - 720, 0))
            return tuple(round(v) for v in (x0, y0, x0 + min(1280, w), y0 + min(720, h)))
        if layer["view"] == 2 and layer["zoom"] > 1000:
            w, h = 1280 * 1000 / layer["zoom"], 720 * 1000 / layer["zoom"]
            x0 = min(max(layer["x"] - w / 2, 0), 1280 - w)
            y0 = min(max(layer["y"] - h / 2, 0), 720 - h)
            box = (x0, y0, x0 + w, y0 + h)
        elif layer["view"] == 1 and layer["rw"] > 0 and layer["rh"] > 0 \
                and (layer["rx"], layer["ry"], layer["rw"], layer["rh"]) != (0, 0, 1280, 720):
            box = (layer["rx"], layer["ry"], min(layer["rx"] + layer["rw"], 1280), min(layer["ry"] + layer["rh"], 720))
        else:
            return None
        return tuple(round(v) for v in box)

    def inset(self, eid, shift, rise=0):
        """an inset picture as a sprite: (name, x, y) in the 400-wide scene area; `rise`: the
        buffer's y (field 1, 720-high units) moves the picture up (the IBN 5100 at y 100 in
        SG02_06 / SG02_14 / SG02_16, as in the playthroughs; at y 0 in SG09_05 where it was)"""
        base = os.path.splitext(self.arc["bg"].name(eid))[0].lower() + "_b"
        image = self.bg_rgba(eid)
        box = image.getchannel("A").point(lambda a: 255 if a else 0).getbbox()
        if ("sprites", base) not in self.done:
            from PIL import Image
            self.done.add(("sprites", base))
            cut = image.crop(box)
            for folder, scale in (("hd/sprites", 1), ("sprites", SD_SCALE)):
                os.makedirs(os.path.join(self.out, folder), exist_ok=True)
                part = cut if scale == 1 else cut.resize(
                    (max(1, round(cut.width / scale)), max(1, round(cut.height / scale))), Image.LANCZOS)
                part.save(os.path.join(self.out, folder, base + ".png"))
        x = round((box[0] + shift / 32 - 960) / SD_SCALE + 200)
        y = round((box[1] - rise * 1.5) / SD_SCALE)
        return (base, x, y)

    def colour(self, value):
        """a plain colour screen: black and white are 3DVN's own; others a picture col_rrggbb"""
        if value in ("#000000", "#ffffff"):
            return "black" if value == "#000000" else "white"
        base = "col_" + value[1:]
        if ("bg", base) not in self.done:
            from PIL import Image
            self.done.add(("bg", base))
            buf = io.BytesIO()
            Image.new("RGB", (16, 9), value).save(buf, "PNG")
            self.write_bg(base, buf.getvalue())
        return base

    def camera_lines(self):
        """buffer 128 as the game's zoom of the whole screen (shown, no picture loaded since its
        reset, a view set): "camera view" on that part, background and characters together;
        back to normal when it ends"""
        layer = self.layers[SCREEN_ZOOM_LAYER]
        box = self.view_box(layer) if layer["shown"] and not layer.get("loaded", True) else None
        if box is not None:
            x0, y0, x1, y1 = box   # 1280x720 -> the scene's 400x240 about 200,120 (x / 3 - 13.3)
            want = "camera view %.1f %.1f %.1f %.1f 0.5" % (x0 / 3 - 40 / 3, y0 / 3, (x1 - x0) / 3, (y1 - y0) / 3)
        else:
            want = "camera c 0.5"
        if want == getattr(self, "camera_now", "camera c 0.5"):
            return []
        self.camera_now = want
        return [want]

    def note_wipe(self, k, leaving):
        """a fade macro on buffer k: through its mask when it is in mask mode (else a fade)"""
        layer = self.layers[k]
        if layer["mode"] == MASK_MODE and layer.get("mask") and layer["mask"] != LETTERBOX_MASK:
            self.wipe = (layer["mask"], max(1, min(255, layer.get("soft") or 16)), self.fade_frames, leaving)
        self.fade_frames = 31

    def rule_mask(self, mask):
        """the game's mask picture as rule/maskNN.png (greyscale), once; its name"""
        base = "mask%02d" % mask
        if ("rule", base) not in self.done:
            from PIL import Image
            self.done.add(("rule", base))
            os.makedirs(os.path.join(self.out, "rule"), exist_ok=True)
            Image.open(io.BytesIO(self.arc["mask"].read(self.arc["mask"].by_id[mask]))).convert("L") \
                .save(os.path.join(self.out, "rule", base + ".png"))
        return base

    def bg_change(self, name):
        """the line for a new picture: a fade, or the game's wipe through a mask"""
        wipe, self.wipe = self.wipe, None
        if wipe is None or wipe[2] < 2:
            return f"bg {name} fade 0.4"
        mask, soft, frames, leaving = wipe
        return f"bg {name} fade {frames / 60:.2f} rule {self.rule_mask(mask)} soft {soft}" + ("" if leaving else " reverse")

    def scene_rect(self, box, units=(1280, 720)):
        """a box on a picture `units` big (None: all of it), drawn centred, in the scene's units
        (400x240 about 200,120)"""
        x0, y0, x1, y1 = box if box is not None else (0, 0) + tuple(units)
        return "%.1f %.1f %.1f %.1f" % (x0 / 3 + 200 - units[0] / 6, y0 / 3 + 120 - units[1] / 6,
                                        (x1 - x0) / 3, (y1 - y0) / 3)

    def whole_bg(self, eid):
        """an oversized picture whole, at its own shape (for camera bg)"""
        base = os.path.splitext(self.arc["bg"].name(eid))[0].lower() + "_all"
        if ("bg", base) not in self.done:
            from PIL import Image
            self.done.add(("bg", base))
            image = self.bg_rgba(eid).convert("RGB")
            os.makedirs(os.path.join(self.out, "hd", "bg"), exist_ok=True)
            os.makedirs(os.path.join(self.out, "bg"), exist_ok=True)
            image.save(os.path.join(self.out, "hd", "bg", base + ".jpg"), quality=92)
            image.resize((round(image.width / SD_SCALE), round(image.height / SD_SCALE)), Image.LANCZOS) \
                .save(os.path.join(self.out, "bg", base + ".jpg"), quality=90)
        return base

    def pan_lines(self, name):
        """the eased move (pan or zoom) of the buffer showing alone since the last line: the whole
        picture, "camera bg" from the view where it began to where it ends over its frames (the
        game waits for it); [] when there is none or it cannot be shown so"""
        moves, frames = self.pan_from, self.pan_frames
        self.pan_from, self.pan_frames, self.pan_closed = {}, 0, False
        if name is None or len(moves) != 1 or frames < 4:
            return []
        (k, old), = moves.items()
        layer = self.layers[k]
        if getattr(self, "stack_layers", None) != [k] or old["pic"] != layer["pic"] \
                or not isinstance(layer["pic"], int) or layer["mode"] == NEGATIVE_MODE:
            return []
        start, end = self.view_box(dict(layer, **old)), self.view_box(layer)
        if start == end:
            return []
        saved = {f: layer[f] for f in VIEW_FIELDS}
        units = (1280, 720)
        if self.oversized(layer["pic"]):
            if self.screen_tint["level"] > 0 or getattr(self, "dip", None) is not None:
                return []   # (whole_bg has no colour over it)
            whole, units = self.whole_bg(layer["pic"]), self.bg_units(layer["pic"])
        else:
            layer["view"] = 0
            whole = self.bg_visible()
            layer.update(saved)
            self.bg_visible()   # what goes with the end (letterbox, insets, the screen's colour)
        if whole is None:
            return []
        # from what was on screen: at once if it was this picture at the start view
        old_name = None
        if self.bg_shown is not None:
            layer.update({f: old[f] for f in VIEW_FIELDS})
            old_name = self.bg_visible()
            layer.update(saved)
            self.bg_visible()
        fade = "" if old_name == self.bg_shown else " fade 0.4"
        seconds = frames / 60
        return [f"bg {whole}{fade}", f"camera bg {self.scene_rect(start, units)} 0",
                f"camera bg {self.scene_rect(end, units)} {seconds:.2f}", f"wait {seconds:.2f}"]

    def bg_flush(self):
        """before a line (or a pause): the picture the buffers show, if it changed. The
        characters leave with a new scene picture (buffer 1's) and under an event picture or a
        colour screen; the game keeps them over effect layers"""
        name = self.bg_visible()
        pan = self.pan_lines(name) if self.pan_from else []
        if pan:
            name = self.bg_visible()   # pan_lines looked at other views
        scene = self.layers[0]["pic"]
        out = []
        if name is None or (name == self.bg_shown and not pan):
            self.wipe = None   # (a wipe to the same picture: nothing to show)
            self.scene_seen = scene
            return out + self.inset_lines() + self.letterbox_lines() + self.tint_lines() + self.camera_lines()
        covering = name.startswith(("ev_", "col_")) or name in ("black", "white")
        # a new scene picture, in buffer 1 or another (chapter 1's introductions: Daru over
        # one picture, then Mayuri alone over the lab)
        base = getattr(self, "base_now", None)
        def scene_bg(pic):   # a scene background (BG...), not an effect, event picture or colour
            return isinstance(pic, int) and self.arc["bg"].name(pic).upper().startswith("BG")
        old = getattr(self, "base_seen", None)
        new_base = old != base and scene_bg(old) and scene_bg(base)
        self.base_seen = base
        if self.shown and (scene != getattr(self, "scene_seen", None) or covering or new_base):
            out.append("hide * fade 0.3")
            self.shown = {}
        self.scene_seen = scene
        self.bg_shown = self.current_bg = name
        return out + (pan + [f"bg {name}"] if pan else [self.bg_change(name)]) + self.inset_lines() + self.letterbox_lines() + self.tint_lines() + self.camera_lines()

    def letterbox(self, colour, level, soft):
        """the letterbox picture: the colour where mask 17 is below the level, soft edge `soft`
        wide; its sprite name (in front: "_b")"""
        base = f"lbox_{colour[1:7]}_{level:03d}_{soft}_b"
        if ("sprites", base) not in self.done:
            from PIL import Image
            import numpy as np
            self.done.add(("sprites", base))
            mask = np.array(Image.open(io.BytesIO(self.arc["mask"].read(self.arc["mask"].by_id[LETTERBOX_MASK])))
                            .convert("L"))
            mask[0] = mask[1]   # its first row is white (the playthrough shows black up to the edge)
            mask = Image.fromarray(mask)
            for folder, size, full in (("hd/sprites", (1920, 1080), FULL_HD), ("sprites", (427, 240), FULL_SD)):
                m = np.asarray(mask.resize(size, Image.BILINEAR), dtype=np.float32)
                pad = (full[0] - size[0]) // 2   # its edge columns repeated out to the full width
                m = np.pad(m, ((0, 0), (pad, full[0] - size[0] - pad)), mode="edge")
                size = full
                alpha = np.clip((level - m) / soft + 0.5, 0, 1)
                rgba = np.zeros(size[::-1] + (4,), dtype=np.uint8)
                rgba[..., :3] = [int(colour[i:i + 2], 16) for i in (1, 3, 5)]
                rgba[..., 3] = (alpha * 255).round().astype(np.uint8)
                os.makedirs(os.path.join(self.out, folder), exist_ok=True)
                Image.fromarray(rgba, "RGBA").save(os.path.join(self.out, folder, base + ".png"))
        return base

    def light_table(self):
        """MACROSYS label 126: background picture -> the colour of the characters over it"""
        if not hasattr(self, "_light_table"):
            self._light_table = {}
            eid = next((k for k in self.official.by_id if (self.official.name(k) or "").upper().startswith("MACROSYS.")), None)
            if eid is not None:
                d = self.official.read(self.official.by_id[eid])
                at = struct.unpack_from("<I", d, 12 + 4 * LIGHT_TABLE_LABEL)[0]
                while at + 8 <= len(d):
                    pic, colour = struct.unpack_from("<ii", d, at)
                    if pic == -1:
                        break
                    self._light_table[pic] = colour & 0xFFFFFF
                    at += 8
        return self._light_table

    def tint_sprite(self, colour, level):
        """the screen's colour (ScrWork[4410-4412]) as a picture in front of everything"""
        base = f"tint_{colour[1:7]}_{level:03d}_b"
        if ("sprites", base) not in self.done:
            from PIL import Image
            self.done.add(("sprites", base))
            rgba = tuple(int(colour[i:i + 2], 16) for i in (1, 3, 5)) + (min(255, level * 255 // 256),)
            for folder, size in (("hd/sprites", FULL_HD), ("sprites", FULL_SD)):
                os.makedirs(os.path.join(self.out, folder), exist_ok=True)
                Image.new("RGBA", size, rgba).save(os.path.join(self.out, folder, base + ".png"))
        return base

    def tint_lines(self):
        want = getattr(self, "tint_want", None)
        if want == getattr(self, "tint_shown", None):
            return []
        self.tint_shown = want
        fade = getattr(self, "dip_fade", None)
        self.dip_fade = None
        fade = " fade %.2f" % fade if fade else (" fade 0.3" if fade is None else "")
        if want is None:
            return [f"hide {TINT_SPRITE}{fade}"]
        return [f"show {TINT_SPRITE} {want} at {FULL_X} 0{fade}"]

    def letterbox_lines(self):
        want = getattr(self, "letterbox_want", None)
        if want == getattr(self, "letterbox_shown", None):
            return []
        self.letterbox_shown = want
        if want is None:
            return [f"hide {LETTERBOX_SPRITE} fade 0.3"]
        return [f"show {LETTERBOX_SPRITE} {want} at {FULL_X} 0 fade 0.3"]

    def inset_lines(self):
        want = getattr(self, "inset_want", None)
        if want == self.inset_shown:
            return []
        self.inset_shown = want
        if want is None:
            return [f"hide ch{INSET_SLOT} fade 0.3"]
        return [f"show ch{INSET_SLOT} {want[0]} at {want[1]} {want[2]} fade 0.3"]

    def sprite(self, eid, face=1):
        """character eid (its sheet; eid + 1 is its .lay) and face -> (sprite name, left, top) or
        None, composed once: the body (state 1), the face (0x2000000N; the first one if the
        sheet has no face N) and its closed mouth (0x40000N00), 30x30 tiles placed around the
        centre of a 1920x1080 screen as the game does at x 640 (of 1280), cut at its bottom
        edge; left / top: where the cut picture's corner was on that screen. The sizes are the
        sheets' own: NAME_AL* close-ups, _AM* standing, _AS* further away"""
        return self.sprite_at(eid, face)

    def sprite_at(self, eid, face=1, zx=1000, zy=1000, height=360, light=0xFFFFFF, alpha=256):
        """sprite() at the character buffer's scale (fields 5 / 6, per mille, about its point)
        and height (field 1, 360 the middle of the 720-high screen): the body composed below the
        screen too, then scaled and moved, then cut at the screen's bottom edge (SG07_02:
        Suzuha's face twice as large)"""
        key = (eid, face) if (zx, zy, height) == (1000, 1000, 360) else (eid, face, zx, zy, height)
        light &= 0xFFFFFF
        if light != 0xFFFFFF:
            key = key + ("light", light)
        if alpha < 256:
            key = key + ("alpha", alpha)
        if key in self.sprites:
            return self.sprites[key]
        self.sprites[key] = None
        from PIL import Image
        sheet_name = self.arc["chara"].name(eid)
        lay = self.arc["chara"].by_id.get(eid + 1)
        if sheet_name is None or lay is None:
            return None
        sheet = Image.open(io.BytesIO(self.arc["chara"].read(self.arc["chara"].by_id[eid]))).convert("RGBA")
        d = self.arc["chara"].read(lay)
        count = struct.unpack_from("<i", d, 0)[0]
        states = {}
        for k in range(count):
            sid, start, n = struct.unpack_from("<iii", d, 8 + 12 * k)
            states[sid & 0xFFFFFFFF] = (start, n)
        faces = sorted(s for s in states if s >> 28 == 2)
        if 0x20000000 | face not in states:
            face = faces[0] & 0xFFFF if faces else 0
        base = os.path.splitext(sheet_name)[0].lower() + f"_f{face}"
        if (zx, zy) != (1000, 1000):
            base += f"_z{zx}" if zx == zy else f"_z{zx}x{zy}"
        if height != 360:
            base += f"_y{height}"
        if light != 0xFFFFFF:
            base += f"_l{light:06x}"
        if alpha < 256:
            base += f"_a{alpha}"
        table = 8 + 12 * count
        tall = 2160 if (zx, zy, height) != (1000, 1000, 360) else 1080   # the body below the screen, to scale up

        def compose(mouth):
            canvas = Image.new("RGBA", (1920, tall), (0, 0, 0, 0))
            for sid in (1, 0x20000000 | face, 0x40000000 | (face << 8) | mouth):
                if sid not in states:
                    continue
                start, n = states[sid]
                for j in range(n):
                    x, y, u, v = struct.unpack_from("<ffff", d, table + 16 * (start + j))
                    tile = sheet.crop((int(u), int(v), int(u) + 30, int(v) + 30))
                    canvas.alpha_composite(tile, (int(960 + x), int(540 + y)))
            if tall == 1080:
                return canvas
            # scaled about the point (960, 540), moved by the height, onto the screen's 1920x1080
            w, h = max(1, round(1920 * zx / 1000)), max(1, round(tall * zy / 1000))
            big = canvas.resize((w, h), Image.LANCZOS)
            screen = Image.new("RGBA", (1920, 1080), (0, 0, 0, 0))
            screen.paste(big, (round(960 - 960 * zx / 1000), round(540 - 540 * zy / 1000 + (height - 360) * 1.5)))
            return screen
        closed = compose(0)
        box = closed.getbbox()
        if box is None:
            return None
        crop = (box[0], box[1], box[2], 1080)     # stands on the screen's bottom edge
        # the mouth's other two frames (_m1, _m2): 3DVN moves the mouth while this character's
        # voice plays (voice files and sprites share their prefix: may_0001, may_ama_f3)
        frames = [("", closed)]
        for mouth in (1, 2):
            if 0x40000000 | (face << 8) | mouth in states:
                frames.append((f"_m{mouth}", compose(mouth)))
        for suffix, canvas in frames:
            canvas = canvas.crop(crop)
            if light != 0xFFFFFF:   # the background's light on the character (MACROSYS 116)
                from PIL import ImageChops
                rgb = ImageChops.multiply(canvas.convert("RGB"),
                                          Image.new("RGB", canvas.size, ((light >> 16) & 255, (light >> 8) & 255, light & 255)))
                canvas = Image.merge("RGBA", rgb.split() + (canvas.getchannel("A"),))
            if alpha < 256:   # see-through (field 7)
                canvas.putalpha(canvas.getchannel("A").point(lambda a: a * alpha // 256))
            for folder, scale in (("hd/sprites", 1), ("sprites", SD_SCALE)):
                os.makedirs(os.path.join(self.out, folder), exist_ok=True)
                image = canvas if scale == 1 else canvas.resize(
                    (max(1, round(canvas.width / scale)), max(1, round(canvas.height / scale))), Image.LANCZOS)
                image.save(os.path.join(self.out, folder, base + suffix + ".png"))
        self.done.add(("chara", base))
        self.sprites[key] = (base, box[0], box[1])
        return self.sprites[key]

    def cha_work(self, t):
        """a script's ScrWork[N] = V (tokens t) on a character buffer's x or face: noted; True
        if it was one"""
        if len(t) > 4 and t[0] == "op28" and t[2] == "op14" and isinstance(t[1], int) and isinstance(t[3], int) \
                and t[4] == "op04" and CHA_WORK <= t[1] < CHA_WORK + 8 * CHA_STRIDE \
                and (t[1] - CHA_WORK) % CHA_STRIDE == 7:
            slot = (t[1] - CHA_WORK) // CHA_STRIDE   # fading out: a ghost goes
            cha = self.cha.setdefault(slot, {"eid": None, "x": 640, "face": 1})
            if cha.get("alpha", 256) < 256:
                cha["alpha"] = 0
                self.cha_dirty.add(slot)
            return True
        if not (len(t) == 4 and t[0] == "op28" and t[2] == "op14" and isinstance(t[1], int)
                and isinstance(t[3], int) and CHA_WORK <= t[1] < CHA_WORK + 8 * CHA_STRIDE):
            return False
        slot, field = divmod(t[1] - CHA_WORK, CHA_STRIDE)
        if field == CHA_LIGHT:
            self.cha_light[slot] = t[3]
            self.cha_dirty.add(slot)
            return True
        if field not in CHA_FIELDS:
            return False
        cha = self.cha.setdefault(slot, {"eid": None, "x": 640, "face": 1})
        if field == 7 and t[3] <= 0 and cha.get("alpha", 256) >= 256:
            # 0 on a character seen whole: a copy kept out of sight for MACROSYS's swaps
            # (455 / 463 bring it back at 256), not followed
            return True
        cha[CHA_FIELDS[field]] = t[3]
        self.cha_dirty.add(slot)
        return True

    def cha_show(self):
        """the characters loaded or changed since the last line: shown where the script put
        them (their x on its 1280-wide screen; 640 the centre), before that line"""
        out = []
        for slot in sorted(self.cha_reset - self.cha_dirty):   # reset and not loaded again: gone
            if slot in self.shown:
                del self.shown[slot]
                out.append(f"hide ch{slot} fade 0.3")
        self.cha_reset = set()
        for slot in sorted(self.cha_dirty):
            cha = self.cha.get(slot)
            alpha = min(256, cha.get("alpha", 256)) if cha else 256
            made = self.sprite_at(cha["eid"], cha["face"], cha.get("zx", 1000), cha.get("zy", 1000),
                                  cha.get("y", 360), self.cha_light.get(slot, 0xFFFFFF), alpha) \
                if cha and cha["eid"] is not None and alpha > 0 else None
            if made is None:
                if alpha <= 0 and slot in self.shown:   # gone from sight (field 7 at 0)
                    del self.shown[slot]
                    out.append(f"hide ch{slot} fade 0.3")
                continue
            name, left, top = made
            # 1920x1080 -> the 400-wide scene area of the 427x240 screen (its centre at 200)
            x = round((left + (cha["x"] - 640) * 1.5 - 960) / SD_SCALE + 200)
            y = 240 - max(1, round((1080 - top) / SD_SCALE))   # its bottom on the screen's
            if self.shown.get(slot) == (name, x, y):
                continue
            # fading in when the character comes; a new face or place on screen swaps at once,
            # as in the game (a cross-fade showed both pictures over each other)
            fade = "" if slot in self.shown else " fade 0.3"
            self.shown[slot] = (name, x, y)
            out.append(f"show ch{slot} {name} at {x} {y}{fade}")
        self.cha_dirty = set()
        return out

    def cha_clear(self):
        """a macro that takes every character away (and resets their buffers)"""
        out = ["hide * fade 0.3"] if self.shown else []
        self.shown, self.cha, self.cha_dirty = {}, {}, set()
        return out

    def cg_cover(self, lines):
        """an event picture (ev_...) covers the characters in the game: their shows wait until
        a background of the scene comes back (and are dropped if they are hidden first)"""
        out = []
        for line in lines:
            if line.startswith("bg "):
                self.cg_up = line.split()[1].lower().startswith(("ev_", "col_"))
                out.append(line)
                if not self.cg_up and self.cg_waiting:
                    out += [re.sub(r"( fade [0-9.]+)?$", " fade 0.3", l, count=1) for l in self.cg_waiting.values()]
                    self.cg_waiting = {}
                continue
            if line.startswith("hide "):
                target = line.split()[1]
                if target == "*":
                    self.cg_waiting = {}
                else:
                    self.cg_waiting.pop(target, None)
            if line.startswith("show ") and self.cg_up:
                self.cg_waiting[line.split()[1]] = line
                continue
            out.append(line)
        return out

    def contact_entry(self, index):
        """the address book's contact `index`: (name, number)"""
        self.mail(-1)
        d, offs, _ = self._mails
        at = CONTACTS_FIRST + 2 * index
        if at + 1 >= len(offs):
            return "", ""
        return decode_string(d, offs[at])[1], decode_string(d, offs[at + 1])[1]

    def screen(self, kind, *args):
        """a phone screen line; the address book lists the contacts with names"""
        if kind == "address":
            names, selected = [], 0
            for i in range(13):
                name = self.contact_entry(i)[0]
                if name:
                    if i == getattr(self, "contact", 0):
                        selected = len(names)
                    names.append(name)
            args = ("|".join(names), str(selected), getattr(self, "popup", ""))
        return " ".join(["phone screen", kind] + [quote(a) for a in args])

    def mail_records(self):
        self.mail(-1)
        return self._mails[2]

    def chapter_start(self, chapter):
        """script lines for a chapter's start: its mail threads in the phone's five slots
        (CHAPTER_SLOTS, MAIN00's ScrWork[6825-6829]), each thread from its first mail"""
        self.slot_roots = {}
        self.thread_mask = 0   # no slot picked yet (Kurisu's moves anyway)
        out = []
        for k, slot in enumerate(CHAPTER_SLOTS.get(chapter, [None] * SLOTS)):
            choices = []   # (condition or None, root)
            if isinstance(slot, int):
                choices = [(None, slot)]
            elif isinstance(slot, tuple) and slot[0] == "read":     # the last one read: go on
                choices = [(f"mo{slot[1]} == 1", slot[2])]
            elif isinstance(slot, tuple) and slot[0] == "unread":   # instead of Kurisu's
                choices = [(f"mo{slot[1]} != 1", slot[2])]
            elif isinstance(slot, tuple) and slot[0] == "if":
                choices = [(slot[1], slot[2])]
            out.append(f"set sl{k} = 999")
            for cond, root in choices:
                out += [f"set mt{root} = 0"]
                out += [f"if {cond}", f"  set sl{k} = {root}", "end"] if cond else [f"set sl{k} = {root}"]
            self.slot_roots[k] = [root for _, root in choices]
        return out

    def mail_checkpoint(self, slot):
        """a checkpoint (InstPhoneSG 19): the next mail of the thread in slot `slot`
        (ScrWork[1421], set by the scene) and of Kurisu's (slot 0, whose next mail comes at the
        first checkpoint after the player replied; the game's MACROSYS2 321 picks it)"""
        out = []
        for k in sorted({0, slot} if isinstance(slot, int) and 0 <= slot < SLOTS else {0}):
            for root in getattr(self, "slot_roots", {}).get(k, []):
                step = self.thread_step(root)
                if step:
                    out += [f"if sl{k} == {root}"] + step + ["end"]
        return out

    def thread_step(self, root):
        """the script for one step of the thread from `root`: the next mail after the reply given.
        A mail's links to Okabe's replies (box 3) go with its reply words, in order; a link to
        another received mail (box 2) is a follow-up that comes at the next step, and when the
        mail also has reply words, it comes instead of a reply not given (Kurisu's chain in
        chapter 4: mail 334 and others go on to their follow-up when left unanswered)"""
        records = self.mail_records()
        var, out, seen, todo = f"mt{root}", [], set(), [root]
        while todo:   # every received mail of the thread, and where each reply leads
            m = todo.pop(0)
            if m in seen or m >= len(records):
                continue
            seen.add(m)
            links = [x for x in records[m][4:12] if x != 999 and x < len(records)]
            replies = [x for x in links if records[x][0] in (1, 3)]
            direct = [x for x in links if records[x][0] in (0, 2)]
            words = [w.strip() for w in re.findall(r"\[\[(.+?)\]\]", self.mail_text(m)[2])]
            branches = []
            for word, reply in zip(words, replies):
                follow = [x for x in records[reply][4:12] if x != 999]
                branches.append((word, reply, follow[0] if follow else None))
                if follow:
                    todo.append(follow[0])
            direct = [x for x in direct if x not in THREAD_ROOTS]   # a later chapter's start
            if direct:
                todo.append(direct[0])
            if not branches and not direct:
                continue
            out.append(f"if {var} == {m}")
            for j, (word, reply, follow) in enumerate(branches):
                word = word.encode()[:31].decode(errors="ignore")   # as the phone keeps it
                out.append(("if" if j == 0 else "elif") + f" mr{m} == {quote(word)}")
                if follow is not None:
                    out += self.mail(follow, again=True)
                out.append(f"set {var} = {follow if follow is not None else 1}")
            if direct:
                if branches:
                    out.append("else")
                out += self.mail(direct[0], again=True) + [f"set {var} = {direct[0]}"]
            if branches or direct:
                if branches:
                    out.append("end")
            out.append("end")
        out += [f"if {var} == 0"] + self.mail(root, again=True) + [f"set {var} = {root}", "end"]
        return out

    def attachment(self, aid):
        """a mail's attachment: a text in _ATCH.SCX. Its label 1 lists, per attachment, the
        label whose u16 list (to 65535) names its lines (strings)"""
        if not hasattr(self, "_atch"):
            d = self.scripts.read(self.scripts.by_name["_ATCH.SCX"])
            self._atch = (d, string_table(d), labels_of(d))
        d, offs, labs = self._atch
        if not 0 <= aid or 1 >= len(labs):
            return ""
        index_at = labs[1]
        label = struct.unpack_from("<H", d, index_at + 2 * aid)[0]
        if label >= len(labs) or label < 2:
            return ""
        lines, at = [], labs[label]
        while len(lines) < 400:
            sid = struct.unpack_from("<H", d, at)[0]
            if sid == 0xFFFF or sid >= len(offs):
                break
            lines.append(decode_string(d, offs[sid], breaks=True)[1])
            at += 2
        return "\n".join(lines).strip()

    def mail_text(self, mid):
        d, offs, records = self._mails
        return tuple(decode_string(d, offs[s], breaks=True)[1].strip() if s < len(offs) else ""
                     for s in records[mid][12:15])

    def mail(self, mid, again=False):
        """a mail from _MAIL.SCX: after its last label a table of 30-byte records (box: 0 received,
        1 sent; date; time; 9 links, 999 = none; subject, contact, body string numbers)"""
        if not hasattr(self, "_mails"):
            d = self.scripts.read(self.scripts.by_name["_MAIL.SCX"])
            start, end = max(labels_of(d)), struct.unpack_from("<I", d, 4)[0]
            self._mails = (d, string_table(d), [struct.unpack_from("<15H", d, start + 30 * i)
                                                for i in range((end - start) // 30)])
        d, offs, records = self._mails
        if mid < 0 or mid >= len(records) or (mid in self.done_mails and not again):
            return []
        self.done_mails.add(mid)
        record = records[mid]
        subject, contact, body = self.mail_text(mid)
        month, day = divmod(record[1], 100)
        self.last_when = f"{month}/{day} {record[2] // 100}:{record[2] % 100:02d}"
        if record[3] != 999:   # its attachment (a text), below the mail
            text = self.attachment(record[3])
            if text:
                body = (body + "\n\n" if body else "") + "[Attachment]\n" + text
        body = re.sub(r"\[\[\s*(.*?)\s*\]\]", r"[[\1]]", body)   # no spaces inside the word marks
        has_words = record[0] == 2 and "[[" in body
        if not has_words:
            body = body.replace("[[", "").replace("]]", "")
        if len(body.encode()) > 240:   # a long mail: in the game folder (3DVN reads "file:")
            os.makedirs(os.path.join(self.out, "mail"), exist_ok=True)
            with open(os.path.join(self.out, "mail", f"{mid}.txt"), "w", encoding="utf-8") as f:
                f.write(body)
            body = f"file:mail/{mid}.txt"
        if record[0] in (1, 3):   # Okabe's own (sent) mails
            contact = "To: " + contact if contact else "Sent"
        def q(text):
            return quote(text.replace("\n", "\x00")).replace("\x00", "\\n")
        sent = " sent" if record[0] in (1, 3) else ""
        read = f" read mo{mid}" if mid in self.read_mails and not sent else ""
        # mo<id> / the route's mr<id> start at 0 / "" once, in main.3vs: a mail delivered again
        # (SG04_02 brings Kurisu's 334 three times) keeps whether it was opened or answered
        # (reset here, opening it at its first arrival did not count: no Kurisu or True route)
        first = [] if mid in ROUTE_REPLIES else [f"set mr{mid} = \"\""]
        if has_words:   # the player may answer with one of the highlighted words; each word's
            # reply (Okabe's mail, links 1..) is filed by the phone the moment he replies
            out = first + [
                           f"phonemail {q(contact or '?')} {q(subject)} {q(body)} reply mr{mid}{read}{sent}"]
            replies = [x for x in record[4:12] if x != 999 and x < len(records)]
            for n, reply in enumerate(replies, 1):
                r_subject, r_contact, r_body = self.mail_text(reply)
                r_body = r_body.replace("[[", "").replace("]]", "")
                if len(r_body.encode()) > 240:
                    os.makedirs(os.path.join(self.out, "mail"), exist_ok=True)
                    with open(os.path.join(self.out, "mail", f"{reply}.txt"), "w", encoding="utf-8") as f:
                        f.write(r_body)
                    r_body = f"file:mail/{reply}.txt"
                out += [f"set mr{mid}_{n}f = {q('To: ' + r_contact if r_contact else 'Sent')}",
                        f"set mr{mid}_{n}s = {q(r_subject)}", f"set mr{mid}_{n}b = {q(r_body)}"]
            return out
        return [f"phonemail {q(contact or '?')} {q(subject)} {q(body)}{read}{sent}"]

    def date_plate(self, value):
        """the phone's status plate for a date (728: 7/28 (WED)), from the game's own pieces"""
        month, day = divmod(value, 100)
        try:
            weekday = datetime.date(DATE_YEAR, month, day).strftime("%a").upper()
        except ValueError:
            return None
        base = f"date_{value:04d}"
        if base in self.done:
            return base
        self.done.add(base)
        from PIL import Image
        if not hasattr(self, "_phone_sheet"):
            system = Mpk(os.path.join(self.steam, "system.mpk"))
            self._phone_sheet = Image.open(io.BytesIO(system.read(system.by_name["PHONE.DDS"]))).convert("RGBA")
        sheet = self._phone_sheet
        plate = sheet.crop(PLATE)
        def put(box, x, y):
            plate.alpha_composite(sheet.crop(box), (x, y))
        put(BATTERY, 263, 13)
        put(SIGNAL, 305, 13)
        x = 52
        for ch in f"{month}/{day}":
            i = "0123456789#*X/:".index(ch)
            put((BIG_X + 36 * i, BIG_Y, BIG_X + 36 * i + BIG_W, BIG_Y + BIG_H), x, 33)
            x += 36
        put(OPEN_BRACKET, 207, 56)
        dx, dy = DAYS[weekday]
        put((dx, dy, dx + DAY_W, dy + DAY_H), 218, 56)
        put(CLOSE_BRACKET, 272, 56)
        hd, sd = os.path.join(self.out, "hd", "ui"), os.path.join(self.out, "ui")
        os.makedirs(hd, exist_ok=True)
        os.makedirs(sd, exist_ok=True)
        for suffix, image in (("", plate), ("m", None)):
            if suffix == "m":   # the same with an envelope: unread mail (as in the game)
                image = plate.copy()
                image.alpha_composite(sheet.crop(MAIL_ICON), (225, 13))
            image.save(os.path.join(hd, base + suffix + ".png"))
            image.resize((image.width * 400 // 1920, image.height * 400 // 1920), Image.LANCZOS).save(
                os.path.join(sd, base + suffix + ".png"))
        return base

    def phone_sound(self, macro):
        def se(eid, loop=False):
            name = self.media("se", eid, self.write_audio("se"))
            if name and loop:
                self.loops[2] = name
            return [f"sfx se/{name}" + (" loop" if loop else "")] if name else []

        def bgm_stop(frames):
            return [f"music stop fade {frames / 60:.2f}"]
        screen = getattr(self, "phone_screen", 0)
        if macro == 121:
            self.phone_screen = 0
            music = self.media("bgm", RINGTONE, self.write_audio("bgm"))
            return self.stop_channel(2, self.se_fade) + ([f"music bgm/{music}"] if music else [])
        if macro in (123, 124):
            self.bgm_fade, self.phone_screen = 1, 11 if macro == 123 else 12
            return bgm_stop(1) + se(PICK_UP)
        if macro in (126, 127):
            self.bgm_fade = 16 if macro == 126 else 1
            return bgm_stop(self.bgm_fade) + (se(HANG_UP) if macro == 127 else [])
        if macro == 9:
            self.phone_screen = 10
            return self.stop_channel(2) + se(RING_OUT, loop=True)
        if macro in (10, 11):
            self.phone_screen = 11 if macro == 10 else 12
            return bgm_stop(self.bgm_fade)
        if macro in (12, 13):
            self.phone_screen = 11 if macro == 12 else 12
            return se(PICK_UP)
        # 117, 119
        self.phone_screen = 0
        return se(HANG_UP) if screen != 0 else []

    def stop_channel(self, channel, frames=0):
        """the sound on a channel stops, fading out over `frames` (60 a second); the other
        channels' sounds play on. One-shots too: they play across lines (effects_across_lines,
        as the playthroughs show) until they end or the script stops them"""
        se = self.loops.pop(channel, None) or self.oneshots.pop(channel, None)
        if se is None:
            return []
        return [f"sfx stop se/{se}" + (f" fade {frames / 60:.2f}" if frames > 1 else "")]

    def write_audio(self, folder):
        def write(base, data):
            path = os.path.join(self.out, "audio", folder, base + ".ogg")
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
            # the game's loop points (Vorbis comments LOOPSTART / LOOPLENGTH, in samples): the
            # intro plays once, then the track repeats from LOOPSTART; 3DVN reads NAME.loop
            rate, total = ogg_rate_samples(data)
            start = re.search(rb"LOOPSTART=(\d+)", data[:8192])
            length = re.search(rb"LOOPLENGTH=(\d+)", data[:8192])
            if rate and start and length:
                start = int(start[1])
                end = min(start + int(length[1]), total)
                if start > 0 or end < total - 1:
                    with open(path[:-4] + ".loop", "w") as f:
                        f.write(f"{start / rate:.4f} {0 if end >= total - 1 else end / rate:.4f}\n")
        return write

    def play_once(self, base):
        """a track the game plays without looping (the songs): to its end, then its silent last
        moment over and over (3DVN's music always loops)"""
        path = os.path.join(self.out, "audio", "bgm", base + ".ogg")
        with open(path, "rb") as f:
            rate, total = ogg_rate_samples(f.read())
        if rate:
            with open(path[:-4] + ".loop", "w") as f:
                f.write(f"{max(0, total / rate - 0.2):.4f} 0\n")

    def speaker_id(self, name):
        if name not in self.speakers:
            self.speakers[name] = f"c{len(self.speakers) + 1}"
        return self.speakers[name]

    def scene(self, scene):
        """a scene's script lines: its blocks in story order (by their string numbers), and where
        the player decides (a trigger window, see TRIGGERS) or the phone's state decides (mail
        checks), the blocks only one side reaches in "if ... else ... end" after the window"""
        self.scene_now = scene
        entry = self.scripts.by_name.get(scene.upper() + ".SCX")
        if entry is None:
            raise SystemExit(f"no script {scene} in the archive")
        d = self.scripts.read(entry)
        offs = string_table(d)
        program = dict(blocks(d))
        partial = set(PARTIAL_BLOCKS)
        parts, pending = [], []
        for k, ops in program.items():
            lines = [o[3][-1] for o in ops if o[2] == "InstMes" and isinstance(o[3][-1], int)]
            if lines:
                # blocks without lines (setup: the opening background, music) go with the next
                # block that has lines, before it
                for j, (pk, pops) in enumerate(pending):
                    parts.append((min(lines), -len(pending) + j, pk, pops))
                pending = []
                parts.append((min(lines), k, k, ops))
            else:
                pending.append((k, ops))
        # blocks after the last line (e.g. SG02_02's @channel browser) follow it, if they are
        # code that decodes to its end (tables at the file's end do not)
        for j, (pk, pops) in enumerate(pending):
            if pops and pk not in partial:
                parts.append((float("inf"), j, pk, pops))
        parts.sort(key=lambda p: p[:3])
        decisions, path = self.decisions(scene, d, program)
        out = [f"# {scene}"]
        self.emit_parts(scene, d, offs, parts, decisions, path, (), out)
        # the next scene starts with the whole screen (the game resets its zoom with the next
        # script; the engine keeps a camera view until told, e.g. SG07_12's last close-up)
        if getattr(self, "camera_now", "camera c 0.5") != "camera c 0.5":
            out.append("camera c 0")
            self.camera_now = "camera c 0.5"
        return out

    def decisions(self, scene, d, program):
        """the scene's decisions ([{kind, window, cond, ...}]) and each block's decision path:
        ((decision, 1 taken / 0 not), ...) for the blocks only one side of a decision reaches"""
        order = labels_of(d)
        block_of = {a: k for k, a in enumerate(order)}
        number = {n: block_of[a] for n, a in enumerate(label_table(d)) if a in block_of}
        succ = {}
        for k, ops in program.items():
            nxt = set()
            for _, key, name, args in ops:
                if (name in JUMPS or (name == "InstPhoneSG" and args and args[0] in (2, 3))) \
                        and isinstance(args[-1], int) and args[-1] in number:
                    nxt.add(number[args[-1]])
            if not ops or ops[-1][1] not in STOP:
                if k + 1 in program:
                    nxt.add(k + 1)
            succ[k] = nxt

        def reach(starts, cut=None):
            """blocks reachable from starts; cut = (window, target): that jump not taken"""
            seen, todo = set(), list(starts)
            while todo:
                k = todo.pop()
                if k not in seen:
                    seen.add(k)
                    todo += [n for n in succ.get(k, ()) if cut is None or (k, n) != cut]
            return seen

        found = {}   # target block -> decision (the last window block that jumps there)
        for k, ops in program.items():
            for at, key, name, args in ops:
                target = number.get(args[-1]) if args and isinstance(args[-1], int) else None
                if target is None:
                    continue
                if name == "InstFlagOnJump" and args[0] == 1 and args[1] in TRIGGERS:
                    found[target] = {"kind": TRIGGERS[args[1]], "window": k, "target": target}
                elif name == "InstPhoneSG" and args[0] == 2 and args[1] in MAIL_BITS and isinstance(args[2], int):
                    found[target] = {"kind": "mail", "window": k, "target": target,
                                     "cond": MAIL_BITS[args[1]].format(args[2])}
                    if args[1] == 1:
                        self.read_mails.add(args[2])
        decisions = sorted(found.values(), key=lambda x: (x["window"], x["target"]))
        for dec in decisions:
            w, t = dec["window"], dec["target"]
            taken = reach([t]) - {w}
            other = reach(succ[w] - {t}, cut=(w, t)) - {w}
            dec["sides"] = {1: taken - other, 0: other - taken}
            # not doing it only goes round the window again: the game waits until the player does
            dec["forced"] = dec["kind"] != "mail" and not dec["sides"][0] and succ[w] - {t} <= {w}
            self.decision_details(scene, d, program, dec)
        # outer decisions first: a later one's sides are only the blocks within its window's
        # own region (a side that runs on past an outer join is cut there)
        path, kept = {}, []
        for dec in decisions:
            head = path.get(dec["window"], ())
            n = len(kept)
            for side in (0, 1):
                dec["sides"][side] = {k for k in dec["sides"][side] if path.get(k, ())[:len(head)] == head}
            if not (dec["sides"][0] | dec["sides"][1]):
                print(f"  note: {scene}: the decision at block {dec['window']} changes nothing; left out",
                      file=sys.stderr)
                continue
            kept.append(dec)
            for side in (0, 1):
                for k in dec["sides"][side]:
                    path[k] = head + ((n, side),) + path.get(k, ())[len(head):]
        for k, p in list(path.items()):   # a block whose path no window leads to: in order
            if any(path.get(kept[n]["window"], ()) != p[:i] for i, (n, _) in enumerate(p)):
                print(f"  note: {scene}: block {k} kept in order (no decision leads to it)", file=sys.stderr)
                path[k] = ()
        return kept, path

    def decision_details(self, scene, d, program, dec):
        """what the prompt after a trigger window needs: the mail, the caller, the message"""
        def works(ks, index):
            vals = []
            for k in sorted(ks):
                for at, key, name, args in program.get(k, ()):
                    if name == "expr":
                        t = expr_tokens(d, at + 1)
                        if len(t) == 4 and t[:3] == ["op28", index, "op14"] and isinstance(t[3], int):
                            vals.append(t[3])
            return vals
        window, taken = [dec["window"]], [dec["target"]]
        dec["var"] = f"pd_{scene.lower()}_{dec['window']}"
        if dec["kind"] == "read" and not works(window, MAIL_WORK) and works(taken, SEND_WORK):
            dec["kind"] = "send"   # no new mail: the window offers to send one (a reply)
        if dec["kind"] == "read":
            mails = works(window, MAIL_WORK)
            dec["mail"] = mails[-1] if mails else None
            if dec["mail"] is not None:
                self.read_mails.add(dec["mail"])
                dec["cond"] = f"mo{dec['mail']} == 1"
        elif dec["kind"] == "call":
            who = works(window, CONTACT_WORK)
            dec["who"] = self.contact_entry(who[-1])[0] if who else ""
        elif dec["kind"] == "dial":
            who = works(taken, CONTACT_WORK) or works(window, CONTACT_WORK)
            dec["who"] = self.contact_entry(who[0])[0] if who else ""
        elif dec["kind"] == "send":
            threads = [args[2] for _, key, name, args in program[dec["window"]]
                       if name == "InstCreateThread" and len(args) >= 3 and args[1] == 7 and args[2] in DMAIL_THREADS]
            sends = works(taken, SEND_WORK)
            dec["mail"] = DMAIL_THREADS[threads[-1]] if threads else (sends[0] if sends else None)
        dec.setdefault("cond", f"{dec['var']} == 1")

    def decision_prompt(self, scene, n, dec):
        """the script lines that ask the player, after the window's lines"""
        var, kind = dec["var"], dec["kind"]
        if kind == "mail" or (kind == "read" and dec.get("mail") is not None):
            return []   # the phone's own state: the mail opened (read VAR) or replied to
        if kind == "call":
            return [f"set {var} = 0", f"phonecall {quote(dec['who'] or 'Unknown')} {var}"]
        if kind == "send" and dec.get("mail") is not None:
            subject, _, body = self.mail_text(dec["mail"]) if self.mail_records() else ("", "", "")
            text = re.sub(r"\s+", " ", (body or subject).replace("[[", "").replace("]]", "")).strip()
            text = text.encode()[:200].decode(errors="ignore") or "(the message)"
            return [f"set {var} = 0", f"dmail {var} {quote(text)}"]
        ask = {"dial": f"Call {dec['who']}" if dec.get("who") else "Make the call",
               "send": "Send the mail", "read": "Look at the phone"}[kind]
        return [f"set {var} = 0", "menu", f"  choice {quote(ask)}", f"    set {var} = 1",
                f"  choice {quote('Leave the phone')}", f"    set {var} = 0", "end"]

    # scene state, kept apart for each side of a decision and each branch of the story
    KEEP = {"steam", "out", "scripts", "official", "arc", "sprites", "done", "speakers", "prelude",
            "alpha", "_mails", "_atch", "_phone_sheet", "roots", "read_mails"}

    def save_state(self):
        import copy
        return {k: copy.deepcopy(v) for k, v in self.__dict__.items() if k not in self.KEEP}

    def load_state(self, saved):
        for k in [k for k in self.__dict__ if k not in self.KEEP and k not in saved]:
            del self.__dict__[k]
        self.__dict__.update(saved)

    def emit_parts(self, scene, d, offs, parts, decisions, path, prefix, out):
        """the blocks whose decision path is `prefix`; after a decision's window, its two sides"""
        for _, _, k, ops in parts:
            if path.get(k, ()) != prefix:
                continue
            self.run_block(d, offs, ops, out)
            for n, dec in enumerate(decisions):
                if dec["window"] != k:
                    continue
                if dec.get("forced"):
                    self.emit_parts(scene, d, offs, parts, decisions, path, prefix + ((n, 1),), out)
                    continue
                out += self.decision_prompt(scene, n, dec)
                out.append(f"if {dec['cond']}")
                saved = self.save_state()
                self.emit_parts(scene, d, offs, parts, decisions, path, prefix + ((n, 1),), out)
                self.load_state(saved)
                out.append("else")
                self.emit_parts(scene, d, offs, parts, decisions, path, prefix + ((n, 0),), out)
                out.append("end")

    def in_order(self, line):
        """3DVN draws its sprites in the order of their places in its list (one shown anew takes
        the first free place; the list is saved as it is). The game draws a lower character
        buffer in front of a higher one (SG03_01: Kurisu, buffer 4, in front of Daru, 5, who
        came after her) and an inset in front of them all. A show that would land out of that
        order takes them all away at once and shows them again from the back: the line(s)"""
        places = self.__dict__.setdefault("places", [None] * 8)   # the engine's list: names
        shows = self.__dict__.setdefault("place_shows", {})        # name: its last show line
        fresh = self.__dict__.setdefault("place_fresh", set())      # shown since the last text
        words = line.split()
        if re.match(r'^(c\d+: )?"', line):
            fresh.clear()
            return [line]
        if len(words) >= 2 and words[0] == "hide":
            if words[1] == "*":
                places[:] = [None] * len(places)
            elif words[1] in places:
                places[places.index(words[1])] = None
            return [line]
        if len(words) < 3 or words[0] != "show" or not re.fullmatch(r"ch\d+", words[1]):
            return [line]
        name = words[1]

        def front(n):   # larger: nearer the front
            asset = shows[n].split()[2]
            if n == LETTERBOX_SPRITE:
                return 200
            if n == TINT_SPRITE:
                return 150
            return 100 if asset.startswith("ibg") else -int(n[2:])

        shows[name] = line
        fresh.add(name)
        if name in places:
            return [line]
        if None not in places:
            return [line]
        at = places.index(None)
        bad = any(other is not None and ((k < at and front(other) > front(name)) or
                                        (k > at and front(other) < front(name)))
                  for k, other in enumerate(places))
        if not bad:
            places[at] = name
            return [line]
        on = [n for n in places if n is not None] + [name]
        on.sort(key=front)                       # from the back
        out = [f"hide {n}" for n in places if n is not None]
        for n in on:
            again = shows[n]
            if n not in fresh:                   # already on screen: back at once
                again = re.sub(r" fade [\d.]+$", "", again)
            out.append(again)
        places[:] = on + [None] * (len(places) - len(on))
        return out

    def run_block(self, d, offs, ops, out):
        for at, key, name, args in ops:
            if name == "expr":
                t = expr_tokens(d, at + 1)
                if self.cha_work(t):
                    continue
                if len(t) == 4 and t[:3] == ["op28", NEXT_WORK, "op14"] and isinstance(t[3], int):
                    out.append(f"set sg_next = {t[3]}")   # where MAIN00 goes on (FLOW)
                    continue
                if len(t) == 4 and t[0] == "op28" and t[2] == "op14" and isinstance(t[1], int) \
                        and isinstance(t[3], int) and LAYER_WORK <= t[1] < LAYER_WORK + LAYERS * LAYER_STRIDE \
                        and (t[1] - LAYER_WORK) % LAYER_STRIDE in LAYER_FIELDS:
                    field = LAYER_FIELDS[(t[1] - LAYER_WORK) % LAYER_STRIDE]
                    self.layers[(t[1] - LAYER_WORK) // LAYER_STRIDE][field] = t[3]
                    continue
                if len(t) == 5 and t[0] == "op28" and t[2] == "op14" and t[3] == "op28" \
                        and all(isinstance(v, int) and LAYER_WORK <= v < LAYER_WORK + LAYERS * LAYER_STRIDE
                                for v in (t[1], t[4])) \
                        and (t[1] - LAYER_WORK) % LAYER_STRIDE in LAYER_FIELDS \
                        and (t[1] - LAYER_WORK) % LAYER_STRIDE == (t[4] - LAYER_WORK) % LAYER_STRIDE:
                    field = LAYER_FIELDS[(t[1] - LAYER_WORK) % LAYER_STRIDE]   # one buffer's to another
                    self.layers[(t[1] - LAYER_WORK) // LAYER_STRIDE][field] = \
                        self.layers[(t[4] - LAYER_WORK) // LAYER_STRIDE][field]
                    continue
                if len(t) == 4 and t[:3] == ["op28", DATE_WORK, "op14"] and isinstance(t[3], int):
                    plate = self.date_plate(t[3])
                    if plate:
                        out.append(f"phone date {plate}")
                if len(t) == 4 and t[0] == "op28" and t[2] == "op14" and isinstance(t[3], int) \
                        and t[1] in (SCREEN_TINT_WORK, SCREEN_TINT_WORK + 1, SCREEN_TINT_WORK + 2):
                    self.screen_tint[("colour", "level", "prio")[t[1] - SCREEN_TINT_WORK]] = t[3]
                if len(t) >= 4 and t[:3] == ["op28", DIP_WORK + 1, "op14"] and isinstance(t[3], int) \
                        and (t[3] == 0 or (len(t) > 4 and t[4] == "op04")) and getattr(self, "dip", None) is not None:
                    self.dip = None   # the dip over: at once, or faded out in a loop
                    self.dip_fade = 0.5 if len(t) > 4 else 0
                if len(t) > 4 and t[:3] == ["op28", SCREEN_TINT_WORK + 1, "op14"] and isinstance(t[3], int) \
                        and t[4] == "op04":
                    # ScrWork[4411] = N - (a counter going up to N), in a loop: fading out, to 0
                    # (171 times, mostly with no 0 written after it: SG05_17's dimming ends there)
                    self.screen_tint["level"] = 0
                if len(t) == 4 and t[:3] == ["op28", CUT_WORK, "op14"] and isinstance(t[3], int):
                    self.cut_work = t[3]
                if len(t) == 4 and t[:3] == ["op28", MOVE_FRAMES_WORK, "op14"] and isinstance(t[3], int):
                    self.work2 = t[3]
                if len(t) == 4 and t[:3] == ["op28", FADE_FRAMES_WORK, "op14"] and isinstance(t[3], int):
                    self.fade_frames = t[3]
                if len(t) == 4 and t[:3] == ["op28", BGM_FADE_WORK, "op14"] and isinstance(t[3], int):
                    self.bgm_fade = t[3]
                if len(t) == 4 and t[:3] == ["op28", SE_FADE_WORK, "op14"] and isinstance(t[3], int):
                    self.se_fade = t[3]
                if len(t) == 4 and t[:3] == ["op28", MAIL_WORK, "op14"] and isinstance(t[3], int):
                    self.mail_work = t[3]
                if len(t) == 4 and t[:3] == ["op28", THREAD_WORK, "op14"] and isinstance(t[3], int):
                    self.thread_mask = t[3]
                if len(t) == 4 and t[:3] == ["op28", CONTACT_WORK, "op14"] and isinstance(t[3], int):
                    self.contact = t[3]
                if len(t) == 4 and t[:3] == ["op28", 1, "op14"] and isinstance(t[3], int):
                    self.work1 = t[3]   # a macro's argument (the browser's first page)
                if len(t) == 4 and t[:3] == ["op28", BBS_PAGE_WORK, "op14"] and isinstance(t[3], int):
                    self.bbs_page = t[3]
                if len(t) == 4 and t[:3] == ["op28", SCREEN_WORK, "op14"] and isinstance(t[3], int):
                    self.phone_screen = t[3]
                    self.screen_next.append([self.screen(SCREENS.get(t[3], "dark")), 1])
                if len(t) == 4 and t[:3] == ["op28", DATE_WORK, "op14"] and isinstance(t[3], int):
                    self.date = t[3]
                continue
            if key == (1, 5) and len(args) >= 2 and args[0] in (5, 6) and isinstance(args[1], int) \
                    and MOVE_SLOT <= args[1] < MOVE_SLOT + 10 * LAYERS and (args[1] - MOVE_SLOT) % 10 in MOVE_FIELDS:
                k = (args[1] - MOVE_SLOT) // 10
                lines = []
                if self.pan_closed:   # the move before ended (its loop passed): shown first
                    lines = self.bg_flush()
                if k not in self.pan_from:
                    self.pan_from[k] = dict({f: self.layers[k][f] for f in VIEW_FIELDS}, pic=self.layers[k]["pic"])
                self.pan_frames = max(self.pan_frames, self.work2)
                for line in lines:
                    out += self.in_order(line)
                continue
            if name == "InstMwait" and self.pan_from:
                self.pan_closed = True
            for line in self.cg_cover(self.op(d, offs, name, args)):
                if line.startswith("hide * "):
                    self.inset_shown = None
                    self.letterbox_shown = None
                    self.tint_shown = None
                # a phone the story showed goes away when the scene changes (the game's own
                # macros put it away in ways not followed here)
                if line.startswith("bg ") and self.phone_shown:
                    out.append("phone down")
                    self.phone_shown = False
                if line.startswith("phone up") or line.startswith("phone down"):
                    self.phone_shown = self.phone_flag = line.startswith("phone up")
                if line.startswith("phone screen") and not line.startswith("phone screen page"):
                    # the phone takes a new screen during the next line (as the game shows;
                    # opening an attachment a line later still)
                    self.screen_next.append([line, 2 if line.startswith("phone screen attach") else 1])
                    continue
                out += self.in_order(line)
                if line.startswith("hide * "):
                    # what lies over the whole screen (the letterbox, the screen's colour or a
                    # dip to black) is back at once, not a line later
                    again = []
                    if getattr(self, "letterbox_want", None) is not None:
                        self.letterbox_shown = self.letterbox_want
                        again.append(f"show {LETTERBOX_SPRITE} {self.letterbox_want} at {FULL_X} 0")
                    tint = self.tint_sprite("#%06x" % self.dip, 256) if getattr(self, "dip", None) is not None \
                        else getattr(self, "tint_want", None)
                    if tint is not None:
                        self.tint_shown = tint
                        again.append(f"show {TINT_SPRITE} {tint} at {FULL_X} 0")
                    for line2 in again:
                        out += self.in_order(line2)
                if re.match(r'^(c\d+: )?"', line) and self.screen_next:
                    for entry in self.screen_next:
                        entry[1] -= 1
                    late = [e[0] for e in self.screen_next if e[1] <= 0]
                    self.screen_next = [e for e in self.screen_next if e[1] > 0]
                    for screen in late:
                        out.append(screen)
                        if self.phone_flag and not self.phone_shown:
                            out.append("phone up")
                            self.phone_shown = True
                if line.startswith("phone screen") and self.phone_flag and not self.phone_shown:
                    # the game still has it up (put away here at a scene change): back
                    out.append("phone up")
                    self.phone_shown = True
                if line.startswith("bg ") and " fade " in line:
                    # the game closes its text window for a scene change and goes on when
                    # the new picture is in (A skips the fade)
                    out.append("waitbg skippable")

    def op(self, d, offs, name, args):
        if name == "InstMes":
            t = args[0]
            line = args[-1]
            if not isinstance(line, int) or line >= len(offs):
                return []
            speaker, text = decode_string(d, offs[line], styled=True)
            if not text:
                return []
            lines = self.bg_flush() + self.cha_show()
            if t & 1 and isinstance(args[1], int):
                voice = self.media("voice", args[1], self.write_audio("v"))
                if voice:
                    lines.append(f"sfx v/{voice}")
            if speaker:
                lines.append(f"{self.speaker_id(speaker)}: {quote(text)}")
            else:
                lines.append(quote(text))
            return lines
        if name == "InstBGload" and len(args) >= 2 and isinstance(args[0], int) and args[0] > 0:
            # a picture into buffer 1 << k (shown by its flag; see bg_flush): an archive entry,
            # a colour (negative: 0xAARRGGBB), or ScrWork[4507] ("x"), buffer 1's own picture
            k = args[0].bit_length() - 1
            if k >= LAYERS:
                return []
            picture = args[1]
            if picture == "x":
                pic = self.layers[0]["pic"]
            elif isinstance(picture, int) and picture < 0:
                pic = "#%06x" % (picture & 0xFFFFFF)
            elif isinstance(picture, int) and self.arc["bg"].name(picture) is not None:
                pic = picture
            else:
                return []
            self.layers[k]["pic"] = pic
            self.layers[k]["loaded"] = True
            self.last_loaded = k
            if k == 0:
                # a new scene picture: what the other buffers showed goes (the playthrough: the
                # red screen ends at the black one; buffers loaded after it still show). Not
                # for a cut-out inset, shown over them (SG11_08: the manhole over the street)
                inset = isinstance(pic, int) and self.arc["bg"].name(pic).upper().startswith("IBG") \
                    and self.bg_has_alpha(pic)
                for other in self.layers[1:]:
                    if not inset:
                        other["shown"] = False
                if isinstance(pic, int):
                    self.scene_bg = self.media("bg", pic, self.write_bg)
            return []
        if name in ("InstSetFlag", "InstResetFlag") and args and args[0] == PLATE_FLAG:
            on = name == "InstSetFlag"
            if on == getattr(self, "plate_on", False):
                return []
            self.plate_on = on
            return ["phone plate on" if on else "phone plate off"]
        if name in ("InstSetFlag", "InstResetFlag") and args and args[0] in CHA_ASIDE_FLAGS:
            out = ["hide * fade 0.3"] if self.shown else []
            stash = self.__dict__.setdefault("cha_aside", {})
            if name == "InstResetFlag":
                stash[args[0]] = {slot: dict(self.cha[slot]) for slot in self.shown if slot in self.cha}
                self.shown = {}
                return out
            aside = stash.pop(args[0], {})
            self.shown = {}
            for slot, cha in aside.items():   # back with the next line
                self.cha[slot] = cha
                self.cha_dirty.add(slot)
            self.base_seen = "restored"      # (the picture they come back to is no new scene)
            return out
        if name in ("InstSetFlag", "InstResetFlag") and args and isinstance(args[0], int) \
                and LAYER_FLAG <= args[0] < LAYER_FLAG + LAYERS:
            self.layers[args[0] - LAYER_FLAG]["shown"] = name == "InstSetFlag"
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in LAYER_RESET:
            # MACROSYS label 3: the buffer's flag off, its fields 0, its priority (field 8) 0 for
            # buffer 1 and 14 for the others, so a reset buffer 2 is in front of buffer 1 (the
            # maids' picture over the last scene's station, SG01_10)
            k = LAYER_RESET[args[1]]
            self.layers[k].update(prio=0 if k == 0 else 14, level=0, mode=0, loaded=False, shown=False,
                                  mask=0, soft=16, bright=256, **{f: 0 for f in VIEW_FIELDS})
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in LAYER_FADE_IN:
            self.note_wipe(LAYER_FADE_IN[args[1]], False)
            self.layers[LAYER_FADE_IN[args[1]]].update(shown=True, mode=0, level=0)
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in LAYER_FADE_OUT:
            self.note_wipe(LAYER_FADE_OUT[args[1]], True)
            self.layers[LAYER_FADE_OUT[args[1]]].update(shown=False, mode=0, level=0)
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in LAYERS_OUT:
            for layer in self.layers:
                layer["shown"] = False
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] == LAYER_IN:
            self.note_wipe(1, False)
            # buffer 2's picture comes in (a transition) and is the scene's from then on, seen
            # whole: the playthroughs show the room whole after it (SG03_07, SG02_01; tried
            # against all 289 uses: keeping buffer 1's view, or taking buffer 2's, fit worse)
            if self.layers[1]["pic"] is not None:
                self.layers[0].update(pic=self.layers[1]["pic"], shown=True, **{f: 0 for f in VIEW_FIELDS})
                self.layers[1]["shown"] = False
            return []
        if name == "InstBGswap":
            # (1 << j, 1 << k): buffers j and k swap pictures (13 of the 39 swaps are not 1 and 2:
            # SG01_13's 2, 4 kept the lab as buffer 1, the banana going to buffer 3)
            j, k = 0, 1
            if len(args) >= 2 and all(isinstance(v, int) and v > 0 for v in args[:2]):
                j, k = args[0].bit_length() - 1, args[1].bit_length() - 1
            if j < LAYERS and k < LAYERS:
                a, b = self.layers[j], self.layers[k]
                a["pic"], b["pic"] = b["pic"], a["pic"]
        if name == "InstCHAload" and len(args) >= 3 and isinstance(args[2], int):
            # (buffer, 1 << k, sheet): character k gets this sheet; its face and x follow
            mask = args[1] if isinstance(args[1], int) and args[1] > 0 else 1
            slot = mask.bit_length() - 1
            self.cha.setdefault(slot, {"eid": None, "x": 640, "face": 1})["eid"] = args[2]
            self.cha_dirty.add(slot)
            self.last_cha = slot
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] == CHA_MOVE:
            moved = self.cha.pop(0, None) if self.last_cha != 0 else self.cha.get(0)
            self.cha_dirty.discard(0)
            if moved and self.last_cha in self.cha:
                self.cha[self.last_cha]["x"] = moved["x"]
                self.cha_dirty.add(self.last_cha)
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in CHA_RESET:
            slot = CHA_RESET[args[1]]
            self.cha[slot] = {"eid": None, "x": 640, "face": 1}
            self.cha_reset.add(slot)   # it leaves, unless loaded again before the next line
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] == LIGHT_MACRO:
            light = self.light_table().get(getattr(self, "work1", None), 0xFFFFFF)
            if light != 0:
                for slot in range(8):
                    if self.cha_light.get(slot, 0xFFFFFF) != light:
                        self.cha_light[slot] = light
                        if slot in self.shown:
                            self.cha_dirty.add(slot)
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in DIP_IN:
            colour, frames = DIP_IN[args[1]]
            self.dip = colour
            want = self.tint_sprite("#%06x" % colour, 256)
            if want == getattr(self, "tint_shown", None):
                return []
            self.tint_shown = want
            # the game waits while it fades in; what changes behind it comes after
            return [f"show {TINT_SPRITE} {want} at {FULL_X} 0" + (" fade %.2f" % (frames / 60) if frames else "")] \
                + (["wait %.2f" % (frames / 60)] if frames else [])
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in DIP_OUT:
            if getattr(self, "dip", None) is not None:
                self.dip = None
                self.dip_fade = DIP_OUT[args[1]] / 60   # used as it goes, at the next line
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 6 and args[1] in CHA_CLEAR:
            return self.cha_clear()
        if (name == "InstBGswap" or (name == "InstCallFar" and len(args) >= 2 and args[0] == 6
                                     and args[1] in CHA_CUT)):
            # a new shot (the layer-2 picture swapped in, or the game's cut): who was on screen
            # leaves; characters loaded for the new shot still come with the next line
            out = ["hide * fade 0.3"] if self.shown else []
            self.shown = {}
            self.cha = {k: v for k, v in self.cha.items() if k in self.cha_dirty}
            if name == "InstCallFar" and args[1] == CHA_FLASH:
                out.append("flash 0.6")
            src = (getattr(self, "cut_work", 2) & 0xFF).bit_length() - 1
            if name == "InstCallFar" and args[1] == CUT_IN and 0 < src < LAYERS \
                    and self.layers[src]["pic"] is not None:
                # the cut's new shot: the buffer ScrWork[51] names (its low byte: 2 mostly; 16
                # holding the room's own picture, ScrWork[4507], when an @channel page in buffer
                # 2 has gone: SG05_08's lab, as in the playthrough) is the scene now, with its
                # view (the workshop when Kurisu visits the lab; SG02_07's street seen close as
                # Suzuha talks)
                self.layers[0].update(pic=self.layers[src]["pic"], shown=True,
                                      **{f: self.layers[src][f] for f in VIEW_FIELDS})
                self.layers[src]["shown"] = False
            if name == "InstCallFar" and args[1] == CUT_IN:
                # buffer 128 in mode 15 with a mask: the cut wipes through it (12 cuts, mask 2,
                # 32 frames); the new shot comes through its dark parts first (SG02_05's lab
                # to Mayuri's close-up in the playthrough)
                self.note_wipe(SCREEN_ZOOM_LAYER, True)
                if self.layers[SCREEN_ZOOM_LAYER]["mode"] == MASK_MODE:
                    self.layers[SCREEN_ZOOM_LAYER].update(mode=0)
            return out
        if name == "InstBGMplay" and isinstance(args[-1], int):
            music = self.media("bgm", args[-1], self.write_audio("bgm"))
            if music and args[0] == 0:   # played once (the songs)
                self.play_once(music)
            # at full volume at once (the playthroughs: no fade-in)
            return [f"music bgm/{music}"] if music else []
        if name == "InstBGMstop":
            return [f"music stop fade {self.bgm_fade / 60:.2f}"]
        if name == "InstSEplayMO6" and len(args) == 4 and isinstance(args[2], int):
            se = self.media("se", args[2], self.write_audio("se"))
            loop = isinstance(args[3], int) and args[3] != 0
            channel = args[0]
            out = self.stop_channel(channel)   # a new sound on a channel replaces its last
            if se and loop:
                self.loops[channel] = se
            elif se:
                self.oneshots[channel] = se
            return out + ([f"sfx se/{se}" + (" loop" if loop else "")] if se else [])
        if name == "InstSEstop" and isinstance(args[0], int):
            # per channel, fading out over ScrWork[2191] frames
            return self.stop_channel(args[0], self.se_fade)
        if name in ("InstSetFlag", "InstResetFlag") and args and args[0] == PHONE_FLAG:
            return ["phone up" if name == "InstSetFlag" else "phone down"]
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] in (9, 10, 11, 12, 13, 117, 119,
                                                                                    121, 123, 124, 126, 127):
            return self.phone_sound(args[1])
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] in (61, 65, 66, 15, 16, 210):
            lab = args[1]
            if lab == 61:
                return [self.screen("attach", self.last_when)]
            if lab == 65:
                self.popup = ""
            if lab in (15, 16):
                self.popup = "Mail" if lab == 15 else "Call"
            if lab in (65, 66, 15, 16):
                return [self.screen("address")]
            if lab == 210:
                name, number = self.contact_entry(getattr(self, "contact", 0))
                return [self.screen("calling", name, number)]
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] in MAIL_MACROS \
                and getattr(self, "mail_work", None) is not None:
            out = self.mail(self.mail_work) + ([PHONE_MACROS[args[1]]] if args[1] in PHONE_MACROS else [])
            if args[1] in (55, 56, 75, 87):   # the phone shows it
                out.append(self.screen("mail", self.last_when))
            if args[1] == 110:   # Okabe's mail, as he wrote it
                out.append(self.screen("outgoing"))
            self.mail_work = None
            return out
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] == BBS_OPEN:
            self.bbs_open, self.bbs_page = True, getattr(self, "work1", 0)
            return []
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] == BBS_SHOW \
                and getattr(self, "bbs_open", False):
            # a page of the @channel browser: its attachment text, read on the phone held up
            # close, for a while (A goes on), as the game's browser
            aid = self.bbs_page
            os.makedirs(os.path.join(self.out, "mail"), exist_ok=True)
            with open(os.path.join(self.out, "mail", f"bbs_{aid}.txt"), "w", encoding="utf-8") as f:
                # the posters' names ([[...]]: the game's link colour) as plain text
                f.write(self.attachment(aid).replace("[[", "").replace("]]", ""))
            self.bbs_shown = True
            return ["phone up", f'phone screen page "file:mail/bbs_{aid}.txt"', "wait 15"]
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] == BBS_CLOSE \
                and getattr(self, "bbs_open", False):
            self.bbs_open = self.bbs_shown = False
            return ["phone screen dark"]
        if name == "InstCallFar" and len(args) >= 2 and args[0] == 7 and args[1] in PHONE_MACROS:
            return [PHONE_MACROS[args[1]]]
        if name == "InstEncyclopedia" and len(args) >= 2 and args[0] == 0 and isinstance(args[1], int):
            # a TIP added to the Tips list (glossary.3vg's "@unlock g_tipN": kept across saves, as
            # the game keeps its TIPS)
            return [f"set g_tip{args[1]} = 1"]
        if name == "InstPhoneSG" and args and args[0] == 19:
            return self.mail_checkpoint(getattr(self, "thread_mask", 0) or 0)
        if name == "InstPhoneSG" and len(args) == 3 and args[0] == 0 and args[1] == 0 and isinstance(args[2], int):
            return self.mail(args[2])   # mail flag 0 set: the mail is in the phone now
        if name in ("InstWait", "InstMwait") and isinstance(args[0], int) and args[0] >= 30:
            return self.bg_flush() + [f"wait {args[0] / 60:.2f}"]
        return []


def patch_archive(patch, name):
    """an archive from Committee of Zero's patch (its zip, or a folder holding enscript.mpk)"""
    if patch is None:
        return None
    if patch.lower().endswith(".zip"):
        with zipfile.ZipFile(patch) as z:
            hits = [n for n in z.namelist() if n.endswith("languagebarrier/" + name)]
            return Mpk(data=z.read(hits[0])) if hits else None
    path = os.path.join(os.path.dirname(patch), name)
    return Mpk(path) if os.path.exists(path) else None


FONTS = ["/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/open-sans/OpenSans-Regular.ttf",
         "/usr/share/fonts/truetype/open-sans/OpenSans-Regular.ttf"]
LICENSES = ["/usr/share/licenses/google-noto-fonts-common/LICENSE",
            "/usr/share/doc/fonts-noto-core/copyright", "/usr/share/licenses/open-sans-fonts/LICENSE"]


def copy_font(out, font):
    """a free font close to the game's (a humanist sans: Noto Sans, else Open Sans; --font for
    another) as ui/sgfont.ttf, with its licence next to it. None when none is found."""
    import shutil
    path = font or next((f for f in FONTS if os.path.exists(f)), None)
    if path is None:
        return None
    shutil.copyfile(path, os.path.join(out, "ui", "sgfont.ttf"))
    licence = next((f for f in LICENSES if os.path.exists(f)), None)
    if licence is not None and font is None:
        shutil.copyfile(licence, os.path.join(out, "ui", "sgfont-LICENSE.txt"))
    return os.path.basename(path)


# where characters the text font lacks come from (all OFL, like Noto Sans): the "Tutturu♪" note,
# the emoticons' ∀ ≦ ≧ ▽ and their kana (・ ノ ヽ)
FALLBACK_FONTS = [("/usr/share/fonts/google-noto/NotoSansMath-Regular.ttf", 0),
                  ("/usr/share/fonts/google-noto/NotoSansSymbols2-Regular.ttf", 0),
                  ("/usr/share/fonts/google-noto-sans-cjk-vf-fonts/NotoSansCJK-VF.ttc", 0),
                  ("/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc", 0),
                  ("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 0)]


def fill_font(out):
    """the characters the converted text uses that ui/sgfont.ttf lacks (they show as a box),
    copied into it from FALLBACK_FONTS, scaled to its size; returns those still missing"""
    from fontTools.ttLib import TTFont
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.pens.transformPen import TransformPen
    from fontTools.pens.cu2quPen import Cu2QuPen
    path = os.path.join(out, "ui", "sgfont.ttf")
    if not os.path.exists(path):
        return []
    font = TTFont(path)
    if "glyf" not in font:
        return []
    have = font.getBestCmap()
    used = set()
    for name in glob.glob(os.path.join(out, "s", "*.3vs")) + glob.glob(os.path.join(out, "mail", "*")) \
            + [os.path.join(out, n) for n in ("main.3vs", "glossary.3vg")]:
        if os.path.isfile(name):
            with open(name, encoding="utf-8", errors="ignore") as f:
                used.update(f.read())
    # (private-use characters are the game's own pictures, not text)
    missing = sorted(c for c in used if ord(c) > 32 and ord(c) not in have and not 0xE000 <= ord(c) <= 0xF8FF)
    upem = font["head"].unitsPerEm
    for source, number in FALLBACK_FONTS:
        if not missing:
            break
        if not os.path.exists(source):
            continue
        other = TTFont(source, fontNumber=number)
        cmap, glyphs = other.getBestCmap(), other.getGlyphSet()
        scale = upem / other["head"].unitsPerEm
        cubic = "glyf" not in other   # CFF outlines: cubic, the other way round
        for ch in list(missing):
            if ord(ch) not in cmap:
                continue
            g = glyphs[cmap[ord(ch)]]
            pen = TTGlyphPen(None)
            g.draw(TransformPen(Cu2QuPen(pen, max_err=1.0, reverse_direction=cubic), (scale, 0, 0, scale, 0, 0)))
            glyph = pen.glyph()
            name = "uni%04X" % ord(ch)
            font["glyf"][name] = glyph
            if name not in font.getGlyphOrder():
                font.setGlyphOrder(font.getGlyphOrder() + [name])
            glyph.recalcBounds(font["glyf"])
            font["hmtx"][name] = (round(g.width * scale), getattr(glyph, "xMin", 0) if glyph.numberOfContours else 0)
            for table in font["cmap"].tables:
                if table.isUnicode() and (ord(ch) <= 0xFFFF or table.format in (12, 13)):
                    table.cmap[ord(ch)] = name
            missing.remove(ch)
    font.save(path)
    return missing


def tips_table(scripts):
    """the TIPS (_TIPS.SCX): [(name, sort key, text)] by their number (InstEncyclopedia [0, N]).
    Its table: per tip a count of text pages, then string numbers: category, name, display
    name, sort key, the pages; found as the longest run of such records in the file"""
    entry = scripts.by_name.get("_TIPS.SCX")
    if entry is None:
        return []
    d = scripts.read(entry)
    offs = string_table(d)
    end = struct.unpack("<I", d[4:8])[0]

    def run(at):
        recs, expect = [], None
        while at + 2 <= end:
            pages = struct.unpack_from("<H", d, at)[0]
            if not 1 <= pages <= 9 or at + 2 * (5 + pages) > end:
                break
            r = struct.unpack_from("<%dH" % (4 + pages), d, at + 2)
            if any(b != a + 1 for a, b in zip(r, r[1:])) or r[-1] >= len(offs) \
                    or (expect is not None and r[0] != expect):
                break
            recs.append(r)
            expect = r[-1] + 1
            at += 2 * (5 + pages)
        return recs
    best = max((run(at) for at in range(0, end - 12, 2)), key=len)
    if len(best) < 10:
        return []
    text = lambda i: decode_string(d, offs[i])[1]
    return [(text(r[1]), text(r[3]), "\n\n".join(text(i) for i in r[4:])) for r in best]


def write_glossary(out, scripts):
    """glossary.3vg from the game's TIPS, each hidden until the story adds it (g_tipN)"""
    tips = tips_table(scripts)
    if not tips:
        return 0
    lines = ["# STEINS;GATE's TIPS (from your copy), each shown once the story adds it"]
    for n, (name, key, text) in sorted(enumerate(tips), key=lambda t: t[1][1].lower()):
        lines += [f"term {name[:47]}", f"@unlock g_tip{n}"]
        for row in text[:1600].split("\n"):
            # a description line that would read as a directive or comment
            lines.append(" " + row if row.startswith(("#", "term ", "@unlock")) else row)
    with open(os.path.join(out, "glossary.3vg"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return len(tips)


def write_theme(out, steam, patch, font=None):
    """the game's own dialogue box and name plate (Committee of Zero's sheet when given) and a
    free font like the game's, as ui/ + game.3vc"""
    from PIL import Image
    system = Mpk(os.path.join(steam, "system.mpk"))
    c0 = patch_archive(patch, "c0data.mpk")

    def entry(name):
        for arc in (c0, system):
            if arc is not None and name.upper() in arc.by_name:
                return arc.read(arc.by_name[name.upper()])
        return None
    ui, hd_ui = os.path.join(out, "ui"), os.path.join(out, "hd", "ui")
    os.makedirs(ui, exist_ok=True)
    os.makedirs(hd_ui, exist_ok=True)

    def save(image, name):   # ui/ at the 400x240 screen's size (images there stay within 1024
        image.save(os.path.join(hd_ui, name))   # pixels); hd/ui/ at full size for PC, Wii U
        image.resize((max(1, image.width * 400 // 1920), max(1, image.height * 400 // 1920)),
                     Image.LANCZOS).save(os.path.join(ui, name))
    sheet = Image.open(io.BytesIO(entry("DATA01.DDS"))).convert("RGBA")
    # positions: Impacto's STEINS;GATE (PS3) profile, x1.5 for the Steam sheet
    save(sheet.crop((1150, 1209, 1150 + 1920, 1209 + 324)), "textbox.png")
    # the name plate: two halves, drawn either side of the speaker's name (name_center)
    save(sheet.crop((1152, 1180, 1152 + 293, 1180 + 17)), "namebox.png")
    save(sheet.crop((1446, 1180, 1446 + 300, 1180 + 17)), "namebox_right.png")
    # the wait icon: the silver gear, a whole turn (24 frames side by side), and the AUTO / SKIP
    # badges (off above, on below)
    gear = sheet.crop((1, 144, 51, 194))
    strip = Image.new("RGBA", (50 * 24, 50), (0, 0, 0, 0))
    for f in range(24):   # 15 degrees apart: the last frame leads smoothly back to the first
        strip.alpha_composite(gear.rotate(-f * 15, resample=Image.BICUBIC), (50 * f, 0))
    strip.save(os.path.join(hd_ui, "wait.png"))   # its small copy: whole frames (24 x 11)
    strip.resize((24 * 11, 11), Image.LANCZOS).save(os.path.join(ui, "wait.png"))
    for name, x in (("auto_badge", 2), ("skip_badge", 112)):
        badge = Image.new("RGBA", (106, 84), (0, 0, 0, 0))
        badge.alpha_composite(sheet.crop((x, 722, x + 106, 762)), (0, 0))
        badge.alpha_composite(sheet.crop((x - 1, 765, x + 107, 807)).resize((106, 42)), (0, 42))
        save(badge, name + ".png")
    # the phone: the open flip phone on Steam's PHONE.DDS (body x 7-557, y 26-1080; its screen
    # glass x 67-486, y 140-666 in the crop), halved in ui/ (images there stay within 1024 pixels)
    sheet = Image.open(io.BytesIO(entry("PHONE.DDS"))).convert("RGBA")
    pieces = {"phone": (7, 26, 558, 1081),           # the open flip phone
              "phone_bar": (2656, 0, 3072, 44),      # the screen's status bar (signal, battery)
              "phone_bg": (2656, 280, 3072, 760),    # the screen's wallpaper
              "phone_title": (2656, 760, 3072, 830), # the mail screen's title strip
              "phone_paper": (2656, 830, 3072, 1056)}  # the white sheet a mail is read on
    pieces["phone_mail_icon"] = (419, 1213, 451, 1235)   # the envelope: unread mail
    for name, box in pieces.items():
        piece = sheet.crop(box)
        piece.save(os.path.join(hd_ui, name + ".png"))
        piece.resize((max(1, piece.width // 2), max(1, piece.height // 2)), Image.LANCZOS).save(
            os.path.join(ui, name + ".png"))
    # the menu's icons (mail, contacts, web, settings), each 84 x 80, 102 apart: as they are,
    # and lit (the row below) for the cursor; 4 x 2 cells
    menu = Image.new("RGBA", (4 * 84, 2 * 80), (0, 0, 0, 0))
    for row, top in enumerate((1324, 1426)):
        for col in range(4):
            menu.alpha_composite(sheet.crop((2672 + 102 * col, top, 2756 + 102 * col, top + 80)), (84 * col, 80 * row))
    menu.save(os.path.join(hd_ui, "phone_menu.png"))
    menu.resize((4 * 42, 2 * 40), Image.LANCZOS).save(os.path.join(ui, "phone_menu.png"))
    return copy_font(out, font)


THEME = """label_glossary TIPS
highlight #ff78a0
textbox_img textbox
namebox_img namebox
textbox_x 0
textbox_y 168
textbox_w 400
textbox_h 72
namebox_right_img namebox_right
text_x 46
text_y 9
narration_y 9
text_size 52
name_center 1
name_x 0
name_y 57
name_size 46
namebox_y 62
text_shadow 1
phone_img phone
phone_bar_img phone_bar
phone_bg_img phone_bg
phone_title_img phone_title
phone_paper_img phone_paper
phone_menu_img phone_menu
phone_mail_icon_img phone_mail_icon
phone_screen_x 34
phone_screen_y 70
phone_screen_w 210
phone_screen_h 263
phone_x 337
phone_y 38
phone_size 117
advance_img wait
advance_frames 24
advance_frame_ms 50
advance_y 3
auto_badge_img auto_badge
skip_badge_img skip_badge
badges_x -13
badges_y 231
phone_date_x 9
phone_date_y 14
keyboard_mages 1
"""


def script_archive(steam, patch):
    if patch is None:
        return Mpk(os.path.join(steam, "script.mpk"))
    if patch.lower().endswith(".zip"):
        with zipfile.ZipFile(patch) as z:
            name = next(n for n in z.namelist() if n.endswith("languagebarrier/enscript.mpk"))
            return Mpk(data=z.read(name))
    return Mpk(patch)


# MAIN00's story order, by script id (the archive's: 12 = SG00_01 ... 187 = SG11_08): each scene
# goes on to the next id unless listed here, as [(condition, next), ..., (None, otherwise)];
# ("end", N) is ending N (MAIN00 calls CLRFLG's N). sg_next is ScrWork[1023] (NEXT_WORK),
# mo<id> / mr<id> a mail opened / replied to (MAIL_BITS: MAIN00's InstPhoneSG 2 checks).
FIRST_SCENE, LAST_SCENE = 12, 187
FLOW = {
    34: [("sg_next == 36", 36), (None, 35)], 35: [(None, 38)], 37: [(None, 38)],
    38: [("sg_next == 41", 41), (None, 39)], 40: [(None, 43)], 42: [(None, 43)],
    68: [('mr304 != ""', 69), (None, 70)], 69: [(None, 71)],
    86: [("mo334 == 1", 87), (None, 88)], 87: [(None, 89)],
    102: [("sg_next == 105", 105), (None, 103)],
    123: [("sg_next == 124", 124), (None, 126)], 125: [(None, ("end", 5))],
    138: [("sg_next == 139", 139), (None, 142)], 141: [(None, ("end", 4))],
    153: [("sg_next == 154", 154), (None, 156)], 155: [(None, ("end", 3))],
    165: [("sg_next == 166", 166), (None, 167)],
    171: [("mo334 == 1", 177), (None, 172)], 176: [(None, ("end", 2))],
    179: [('mr386 != ""', 180), (None, ("end", 1))], 187: [(None, ("end", 6))],
}
FLOW_READ_MAILS = {334}   # mails MAIN00 looks at as opened (mo<id>)
ROUTE_REPLIES = {304, 386}   # mails whose answer MAIN00 looks at (mr<id>)
ENDINGS = {1: "kurisu", 2: "mayuri", 3: "ruka", 4: "faris", 5: "suzuha", 6: "true"}


def flow_next(sid):
    return FLOW.get(sid, [(None, sid + 1)])


def write_game(conv, scripts, out, chapters=None):
    """the whole story: s/<scene>.3vs per scene, each ending in where MAIN00 goes on; main.3vs
    starts it. Branches are converted from the scene state before them (save_state)"""
    name_of = {eid: n[:-4] for eid, (n, _, _) in scripts.by_id.items()}
    conv.read_mails |= FLOW_READ_MAILS | THREAD_READ

    def chapter(sid):
        return int(name_of[sid][2:4])

    bodies, order = {}, []

    def walk(sid):
        while isinstance(sid, int) and sid not in bodies and (chapters is None or chapter(sid) <= chapters):
            print(f"converting {name_of[sid]}", file=sys.stderr)
            start = conv.chapter_start(chapter(sid)) if name_of[sid].endswith("_01") else []
            bodies[sid] = start + conv.scene(name_of[sid])
            order.append(sid)
            nexts = flow_next(sid)
            for _, target in nexts[:-1]:   # the other ways first, then back to this state
                saved = conv.save_state()
                walk(target)
                conv.load_state(saved)
            sid = nexts[-1][1]
    walk(FIRST_SCENE)

    def goto(target):
        if isinstance(target, tuple):
            return [f"set g_end_{ENDINGS[target[1]]} = 1", "stop"]
        if target not in bodies:   # past --chapters
            return ["stop"]
        return [f"script s/{name_of[target]}"]

    head = ["# STEINS;GATE, converted by tools/import_steinsgate.py from your own copy"]
    for name, cid in conv.speakers.items():
        head.append(f"character {cid} {quote(name)} {NAME_COLOR}")
    os.makedirs(os.path.join(out, "s"), exist_ok=True)
    for sid in order:
        tail = []
        for cond, target in flow_next(sid):
            if cond is None:
                tail += goto(target)
            else:
                tail += [f"if {cond}"] + ["  " + line for line in goto(target)] + ["end"]
        with open(os.path.join(out, "s", name_of[sid] + ".3vs"), "w", encoding="utf-8") as f:
            f.write("\n".join(head + bodies[sid] + tail + [""]))
    start = ["set sg_next = 0"] + [f'set mr{m} = ""' for m in sorted(ROUTE_REPLIES)] + \
        [f"set mo{m} = 0" for m in sorted(conv.read_mails)] + \
        [f"set sl{k} = 999" for k in range(SLOTS)]
    with open(os.path.join(out, "main.3vs"), "w", encoding="utf-8") as f:
        f.write("\n".join(head + conv.prelude + start + [f"script s/{name_of[FIRST_SCENE]}", ""]))
    with open(os.path.join(out, "endings.txt"), "w", encoding="utf-8") as f:
        f.write("# STEINS;GATE's endings (MAIN00: CLRFLG 1-6)\n" + "".join(
            f"{ENDINGS[n].capitalize()} ending = g_end_{ENDINGS[n]}\n" for n in (5, 4, 3, 2, 1, 6)))
    return [line for sid in order for line in bodies[sid]]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--steam", required=True, help="the STEINS;GATE Steam folder (or its USRDIR)")
    ap.add_argument("--out", required=True, help="the 3DVN game folder to write")
    ap.add_argument("--patch", help="Committee of Zero's patch zip or enscript.mpk (their English)")
    ap.add_argument("--font", help="a .ttf / .otf for the text (default: Noto Sans, else Open Sans)")
    ap.add_argument("--scenes", default="SG00_01", help="comma-separated scene scripts (default: the prologue)")
    ap.add_argument("--chapters", type=int, help="the prologue and chapters 1 to N, every route in them")
    ap.add_argument("--all", action="store_true", help="the whole game: every chapter, route and ending")
    a = ap.parse_args()
    steam = a.steam if os.path.basename(a.steam.rstrip("/")) == "USRDIR" else os.path.join(a.steam, "USRDIR")
    scripts = script_archive(steam, a.patch)
    conv = Converter(steam, a.out, scripts)
    os.makedirs(a.out, exist_ok=True)
    if a.all or a.chapters:   # the story as MAIN00 plays it (FLOW), a file per scene
        body = write_game(conv, scripts, a.out, None if a.all else a.chapters)
    else:   # the scenes given, one after another, in main.3vs
        body = []
        for scene in a.scenes.split(","):
            print(f"converting {scene}", file=sys.stderr)
            body += conv.scene(scene)
        head = ["# STEINS;GATE, converted by tools/import_steinsgate.py from your own copy"]
        for name, cid in conv.speakers.items():
            head.append(f"character {cid} {quote(name)} {NAME_COLOR}")
        with open(os.path.join(a.out, "main.3vs"), "w", encoding="utf-8") as f:
            f.write("\n".join(head + conv.prelude + body + ["stop", ""]))
    font = write_theme(a.out, steam, a.patch, a.font)
    print(f"glossary: {write_glossary(a.out, scripts)} TIPS", file=sys.stderr)
    with open(os.path.join(a.out, "game.3vc"), "w") as f:
        name = f"STEINS;GATE (to chapter {a.chapters})" if a.chapters and not a.all else "STEINS;GATE"
        # voice_folder: auto mode waits for the voices (audio/v/), not for a long sound effect
        # effects_across_lines: the next line stops the voice, not the effects (the game's
        # scripts stop them, 27 times after lines have passed; se021 heard on in SG01_13)
        f.write(f"title {name}\nmenu_title STEINS;GATE\nvoice_folder v\neffects_across_lines 1\n" + ("font sgfont\n" if font else "") + THEME)
    print(f"theme: the game's dialogue box and name plate; font: {font or '3DVN default'}", file=sys.stderr)
    if font:
        lacking = fill_font(a.out)
        if lacking:
            print(f"  note: the font lacks {''.join(lacking)} (no fallback font has them)", file=sys.stderr)
    says = sum(1 for line in body if line.startswith('"') or re.match(r"c\d+: ", line))
    print(f"wrote {a.out}: {says} lines, {len(conv.speakers)} speakers, "
          f"{len(conv.done)} pictures and sounds", file=sys.stderr)


if __name__ == "__main__":
    main()
