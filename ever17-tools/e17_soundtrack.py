#!/usr/bin/env python3
"""Replace Ever17's music with soundtrack albums you own, for the PC / Wii U archive.

usage: e17_soundtrack.py GAME_DIR OUT_DIR [--remix DIR] [--original DIR] [--himmel-patch FILE]
                         [--prefer remix|original] [--format flac|ogg] [--quality Q]

GAME_DIR        the installed game (its bgm.dat is the reference every track is matched to)
OUT_DIR         an overlay for make_pack.py: audio/bgmNN.flac (or .ogg) and bgmNN.loop, plus
                OUT_DIR.exclude listing the game's own files they replace
--remix DIR     the 2016 "High-Resolution Soundtracks" (the Xbox 360 remake's remixes)
--original DIR  the 2002 "Sound Collection" CD (the PC game's own music, CD quality)
--himmel-patch  the Himmel Edition's "Xbox360 BGM Patch" (.rar, or its bgm.dat): its 44 kHz
                copies of the pieces on neither album (Der Mond Das Meer, Coco's and Sara's)
--prefer        which album to use when both have a piece (default: remix)
--format        flac: the albums' files, unchanged where possible (PC, Wii U, Android play
                FLAC); ogg: Ogg Vorbis at --quality (default 8), smaller, e.g. for a Wii U SD
                card. 3DS / PSP archives keep the game's music.

Every game track is matched to the albums by ear, so to speak: harmony (chroma) compared at
the best alignment, not file names. Then each gets loop points (audio/bgmNN.loop, seconds),
because album tracks end in a fade-out where the game's music loops forever:
  - original CD tracks: the game's own loop (its file, which loops whole), found inside the
    CD track; the file is used as it is.
  - remixes: where the music repeats (the track compared with itself), up to just before
    the fade. The remix's second pass is played a little differently, so the last 0.75 s
    before the loop end is blended into what precedes the loop start; that file is written
    again losslessly (FLAC), identical except for the blend. A track without a clear repeat
    loops whole, fade-out included, as the game's own patch did.

Then pack it into the PC / Wii U archive, replacing the game's music there:
  make_pack.py out/ever17 packs/ever17.3vp --exclude images.json --overlay out/ever17-pc \\
      --overlay OUT_DIR --exclude-from OUT_DIR.exclude

Needs Python 3 with numpy, and ffmpeg (decoding; FLAC / Ogg encoding).
"""
import argparse, glob, os, shutil, subprocess, sys, tempfile
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import kid_formats as kid   # noqa: E402

RATE = 11025   # analysis rate
CROSSFADE = 0.75


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", *args], check=True)


def decode(path, rate=RATE, channels=1):
    out = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-vn", "-ac", str(channels),
                          "-ar", str(rate), "-f", "f32le", "-"], check=True, capture_output=True).stdout
    return np.frombuffer(out, dtype=np.float32).reshape(-1, channels) if channels > 1 else \
        np.frombuffer(out, dtype=np.float32)


def native_rate(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries", "stream=sample_rate",
                          "-of", "csv=p=0", path], check=True, capture_output=True, text=True).stdout
    return int(out.strip())


# ---------------------------------------------------------------- matching

def chroma(x, n=4096, hop=1024):
    win = np.hanning(n)
    frames = 1 + (len(x) - n) // hop
    if frames < 1:
        return np.zeros((0, 12))
    spec = np.abs(np.fft.rfft(np.lib.stride_tricks.sliding_window_view(x, n)[::hop][:frames] * win, axis=1))
    freqs = np.fft.rfftfreq(n, 1 / RATE)
    ok = (freqs > 55) & (freqs < 4000)
    pitch = np.round(12 * np.log2(freqs[ok] / 440.0)).astype(int) % 12
    c = np.stack([spec[:, ok][:, pitch == k].sum(1) for k in range(12)], axis=1)
    c = np.log1p(c * 10)
    c -= c.mean(1, keepdims=True)
    return c / np.maximum(np.linalg.norm(c, axis=1, keepdims=True), 1e-9)


def slide(q, c):
    """Mean frame similarity of q against c at every offset (c at least as long as q)."""
    n, m = len(q), len(c)
    if m < n:
        return np.array([-1.0])
    size = 1 << (n + m - 1).bit_length()
    total = np.zeros(m - n + 1)
    for k in range(12):
        total += np.fft.irfft(np.fft.rfft(c[:, k], size) * np.conj(np.fft.rfft(q[:, k], size)), size)[:m - n + 1]
    return total / n


def match_score(game, album):
    """Best similarity of 26 s excerpts of the game track (every 13 s) within the album track."""
    best, length = -1.0, 280
    for start in range(0, max(1, len(game) - length), 140):
        q = game[start:start + length]
        if len(q) < 60:
            continue
        best = max(best, float(slide(q, album).max()))
    return best


# ---------------------------------------------------------------- loops

