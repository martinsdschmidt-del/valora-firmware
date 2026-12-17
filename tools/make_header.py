"""Erzeugt firmware/valora/app_html.h aus app/index.html (gzip) + App-Icon."""
import gzip, os, numpy as np
from PIL import Image
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# --- Icon 180x180
N = 180; y, x = np.mgrid[0:N, 0:N] / N
# App-Signet in den Farben der Raumansicht. Kantenglättung über den Abstand zur Linie.
img = np.full((N, N, 3), [55, 79, 59], dtype=float)
for pos in (.36, .50, .64):
    wave = pos + .052 * np.sin(2 * np.pi * (x - .5) / .64)
    distance = np.hypot(y - wave, np.maximum(0, abs(x - .5) - .31))
    alpha = np.clip((.026 - distance) * N, 0, 1)[..., None]
    img += alpha * (np.array([255, 242, 210]) - img)
bg = Image.fromarray(img.astype(np.uint8))
icon_path = os.path.join(root, "app", "icon.png"); bg.save(icon_path)
png = open(icon_path, "rb").read()
html = open(os.path.join(root, "app", "index.html"), "rb").read()
gz = gzip.compress(html, 9, mtime=0)
classic = gzip.compress(open(os.path.join(root, "app", "klassisch.html"), "rb").read(), 9, mtime=0)
def arr(name, data):
    lines = [", ".join(f"0x{b:02x}" for b in data[i:i + 20]) for i in range(0, len(data), 20)]
    return f"const uint8_t {name}[] PROGMEM = {{\n" + ",\n".join(lines) + "\n};\n" + f"const size_t {name}_LEN = {len(data)};\n"
out = "// AUTOMATISCH ERZEUGT aus app/index.html – nicht von Hand bearbeiten.\n// Neu erzeugen: python3 tools/make_header.py\n#pragma once\n#include <Arduino.h>\n\n"
out += arr("APP_HTML_GZ", gz) + "\n" + arr("APP_CLASSIC_GZ", classic) + "\n" + arr("APP_ICON_PNG", png)
open(os.path.join(root, "firmware", "valora", "app_html.h"), "w").write(out)
print("html", len(html), "gz", len(gz), "classic", len(classic), "icon", len(png))
