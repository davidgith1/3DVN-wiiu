#!/usr/bin/env python3
"""Writes a short 3DVN demo game for the phone commands (phonemail, phonecall, dmail, phone).

    python3 tools/make_phone_demo.py OUT_FOLDER      e.g. 3dvn/games/phone-demo

Everything is made here: the backgrounds and figures are drawn with Pillow, the sounds are
synthesised, and the story is original. No outside assets. Needs Pillow.
"""
import math
import os
import random
import struct
import sys
import wave

from PIL import Image, ImageDraw, ImageFilter

SD = (400, 240)        # bg/ for the 3DS-sized screens
HD_SCALE = 4           # hd/ for PC, Android, Wii U: 1600x960
RATE = 22050


def gradient(size, top, bottom):
    image = Image.new("RGB", size)
    draw = ImageDraw.Draw(image)
    for y in range(size[1]):
        t = y / max(1, size[1] - 1)
        draw.line([(0, y), (size[0], y)], fill=tuple(int(a + (b - a) * t) for a, b in zip(top, bottom)))
    return image


def lab(s):
    w, h = 400 * s, 240 * s
    image = gradient((w, h), (52, 60, 72), (34, 38, 46))
    d = ImageDraw.Draw(image)
    d.rectangle([0, int(h * 0.72), w, h], fill=(58, 50, 44))                     # floor
    d.rectangle([int(w * 0.62), int(h * 0.12), int(w * 0.92), int(h * 0.46)], fill=(20, 26, 46))  # window
    for i in range(14):                                                           # city lights
        x = int(w * 0.63) + random.Random(i).randint(0, int(w * 0.28))
        y = int(h * 0.30) + random.Random(i * 7).randint(0, int(h * 0.14))
        d.rectangle([x, y, x + 2 * s, y + 3 * s], fill=(240, 210, 120))
    d.rectangle([int(w * 0.62), int(h * 0.12), int(w * 0.92), int(h * 0.46)], outline=(90, 96, 104), width=3 * s)
    d.line([(int(w * 0.77), int(h * 0.12)), (int(w * 0.77), int(h * 0.46))], fill=(90, 96, 104), width=2 * s)
    d.rectangle([int(w * 0.05), int(h * 0.55), int(w * 0.55), int(h * 0.62)], fill=(92, 70, 52))   # desk
    d.rectangle([int(w * 0.08), int(h * 0.62), int(w * 0.10), int(h * 0.86)], fill=(70, 54, 40))
    d.rectangle([int(w * 0.50), int(h * 0.62), int(w * 0.52), int(h * 0.86)], fill=(70, 54, 40))
    d.rectangle([int(w * 0.12), int(h * 0.36), int(w * 0.30), int(h * 0.55)], fill=(24, 30, 34))   # monitor
    d.rectangle([int(w * 0.13), int(h * 0.38), int(w * 0.29), int(h * 0.52)], fill=(60, 160, 150))
    d.rectangle([int(w * 0.36), int(h * 0.44), int(w * 0.48), int(h * 0.55)], fill=(200, 200, 205))  # microwave
    d.rectangle([int(w * 0.37), int(h * 0.46), int(w * 0.44), int(h * 0.53)], fill=(40, 44, 48))
    return image


def street(s):
    w, h = 400 * s, 240 * s
    image = gradient((w, h), (10, 14, 38), (40, 34, 70))
    d = ImageDraw.Draw(image)
    rng = random.Random(3)
    x = 0
    while x < w:
        bw, bh = rng.randint(30, 70) * s, rng.randint(70, 160) * s
        d.rectangle([x, h - bh - 40 * s, x + bw, h], fill=(18, 20, 32))
        for wy in range(h - bh - 32 * s, h - 50 * s, 12 * s):
            for wx in range(x + 6 * s, x + bw - 6 * s, 10 * s):
                if rng.random() < 0.35:
                    d.rectangle([wx, wy, wx + 4 * s, wy + 5 * s], fill=(230, 200, 110))
        x += bw + rng.randint(2, 8) * s
    d.rectangle([0, h - 40 * s, w, h], fill=(30, 30, 36))                         # road
    for x in range(0, w, 40 * s):
        d.rectangle([x, h - 20 * s, x + 20 * s, h - 18 * s], fill=(200, 190, 120))
    d.rectangle([int(w * 0.78), h - 150 * s, int(w * 0.78) + 3 * s, h - 40 * s], fill=(60, 60, 66))  # lamp
    glow = Image.new("L", (w, h), 0)
    ImageDraw.Draw(glow).ellipse([int(w * 0.78) - 40 * s, h - 175 * s, int(w * 0.78) + 43 * s, h - 95 * s], fill=120)
    glow = glow.filter(ImageFilter.GaussianBlur(14 * s))
    image.paste((255, 220, 140), mask=glow)
    return image


