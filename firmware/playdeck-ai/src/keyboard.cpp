#include "keyboard.h"
#include <USB.h>
#include <USBHIDKeyboard.h>

static USBHIDKeyboard Keyboard;

static const uint32_t MAX_TALK_MS = 5 * 60 * 1000;  // never leave a key held forever
static const uint32_t TAP_MS = 30;

// HID modifier bits
static const uint8_t M_CTRL = 0x01, M_SHIFT = 0x02, M_ALT = 0x04, M_GUI = 0x08;

struct KeySpec {
  bool hold;      // true: held while talking; false: tapped at start and at stop
  uint8_t mods;
  uint8_t code;   // HID usage id
};

static KeySpec keys[2] = {
  {true, 0, 0x2C},       // UI_CLI: hold Space (Claude Code's default push-to-talk key)
  {false, M_GUI, 0x07},  // UI_VSCODE: tap Cmd+D (claude-vscode.toggleDictation)
};

static bool talking = false;
static uint8_t talkUi = 0;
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
  report(k.mods, k.code);
  delay(TAP_MS);
  report(0, 0);
}

void kbBegin() {
  // Serial (USB CDC) already started the USB stack before setup(); the HID
  // interface registers itself when Keyboard is constructed.
  Keyboard.begin();
}

bool kbReady() { return kbMuted || (bool)USB; }

bool kbTalking() { return talking; }

bool kbTalkStart(uint8_t ui) {
  if (talking) return true;
  if (!kbReady()) return false;
  talkUi = ui > UI_VSCODE ? UI_CLI : ui;
  const KeySpec& k = keys[talkUi];
  if (k.hold) report(k.mods, k.code);
  else tap(k);
  talking = true;
  talkStart = millis();
  return true;
}

void kbTalkStop() {
  if (!talking) return;
  talking = false;
  const KeySpec& k = keys[talkUi];
  if (k.hold) report(0, 0);
  else tap(k);
}

static bool tapKey(uint8_t code) {
  if (!kbReady() || talking) return false;
  tap({false, 0, code});
  return true;
}

bool kbPressEnter() { return tapKey(0x28); }
bool kbPressEsc() { return tapKey(0x29); }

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
  if (!strcasecmp(name, "tab")) return 0x2B;
  if ((name[0] == 'f' || name[0] == 'F') && n <= 3) {
    int f = atoi(name + 1);
    if (f >= 1 && f <= 12) return 0x3A + (f - 1);
    if (f >= 13 && f <= 24) return 0x68 + (f - 13);
  }
  return -1;
}

bool kbSetKey(uint8_t ui, const char* spec) {
  if (ui > UI_VSCODE || !spec) return false;
  char buf[40];
  strlcpy(buf, spec, sizeof(buf));
  KeySpec k = {keys[ui].hold, 0, 0};
  char* p = buf;
  while (*p == ' ') p++;
  if (!strncasecmp(p, "hold ", 5)) { k.hold = true; p += 5; }
  else if (!strncasecmp(p, "tap ", 4)) { k.hold = false; p += 4; }
  for (char* tok = strtok(p, "+ "); tok; tok = strtok(nullptr, "+ ")) {
    if (!strcasecmp(tok, "ctrl") || !strcasecmp(tok, "control")) k.mods |= M_CTRL;
    else if (!strcasecmp(tok, "shift")) k.mods |= M_SHIFT;
    else if (!strcasecmp(tok, "alt") || !strcasecmp(tok, "opt") || !strcasecmp(tok, "option") ||
             !strcasecmp(tok, "meta")) k.mods |= M_ALT;
    else if (!strcasecmp(tok, "cmd") || !strcasecmp(tok, "command") || !strcasecmp(tok, "super") ||
             !strcasecmp(tok, "gui")) k.mods |= M_GUI;
    else {
      int c = keyCode(tok);
      if (c < 0 || k.code) return false;
      k.code = c;
    }
  }
  if (!k.code) return false;
  if (talking && talkUi == ui) kbTalkStop();
  keys[ui] = k;
  return true;
}
