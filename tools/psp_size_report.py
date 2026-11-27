#!/usr/bin/env python3
"""Estimate how large a 3DVN game becomes as a PSP pack, and check it against PSP limits.

usage: psp_size_report.py GAME [GAME ...]      (a game folder or a .3vp archive)
       [--voice-rate HZ] [--music-rate HZ] [--voice-kbps N] [--music-kbps N] [--json]

Reads only file headers (image sizes, WAV / Ogg headers, the scripts), so it is quick
even on multi-gigabyte games. Nothing is converted.

For each game it reports:
  - what the 3DS pack holds now (hd/ is left out, as on the 3DS and the PSP),
  - the size of the PSP pack with its audio as PCM WAV, MS-ADPCM WAV or MP3,
  - images the PSP GPU cannot use directly (wider or taller than 512) and the
    memory a full-screen background / the largest images take as textures,
  - sounds the engine loads whole (voices, sound effects) that are long.

Music is told apart from sound effects by reading the scripts' "music NAME" lines;
everything under audio/v/ is a voice.
"""
import argparse, json, os, re, struct, sys, zipfile

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("games", nargs="+")
parser.add_argument("--voice-rate", type=int, default=22050, help="PCM / ADPCM rate for voices and sfx (default 22050)")
parser.add_argument("--music-rate", type=int, default=44100, help="PCM / ADPCM rate for music (default 44100)")
parser.add_argument("--voice-kbps", type=int, default=48, help="MP3 bitrate for voices / sfx, mono (default 48)")
parser.add_argument("--music-kbps", type=int, default=128, help="MP3 bitrate for music, stereo (default 128)")
parser.add_argument("--json", action="store_true")
args = parser.parse_args()

IMAGE_EXT = (".png", ".jpg", ".jpeg")
AUDIO_EXT = (".wav", ".ogg")
PSP_TEX_MAX = 512
FAT32_MAX = 4 * 1024 ** 3 - 1


class Source:
    """A game folder or a .3vp (stored ZIP): list files, read a file's head or tail."""

    def __init__(self, path):
        self.path = path
        self.zip = zipfile.ZipFile(path) if os.path.isfile(path) else None

    def files(self):
        if self.zip:
            for info in self.zip.infolist():
                if not info.is_dir():
                    yield info.filename, info.file_size
        else:
            for folder, dirs, names in os.walk(self.path, followlinks=True):
                dirs.sort()
                for name in sorted(names):
                    full = os.path.join(folder, name)
                    yield os.path.relpath(full, self.path).replace(os.sep, "/"), os.path.getsize(full)

    def read(self, rel, size=None, tail=None):
        if self.zip:
            with self.zip.open(rel) as f:
                if tail is not None:
                    length = self.zip.getinfo(rel).file_size
                    f.seek(max(0, length - tail))
                return f.read() if size is None else f.read(size)
        with open(os.path.join(self.path, rel), "rb") as f:
            if tail is not None:
                f.seek(0, 2)
                f.seek(max(0, f.tell() - tail))
            return f.read() if size is None else f.read(size)


def image_size(head):
    if head[:8] == b"\x89PNG\r\n\x1a\n":
        return struct.unpack(">II", head[16:24])
    if head[:2] == b"\xff\xd8":
        i = 2
        while i + 9 < len(head):
            if head[i] != 0xFF:
                i += 1
                continue
            marker = head[i + 1]
            if marker in (0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF):
                h, w = struct.unpack(">HH", head[i + 5:i + 9])
                return w, h
            if marker in (0xD8, 0x01) or 0xD0 <= marker <= 0xD7:
                i += 2
                continue
            i += 2 + struct.unpack(">H", head[i + 2:i + 4])[0]
    return None


def jpeg_progressive(head):
    return head[:2] == b"\xff\xd8" and b"\xff\xc2" in head


