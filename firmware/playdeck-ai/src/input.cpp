#include "input.h"
#include "config.h"

static const uint8_t BTN_PINS[4] = {PIN_BTN_1, PIN_BTN_2, PIN_BTN_3, PIN_BTN_4};
static const uint32_t BTN_DEBOUNCE_MS = 40;
static const uint32_t LONG_PRESS_MS = 3000;

static volatile int32_t encCount = 0;
static int32_t encSeen = 0;

static InputEvent queue[8];
static uint8_t qHead = 0, qLen = 0;

static void push(InputType t, int8_t v) {
  if (qLen >= sizeof(queue) / sizeof(queue[0])) return;  // drop on overflow
  queue[(qHead + qLen) % 8] = {t, v};
  qLen++;
}

// Same decoding as firmware/spotify/src/hardware.cpp so the knob feels identical.
static void IRAM_ATTR onEncoder() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last > 5) {
    bool clk = digitalRead(PIN_ENC_CLK);
    bool dt = digitalRead(PIN_ENC_DT);
    if (clk == dt) encCount = encCount - 1; else encCount = encCount + 1;
    last = now;
  }
}

void inputBegin() {
  for (uint8_t p : BTN_PINS) pinMode(p, INPUT_PULLUP);
  pinMode(PIN_ENC_CLK, INPUT_PULLUP);
  pinMode(PIN_ENC_DT, INPUT_PULLUP);
  pinMode(PIN_ENC_SW, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_CLK), onEncoder, CHANGE);
}

void inputPoll() {
  uint32_t now = millis();

  // Buttons: falling edge with per-button debounce
  static int lastRead[4] = {HIGH, HIGH, HIGH, HIGH};
  static uint32_t lastEdge[4] = {0, 0, 0, 0};
  for (int i = 0; i < 4; i++) {
    int r = digitalRead(BTN_PINS[i]);
    if (r != lastRead[i] && now - lastEdge[i] > BTN_DEBOUNCE_MS) {
      lastEdge[i] = now;
      lastRead[i] = r;
      push(r == LOW ? IN_BUTTON : IN_BUTTON_UP, i);
    }
  }

  // Encoder switch: short press on release, long press while held
  static int swLast = HIGH;
  static uint32_t swDown = 0;
  static bool longFired = false;
  int sw = digitalRead(PIN_ENC_SW);
  if (swLast == HIGH && sw == LOW) {
    swDown = now;
    longFired = false;
  } else if (sw == LOW && !longFired && now - swDown >= LONG_PRESS_MS) {
    longFired = true;
    push(IN_KNOB_LONG, 0);
  } else if (swLast == LOW && sw == HIGH) {
    if (!longFired && now - swDown > BTN_DEBOUNCE_MS) push(IN_KNOB_PRESS, 0);
  }
  swLast = sw;

  // Encoder rotation
  int32_t c = encCount;
  while (encSeen < c) { encSeen++; push(IN_KNOB, +1); }
  while (encSeen > c) { encSeen--; push(IN_KNOB, -1); }
}

bool inputNext(InputEvent& out) {
  if (qLen == 0) return false;
  out = queue[qHead];
  qHead = (qHead + 1) % 8;
  qLen--;
  return true;
}
