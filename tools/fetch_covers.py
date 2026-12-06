#!/usr/bin/env python3
"""Fetch cover art for the games in a 3DVN games folder from VNDB (vndb.org).

usage: fetch_covers.py GAMES_DIR [--id NAME=v17 ...] [--only NAME] [--force]
                       [--dry-run] [--allow-suggestive] [--size 512]

For each game (a folder, a .3vp pack, or a KiriKiri / ONScripter game with its
<name>.kirikiri.txt / <name>.onscripter.txt) it looks the game up on VNDB and saves the
cover next to it as GAMES_DIR/<name>.cover.jpg, which the library shows on the game's
tile. Copy that file along with the game to every device; nothing is fetched there.

Which VNDB entry: a "vndb v17" line in the game's game.3vc (or in its .kirikiri.txt /
.onscripter.txt), else --id NAME=v17, else a search for its title (the "title" line, else
the folder name). The match is printed; use --dry-run to check matches first, --id or a
vndb line to correct one.

Only covers VNDB rates as safe are taken (its image flags: sexual content average below
0.5, violence below 1.5); --allow-suggestive also takes covers rated suggestive. A game
whose cover is not taken keeps its scene picture in the library.

Sent to VNDB: each game's title or VNDB id, nothing else. Covers are the publishers'
artwork: they are for your own library, not for sharing or committing.

Needs Python 3 and Pillow (pip install pillow).
"""
import argparse, io, json, os, re, sys, time, urllib.request, zipfile

API = "https://api.vndb.org/kana/vn"
AGENT = "3DVN-cover-fetcher/1.0"


