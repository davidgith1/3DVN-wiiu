#!/usr/bin/env python3
"""Compares a converted game with playthrough videos by their pictures: each scene's screens
(what the conversion shows at each text line: background or event picture, characters, camera
view, phone) are found in the video in order, and the ones the video never shows are reported.
Voice matching (sg_video_match.py) only places each scene in the video; the pictures do the
rest, so a player who skips voices or reads fast is followed as well.

    python3 tools/sg_video_align.py GAME_FOLDER lines.tsv [lines.tsv ...] --videos DIR --out DIR
        [--scenes SG03_01,...] [--pairs 3]

--videos holds the playthrough videos (any size; 240p is plenty) named <name>.<ext> where
<name> is the voice match's video file without "part-" and its extension (part-ID.m4a ->
ID.webm). Their thumbnails (64x36 grey, one a second) are cached beside them as .thumb.npy.
Writes DIR/report.tsv (scene, first line of the screen, its state, video, seconds, distance;
worst first) and DIR/<scene>_<line>.jpg (video left, conversion right) for the worst --pairs
screens of each scene. Needs ffmpeg, numpy and Pillow."""
import argparse
import os
import re
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sg_video_frames import W, H, camera, compose, sprite_line  # noqa: E402

TW, TH = 64, 36
TOP = 25                         # thumbnail rows above the text box (70% of 36)
PLATE = (0, 0, 22, 6)            # the date plate (top left) and its like: not compared


def thumbs(path):
    cache = path + ".thumb.npy"
    if os.path.exists(cache):
        return np.load(cache)
    print(f"thumbnails of {path}", file=sys.stderr)
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-vf", f"fps=1,scale={TW}:{TH},format=gray",
                          "-f", "rawvideo", "-"], check=True, capture_output=True).stdout
    t = np.frombuffer(raw, dtype=np.uint8).reshape(-1, TH, TW)
    np.save(cache, t)
    return t


def mask():
    m = np.ones((TOP, TW), dtype=bool)
    m[PLATE[1]:PLATE[3], PLATE[0]:PLATE[2]] = False
    return m


MASK = mask()


def small(img):
    """a picture as the thumbnails are: grey 64x36, the rows above the text box"""
    return np.asarray(img.convert("L").resize((TW, TH), Image.BILINEAR), dtype=np.float32)[:TOP]