def rooftop(s):
    w, h = 400 * s, 240 * s
    image = gradient((w, h), (250, 150, 90), (90, 60, 120))
    d = ImageDraw.Draw(image)
    d.ellipse([int(w * 0.40), int(h * 0.38), int(w * 0.60), int(h * 0.72)], fill=(255, 210, 120))
    d.rectangle([0, int(h * 0.62), w, h], fill=(70, 64, 76))
    for x in range(0, w, 22 * s):
        d.line([(x, int(h * 0.50)), (x, int(h * 0.62))], fill=(40, 36, 44), width=2 * s)
    d.line([(0, int(h * 0.50)), (w, int(h * 0.50))], fill=(40, 36, 44), width=3 * s)
    return image


def figure(s, hair, coat, skin=(240, 214, 190)):
    """An original, simple bust: head, hair, coat. Transparent background."""
    w, h = 180 * s, 230 * s
    image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(image)
    cx = w // 2
    d.polygon([(cx - 70 * s, h), (cx - 52 * s, 120 * s), (cx + 52 * s, 120 * s), (cx + 70 * s, h)], fill=coat)
    d.polygon([(cx - 14 * s, 120 * s), (cx, 160 * s), (cx + 14 * s, 120 * s)], fill=(235, 235, 240))  # collar
    d.rectangle([cx - 11 * s, 100 * s, cx + 11 * s, 124 * s], fill=skin)            # neck
    d.ellipse([cx - 40 * s, 30 * s, cx + 40 * s, 112 * s], fill=skin)               # head
    d.pieslice([cx - 46 * s, 20 * s, cx + 46 * s, 104 * s], 180, 360, fill=hair)    # hair
    d.rectangle([cx - 46 * s, 60 * s, cx - 34 * s, 120 * s], fill=hair)
    d.rectangle([cx + 34 * s, 60 * s, cx + 46 * s, 120 * s], fill=hair)
    for ex in (cx - 16 * s, cx + 16 * s):                                          # eyes
        d.ellipse([ex - 5 * s, 68 * s, ex + 5 * s, 80 * s], fill=(50, 40, 60))
    d.arc([cx - 10 * s, 86 * s, cx + 10 * s, 98 * s], 20, 160, fill=(150, 80, 80), width=2 * s)  # smile
    return image


