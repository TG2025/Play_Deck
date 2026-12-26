// Buttons + rotary encoder → a small event queue polled from loop()
#pragma once

#include <Arduino.h>

enum InputType : uint8_t {
  IN_NONE = 0,
  IN_BUTTON,      // value = button index 0..3 (pressed)
  IN_BUTTON_UP,   // value = button index 0..3 (released)
  IN_KNOB,        // value = +1 / -1 per detent
  IN_KNOB_PRESS,  // short press (< 1.2 s)
  IN_KNOB_LONG,   // held for 1.2 s (fires once while still held)
};

struct InputEvent {
  InputType type;
  int8_t value;
};

void inputBegin();
void inputPoll();                 // call every loop()
bool inputNext(InputEvent& out);  // pop next event, false if none