def screens(game, scene):
    """[(first line number, state)] of a scene: the state at each text line, runs of the same
    state as one (both sides of an if / else in turn: the video shows one of them)"""
    state = {"bg": None, "sprites": {}, "camera": None, "phone": False}
    out = []
    with open(os.path.join(game, "s", scene + ".3vs"), encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            words = line.split()
            if not words:
                continue
            if words[0] == "bg" and len(words) > 1:
                state["bg"] = words[1]
            elif words[0] in ("show", "hide"):
                sprite_line(state, line)
            elif words[0] == "camera":
                state["camera"] = camera(words[1:])
            elif line.startswith("phone up"):
                state["phone"] = True
            elif line.startswith("phone down"):
                state["phone"] = False
            elif line.startswith('"') or re.match(r"c\d+:", words[0]):
                st = {"bg": state["bg"], "sprites": dict(state["sprites"]), "camera": state["camera"],
                      "phone": state["phone"]}
                if not out or out[-1][1] != st:
                    out.append((number, st))
    return out


def text_lines(game, scene):
    """the line numbers of a scene's text lines"""
    with open(os.path.join(game, "s", scene + ".3vs"), encoding="utf-8") as f:
        return [n for n, line in enumerate(f, 1)
                if line.strip().startswith('"') or re.match(r"\s*c\d+:", line)]


def align(costs):
    """costs: screens x frames. Each screen gets a frame, in order (a later screen never an
    earlier frame): the frames, the least total cost"""
    n, t = costs.shape
    total = np.empty_like(costs)
    back = np.zeros((n, t), dtype=np.int64)
    total[0] = costs[0]
    for i in range(1, n):
        best = np.minimum.accumulate(total[i - 1])       # best of frames <= f
        arg = np.zeros(t, dtype=np.int64)
        idx = 0
        for f in range(t):                                 # where that best is
            if total[i - 1][f] <= total[i - 1][idx]:
                idx = f
            arg[f] = idx
        total[i] = costs[i] + best
        back[i] = arg
    path = [int(np.argmin(total[-1]))]
    for i in range(n - 1, 0, -1):
        path.append(int(back[i][path[-1]]))
    return path[::-1]


def describe(st):
    parts = [st["bg"] or "-"]
    parts += [s[0] for s in sorted(st["sprites"].values())]
    if st["camera"]:
        parts.append("camera x%.2f" % st["camera"][2])
    if st["phone"]:
        parts.append("phone")
    return " ".join(parts)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("game")
    ap.add_argument("lines", nargs="+")
    ap.add_argument("--videos", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--scenes")
    ap.add_argument("--pairs", type=int, default=3)
    ap.add_argument("--min-score", type=float, default=0.7, help="voice matches that place a scene")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    want = set(a.scenes.split(",")) if a.scenes else None

    # where each scene is: its sure voice matches (video, seconds); the video with most of them
    placed = {}
    for path in a.lines:
        with open(path) as f:
            next(f)
            for row in f:
                scene, number, voice, video, seconds, score = row.rstrip("\n").split("\t")
                if float(score) >= a.min_score and (want is None or scene in want):
                    placed.setdefault(scene, []).append((video, float(seconds), int(number)))
    files = {os.path.splitext(n)[0]: os.path.join(a.videos, n) for n in os.listdir(a.videos)
             if not n.endswith((".npy", ".part", ".log", ".ytdl"))}
    cache = {}
    rows = []
    for scene in sorted(placed):
        hits = placed[scene]
        names = [v for v, _, _ in hits]
        video = max(sorted(set(names)), key=names.count)   # ties: the same each run
        key = re.sub(r"^part-", "", os.path.splitext(video)[0])
        if key not in files:
            print(f"{scene}: no video {key}", file=sys.stderr)
            continue
        if key not in cache:
            cache[key] = thumbs(files[key])
        th = cache[key]
        secs = sorted((s, n) for v, s, n in hits if v == video)
        # the scene's stretch: its first and last sure lines, with room for the text before and
        # after them (12 s a line; at least 10 minutes)
        text = text_lines(a.game, scene)
        before = sum(1 for n in text if n < secs[0][1])
        after = sum(1 for n in text if n > secs[-1][1])
        lo = max(0, int(secs[0][0]) - max(600, 12 * before))
        hi = min(len(th), int(secs[-1][0]) + max(600, 12 * after))
        scr = screens(a.game, scene)
        if not scr or hi - lo < 2:
            continue
        frames = th[lo:hi, :TOP].astype(np.float32)
        ours = np.stack([small(compose(a.game, st)) for _, st in scr])
        # distance: mean difference of the blurred pictures, the date plate left out
        flat = frames[:, MASK]
        costs = np.stack([np.abs(flat - o[MASK][None]).mean(axis=1) for o in ours]) / 255.0
        path = align(costs)
        found = []
        for (number, st), f in zip(scr, path):
            d = float(costs[len(found), f])
            found.append((d, number, st, lo + f))
            rows.append((d, scene, number, describe(st), key, lo + f))
        # pictures of the worst screens: the video's frame there next to ours
        for d, number, st, sec in sorted(found, key=lambda x: -x[0])[:a.pairs]:
            r = subprocess.run(["ffmpeg", "-v", "error", "-ss", str(sec), "-i", files[key], "-frames:v", "1",
                                "-f", "image2pipe", "-vcodec", "png", "-"], capture_output=True)
            if r.returncode != 0 or not r.stdout:
                continue
            import io
            shot = Image.open(io.BytesIO(r.stdout)).convert("RGB").resize((W, H))
            pair = Image.new("RGB", (2 * W + 6, H + 16), (255, 255, 255))
            pair.paste(shot, (0, 16))
            pair.paste(compose(a.game, st), (W + 6, 16))
            ImageDraw.Draw(pair).text((2, 2), f"{scene} line {number} {key} @{sec / 60:.1f}min dist {d:.3f}: "
                                      + describe(st)[:70], fill=(0, 0, 0))
            pair.save(os.path.join(a.out, f"{scene}_{number:05d}.jpg"), quality=85)
        worst = max(x[0] for x in found)
        print(f"{scene}: {len(scr)} screens in {key} {lo / 60:.0f}-{hi / 60:.0f} min, worst {worst:.3f}",
              file=sys.stderr)
    rows.sort(reverse=True)
    with open(os.path.join(a.out, "report.tsv"), "w") as f:
        f.write("dist\tscene\tline\tstate\tvideo\tseconds\n")
        for d, scene, number, state, key, sec in rows:
            f.write(f"{d:.3f}\t{scene}\t{number}\t{state}\t{key}\t{sec}\n")


if __name__ == "__main__":
    main()
