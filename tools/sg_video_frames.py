#!/usr/bin/env python3
"""Compares a converted game with a playthrough video, picture by picture: for each change of
what the game shows (background or event picture, characters, camera view, phone) at a
voiced line that sg_video_match.py found in the video, the video's frame next to the same
moment composed from the conversion's own pictures, with a difference score.

    python3 tools/sg_video_frames.py GAME_FOLDER lines.tsv --video ID=URL_OR_FILE ... --out DIR
        [--scenes SG03_01,...] [--every]

--video maps a video file name in lines.tsv (e.g. part-V-JoOuoNU1M.m4a) to its video: a file,
or a YouTube id (the stream is read in place with ffmpeg, no download). Writes DIR/<scene>_
<line>.jpg (video left, conversion right) and DIR/report.tsv sorted worst first. The score is
the mean difference of the two pictures above the text box, blurred (0 same .. 1 different);
camera views are not applied to the composition, so zoomed shots score worse. Needs ffmpeg,
yt-dlp (for ids), numpy and Pillow."""
import argparse
import io
import os
import re
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H = 427, 240          # the conversion's wide screen (SD pictures)
SCENE_X = (W - 400) / 2  # sprites are placed on the 400-wide scene in its middle
TEXT_TOP = 0.70          # compare above the text box


