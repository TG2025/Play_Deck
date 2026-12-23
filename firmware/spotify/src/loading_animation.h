/*
 * Loading Animation for Spotify Controller ESP32-S3
 * 
 * Simple startup animation: gear pops out of toaster once, then displays static sprite
 * with optional scrolling message support.
 */

#ifndef LOADING_ANIMATION_H
#define LOADING_ANIMATION_H

#include <Arduino.h>
#include "LGFX_Config.hpp"

// Colors for the animation
#define LOGO_COLOR 0xFFFF             // White
#define ANIMATION_BG_COLOR 0x0000     // Black

// Animation states
enum AnimationState {
  ANIM_STOPPED,
  ANIM_WIFI_CONNECTING,
  ANIM_AUTHENTICATING,
  ANIM_LOADING_DATA
};

// Function prototypes
void initLoadingAnimation(LGFX* display);
void startLoadingAnimation(AnimationState state, const char* message = nullptr);
void updateLoadingAnimation();  // Call in loop() for message scrolling
void stopLoadingAnimation();
bool isAnimationRunning();

// Update the message without restarting animation
void updateAnimationMessage(const char* message);
void updateLoadingMessage(const char* message);  // Alias for clarity

// Show IP address screen with QR code for authentication
// headline: top line above the QR code (e.g. "Spotify login expired")
void showIPAddressScreen(const char* ipAddress, const char* headline = "Scan QR Code");

#endif // LOADING_ANIMATION_H