def wav_info(head):
    """(seconds, rate, channels, format tag) from a WAV header, or None."""
    if head[:4] != b"RIFF" or head[8:12] != b"WAVE":
        return None
    i, fmt, rate, channels, byte_rate = 12, None, 0, 0, 0
    while i + 8 <= len(head):
        cid, size = head[i:i + 4], struct.unpack("<I", head[i + 4:i + 8])[0]
        if cid == b"fmt ":
            fmt, channels, rate, byte_rate = struct.unpack("<HHII", head[i + 8:i + 20])
        elif cid == b"data" and byte_rate:
            return size / byte_rate, rate, channels, fmt
        i += 8 + size + (size & 1)
    return None


def ogg_info(source, rel, size):
    head = source.read(rel, 64)
    at = head.find(b"\x01vorbis")
    if at < 0:
        return None
    channels = head[at + 11]
    rate = struct.unpack("<I", head[at + 12:at + 16])[0]
    tail = source.read(rel, tail=min(size, 65536))
    last = tail.rfind(b"OggS")
    if last < 0 or rate == 0:
        return None
    granule = struct.unpack("<q", tail[last + 6:last + 14])[0]
    return max(granule, 0) / rate, rate, channels, "ogg"


def music_names(source, names):
    found = set()
    pattern = re.compile(r'^\s*music\s+"?([^"\s]+)', re.M)   # NAME is relative to audio/
    for rel in names:
        if rel.endswith(".3vs"):
            text = source.read(rel).decode("utf-8", "replace")
            for m in pattern.finditer(text):
                if m.group(1) != "stop":
                    found.add(os.path.splitext(m.group(1).lower())[0])
    return found


def human(n):
    for unit in ("B", "KB", "MB", "GB"):
        if abs(n) < 1024 or unit == "GB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024


def analyse(path):
    source = Source(path)
    listing = [(rel, size) for rel, size in source.files() if not rel.startswith("hd/")]
    hd_bytes = sum(size for rel, size in source.files() if rel.startswith("hd/"))
    names = [rel for rel, _ in listing]
    music = music_names(source, names)

    r = {"game": os.path.basename(path.rstrip("/")), "files": len(listing), "hd_left_out": hd_bytes,
         "bytes": {"images": 0, "voices": 0, "music": 0, "sfx": 0, "video": 0, "scripts_other": 0},
         "seconds": {"voices": 0.0, "music": 0.0, "sfx": 0.0},
         "codecs": {}, "images": {"count": 0, "over_512": [], "progressive_jpeg": 0, "max": (0, 0, ""),
                                  "largest_rgba8": 0, "screen_bg": None},
         "long_loaded_sounds": [], "unreadable": [], "est": {"pcm": 0.0, "mp3": 0.0}}
    for rel, size in listing:
        low = rel.lower()
        if low.endswith(IMAGE_EXT):
            r["bytes"]["images"] += size
            head = source.read(rel, 65536)
            dims = image_size(head)
            if not dims:
                r["unreadable"].append(rel)
                continue
            w, h = dims
            r["images"]["count"] += 1
            if jpeg_progressive(head):
                r["images"]["progressive_jpeg"] += 1
            if w > PSP_TEX_MAX or h > PSP_TEX_MAX:
                r["images"]["over_512"].append((rel, w, h))
            if w * h > r["images"]["max"][0] * r["images"]["max"][1]:
                r["images"]["max"] = (w, h, rel)
            if low.startswith("bg/") and r["images"]["screen_bg"] is None:
                r["images"]["screen_bg"] = (w, h)
        elif low.startswith("video/"):
            r["bytes"]["video"] += size
        elif low.endswith(AUDIO_EXT):
            kind = "voices" if low.startswith("audio/v/") else (
                "music" if os.path.splitext(low[len("audio/"):])[0] in music else "sfx")
            r["bytes"][kind] += size
            head = source.read(rel, 4096)
            info = ogg_info(source, rel, size) if head[:4] == b"OggS" else wav_info(head)
            if not info:
                r["unreadable"].append(rel)
                continue
            seconds, rate, channels, fmt = info
            r["seconds"][kind] += seconds
            if kind == "music":
                out_rate, out_ch = min(rate, args.music_rate), min(channels, 2)
                mp3_bits = args.music_kbps * 1000 * (1 if out_ch == 2 else 0.5)
            else:
                out_rate, out_ch, mp3_bits = min(rate, args.voice_rate), 1, args.voice_kbps * 1000
            r["est"]["pcm"] += seconds * out_rate * out_ch * 2
            r["est"]["mp3"] += seconds * mp3_bits / 8
            codec = {1: "pcm", 2: "ms-adpcm", "ogg": "ogg"}.get(fmt, f"wav-{fmt}")
            key = f"{kind}: {codec} {rate} Hz {'mono' if channels == 1 else 'stereo'}"
            r["codecs"][key] = r["codecs"].get(key, 0) + 1
            if kind != "music" and seconds > 20:
                r["long_loaded_sounds"].append((rel, round(seconds, 1)))
        else:
            r["bytes"]["scripts_other"] += size

    s, b = r["seconds"], r["bytes"]
    fixed = b["images"] + b["video"] + b["scripts_other"]
    pcm, mp3 = r["est"]["pcm"], r["est"]["mp3"]
    adpcm = pcm / 4 * 1.03   # 4 bits a sample plus block headers (~3% at 512-byte mono blocks)
    r["now_3ds"] = sum(b.values())
    r["psp"] = {"wav_pcm": fixed + pcm, "wav_ms_adpcm": fixed + adpcm, "mp3": fixed + mp3,
                "ogg_as_now": r["now_3ds"]}
    r["images"]["largest_rgba8"] = r["images"]["max"][0] * r["images"]["max"][1] * 4
    return r


