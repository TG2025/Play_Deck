/*
 * Boot animation and the setup / connecting screens of the Spotify firmware.
 *
 * These follow the Claude Deck firmware's look: same logo art, boot timeline and layout
 * (firmware/common), same fonts and colours (ui_style.h).
 */

#ifndef LOADING_ANIMATION_H
#define LOADING_ANIMATION_H

#include <Arduino.h>
#include "LGFX_Config.hpp"

// Animation states
enum AnimationState {
  ANIM_STOPPED,
  ANIM_WIFI_CONNECTING,
  ANIM_AUTHENTICATING,
  ANIM_LOADING_DATA
};

void initLoadingAnimation(LGFX* display);

// Boot animation: the gear pops out of the toaster, spins up and turns into a CD that
// keeps spinning in the slot; a note floats up and "PlayDeck by Toasty Gear" fades in.
// Blocks for about 4.2 s; any button skips it. `pump` (may be null) is called every frame
// so work can go on underneath.
void playBootAnimation(void (*pump)() = nullptr);

// Logo screen: toaster with the CD spinning in the slot and a status line under it.
void startLoadingAnimation(AnimationState state, const char* message = nullptr);
void updateLoadingAnimation();  // call in loop(): spins the CD
void stopLoadingAnimation();
bool isAnimationRunning();

// Change the status line (does nothing unless the logo screen is showing)
void updateAnimationMessage(const char* message);
void updateLoadingMessage(const char* message);  // same thing

// WiFi setup: QR code to join the setup hotspot, its name and password, where to go.
// `footer` is an optional muted line at the bottom.
void showWifiSetupScreen(const char* ssid, const char* password, const char* footer = nullptr);

// Spotify login: QR code for the deck's own setup page (https://<ip>).
// headline: screen title; anything other than the default is shown in amber.
#define LOGIN_HEADLINE "Spotify login"
void showIPAddressScreen(const char* ipAddress, const char* headline = LOGIN_HEADLINE);

#endif // LOADING_ANIMATION_H
