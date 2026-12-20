#pragma once
#include <stdint.h>

// Negative Werte sind WLAN-Hinweise. 0 bis 100 ist die normale Logo-Helligkeit.
class LogoSignal {
 public:
  static constexpr int SEARCH = -2, LOST = -1;
  static constexpr uint32_t RED = 0xff0000, BLUE = 0x0055ff, GREEN = 0x00ff30;
  uint32_t color(uint32_t now, int input, uint32_t normal) {
    const int phase = input < 0 ? input : 0;
    if (phase != previous) {
      previous = phase;
      since = now;
      success = phase == 0;
    }
    const uint32_t elapsed = now - since;
    if (phase == SEARCH) return elapsed % 1000 < 500 ? BLUE : 0;
    if (phase == LOST) return RED;
    if (elapsed >= 5000) success = false;
    return success ? GREEN : (input ? normal : 0);
  }
 private:
  int previous = -3;
  uint32_t since = 0;
  bool success = false;
};

// LEDs ab 0, bezogen auf Startpunkt und Laufrichtung des Halos.
struct LedGroup {
  uint8_t bits[19] = {};
  void add(int i) {
    if (i >= 0 && i < 150) bits[i / 8] |= 1u << (i % 8);
  }
  bool has(int i) const {
    return i >= 0 && i < 150 && (bits[i / 8] & (1u << (i % 8)));
  }
  bool parse(const char *text, int n) {
    LedGroup next;
    for (;;) {
      if (*text < '0' || *text > '9') return false;
      int p = 0;
      do {
        p = p * 10 + (*text++ - '0');
        if (p >= n || p >= 150) return false;
      } while (*text >= '0' && *text <= '9');
      next.add(p);
      if (!*text) break;
      if (*text++ != ',') return false;
    }
    *this = next;
    return true;
  }
};
static_assert(sizeof(LedGroup) == 19, "LED-Speicherformat");

class SlotLight {
 public:
  void preview(int slot, uint32_t now) { sample = slot; since = now; }
  int select(int active, bool enabled, uint32_t now) {
    // Ein echter Stoß hat Vorrang. Danach darf die Vorschau nicht nachleuchten.
    if (!enabled || active >= 0 || now - since >= 2000) sample = -1;
    return !enabled ? -1 : active >= 0 ? active : sample;
  }
  static void render(uint32_t *pixels, int n, const LedGroup *group, uint32_t color) {
    for (int i = 0; i < n; ++i) pixels[i] = group && group->has(i) ? color : 0;
  }
 private:
  int sample = -1;
  uint32_t since = 0;
};