def read_text(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def setting(text, key):
    """The value of a "key value" line (game.3vc, <name>.kirikiri.txt ...), or None."""
    for line in text.splitlines():
        parts = line.strip().split(None, 1)
        if len(parts) == 2 and parts[0] == key:
            return parts[1].strip()
    return None


def games_in(folder):
    """(name, title, vndb id or None) for each game in the folder."""
    names = {}
    for entry in sorted(os.listdir(folder)):
        path = os.path.join(folder, entry)
        if os.path.isdir(path) and not entry.startswith("."):
            config = read_text(os.path.join(path, "game.3vc"))
            if config or os.path.exists(os.path.join(path, "main.3vs")) or \
                    os.path.exists(os.path.join(folder, entry + ".kirikiri.txt")) or \
                    os.path.exists(os.path.join(folder, entry + ".onscripter.txt")):
                names.setdefault(entry, config)
        elif entry.endswith(".3vp"):
            name = entry[:-4]
            config = ""
            try:
                with zipfile.ZipFile(path) as pack:
                    if "game.3vc" in pack.namelist():
                        config = pack.read("game.3vc").decode("utf-8", "replace")
            except (OSError, zipfile.BadZipFile):
                pass
            if not names.get(name):
                names[name] = config
    out = []
    for name, config in names.items():
        engine = read_text(os.path.join(folder, name + ".kirikiri.txt")) or \
            read_text(os.path.join(folder, name + ".onscripter.txt"))
        title = setting(config, "title") or setting(engine, "title") or \
            re.sub(r"[-_]+", " ", name).strip()
        vndb = setting(config, "vndb") or setting(engine, "vndb")
        out.append((name, title, vndb))
    return out


def query(filters):
    body = json.dumps({"filters": filters, "results": 5,
                       "fields": "id, title, alttitle, released, image.url, image.sexual, "
                                 "image.violence, image.dims"}).encode()
    request = urllib.request.Request(API, data=body, method="POST",
                                     headers={"Content-Type": "application/json", "User-Agent": AGENT})
    with urllib.request.urlopen(request, timeout=30) as reply:
        return json.load(reply).get("results", [])


def pick(results, title):
    """The result whose title is the game's (letter case and punctuation aside), else one whose
    title starts with it ("Never 7" -> "Never7 -the end of infinity-"), else the first."""
    def key(text):
        return re.sub(r"[^0-9a-z]+", "", (text or "").lower())
    want = key(title)
    for test in (lambda t: t == want, lambda t: want and t.startswith(want)):
        for vn in results:
            if test(key(vn.get("title"))) or test(key(vn.get("alttitle"))):
                return vn
    return results[0] if results else None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("games", help="the games folder (e.g. 3dvn/games)")
    parser.add_argument("--id", action="append", default=[], metavar="NAME=vNNN",
                        help="the VNDB entry for a game (its folder or pack name)")
    parser.add_argument("--only", action="append", default=[], metavar="NAME", help="only these games")
    parser.add_argument("--force", action="store_true", help="fetch again over existing covers")
    parser.add_argument("--dry-run", action="store_true", help="show the matches, save nothing")
    parser.add_argument("--allow-suggestive", action="store_true", help="also take covers rated suggestive")
    parser.add_argument("--size", type=int, default=512, help="longest side in pixels (default 512)")
    args = parser.parse_args()
    ids = {}
    for item in args.id:
        name, _, vid = item.partition("=")
        if not re.fullmatch(r"v\d+", vid):
            sys.exit(f"--id {item}: expected NAME=v123")
        ids[name] = vid
    if not args.dry_run:
        try:
            from PIL import Image
        except ImportError:
            sys.exit("Pillow is needed: pip install pillow")
    max_sexual = 1.5 if args.allow_suggestive else 0.5
    games = [g for g in games_in(args.games) if not args.only or g[0] in args.only]
    if not games:
        sys.exit(f"no games found in {args.games}")
    saved = 0
    for name, title, vndb in games:
        out = os.path.join(args.games, name + ".cover.jpg")
        if os.path.exists(out) and not args.force and not args.dry_run:
            print(f"{name}: has a cover (use --force to fetch again)")
            continue
        vid = ids.get(name) or vndb
        try:
            search = re.sub(r"\s*\((?:demo|trial|ons|kirikiri)\)\s*", " ", title, flags=re.I).strip()
            results = query(["id", "=", vid] if vid else ["search", "=", search])
        except Exception as e:   # network, API
            print(f"{name}: VNDB lookup failed ({e})")
            continue
        finally:
            time.sleep(1.0)   # VNDB allows 200 requests in 5 minutes: stay well below
        vn = pick(results, title)
        if vn is None:
            print(f"{name}: nothing on VNDB for \"{title}\" (add --id {name}=vNNN)")
            continue
        image = vn.get("image") or {}
        label = f"{vn['id']} {vn.get('title')} ({vn.get('released') or 'unknown date'})"
        if not image.get("url"):
            print(f"{name}: {label} has no cover")
            continue
        if (image.get("sexual") or 0) >= max_sexual or (image.get("violence") or 0) >= 1.5:
            print(f"{name}: {label}: cover not taken (rated not safe; --allow-suggestive for suggestive)")
            continue
        if args.dry_run:
            print(f"{name}: would use {label}")
            continue
        try:
            request = urllib.request.Request(image["url"], headers={"User-Agent": AGENT})
            with urllib.request.urlopen(request, timeout=60) as reply:
                data = reply.read()
            time.sleep(0.5)
            from PIL import Image
            picture = Image.open(io.BytesIO(data)).convert("RGB")
            picture.thumbnail((args.size, args.size), Image.LANCZOS)   # fits 3DS / PSP textures
            picture.save(out + ".tmp", "JPEG", quality=88)
            os.replace(out + ".tmp", out)
        except Exception as e:
            print(f"{name}: {label}: download failed ({e})")
            continue
        saved += 1
        print(f"{name}: {label} -> {os.path.basename(out)} {picture.width}x{picture.height}")
    if not args.dry_run:
        print(f"{saved} cover(s) saved")


if __name__ == "__main__":
    main()
