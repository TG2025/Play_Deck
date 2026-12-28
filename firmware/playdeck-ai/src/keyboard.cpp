#include "keyboard.h"
#include <USB.h>
#include <USBHIDKeyboard.h>

static USBHIDKeyboard Keyboard;

static const uint32_t MAX_TALK_MS = 5 * 60 * 1000;  // never leave a key held forever
static const uint32_t TAP_MS = 30;

// HID modifier bits
static const uint8_t M_CTRL = 0x01, M_SHIFT = 0x02, M_ALT = 0x04, M_GUI = 0x08;

static bool talking = false;
static KeySpec talkKey = {};
static uint32_t talkStart = 0;

bool kbMuted = false;

static void report(uint8_t mods, uint8_t code) {
  if (kbMuted) return;
  KeyReport r = {};
  r.modifiers = mods;
  r.keys[0] = code;
  Keyboard.sendReport(&r);
}

static void tap(const KeySpec& k) {
  for (int i = 0; i < max<int>(1, k.times); i++) {
    if (i) delay(TAP_MS * 2);
    report(k.mods, k.code);
    delay(TAP_MS);
    report(0, 0);
  }
}

void kbBegin() {
  // Serial (USB CDC) already started the USB stack before setup(); the HID
  // interface registers itself when Keyboard is constructed.
  Keyboard.begin();
}

bool kbReady() { return kbMuted || (bool)USB; }

bool kbTalking() { return talking; }

bool kbTalkStart(const KeySpec& key) {
  if (talking) return true;
  if (!kbReady() || !key.code) return false;
  talkKey = key;  // the same key ends it, even if the assistant's key changes meanwhile
  if (key.hold) report(key.mods, key.code);
  else tap(key);
  talking = true;
  talkStart = millis();
  return true;
}

void kbTalkStop() {
  if (!talking) return;
  talking = false;
  if (talkKey.hold) report(0, 0);
  else tap(talkKey);
}

bool kbPress(const KeySpec& key) {
  if (!kbReady() || talking || !key.code) return false;
  tap(key);
  return true;
}

bool kbPressEnter() { return kbPress({false, 0, 0x28, 1}); }

void kbLoop() {
  if (talking && (millis() - talkStart > MAX_TALK_MS || !kbReady())) kbTalkStop();
}

static int keyCode(const char* name) {
  size_t n = strlen(name);
  if (n == 1) {
    char c = tolower(name[0]);
    if (c >= 'a' && c <= 'z') return 0x04 + (c - 'a');
    if (c >= '1' && c <= '9') return 0x1E + (c - '1');
    if (c == '0') return 0x27;
    return -1;
  }
  if (!strcasecmp(name, "space")) return 0x2C;
  if (!strcasecmp(name, "enter") || !strcasecmp(name, "return")) return 0x28;
  if (!strcasecmp(name, "esc") || !strcasecmp(name, "escape")) return 0x29;
  if (!strcasecmp(name, "backspace")) return 0x2A;
  if (!strcasecmp(name, "tab")) return 0x2B;
  if ((name[0] == 'f' || name[0] == 'F') && n <= 3) {
    int f = atoi(name + 1);
    if (f >= 1 && f <= 12) return 0x3A + (f - 1);
    if (f >= 13 && f <= 24) return 0x68 + (f - 13);
  }
  return -1;
}

bool kbParseKey(const char* spec, KeySpec& key) {
  if (!spec) return false;
  char buf[40];
  strlcpy(buf, spec, sizeof(buf));
  KeySpec k = {key.hold, 0, 0, 1};
  char* p = buf;
  while (*p == ' ') p++;
  if (!*p) { key = {}; return true; }
  if (!strncasecmp(p, "hold ", 5)) { k.hold = true; p += 5; }
  else if (!strncasecmp(p, "tap ", 4)) { k.hold = false; p += 4; }
  for (char* tok = strtok(p, "+ "); tok; tok = strtok(nullptr, "+ ")) {
    if (!strcasecmp(tok, "ctrl") || !strcasecmp(tok, "control")) k.mods |= M_CTRL;
    else if (!strcasecmp(tok, "shift")) k.mods |= M_SHIFT;
    else if (!strcasecmp(tok, "alt") || !strcasecmp(tok, "opt") || !strcasecmp(tok, "option") ||
             !strcasecmp(tok, "meta")) k.mods |= M_ALT;
    else if (!strcasecmp(tok, "cmd") || !strcasecmp(tok, "command") || !strcasecmp(tok, "super") ||
             !strcasecmp(tok, "gui")) k.mods |= M_GUI;
    else if ((tok[0] == 'x' || tok[0] == 'X') && tok[1] >= '2' && tok[1] <= '3' && !tok[2]) k.times = tok[1] - '0';
    else {
      int c = keyCode(tok);
      if (c < 0 || k.code) return false;
      k.code = c;
    }
  }
  if (!k.code) return false;
  key = k;
  return true;
}
