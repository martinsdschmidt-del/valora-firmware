# Valora – Firmware

Smarter 4-Duft-Diffusor („Philips Hue für Düfte“) auf Basis ESP32-S3.

- `firmware/valora/` – Arduino-Sketch (ESP32-S3, Arduino-ESP32 3.3.13)
- `app/index.html` – Web-App, die der ESP unter http://valora.local ausliefert
- `tools/make_header.py` – erzeugt `firmware/valora/app_html.h` aus der App

## Updates

Bei jedem Push mit neuer `FW_VERSION` in `firmware/valora/config.h` baut GitHub Actions die Firmware
und veröffentlicht `firmware.bin` + `version.json` als Release. Die Valora prüft alle 6 Stunden
(oder per „Nach Updates suchen“ in der App) und installiert erst nach Bestätigung in der App.
