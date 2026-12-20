// g++ -std=c++17 tools/check_lights.cpp -o /tmp/check_lights && /tmp/check_lights
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include "../firmware/valora/light_signals.h"

int main() {
  constexpr uint32_t warm = 0xffe6c8;
  for (uint32_t t : {0u, UINT32_MAX-3000u}) {
    LogoSignal led;
    assert(led.color(t, LogoSignal::LOST, warm) == LogoSignal::RED);
    assert(led.color(t+1, LogoSignal::SEARCH, warm) == LogoSignal::BLUE);
    assert(led.color(t+500, LogoSignal::SEARCH, warm) == LogoSignal::BLUE);
    assert(led.color(t+501, LogoSignal::SEARCH, warm) == 0);
    assert(led.color(t+1001, LogoSignal::SEARCH, warm) == LogoSignal::BLUE);
    assert(led.color(t+1200, 0, warm) == LogoSignal::GREEN);
    assert(led.color(t+6199, 60, warm) == LogoSignal::GREEN);
    assert(led.color(t+6200, 60, warm) == warm);
    assert(led.color(t+6201, 0, warm) == 0);
    assert(led.color(t+6202, 60, warm) == warm);
    assert(led.color(t+6300, LogoSignal::LOST, warm) == LogoSignal::RED);
    assert(led.color(t+6600, 20, warm) == LogoSignal::GREEN);
    assert(led.color(t+6700, LogoSignal::LOST, warm) == LogoSignal::RED);
    assert(led.color(t+6800, 0, warm) == LogoSignal::GREEN);
    assert(led.color(t+11800, 0, warm) == 0);
    SlotLight lamp;
    assert(lamp.select(-1,true,t) == -1);
    lamp.preview(3,t+1500);
    assert(lamp.select(-1,true,t+3499) == 3);
    assert(lamp.select(-1,true,t+3500) == -1);
    for (int i=0; i<4; ++i) {
      lamp.preview((i+1)%4,t);
      assert(lamp.select(i,true,t+10) == i);
      assert(lamp.select(-1,true,t+20) == -1);
      assert(lamp.select(i,false,t+25) == -1);
    }
    LedGroup group;
    assert(group.parse("17,18,18,47,0",48));
    for (const char *v : {"", "-1", "48", "0,", "1,,2", "3.5", "99999999999", "17,a"})
      assert(!group.parse(v,48));
    uint32_t pixels[151] = {};
    lamp.render(pixels,48,&group,1);
    for (int i=0;i<48;i++) assert(pixels[i]==unsigned(i==0||i==17||i==18||i==47));
    assert(group.parse("17,18",48));
    lamp.render(pixels,48,&group,1);
    for (int i=0;i<48;i++) assert(pixels[i]==unsigned(i==17||i==18));
    lamp.render(pixels,48,nullptr,1);
    for (int i=0;i<48;i++) assert(!pixels[i]);
    for(int n=1;n<=150;++n) {
      for(int pos=-1;pos<n;++pos) {
        pixels[n] = 123;
        group = {}; group.add(pos);
        lamp.render(pixels,n,&group,0x55ccdd);
        for(int i=0;i<n;++i)assert(pixels[i]==(i==pos ? 0x55ccddu : 0));
        assert(pixels[n] == 123);
      }
    }
  }
  std::puts("WLAN-Farben, 5-Sekunden-Timer, Zeitüberlauf, Nebelpausen und Einzel-LED und LED-Gruppen OK");
}
