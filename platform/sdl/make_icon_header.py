#!/usr/bin/env python3
"""Writes app_icon.h (the PC window icon, a 128 px PNG as bytes) from icon.png (512 px).
usage: python3 platform/sdl/make_icon_header.py"""
import io, os
from PIL import Image
here = os.path.dirname(os.path.abspath(__file__))
buffer = io.BytesIO()
Image.open(os.path.join(here, "icon.png")).convert("RGBA").resize((128, 128), Image.LANCZOS).save(buffer, "PNG", optimize=True)
data = buffer.getvalue()
rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
with open(os.path.join(here, "app_icon.h"), "w") as out:
    out.write("/* The PC window icon: 128 px PNG made from icon.png by make_icon_header.py. */\n")
    out.write(f"static const unsigned char app_icon_png[{len(data)}] = {{\n\t" + ",\n\t".join(rows) + "\n};\n")
print(len(data), "bytes")
