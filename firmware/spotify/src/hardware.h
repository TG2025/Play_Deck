/*
 * Hardware handling for Spotify Controller ESP32-S3
 * 
 * This file contains all the hardware-related functions and definitions
 * for the Spotify Controller project.
 */

#ifndef HARDWARE_H
#define HARDWARE_H

#include <Arduino.h>

// Debug mode - set to true for verbose output
#define DEBUG_MODE false

// Pin definitions
// Button pins
#define BUTTON_1_PIN 48  // Play/Pause
#define BUTTON_2_PIN 34  // Like toggle
#define BUTTON_3_PIN 47  // Back
#define BUTTON_4_PIN 33  // Skip

// Encoder pins
#define ENCODER_CLK_PIN 26  // ENCA
#define ENCODER_DT_PIN 21   // ENCB
#define ENCODER_SW_PIN  35  // Encoder push switch

// Button state variables
extern bool button1State;
extern bool button2State;
extern bool button3State;
extern bool button4State;

// Encoder variables
extern volatile int encoderPos;
extern int lastEncoderPos;

// Function prototypes
void setupButtons();
void setupEncoder();
void handleButtons();
void handleEncoder();
void handleEncoderInterrupt();

// Callback function type for button actions
typedef void (*ButtonCallback)(void);

// Set callback functions for buttons and encoder
void setButtonCallbacks(ButtonCallback playPause, ButtonCallback previous,
                        ButtonCallback next, ButtonCallback like,
                        ButtonCallback volumeUp, ButtonCallback volumeDown);

// Set encoder direction callbacks. When set, these replace the default brightness control.
// Pass nullptr to restore default brightness behavior.
void setEncoderCallbacks(ButtonCallback encoderUp, ButtonCallback encoderDown);

// Set encoder switch callbacks.
// onPress   — fired on a clean short press (released before 3 s).
// onLongPress — fired after 3 s hold (while still held; not repeated).
void setEncoderSwitchCallbacks(ButtonCallback onPress, ButtonCallback onLongPress);

// Set the Button 2 (Like) long-press callback — fired once after ~1 s hold.
// The normal short-press Like still fires on the initial falling edge.
// Used in the profile menu to delete the highlighted account.
void setLikeLongPressCallback(ButtonCallback onLongPress);

#endif // HARDWARE_H