def scene_states(game, scene):
    """{line number of an 'sfx v/' line: state} by reading the scene file in order (both sides
    of an if / else are read one after the other: the video shows one of them)"""
    state = {"bg": None, "sprites": {}, "camera": None, "phone": False}
    out = {}
    with open(os.path.join(game, "s", scene + ".3vs"), encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            words = line.split()
            if not words:
                continue
            if words[0] == "bg" and len(words) > 1:
                state["bg"] = words[1]
                state["camera"] = None
            elif words[0] == "show" and len(words) >= 3:
                m = re.match(r"show (\S+) (\S+) at (-?[\d.]+) (-?[\d.]+)", line)
                if m:
                    state["sprites"][m.group(1)] = (m.group(2), float(m.group(3)), float(m.group(4)))
            elif words[0] == "hide" and len(words) > 1:
                if words[1] == "*":
                    state["sprites"] = {}
                else:
                    state["sprites"].pop(words[1], None)
            elif words[0] == "camera":
                state["camera"] = None if len(words) > 1 and words[1] == "c" else " ".join(words[1:])
            elif line.startswith("phone up"):
                state["phone"] = True
            elif line.startswith("phone down"):
                state["phone"] = False
            elif words[0] == "sfx" and len(words) > 1 and words[1].startswith("v/"):
                out[number] = {"bg": state["bg"], "sprites": dict(state["sprites"]),
                               "camera": state["camera"], "phone": state["phone"]}
    return out


def key(st):
    return (st["bg"], tuple(sorted(st["sprites"].items())), st["camera"], st["phone"])


def compose(game, st):
    img = Image.new("RGB", (W, H), (0, 0, 0))
    bg = st["bg"]
    if bg in ("white",):
        img.paste((255, 255, 255), (0, 0, W, H))
    elif bg and not bg.startswith("#") and bg != "black":
        path = next((os.path.join(game, "bg", bg + e) for e in (".jpg", ".png")
                     if os.path.exists(os.path.join(game, "bg", bg + e))), None)
        if path is not None:
            pic = Image.open(path).convert("RGB")
            img.paste(pic.resize((W, H)) if pic.size != (W, H) else pic, (0, 0))
    elif bg and bg.startswith("#") and len(bg) == 7:
        img.paste(tuple(int(bg[i:i + 2], 16) for i in (1, 3, 5)), (0, 0, W, H))
    for name, x, y in sorted(st["sprites"].values()):
        path = os.path.join(game, "sprites", name + ".png")
        if os.path.exists(path):
            pic = Image.open(path).convert("RGBA")
            img.paste(pic, (int(round(SCENE_X + x)), int(round(y))), pic)
    return img


_URLS = {}


def frame(source, seconds):
    """the video's picture at `seconds`, as a W x H image (None if it cannot be read)"""
    if re.fullmatch(r"[A-Za-z0-9_-]{11}", source):
        if source not in _URLS:
            _URLS[source] = subprocess.run(
                ["yt-dlp", "--no-warnings", "-g", "-f", "bv*[height<=480]/bv*", f"https://www.youtube.com/watch?v={source}"],
                check=True, capture_output=True, text=True).stdout.split()[0]
        source = _URLS[source]
    r = subprocess.run(["ffmpeg", "-v", "error", "-ss", f"{seconds:.2f}", "-i", source, "-frames:v", "1",
                        "-f", "image2pipe", "-vcodec", "png", "-"], capture_output=True)
    if r.returncode != 0 or not r.stdout:
        return None
    return Image.open(io.BytesIO(r.stdout)).convert("RGB").resize((W, H))


def difference(a, b):
    box = (0, 0, W, int(H * TEXT_TOP))
    x = np.asarray(a.crop(box).convert("L").filter(ImageFilter.GaussianBlur(3)), dtype=np.float32)
    y = np.asarray(b.crop(box).convert("L").filter(ImageFilter.GaussianBlur(3)), dtype=np.float32)
    return float(np.abs(x - y).mean() / 255.0)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("game")
    ap.add_argument("lines")
    ap.add_argument("--video", action="append", default=[], help="NAME=FILE or NAME=YOUTUBE_ID")
    ap.add_argument("--out", required=True)
    ap.add_argument("--scenes")
    ap.add_argument("--every", action="store_true", help="every matched line, not only changes")
    ap.add_argument("--min-score", type=float, default=0.5, help="voice matches below this are skipped")
    ap.add_argument("--delay", type=float, default=1.0, help="seconds after the voice starts")
    a = ap.parse_args()
    videos = dict(v.split("=", 1) for v in a.video)
    want = set(a.scenes.split(",")) if a.scenes else None
    os.makedirs(a.out, exist_ok=True)
    rows = []
    states, last = {}, {}
    with open(a.lines) as f:
        next(f)
        for row in f:
            scene, number, voice, video, seconds, score = row.rstrip("\n").split("\t")
            if (want and scene not in want) or float(score) < a.min_score or video not in videos:
                continue
            if scene not in states:
                states[scene] = scene_states(a.game, scene)
            st = states[scene].get(int(number))
            if st is None or (not a.every and last.get(scene) == key(st)):
                continue
            last[scene] = key(st)
            shot = frame(videos[video], float(seconds) + a.delay)
            if shot is None:
                continue
            ours = compose(a.game, st)
            diff = difference(shot, ours)
            pair = Image.new("RGB", (2 * W + 6, H + 16), (255, 255, 255))
            pair.paste(shot, (0, 16))
            pair.paste(ours, (W + 6, 16))
            label = f"{scene} line {number} {voice} @{float(seconds) / 60:.1f}min diff {diff:.2f}" \
                    + (f" camera {st['camera']}" if st["camera"] else "") + (" phone" if st["phone"] else "")
            ImageDraw.Draw(pair).text((2, 2), label, fill=(0, 0, 0))
            name = f"{scene}_{int(number):05d}.jpg"
            pair.save(os.path.join(a.out, name), quality=85)
            rows.append((diff, scene, number, voice, seconds, st["bg"], name))
            print(f"{name} {diff:.2f}", file=sys.stderr)
    rows.sort(reverse=True)
    with open(os.path.join(a.out, "report.tsv"), "w") as f:
        f.write("diff\tscene\tline\tvoice\tseconds\tbg\timage\n")
        for r in rows:
            f.write("\t".join([f"{r[0]:.3f}"] + [str(x) for x in r[1:]]) + "\n")


if __name__ == "__main__":
    main()