def report(r):
    b, s = r["bytes"], r["seconds"]
    print(f"\n=== {r['game']}  ({r['files']} files; hd/ left out: {human(r['hd_left_out'])})")
    print(f"  now (3DS pack, no hd/): {human(r['now_3ds'])}")
    for kind in ("images", "voices", "music", "sfx", "video", "scripts_other"):
        hours = f"  ({s[kind] / 3600:.1f} h)" if kind in s else ""
        print(f"    {kind:14} {human(b[kind]):>10}{hours}")
    print("  audio as stored:")
    for key, n in sorted(r["codecs"].items()):
        print(f"    {n:6} x {key}")
    p = r["psp"]
    print(f"  PSP pack estimate (images and video as now):")
    print(f"    PCM WAV   (voices <= {args.voice_rate} Hz mono, music <= {args.music_rate} Hz): {human(p['wav_pcm'])}")
    print(f"    MS-ADPCM  (same rates):                       {human(p['wav_ms_adpcm'])}")
    print(f"    MP3       (voices {args.voice_kbps} kbps, music {args.music_kbps} kbps):          {human(p['mp3'])}")
    print(f"    Ogg as now:                                    {human(p['ogg_as_now'])}")
    for name, size in p.items():
        if size > FAT32_MAX:
            print(f"    ! {name}: over the 4 GB FAT32 file limit (one .3vp per game will not fit)")
    im = r["images"]
    w, h, rel = im["max"]
    print(f"  images: {im['count']}, first bg {im['screen_bg']}, largest {w}x{h} ({rel}), "
          f"{human(im['largest_rgba8'])} as RGBA8 / {human(im['largest_rgba8'] / 2)} as 16-bit")
    print(f"    wider or taller than {PSP_TEX_MAX}: {len(im['over_512'])}"
          + (f"  e.g. {', '.join(f'{x[0]} {x[1]}x{x[2]}' for x in im['over_512'][:3])}" if im["over_512"] else ""))
    print(f"    progressive JPEG (no PSP hardware decode): {im['progressive_jpeg']}")
    if r["long_loaded_sounds"]:
        longest = sorted(r["long_loaded_sounds"], key=lambda x: -x[1])[:3]
        print(f"  voices / sfx over 20 s (loaded whole): {len(r['long_loaded_sounds'])}, longest "
              + ", ".join(f"{x[0]} {x[1]} s" for x in longest))
    if r["unreadable"]:
        print(f"  unreadable headers: {len(r['unreadable'])} (e.g. {r['unreadable'][0]})")


results = [analyse(path) for path in args.games]
if args.json:
    json.dump(results, sys.stdout, indent=1, default=str)
else:
    for r in results:
        report(r)
