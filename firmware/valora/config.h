// ============================================================
//  VALORA Prototyp v0.1 – Konfiguration
//  Board: ESP32-S3-DevKitC-1 (N8 / N8R2 / N16R8)
//  Arduino-Core: esp32 by Espressif >= 3.0
// ============================================================
#pragma once

#define FW_VERSION      "0.7.2"
#define DEFAULT_HOST    "valora"          // -> http://valora.local
#define UPDATE_REPO_URL "https://github.com/martinsdschmidt-del/valora-firmware"   // Cloud-Updates je Kanal: /releases/download/<kanal>-latest/
#define FW_CHANNEL      "claude"    // Firmware-Linie: claude | codex
#define OTA_PASSWORD    "valora"          // für Arduino-OTA-Updates
#define AP_PASSWORD     "valora123"       // Setup-WLAN "Valora-Setup-XXXX"
#define TZ_INFO         "CET-1CEST,M3.5.0,M10.5.0/3"   // Deutschland

// ---------------- Pins (ESP32-S3) ----------------
static const uint8_t PUMP_PINS[4] = {4, 5, 6, 7};  // -> D4184 Modul 1..4 (PWM/SIG)
#define FAN_PWR_PIN     15     // -> D4184 Modul 5 (Lüfter-Versorgung, bei 2-Pin-Lüfter auch Drehzahl per PWM)
#define FAN_2PIN        1      // 1 = einfacher 2-Pin-Lüfter (Drehzahl über D4184-PWM), 0 = 4-Pin-PWM-Lüfter
#define FAN_PWM_PIN     16     // -> 2N7000 Gate (Open-Drain an Lüfter-PWM-Ader)
#define FAN_PWM_INVERT  1      // 1 = über 2N7000 (invertiert), 0 = direkt
#define LED_PIN         17     // -> 330 Ohm -> DIN LED-Streifen
#define LED_COUNT       48     // WS2812B, 60 LED/m, ca. 80 cm Halo
#define LED_MAX_BRI     110    // Hardware-Limit (0..255) – schützt Netzteil (ca. 1.2 A max)
#define BOARD_RGB_PIN   48     // RGB-LED auf dem ESP32-S3-DevKitC-1 (v1.1: 38)
#define LOGO_PIN        18     // -> 330 Ohm -> DIN Logo-LEDs (Rest vom Halo-Streifen)
#define LOGO_COUNT      5      // 5 LEDs im Lichtkasten hinter dem VALORA-Schriftzug
#define LOGO_COLOR      0xFFE6C8  // warmweiß
static const uint8_t TOUCH_PINS[3] = {11, 12, 13}; // Pads: [-]  [Power]  [+]

// ---------------- Dosierung ----------------
#define PUMP_PWM_FREQ   20000  // Hz, oberhalb Hörbereich
#define PUMP_QUIET_DUTY 185    // 0..255 im Leise-Modus (~72 %)
#define FAN_PWM_FREQ    500    // Hz – Optokoppler-Module kommen bei 25 kHz nicht mit (in der App einstellbar)
#define ATOMIZER_MESH   1      // 1 = Ultraschall-Mesh-Module (nur ein/aus, kein PWM), 0 = Luftpumpen
#if ATOMIZER_MESH
#define MIN_PULSE_S     1.00f  // Mesh-Platine braucht kurz zum Anschwingen
#else
#define MIN_PULSE_S     0.40f  // kürzester Pumpenimpuls (kleinere Anteile werden angespart)
#endif
#define GAP_MS          350    // Pause zwischen zwei Kanälen
#define FAN_OVERRUN_MS  12000  // Nachlauf nach letztem Impuls
#define MAX_TEST_S      600    // max. Testlauf (Kalibrierung 10 min)

// ---------------- Duft-Erkennung per NFC ----------------
// RC522-Leser unter den Plätzen (3,3 V!), gemeinsamer SPI-Bus, je Leser ein eigener SDA/SS-Pin.
// Jeder Aufkleber (NTAG) wird einmal in der App eingelernt; danach setzt Valora den Duft automatisch.
#define NFC_ENABLED     1
#define NFC_SCK         40
#define NFC_MOSI        41
#define NFC_MISO        42
#define NFC_RST         38     // gemeinsam für alle Leser
static const int8_t NFC_SS[4] = {39, -1, -1, -1};   // Platz 1..4 (-1 = kein Leser). Geplant: 39, 1, 2, 21
#if NFC_ENABLED
#define SCENT_DETECT "nfc"
#else
#define SCENT_DETECT "manual"
#endif