def ncc(seg, x):
    """Normalized cross-correlation of seg at every position of x."""
    n = len(x) + len(seg)
    size = 1 << (n - 1).bit_length()
    corr = np.fft.irfft(np.fft.rfft(x, size) * np.conj(np.fft.rfft(seg, size)), size)[:len(x) - len(seg) + 1]
    sums = np.concatenate([[0.0], np.cumsum(x.astype(np.float64) ** 2)])
    energy = np.sqrt(np.maximum(sums[len(seg):] - sums[:-len(seg)], 1e-12))
    return corr / (energy * np.linalg.norm(seg) + 1e-12)


def fade_start(x, rate):
    """Seconds where the closing fade-out begins (loudness below half the track's typical)."""
    w = rate
    rms = np.array([np.sqrt(np.mean(x[i:i + w] ** 2)) for i in range(0, len(x) - w, w)])
    typical, i = np.median(rms), len(rms) - 1
    while i > 0 and rms[i] < typical * 0.5:
        i -= 1
    return float(i + 1)


def original_loop(game, album, rate):
    """The game track loops whole: where it lies in the album track gives the loop (frames).
    None when the album has a longer version (a song the game plays shortened): that plays
    whole, as the Himmel patch did."""
    if len(album) > 1.3 * len(game):
        return None
    # 8 s from 12 s in (the first seconds are often a quiet fade-in, too faint to place)
    at = 12 * RATE if len(game) > 30 * RATE else 0
    piece = game[at:at + 8 * RATE]
    r = ncc(piece, album[:min(len(album), at + 30 * RATE)])
    found = int(np.argmax(r))
    offset = found - at
    if r[found] < 0.8 or offset < 0:
        return None
    start = offset * rate / RATE
    end = start + len(game) * rate / RATE
    return int(round(start)), int(round(end)), float(r[found])


def remix_loop(x, rate):
    """Loop points (frames at `rate`) where the track repeats itself before its fade-out, from
    the analysis signal x (RATE); None without a consistent repeat."""
    c = chroma(x, 2048, 256)
    fps = RATE / 256
    fade = int(fade_start(x, RATE) * fps)
    window = int(8 * fps)
    candidates = []
    for lag in range(int(20 * fps), fade - window, 2):
        a = fade - window - lag
        if a < 0:
            break
        candidates.append((float((c[a:a + window] * c[a + lag:a + lag + window]).sum(1).mean()), lag))
    candidates.sort(reverse=True)
    shortest = 0.45 * fade / fps   # a loop of a small part of the track gets repetitive
    for score, lag in candidates[:40]:
        if score < 0.6:
            break
        approx = lag / fps
        if approx < shortest:
            continue
        # the exact lag: the same at several places of the first pass (waveform)
        found = []
        for t in np.arange(2.0, fade / fps - approx - 4.0, 4.0):
            a = int(t * RATE)
            seg = x[a:a + 3 * RATE]
            lo, hi = int(a + (approx - 1.0) * RATE), int(a + (approx + 1.0) * RATE + 3 * RATE)
            if hi > len(x):
                break
            r = ncc(seg, x[lo:hi])
            k = int(np.argmax(r))
            if r[k] > 0.4:
                found.append((lo + k - a) / RATE)
        if len(found) >= 2 and np.ptp(np.round(found, 2)) < 0.02:
            length = float(np.median(found))
            end = fade / fps - 2.0                  # a little before the fade-out
            start = end - length
            if start > 0.5:
                return int(round(start * rate)), int(round(end * rate)), score
    return None


# ---------------------------------------------------------------- output

