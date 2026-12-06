"""Erzeugt firmware/valora/app_html.h aus app/index.html (gzip) + App-Icon."""
import gzip, io, os, numpy as np
from PIL import Image, ImageFilter, ImageDraw
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# --- Icon 180x180
N = 180; y, x = np.mgrid[0:N, 0:N] / N
img = np.zeros((N, N, 3)); img[:] = np.array([14, 13, 12]) / 255
def blob(cx, cy, r, col, a=1.0):
    d = np.sqrt((x - cx) ** 2 + (y - cy) ** 2); w = np.clip(1 - d / r, 0, 1) ** 1.6 * a
    for k in range(3): img[..., k] = img[..., k] * (1 - w) + col[k] / 255 * w
for (cx, cy, r, c) in [(.40, .40, .42, (245, 184, 61)), (.62, .42, .38, (79, 163, 217)), (.45, .64, .36, (155, 127, 209)), (.64, .64, .30, (156, 107, 62))]:
    blob(cx, cy, r, c, .9)
im = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(6))
mask = Image.new("L", (N, N), 0); ImageDraw.Draw(mask).ellipse([30, 30, 150, 150], fill=255); mask = mask.filter(ImageFilter.GaussianBlur(3))
bg = Image.new("RGB", (N, N), (14, 13, 12)); bg.paste(im, (0, 0), mask)
d = ImageDraw.Draw(bg); d.ellipse([30, 30, 150, 150], outline=(244, 239, 233), width=2)
icon_path = os.path.join(root, "app", "icon.png"); bg.save(icon_path)
png = open(icon_path, "rb").read()
html = open(os.path.join(root, "app", "index.html"), "rb").read()
gz = gzip.compress(html, 9, mtime=0)
def arr(name, data):
    lines = [", ".join(f"0x{b:02x}" for b in data[i:i + 20]) for i in range(0, len(data), 20)]
    return f"const uint8_t {name}[] PROGMEM = {{\n" + ",\n".join(lines) + "\n};\n" + f"const size_t {name}_LEN = {len(data)};\n"
out = "// AUTOMATISCH ERZEUGT aus app/index.html – nicht von Hand bearbeiten.\n// Neu erzeugen: python3 tools/make_header.py\n#pragma once\n#include <Arduino.h>\n\n"
out += arr("APP_HTML_GZ", gz) + "\n" + arr("APP_ICON_PNG", png)
open(os.path.join(root, "firmware", "valora", "app_html.h"), "w").write(out)
print("html", len(html), "gz", len(gz), "icon", len(png))
