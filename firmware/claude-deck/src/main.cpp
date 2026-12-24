/*
 * Claude Deck — PlayDeck firmware that turns the device into a Claude Code companion.
 *
 * Shows what Claude Code is doing (state, current tool, task list, context and
 * plan usage) and lets you approve or deny permission requests with the buttons.
 * The computer side is the Claude Code plugin in the repo's plugin/ folder.
 *
 * Build with PlatformIO (see ../platformio.ini). Independent of the Spotify firmware,
 * except that the two share the saved WiFi network (firmware/common/wifi_store.h). The
 * pairing code is kept in NVS. With no WiFi saved it opens a setup hotspot (QR code on
 * screen).
 */

#include <Arduino.h>
#include "config.h"
#include "input.h"
#include "ui.h"
#include "deck_state.h"
#include "deck_server.h"
#include "keyboard.h"
#include "usb_flash.h"
#include "game.h"

#ifndef FW_VERSION
#define FW_VERSION "dev"  // release builds set this from the git tag
#endif

void setup() {
  Serial.begin(115200);
  uiBegin();      // screen first, so there's something to look at
  inputBegin();
  kbBegin();
  gameBegin();
  netBegin();
  Serial.println("[deck] Claude Deck firmware " FW_VERSION);
  Serial.printf("[deck] pairing code %s, free heap %lu\n", pairingCode(), (unsigned long)ESP.getFreeHeap());
}

// Debug commands from the USB serial port, one per line (see uiDebugCommand).
// "pair" is handled here, not in uiDebugCommand: that one is also reachable over
// WiFi (/api/debug), and the pairing code is the HMAC key, so it stays USB-only.
static void serialCommand(const char* line) {
  if (!strcmp(line, "pair")) {
    Serial.printf("pair %s %s (%s.local)%s\n", netIP().c_str(), pairingCode(), DECK_HOSTNAME,
                  isPaired() ? " paired" : "");
    return;
  }
  Serial.println(uiDebugCommand(line));
}

static void serialPoll() {
  static char line[64];
  static uint8_t len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (len) { line[len] = '\0'; serialCommand(line); len = 0; }
    } else if (len < sizeof(line) - 1) {
      line[len++] = c;
    }
  }
}

void loop() {
  serialPoll();
  usbFlashLoop();
  netLoop();
  inputPoll();
  kbLoop();
  InputEvent e;
  while (inputNext(e)) uiHandleInput(e);
  stateHousekeeping();
  uiLoop();
  delay(5);
}
