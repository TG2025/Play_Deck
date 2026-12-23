/*
 * Hardware handling for Spotify Controller ESP32-S3
 * 
 * This file contains all the hardware-related functions and definitions
 * for the Spotify Controller project.
 */

#include "hardware.h"
#include "display_manager.h"

// Button state variables
bool button1State = false;
bool button2State = false;
bool button3State = false;
bool button4State = false;

// Encoder variables
volatile int encoderPos = 0;
int lastEncoderPos = 0;
int currentBrightness = 255; // Track current brightness level (0-255)

// Callback function pointers
ButtonCallback onPlayPause = nullptr;
ButtonCallback onPrevious = nullptr;
ButtonCallback onNext = nullptr;
ButtonCallback onLike = nullptr;
ButtonCallback onVolumeUp = nullptr;
ButtonCallback onVolumeDown = nullptr;
ButtonCallback onEncoderUp = nullptr;
ButtonCallback onEncoderDown = nullptr;
ButtonCallback onEncoderPress = nullptr;
ButtonCallback onEncoderLongPress = nullptr;
ButtonCallback onLikeLongPress = nullptr;

// Button setup function
void setupButtons() {
  Serial.println("Setting up buttons...");
  
  // Initialize button pins as inputs with pull-up resistors
  pinMode(BUTTON_1_PIN, INPUT_PULLUP);
  pinMode(BUTTON_2_PIN, INPUT_PULLUP);
  pinMode(BUTTON_3_PIN, INPUT_PULLUP);
  pinMode(BUTTON_4_PIN, INPUT_PULLUP);
  
  Serial.println("Buttons setup complete!");
}

// Encoder setup function
void setupEncoder() {
  Serial.println("Setting up encoder...");
  
  // Initialize encoder pins
  pinMode(ENCODER_CLK_PIN, INPUT_PULLUP);
  pinMode(ENCODER_DT_PIN, INPUT_PULLUP);
  pinMode(ENCODER_SW_PIN, INPUT_PULLUP);
  
  // Attach interrupt for encoder
  attachInterrupt(digitalPinToInterrupt(ENCODER_CLK_PIN), handleEncoderInterrupt, CHANGE);
  
  Serial.println("Encoder setup complete!");
}

// Button handling function
void handleButtons() {
  static unsigned long lastPressTime = 0;
  const unsigned long debounceDelay = 250; // 250ms debounce to prevent double skips
  
  // Current readings
  int read1 = digitalRead(BUTTON_1_PIN);
  int read2 = digitalRead(BUTTON_2_PIN);
  int read3 = digitalRead(BUTTON_3_PIN);
  int read4 = digitalRead(BUTTON_4_PIN);
  
  // Previous readings (static) to detect edges
  static int lastRead1 = HIGH;
  static int lastRead2 = HIGH;
  static int lastRead3 = HIGH;
  static int lastRead4 = HIGH;

  // Check Button 1 (Play/Pause) - Falling Edge
  if (lastRead1 == HIGH && read1 == LOW) {
    if (millis() - lastPressTime > debounceDelay) {
      if (onPlayPause) onPlayPause();
      lastPressTime = millis();
    }
  }
  lastRead1 = read1;

  // Check Button 2 (Like) - Falling Edge for short press, plus ~1 s long press.
  // Short press fires immediately (as before); long press fires once while held
  // and is used by the profile menu to delete an account.
  static unsigned long button2PressStart = 0;
  static bool button2LongFired = false;
  if (lastRead2 == HIGH && read2 == LOW) {
    if (millis() - lastPressTime > debounceDelay) {
      if (onLike) onLike();
      lastPressTime = millis();
    }
    button2PressStart = millis();
    button2LongFired = false;
  } else if (read2 == LOW && !button2LongFired) {
    if (millis() - button2PressStart >= 1000) {
      button2LongFired = true;
      if (onLikeLongPress) onLikeLongPress();
    }
  }
  lastRead2 = read2;

  // Check Button 3 (Back) - Falling Edge
  if (lastRead3 == HIGH && read3 == LOW) {
    if (millis() - lastPressTime > debounceDelay) {
      if (onPrevious) onPrevious();
      lastPressTime = millis();
    }
  }
  lastRead3 = read3;

  // Check Button 4 (Skip) - Falling Edge
  if (lastRead4 == HIGH && read4 == LOW) {
    if (millis() - lastPressTime > debounceDelay) {
      if (onNext) onNext();
      lastPressTime = millis();
    }
  }
  lastRead4 = read4;
}

// Encoder switch handling — called from handleEncoder()
static void handleEncoderSwitch() {
  static int lastSwRead = HIGH;
  static unsigned long pressStart = 0;
  static bool longFired = false;

  int sw = digitalRead(ENCODER_SW_PIN);

  if (lastSwRead == HIGH && sw == LOW) {
    // Falling edge — button just pressed
    pressStart = millis();
    longFired  = false;
  } else if (sw == LOW && !longFired) {
    // Held down — check for 3 s long press
    if (millis() - pressStart >= 3000) {
      longFired = true;
      if (onEncoderLongPress) onEncoderLongPress();
    }
  } else if (lastSwRead == LOW && sw == HIGH) {
    // Rising edge — released
    if (!longFired && (millis() - pressStart < 3000)) {
      if (onEncoderPress) onEncoderPress();
    }
  }

  lastSwRead = sw;
}

// Encoder handling function
void handleEncoder() {
  handleEncoderSwitch();

  if (encoderPos != lastEncoderPos) {
    bool increased = (encoderPos > lastEncoderPos);
    lastEncoderPos = encoderPos;

    if (onEncoderUp != nullptr || onEncoderDown != nullptr) {
      if (increased) { if (onEncoderUp) onEncoderUp(); }
      else            { if (onEncoderDown) onEncoderDown(); }
    } else {
      if (increased) {
        currentBrightness = min(255, currentBrightness + 10);
      } else {
        currentBrightness = max(0, currentBrightness - 10);
      }
      setBacklightBrightness(currentBrightness);
    }
  }
}

// Encoder interrupt handler
void IRAM_ATTR handleEncoderInterrupt() {
  static unsigned long lastInterruptTime = 0;
  unsigned long interruptTime = millis();
  
  // Debounce
  if (interruptTime - lastInterruptTime > 5) {
    // Read both pins
    bool clkState = digitalRead(ENCODER_CLK_PIN);
    bool dtState = digitalRead(ENCODER_DT_PIN);
    
    // Determine direction based on the state of both pins
    // CW rotation increments (volume up / menu down)
    if (clkState == dtState) {
      encoderPos--;
    } else {
      encoderPos++;
    }
    
    lastInterruptTime = interruptTime;
  }
}

// Set callback functions for buttons and encoder
void setButtonCallbacks(ButtonCallback playPause, ButtonCallback previous,
                        ButtonCallback next, ButtonCallback like,
                        ButtonCallback volumeUp, ButtonCallback volumeDown) {
  onPlayPause = playPause;
  onPrevious = previous;
  onNext = next;
  onLike = like;
  onVolumeUp = volumeUp;
  onVolumeDown = volumeDown;
}

void setEncoderCallbacks(ButtonCallback encoderUp, ButtonCallback encoderDown) {
  onEncoderUp = encoderUp;
  onEncoderDown = encoderDown;
}

void setEncoderSwitchCallbacks(ButtonCallback press, ButtonCallback longPress) {
  onEncoderPress     = press;
  onEncoderLongPress = longPress;
}

void setLikeLongPressCallback(ButtonCallback longPress) {
  onLikeLongPress = longPress;
} 