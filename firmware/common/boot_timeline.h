// Boot animation timeline and layout, shared by both firmwares so they open the same way.
// They differ in what the gear turns into, and the wordmark. Claude Deck: the pet, which
// climbs out and hops down as below. Spotify: a CD, which stays in the slot spinning, so
// everything from 2200 on is its own (see its loading_animation.cpp).
//
//      0- 250  toaster
//    250-1050  gear pops out of the slot
//   1050-1650  gear spins up and changes colour
//   1650-2000  gear shrinks ... 1900-2200 burst, the character appears
//   2200-2800  toaster slides left, the character rises above the slot
//   2800-3400  hop to the right of the toaster
//   3400-      land, wordmark fades in
#pragma once
#include <Arduino.h>
#include "logo_bitmaps.h"

static const uint32_t BOOT_HOLD_MS = 500;            // finished picture stays up this long
static const uint32_t BOOT_MS = 4700 + BOOT_HOLD_MS;  // total length

static const uint32_t BOOT_T_GEAR     = 250;   // gear starts to rise
static const uint32_t BOOT_T_SPIN     = 1050;  // gear is out; spins up
static const uint32_t BOOT_T_SHRINK   = 1650;  // gear shrinks
static const uint32_t BOOT_T_BURST    = 1900;  // burst begins
static const uint32_t BOOT_T_SLIDE    = 2200;  // toaster slides left (gear and burst are gone)
static const uint32_t BOOT_T_HOP      = 2800;  // hop to the right
static const uint32_t BOOT_T_LAND     = 3400;  // landed
static const uint32_t BOOT_T_WORDMARK = 3450;  // wordmark fades in over BOOT_FADE_MS
static const uint32_t BOOT_FADE_MS    = 300;

// Layout on the 320x240 screen
static const int LOGO_TX = (320 - TOASTER_W) / 2;  // toaster, centred
static const int LOGO_TY = 76;
static const int LOGO_SLOT_Y = LOGO_TY + TOASTER_SLOT_Y;  // clip line for things in the slot
static const int GEAR_CY = 70;                     // gear centre when fully popped out
static const int GEAR_IN_CY = LOGO_SLOT_Y + GEAR_H / 2;  // gear centre while still inside
static const int BOOT_TX_END = 34;                 // toaster x after sliding left
static const int BOOT_BASE_Y = LOGO_TY + TOASTER_H - 1;  // first row below the toaster's feet: landing line
static const int BOOT_TITLE_Y = 190, BOOT_SUB_Y = 220;   // wordmark, "by Toasty Gear"
static const int STATUS_TEXT_Y = 190;              // status line under the logo (connecting)

static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static inline float easeOut(float t) { t = 1 - clamp01(t); return 1 - t * t * t; }
static inline float easeInOut(float t) { t = clamp01(t); return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }

// Gear during the boot animation (valid for BOOT_T_GEAR <= t < BOOT_T_SHRINK + 350)
static inline int bootGearCY(uint32_t t) {
  return GEAR_IN_CY + (int)((GEAR_CY - GEAR_IN_CY) * easeOut((t - BOOT_T_GEAR) / 800.0f));
}
static inline float bootGearSpin(uint32_t t) {  // degrees; speeds up
  return t < BOOT_T_SPIN ? 0 : (t - BOOT_T_SPIN) * (float)(t - BOOT_T_SPIN) / 2400.0f;
}
static inline float bootGearZoom(uint32_t t) {
  return t < BOOT_T_SHRINK ? 1.0f : 1.0f - (t - BOOT_T_SHRINK) / 350.0f;
}
static inline float bootGearTint(uint32_t t) { return clamp01(((float)t - BOOT_T_SPIN) / 600.0f); }
static inline int bootToasterX(uint32_t t) {
  if (t < BOOT_T_SLIDE) return LOGO_TX;
  return LOGO_TX + (int)((BOOT_TX_END - LOGO_TX) * easeInOut((t - BOOT_T_SLIDE) / 600.0f));
}
// The hop: x eases out fast and y drops slowly, so the character is past the toaster's
// right edge before it comes down below the toaster's top. h = 0..1.
static inline int bootHopX(float h, int x0, int x1) { return x0 + (int)((x1 - x0) * (1 - powf(1 - h, 3))); }
static inline int bootHopY(float h, int y0, int y1) { return y0 + (int)((y1 - y0) * h * h - 20 * sinf(PI * h)); }