def render(path, out, rate, start, end, blend, fmt, quality):
    """Writes the track (cut at the loop end, the seam blended) as FLAC or Ogg."""
    pcm = decode(path, rate, 2).astype(np.float64)
    pcm = pcm[:end].copy()
    if blend:
        n = min(int(CROSSFADE * rate), start)
        t = np.linspace(0.0, np.pi / 2, n)[:, None]
        pcm[end - n:end] = pcm[end - n:end] * np.cos(t) + pcm[start - n:start] * np.sin(t)
    data = np.clip(np.round(pcm * 32767.0), -32768, 32767).astype("<i2").tobytes()
    codec = ["-c:a", "flac", "-compression_level", "8"] if fmt == "flac" else \
        ["-c:a", "libvorbis", "-q:a", str(quality)]
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "s16le", "-ar", str(rate), "-ac", "2",
                    "-i", "-", *codec, out], input=data, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game")
    parser.add_argument("out")
    parser.add_argument("--remix")
    parser.add_argument("--original")
    parser.add_argument("--himmel-patch")
    parser.add_argument("--prefer", choices=("remix", "original"), default="remix")
    parser.add_argument("--format", choices=("flac", "ogg"), default="flac")
    parser.add_argument("--quality", type=float, default=8.0)
    args = parser.parse_args()
    if not args.remix and not args.original:
        sys.exit("give --remix and/or --original")
    work = tempfile.mkdtemp(prefix="e17-ost-")
    try:
        run(args, work)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def run(args, work):
    # the game's music: the reference
    print("reading the game's music ...", flush=True)
    game = {}
    bgm = os.path.join(args.game, "bgm.dat")
    with open(bgm, "rb") as handle:
        for name, offset, length in kid.lnk_entries(bgm):
            wav = os.path.join(work, name[:-4] + ".wav")
            with open(wav, "wb") as out:
                out.write(kid.waf_to_wav(kid.lnk_read(handle, offset, length)))
            game[name[:-4]] = decode(wav)
    game_chroma = {k: chroma(v) for k, v in game.items()}

    albums = {}
    for kind, folder in (("remix", args.remix), ("original", args.original)):
        if not folder:
            continue
        for path in sorted(glob.glob(os.path.join(glob.escape(folder), "*.flac"))):   # names have [...]
            print(f"  {kind}: {os.path.basename(path)}", flush=True)
            x = decode(path)
            albums[path] = (kind, x, chroma(x))

    print("matching ...", flush=True)
    score = {(name, path): match_score(game_chroma[name], c) for name in game for path, (_, _, c) in albums.items()}

    def pairing(name, kind):
        """The album track of `kind` that this game track and it are each other's best match;
        a remix sounds different, so its scores are lower than the original's (about 1.0)."""
        paths = [p for p, (k, _, _) in albums.items() if k == kind]
        if not paths:
            return None
        best = max(paths, key=lambda p: score[name, p])
        mutual = max(game, key=lambda g: score[g, best]) == name
        if mutual and score[name, best] >= (0.9 if kind == "original" else 0.4):
            return score[name, best], best, kind
        return None

    order = [args.prefer, "original" if args.prefer == "remix" else "remix"]
    choice = {}
    for name in sorted(game):
        choice[name] = next((p for p in (pairing(name, kind) for kind in order) if p is not None), None)

    patch = {}
    if args.himmel_patch:
        patch_dat = args.himmel_patch
        if patch_dat.lower().endswith(".rar"):
            subprocess.run(["unar", "-q", "-f", "-o", work, patch_dat], check=True)
            patch_dat = glob.glob(os.path.join(work, "**", "bgm.dat"), recursive=True)[0]
        with open(patch_dat, "rb") as handle:
            for name, offset, length in kid.lnk_entries(patch_dat):
                patch[name[:-4]] = kid.waf_to_wav(kid.lnk_read(handle, offset, length))

    os.makedirs(os.path.join(args.out, "audio"), exist_ok=True)
    replaced, report = [], []
    for name in sorted(game):
        picked = choice[name]
        target = os.path.join(args.out, "audio", name)
        for old in glob.glob(target + ".*"):
            os.remove(old)
        if picked is None:
            if name in patch:   # the Himmel patch's 44 kHz copy, as it is (loops whole, as in the game)
                with open(target + ".wav", "wb") as out:
                    out.write(patch[name])
                replaced.append(f"audio/{name}.wav")   # the overlay's file replaces it anyway
                report.append((name, "Himmel patch (44 kHz)", "whole file", ""))
            else:
                report.append((name, "game's own", "", ""))
            continue
        score, path, kind = picked
        rate = native_rate(path)
        x = albums[path][1]
        loop = original_loop(game[name], x, rate) if kind == "original" else remix_loop(x, rate)
        title = os.path.basename(path)
        if loop is None:
            how, blend, start, end = "whole file (no clear repeat)", False, 0, 0
        else:
            start, end, quality = loop
            # a seamless jump needs the music after the loop end to be what follows the start
            full = decode(path, rate, 1)
            n = int(0.5 * rate)
            a, b = full[end:end + n], full[start:start + n]
            seam = float(np.corrcoef(a, b)[0, 1]) if len(a) == n and a.std() > 0 and b.std() > 0 else 0.0
            # an original CD track loops exactly where the game's file does (after it the CD
            # may have silence, so the seam cannot be compared); a remix is blended unless
            # its music really continues the same
            blend = kind == "remix" and seam < 0.98
            how = f"{start / rate:.2f}-{end / rate:.2f} s" + (" (blended seam)" if blend else " (exact)")
        ext = ".flac" if args.format == "flac" else ".ogg"
        if args.format == "flac" and not blend:
            shutil.copyfile(path, target + ext)   # the album's file, unchanged
        else:
            frames = end if loop is not None else len(decode(path, rate, 1))
            render(path, target + ext, rate, start, frames, blend, args.format, args.quality)
        if loop is not None:
            with open(target + ".loop", "w") as out:
                out.write(f"{start / rate:.6f} {end / rate:.6f}\n")
        replaced.append(f"audio/{name}.wav")
        report.append((name, f"{kind}: {title}", how, f"{score:.2f}"))

    with open(os.path.normpath(args.out) + ".exclude", "w") as out:
        out.write("".join(path + "\n" for path in replaced if not os.path.exists(os.path.join(args.out, path))))
    print()
    for name, source, how, score in report:
        print(f"{name}  {score:>5}  {source}  {how}")


if __name__ == "__main__":
    main()
