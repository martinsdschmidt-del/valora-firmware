"""Erzeugt firmware/valora/app_html.h aus app/index.html (gzip) + App-Icon."""
import gzip, os, numpy as np
from PIL import Image, ImageDraw
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# --- Icon 180x180
# Das Signet der Kopfzeile, für das Home-Screen-Icon vierfach gezeichnet.
N = 720
y, x = np.mgrid[0:N, 0:N] / N
glow = np.exp(-6 * ((x-.66)**2 + (y-1.24)**2))[..., None]
pixels = np.array([14, 16, 18]) + glow * np.array([164, 87, 45])
bg = Image.fromarray(pixels.astype(np.uint8))
pen = ImageDraw.Draw(bg)
for outline, color in [
    ([(1,4),(5,4.4),(7,5.6),(9,9),(17,26),(15,28),(13,28),(11,25)], '#fff7eb'),
    ([(12,4),(16,4.4),(19,7),(21,12),(18,20)], '#fff7eb'),
    ([(23,4),(31,4),(19,28),(18,24),(19,19)], '#ffc48d')
]:
    pen.polygon([(int(112+15.5*a), int(118+15.5*b)) for a,b in outline], fill=color)
bg = bg.resize((180,180), Image.Resampling.LANCZOS)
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
