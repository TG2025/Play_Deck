// Colours and web accent of the setup / boot screens. Same palette as the Claude Deck
// firmware (firmware/claude-deck/src/ui.cpp), so both look like one product.
#pragma once
#include <Arduino.h>

#define SETUP_ACCENT "#FF5500"  // Toasty Gear orange, for the setup web pages
#include "setup_page.h"         // firmware/common

static constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

static const uint16_t C_BG      = rgb565(0, 0, 0);
static const uint16_t C_PANEL   = rgb565(34, 34, 38);
static const uint16_t C_TEXT    = rgb565(236, 236, 236);
static const uint16_t C_MUTED   = rgb565(150, 150, 158);
static const uint16_t C_FAINT   = rgb565(70, 70, 78);
static const uint16_t C_ACCENT  = rgb565(255, 85, 0);
static const uint16_t C_YELLOW  = rgb565(232, 186, 64);
// The pixel-art CD in the boot animation (muted, so it sits with the line art)
static const uint16_t C_DISC    = rgb565(142, 142, 150);  // checkered with C_DISC_D
static const uint16_t C_DISC_D  = rgb565(104, 104, 112);
static const uint16_t C_DISC_HI = rgb565(196, 196, 202);  // shine, hub
static const uint16_t C_DISC_R  = rgb565(62, 62, 70);     // rim
static const uint16_t C_DISC_A  = rgb565(204, 168, 62);   // yellow glint
static const uint16_t C_DISC_B  = rgb565(40, 176, 88);    // green glint: a hint at Spotify
static const uint16_t C_RAY     = rgb565(40, 210, 100);   // burst rays when the CD appears

static inline uint16_t lerpColor(uint16_t a, uint16_t b, float t) {
  t = constrain(t, 0.0f, 1.0f);
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  return ((int)(ar + (br - ar) * t) << 11) | ((int)(ag + (bg - ag) * t) << 5) | (int)(ab + (bb - ab) * t);
}
