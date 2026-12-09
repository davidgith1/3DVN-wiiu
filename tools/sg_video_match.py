#!/usr/bin/env python3
"""Finds where each voiced line of a converted game is spoken in a playthrough video's audio,
to compare the conversion with the video line by line (sg_video_frames.py takes the frames).

    python3 tools/sg_video_match.py GAME_FOLDER VIDEO_AUDIO [VIDEO_AUDIO ...] --out lines.tsv
        [--scenes SG03_01,SG03_02 ...]

GAME_FOLDER is a 3DVN game converted by import_steinsgate.py (s/*.3vs, audio/v/*.ogg). Each
scene is placed first (its longest voice clips searched in all of the audio), then its lines in
order near each other. Writes: scene, line number in the scene file, voice, video file, seconds,
score (0..1; below about 0.5 the match is doubtful). Needs ffmpeg and numpy.

The features are log energies in 32 bands (100-3800 Hz) every 32 ms, each band normalised:
music under the voices in the video changes them less than plain samples would."""
import argparse
import os
import re
import subprocess
import sys

import numpy as np

RATE, HOP, WIN, BANDS = 8000, 256, 512, 32
FPS = RATE / HOP


def pcm(path):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-ac", "1", "-ar", str(RATE), "-f", "s16le", "-"],
                         check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype=np.int16).astype(np.float32) / 32768.0


_BANK = None


def bank():
    global _BANK
    if _BANK is None:
        freqs = np.fft.rfftfreq(WIN, 1.0 / RATE)
        edges = np.geomspace(100, 3800, BANDS + 1)
        _BANK = np.array([(freqs >= edges[i]) & (freqs < edges[i + 1]) for i in range(BANDS)], dtype=np.float32)
    return _BANK


def features(samples):
    """frames x BANDS: log band energies, each frame's mean removed (loudness), float32"""
    if len(samples) < WIN:
        samples = np.pad(samples, (0, WIN - len(samples)))
    count = 1 + (len(samples) - WIN) // HOP
    out = np.empty((count, BANDS), dtype=np.float32)
    window = np.hanning(WIN).astype(np.float32)
    step = 20000
    for start in range(0, count, step):
        n = min(step, count - start)
        idx = (start + np.arange(n))[:, None] * HOP + np.arange(WIN)[None, :]
        spec = np.abs(np.fft.rfft(samples[idx] * window, axis=1)) ** 2
        out[start:start + n] = np.log(spec @ bank().T + 1e-6)
    out -= out.mean(axis=1, keepdims=True)
    return out


def normalise(f):
    f = f - f.mean(axis=0, keepdims=True)
    return f / (np.linalg.norm(f) + 1e-9)


def correlate(clip, video, start=0, end=None):
    """the best place of clip (frames x bands) in video[start:end]: (frame, score)"""
    end = len(video) if end is None else min(end, len(video))
    region = video[start:end]
    n = len(clip)
    if len(region) < n:
        return start, 0.0
    c = normalise(clip)
    size = 1 << int(np.ceil(np.log2(len(region) + n)))
    total = np.zeros(len(region) - n + 1, dtype=np.float64)
    for b in range(BANDS):
        a = np.fft.rfft(region[:, b], size)
        k = np.fft.rfft(c[::-1, b], size)
        total += np.fft.irfft(a * k, size)[n - 1:len(region)]
    # each window's own spread, for a normalised score
    cs = np.cumsum(np.vstack([np.zeros((1, BANDS)), region]), axis=0)
    cs2 = np.cumsum(np.vstack([np.zeros((1, BANDS)), region.astype(np.float64) ** 2]), axis=0)
    s = cs[n:] - cs[:-n]
    s2 = cs2[n:] - cs2[:-n]
    var = (s2 - s * s / n).sum(axis=1)
    score = total / np.sqrt(np.maximum(var, 1e-9))
    best = int(np.argmax(score))
    return start + best, float(score[best])


def scene_lines(game, scene):
    """[(line number, voice name)] of a scene file, in order"""
    out = []
    with open(os.path.join(game, "s", scene + ".3vs"), encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            m = re.match(r"\s*sfx v/(\S+)", line)
            if m:
                out.append((number, m.group(1)))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("game")
    ap.add_argument("audio", nargs="+")
    ap.add_argument("--out", required=True)
    ap.add_argument("--scenes", help="only these scenes (comma-separated)")
    a = ap.parse_args()
    videos = []
    for path in a.audio:
        cache = path + ".feat.npy"
        if os.path.exists(cache):
            feat = np.load(cache)
        else:
            print(f"features of {path}", file=sys.stderr)
            feat = features(pcm(path))
            np.save(cache, feat)
        videos.append((path, feat))
    scenes = a.scenes.split(",") if a.scenes else sorted(f[:-4] for f in os.listdir(os.path.join(a.game, "s")))
    clip_cache = {}

    def clip(voice):
        if voice not in clip_cache:
            path = os.path.join(a.game, "audio", "v", voice + ".ogg")
            clip_cache[voice] = features(pcm(path)) if os.path.exists(path) else None
        return clip_cache[voice]

    with open(a.out, "w") as out:
        out.write("scene\tline\tvoice\tvideo\tseconds\tscore\n")
        for scene in scenes:
            lines = scene_lines(a.game, scene)
            if not lines:
                continue
            # the scene's place: its three longest clips, searched in every video
            longest = sorted((c for c in (clip(v) for _, v in lines) if c is not None), key=len)[-3:]
            best = (None, 0, -1.0)
            for vi, (_, feat) in enumerate(videos):
                for c in longest:
                    frame, score = correlate(c, feat)
                    if score > best[2]:
                        best = (vi, frame, score)
            vi, anchor, anchor_score = best
            if vi is None:
                continue
            feat = videos[vi][1]
            # lines in order around the anchor: a scene is rarely more than 40 minutes
            at = max(0, anchor - int(FPS * 40 * 60))
            limit = anchor + int(FPS * 40 * 60)
            first = True
            for number, voice in lines:
                c = clip(voice)
                if c is None:
                    continue
                span = int(FPS * (40 * 60 if first else 6 * 60))
                frame, score = correlate(c, feat, at, min(limit, at + span + len(c)))
                if score >= 0.5:
                    at = frame + len(c) // 2
                    first = False
                out.write(f"{scene}\t{number}\t{voice}\t{os.path.basename(videos[vi][0])}\t{frame / FPS:.2f}\t{score:.3f}\n")
            out.flush()
            print(f"{scene}: anchor {os.path.basename(videos[vi][0])} {anchor / FPS / 60:.1f} min ({anchor_score:.2f})",
                  file=sys.stderr)


if __name__ == "__main__":
    main()
