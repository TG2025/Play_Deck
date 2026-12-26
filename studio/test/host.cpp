// Runs an app on the device's own engine, on a computer.   host app.js events.txt keysAllowed > frames
// Events, one per line: "frame ms", "key n 0|1", "turn d", "press". "shot" writes the 320x240 screen to stdout.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include "../../firmware/studio/src/studio_engine.h"

struct Host : StudioHost {
  uint32_t millis() override {
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
  }
  bool clock(StudioClock& c) override { c = {9, 41, 30, 26, 12, 2026, 6}; return true; }
  bool keys(const char* kind, const char* what) override { fprintf(stderr, "keys %s %s\n", kind, what); return true; }
  void save(const char* s) override { saved = s; }
  void log(const char* s) override { fprintf(stderr, "log %s\n", s); }
  std::string saved;
};

int main(int argc, char** argv) {
  std::ifstream f(argv[1]);
  std::stringstream ss;
  ss << f.rdbuf();
  std::string code = ss.str();
  static uint8_t screen[STUDIO_W * STUDIO_H];
  Host host;
  StudioEngine e(host, screen);
  bool ok = e.load(code.data(), code.size(), "", argc > 3 && *argv[3] == '1');
  std::ifstream ev(argv[2]);
  std::string line;
  while (ok && std::getline(ev, line)) {
    char what[16];
    int a = 0, b = 0;
    sscanf(line.c_str(), "%15s %d %d", what, &a, &b);
    if (!strcmp(what, "frame")) ok = e.frame(a);
    else if (!strcmp(what, "key")) ok = e.key(a, b);
    else if (!strcmp(what, "turn")) ok = e.turn(a);
    else if (!strcmp(what, "press")) ok = e.press();
    else if (!strcmp(what, "shot")) fwrite(screen, 1, sizeof(screen), stdout);
  }
  if (!ok) fprintf(stderr, "error line %d: %s\n", e.errorLine(), e.error());
  fprintf(stderr, "heap %zu peak %zu\n", e.heapUsed(), e.heapPeak());
  return ok ? 0 : 1;
}