def tone(path, notes, volume=0.35, loop_gap=0.0):
    """notes: (frequency or 0 for silence, seconds). A soft sine with short fades."""
    samples = []
    for freq, seconds in notes:
        n = int(RATE * seconds)
        for i in range(n):
            env = min(1.0, i / (RATE * 0.01), (n - i) / (RATE * 0.03))
            value = math.sin(2 * math.pi * freq * i / RATE) if freq else 0.0
            value += 0.3 * math.sin(4 * math.pi * freq * i / RATE) if freq else 0.0
            samples.append(int(32767 * volume * env * value / 1.3))
    samples += [0] * int(RATE * loop_gap)
    with wave.open(path, "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(struct.pack("<%dh" % len(samples), *samples))


def ambient(path, seconds=16.0):
    """A slow two-chord pad that loops."""
    chords = [(220.0, 277.18, 329.63), (196.0, 246.94, 293.66)]
    samples = []
    n = int(RATE * seconds)
    for i in range(n):
        t = i / RATE
        chord = chords[int(t / (seconds / 2)) % 2]
        phase = (t % (seconds / 2)) / (seconds / 2)
        env = min(1.0, phase / 0.15, (1 - phase) / 0.15)
        value = sum(math.sin(2 * math.pi * f * t) for f in chord) / 3
        samples.append(int(32767 * 0.16 * (0.4 + 0.6 * env) * value))
    with wave.open(path, "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(struct.pack("<%dh" % len(samples), *samples))


SCRIPT = r'''# The phone demo: mails with reply words, a call, the phone opened by the story, and a
# message to the past. Made by tools/make_phone_demo.py (original story and assets).
character mira "Mira" #e87890
character ren "Ren" #78b4e8
character prof "Prof. Okada" #c8c070
set food = ""
set answered = 0
set sent = 0

music ambient fade 1
bg lab fade 1
"Late evening at the lab. The microwave hums. Nothing ever happens here."
show mira at left fade 0.5
mira: "It works! Our phone prototype gets mail, takes calls... and maybe more."
mira: "When a mail comes in, open the phone: D-pad right, or P on a keyboard."
phonemail ren "Dinner?" "Still at the lab? I can bring [[ramen]] or [[pizza]]. Or should I [[skip]] it?" reply food
"Your phone buzzes in your pocket."
mira: "That's Ren. Read it, and reply with one of the highlighted words."
mira: "I'll keep talking, so take your time."
mira: "The trick is in the reply. Pick a word, and the world takes that word as your answer."
if food == ""
  mira: "No reply? Fine, I'll just tell him to bring something."
  set food = "ramen"
else
  mira: "{food}? Good choice."
end

mira: "Oh no. That ringtone..."
phonecall prof answered ring 10
if answered
  prof: "Ah, you picked up. Is the prototype finished?"
  prof: "Send me the logs tonight. And please do not microwave anything metallic."
  mira: "He always knows."
else
  mira: "You let it ring out? Bold. He'll mail instead, you'll see."
  phonemail prof "Logs" "You did not answer. Send the logs tonight. No metal in the microwave."
end

mira: "Before Ren comes: check your inbox. All of it."
phone
mira: "Good. Let's go meet him outside."

bg street fade 1
show mira at left fade 0.3
show ren at right fade 0.5
ren: "Here you go: {food}, as ordered."
mira: "And now the real test. The phone can send one message to yesterday."
ren: "You're joking."
mira: "Pick one. Whatever arrives yesterday changes today."
dmail sent "Bring an umbrella tomorrow." "Buy the {food} at the shop near the station." "Don't microwave the spoon."
if sent == 0
  mira: "You chickened out. Probably wise."
  set g_end_safe = 1
elif sent == 3
  bg rooftop fade 1.5
  show mira at left fade 0.3
  show ren at right fade 0.3
  "The lab is gone. In its place: a rooftop, a sunset, and no smell of burnt metal."
  mira: "...Did we just save the microwave?"
  set g_end_changed = 1
else
  shake 0.6 8
  mira: "Something changed. I just can't tell what."
  set g_end_odd = 1
end
ren: "So what's for dessert?"
music stop fade 2
"The end of the phone demo."
stop
'''

ENDINGS = """# The phone demo's endings
Played it safe = g_end_safe
Saved the microwave = g_end_changed
Something changed = g_end_odd
"""


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = sys.argv[1]
    for sub in ("bg", "sprites", "audio", "hd/bg", "hd/sprites"):
        os.makedirs(os.path.join(out, sub), exist_ok=True)
    for name, make in (("lab", lab), ("street", street), ("rooftop", rooftop)):
        make(1).save(os.path.join(out, "bg", name + ".png"))
        make(HD_SCALE).save(os.path.join(out, "hd", "bg", name + ".png"))
    for name, hair, coat in (("mira", (160, 40, 60), (235, 235, 240)), ("ren", (40, 40, 50), (60, 90, 150))):
        figure(1, hair, coat).save(os.path.join(out, "sprites", name + ".png"))
        figure(HD_SCALE, hair, coat).save(os.path.join(out, "hd", "sprites", name + ".png"))
    tone(os.path.join(out, "audio", "phone_mail.wav"), [(1318.5, 0.09), (0, 0.03), (1760.0, 0.14)])
    tone(os.path.join(out, "audio", "phone_ring.wav"),
         [(880, 0.05), (1100, 0.05)] * 6 + [(0, 0.6)])
    tone(os.path.join(out, "audio", "phone_send.wav"), [(660, 0.06), (880, 0.06), (1320, 0.12)])
    ambient(os.path.join(out, "audio", "ambient.wav"))
    with open(os.path.join(out, "main.3vs"), "w") as f:
        f.write(SCRIPT)
    with open(os.path.join(out, "endings.txt"), "w") as f:
        f.write(ENDINGS)
    with open(os.path.join(out, "game.3vc"), "w") as f:
        f.write("title Phone Demo\nmenu_title Phone Demo\n")
    print("wrote", out)


if __name__ == "__main__":
    main()
