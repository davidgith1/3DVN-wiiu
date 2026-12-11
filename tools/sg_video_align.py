#!/usr/bin/env python3
"""Compares a converted game with playthrough videos by their pictures: each scene's screens
(what the conversion shows at each text line: background or event picture, characters, camera
view, phone) are found in the video in order, and the ones the video never shows are reported.
Voice matching (sg_video_match.py) only places each scene in the video; the pictures do the
rest, so a player who skips voices or reads fast is followed as well. A scene without a sure
voice line is looked for between the scenes placed before and after it (in name order).

    python3 tools/sg_video_align.py GAME_FOLDER lines.tsv [lines.tsv ...] --videos DIR --out DIR
        --series NAME=ID,ID,... [--series ...] [--scenes SG03_01,...] [--pairs 3]

--videos holds the playthrough videos (any size; 240p is plenty) named <name>.<ext> where
<name> is the voice match's video file without "part-" and its extension (part-ID.m4a ->
ID.webm). Their thumbnails (64x36 grey, one a second) are cached beside them as .thumb.npy.
Writes DIR/report.tsv (scene, first line of the screen, its state, video, seconds, distance;
worst first) and DIR/<scene>_<line>.jpg (video left, conversion right) for the worst --pairs
screens of each scene. Needs ffmpeg, numpy and Pillow."""
import argparse
import copy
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


def screens(game, scene, start=None):
    """[(first line number, state)] of a scene: the state at each text line, runs of the same
    state as one (both sides of an if / else in turn: the video shows one of them), and the
    state at its end. `start`: the state the scene begins in (the scene before's end; the
    engine keeps its picture and characters)"""
    state = copy.deepcopy(start) if start else {"bg": None, "sprites": {}, "camera": None, "phone": False}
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
            elif words[0] == "camera" and words[1:2] != ["bg"]:
                # (camera bg: a pan of the background between lines, which ends on the cropped
                # picture the next bg shows; a text line never sees it)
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
    return out, state


def text_lines(game, scene):
    """the line numbers of a scene's text lines"""
    with open(os.path.join(game, "s", scene + ".3vs"), encoding="utf-8") as f:
        return [n for n, line in enumerate(f, 1)
                if line.strip().startswith('"') or re.match(r"\s*c\d+:", line)]


def time_prior(scr, sure, lo, count):
    """screens x frames: a cost for a screen shown far from where its sure voice lines put it
    (by line number, between them; 12 s a line beyond them; 0.01 a minute off, at most 0.04):
    a scene that shows the same view again and again is not squeezed into its first minutes"""
    pts = sorted((n + 1, t) for t, n in sure)   # (the voice's sfx line: its text is the next line)
    # the sure lines in order in both (a voice found in a wrong place left out)
    best = []
    for n, t in pts:
        if not best or t >= best[-1][1]:
            best.append((n, t))
    if len(best) < 2:
        return np.zeros((len(scr), count), dtype=np.float32)
    ns = np.array([b[0] for b in best], float)
    ts = np.array([b[1] for b in best], float)
    frames = lo + np.arange(count, dtype=np.float32)
    out = np.empty((len(scr), count), dtype=np.float32)
    for j, (number, _) in enumerate(scr):
        if number < ns[0]:
            want = ts[0] - 12 * (ns[0] - number) / 2
        elif number > ns[-1]:
            want = ts[-1] + 12 * (number - ns[-1]) / 2
        else:
            want = np.interp(number, ns, ts)
        out[j] = np.minimum(np.abs(frames - want) / 60 * 0.01, 0.04)
    return out


