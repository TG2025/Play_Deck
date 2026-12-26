// Runs one Studio app: a small JavaScript program that draws the screen and answers the keys and the knob.
//
// No Arduino in here, so studio/test builds the same file on a computer and compares it with the browser preview
// (studio/runtime/runtime.js). What an app can call is documented in studio/workflow/app-api.md.
#pragma once

#include <stddef.h>
#include <stdint.h>

#define STUDIO_W 320
#define STUDIO_H 240
#define STUDIO_MAX_CODE (24 * 1024)   // bytes of app code
#define STUDIO_MAX_STORE 2048         // bytes an app can remember
#define STUDIO_MAX_HEAP (32 * 1024 * sizeof(void*))  // memory for the JavaScript engine and the app: 128 KB on the device
#define STUDIO_CALL_MS 400            // an app function that runs longer is stopped
#define STUDIO_START_MS 3000          // loading the code may take longer

struct StudioClock { int hour, minute, second, day, month, year, weekday; };

// What the engine needs from the device.
struct StudioHost {
  virtual ~StudioHost() {}
  virtual uint32_t millis() = 0;
  virtual bool clock(StudioClock& out) = 0;                    // false: the time isn't known
  virtual bool keys(const char* kind, const char* what) = 0;   // "shortcut" "ctrl+shift+m" / "media" "mute"
  virtual void save(const char* json) = 0;
  virtual void log(const char* text) = 0;
};

class StudioEngine {
 public:
  // screen: 320x240 bytes, RGB332
  StudioEngine(StudioHost& host, uint8_t* screen) : host_(host), buf_(screen) {}
  ~StudioEngine() { stop(); }

  bool load(const char* code, size_t len, const char* savedJson, bool keysAllowed);
  void stop();
  bool running() const { return ctx_ != nullptr; }
  bool key(int n, bool down);
  bool turn(int d);
  bool press();
  bool frame(uint32_t ms);  // tick, then draw into the screen buffer. false: the app stopped, see error()
  const char* error() const { return error_; }
  int errorLine() const { return line_; }
  size_t heapUsed() const { return heap_; }
  size_t heapPeak() const { return peak_; }

  // used by the functions an app calls
  struct Internals;

 private:
  bool call(const char* name, int argc, const int* args, bool input);
  void fail();
  StudioHost& host_;
  uint8_t* buf_;
  void* ctx_ = nullptr;
  char error_[96] = "";
  int line_ = 0;
  size_t heap_ = 0, peak_ = 0, limit_ = STUDIO_MAX_HEAP;
  uint32_t now_ = 0, deadline_ = 0;
  bool input_ = false, keysAllowed_ = false, timing_ = false;
};