def fine_distance(video, sec, ours):
    """the least distance of a screen (a thumbnail as small() gives) to the video's frames at
    10 a second from 2 s before `sec` to 3 s after"""
    raw = subprocess.run(["ffmpeg", "-v", "error", "-ss", str(max(0, sec - 2)), "-t", "5", "-i", video,
                          "-vf", f"fps=10,scale={TW}:{TH},format=gray", "-f", "rawvideo", "-"],
                         capture_output=True).stdout
    frames = np.frombuffer(raw, dtype=np.uint8)
    if len(frames) < TW * TH:
        return 1.0
    frames = frames[:len(frames) // (TW * TH) * TW * TH].reshape(-1, TH, TW)[:, :TOP].astype(np.float32)
    return float((np.abs(frames[:, MASK] - ours[MASK][None]).mean(axis=1) / 255.0).min())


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
    ap.add_argument("--fine", type=float, default=0.15,
                    help="screens farther than this are looked for again at 10 frames a second, 2 s "
                         "before to 3 s after their place (shown for a moment between two thumbnails)")
    ap.add_argument("--series", action="append", required=True,
                    help="NAME=ID,ID,...: a playthrough's videos in order (scenes may cross parts)")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    want = set(a.scenes.split(",")) if a.scenes else None

    # where each scene is: its sure voice matches (video, seconds, line)
    # (by the voice: the line numbers of a voice match made from an older conversion drift)
    placed, voice_lines = {}, {}
    for path in a.lines:
        with open(path) as f:
            next(f)
            for row in f:
                scene, number, voice, video, seconds, score = row.rstrip("\n").split("\t")
                if float(score) < a.min_score:
                    continue
                if scene not in voice_lines:
                    voice_lines[scene] = {}
                    scene_file = os.path.join(a.game, "s", scene + ".3vs")
                    if os.path.exists(scene_file):
                        with open(scene_file, encoding="utf-8") as sf:
                            for n, line in enumerate(sf, 1):
                                m = re.match(r"\s*sfx v/(\S+)", line)
                                if m:
                                    voice_lines[scene].setdefault(m.group(1), n)
                if voice not in voice_lines[scene]:
                    continue
                key = re.sub(r"^part-", "", os.path.splitext(video)[0])
                placed.setdefault(scene, []).append((key, float(seconds), voice_lines[scene][voice]))
    files = {os.path.splitext(n)[0]: os.path.join(a.videos, n) for n in os.listdir(a.videos)
             if not n.endswith((".npy", ".part", ".log", ".ytdl"))}
    # each playthrough's parts in order, as one timeline (parts without a video left out)
    series = []
    for spec in a.series:
        name, ids = spec.split("=", 1)
        parts, at = [], 0
        for key in ids.split(","):
            if key in files:
                n = len(thumbs(files[key]))
                parts.append((key, at, n))
                at += n
        series.append((name, parts))

    def where(key, sec):   # (series index, time on its timeline) or None
        for i, (_, parts) in enumerate(series):
            for k, at, n in parts:
                if k == key:
                    return i, at + sec
        return None

    def timeline(i, lo, hi):   # the thumbnails of series i from lo to hi, [(key, local start)]
        out = []
        for k, at, n in series[i][1]:
            a0, b0 = max(lo, at), min(hi, at + n)
            if a0 < b0:
                out.append((k, at, thumbs(files[k])[a0 - at:b0 - at]))
        return out

    # the sure stretch of each placed scene on each series: (first, last, first line, last line)
    spans = {}
    for scene, hits in placed.items():
        by = {}
        for key, sec, number in hits:
            w = where(key, sec)
            if w:
                by.setdefault(w[0], []).append((w[1], number))
        for i, pts in by.items():
            if len(pts) >= 2 or len(by) == 1:
                pts.sort()
                spans.setdefault(scene, {})[i] = pts
    order = sorted(set(os.path.splitext(n)[0] for n in os.listdir(os.path.join(a.game, "s"))))
    rows = []
    end_state = None
    for scene in order:
        scr, end_state = screens(a.game, scene, end_state)   # (name order: the story's, endings aside)
        if want and scene not in want:
            continue
        if not scr:
            continue
        text = text_lines(a.game, scene)
        candidates = []   # (series, lo, hi, how)
        for i, pts in spans.get(scene, {}).items():
            # its first and last sure lines, with room for the text before and after them
            # (12 s a line; at least 10 minutes)
            before = sum(1 for n in text if n < pts[0][1])
            after = sum(1 for n in text if n > pts[-1][1])
            candidates.append((i, int(pts[0][0]) - max(600, 12 * before),
                               int(pts[-1][0]) + max(600, 12 * after), "voice", len(pts)))
        if not candidates:
            # no sure voice line: between the scenes placed before and after it in the story
            k = order.index(scene)
            for i in range(len(series)):
                prev = next((spans[s][i][-1][0] for s in reversed(order[:k]) if i in spans.get(s, {})), None)
                nxt = next((spans[s][i][0][0] for s in order[k + 1:] if i in spans.get(s, {})), None)
                if prev is not None and nxt is not None and 0 < nxt - prev <= 4 * 3600:
                    candidates.append((i, int(prev) - 300, int(nxt) + 300, "between", 0))
        best = None
        for i, lo, hi, how, n_sure in candidates:
            pieces = timeline(i, max(0, lo), hi)
            if not pieces:
                continue
            frames = np.concatenate([p[2] for p in pieces])[:, :TOP].astype(np.float32)
            local = []
            for k_, at, th in pieces:
                start = max(max(0, lo), at) - at
                local += [(k_, start + t) for t in range(len(th))]
            if len(frames) < 2:
                continue
            ours = np.stack([small(compose(a.game, st)) for _, st in scr])
            flat = frames[:, MASK]
            costs = np.stack([np.abs(flat - o[MASK][None]).mean(axis=1) for o in ours]) / 255.0
            path = align(costs + time_prior(scr, spans.get(scene, {}).get(i, []), max(0, lo), len(frames)))
            total = float(np.mean([costs[j, f] for j, f in enumerate(path)]))
            # voice-placed stretches first (the one with most sure lines), then the best fit
            rank = (0 if how == "voice" else 1, -n_sure, total)
            if best is None or rank < best[0]:
                best = (rank, how, costs, path, local)
        if best is None:
            print(f"{scene}: not placed", file=sys.stderr)
            continue
        _, how, costs, path, local = best
        found = []
        for j, ((number, st), f) in enumerate(zip(scr, path)):
            d = float(costs[j, f])
            key, sec = local[f]
            fine = d
            if a.fine and d > a.fine:
                fine = min(d, fine_distance(files[key], sec, ours[j]))
            found.append((d, number, st, key, sec))
            rows.append((d, scene, number, describe(st), key, sec, fine))
        # pictures of the worst screens: the video's frame there next to ours
        for d, number, st, key, sec in sorted(found, key=lambda x: -x[0])[:a.pairs]:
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
        print(f"{scene}: {len(scr)} screens by {how}, {found[0][3]} {found[0][4] / 60:.0f} min, worst {worst:.3f}",
              file=sys.stderr)
    rows.sort(reverse=True)
    with open(os.path.join(a.out, "report.tsv"), "w") as f:
        f.write("dist\tscene\tline\tstate\tvideo\tseconds\tfine\n")
        for d, scene, number, state, key, sec, fine in rows:
            f.write(f"{d:.3f}\t{scene}\t{number}\t{state}\t{key}\t{sec}\t{fine:.3f}\n")


if __name__ == "__main__":
    main()
