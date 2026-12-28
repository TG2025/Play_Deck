// Playdeck AI — build-time configuration
#pragma once

#include <Arduino.h>

#ifndef FW_VERSION
#define FW_VERSION "dev"  // release builds set this from the git tag
#endif

// ---------------------------------------------------------------------------
// Pins (same PCB as the Spotify firmware — see firmware/spotify/src/hardware.h)
// ---------------------------------------------------------------------------
#define PIN_BTN_1   48   // labelled Play/Pause on the Spotify firmware
#define PIN_BTN_2   34   // Like
#define PIN_BTN_3   47   // Back
#define PIN_BTN_4   33   // Skip

#define PIN_ENC_CLK 26
#define PIN_ENC_DT  21
#define PIN_ENC_SW  35

// ---------------------------------------------------------------------------
// Button roles on the approval screen. Change these to match the physical
// layout you prefer; the on-screen hints follow automatically.
// ---------------------------------------------------------------------------
#define BTN_ALLOW   0    // index into the 4 buttons: 0 = BTN_1 ... 3 = BTN_4
#define BTN_DENY    2
#define BTN_DEFER   3    // "answer in the terminal instead"
#define BTN_ALWAYS  1    // "allow for this session" (when the assistant offers it)

// Home screen
#define BTN_SEND    0    // open the list of prompts to send
#define BTN_BACK    2    // leave a list; on the home / clock screen: switch assistants
#define BTN_TALK    1    // hold on the home screen: voice dictation (USB keyboard)
#define BTN_STOP    2    // hold on the home screen: interrupt the assistant (USB keyboard)
#define STOP_HOLD_MS 800
#define BTN_GAME    3    // home / clock screen: play Bug Hop

static const char* const BUTTON_LABELS[4] = {"PLAY", "LIKE", "BACK", "SKIP"};

// A press only counts once the approval has been on screen this long, so a
// press meant for something else can't approve a command by accident.
#define APPROVAL_ARM_MS 700

// ---------------------------------------------------------------------------
// Network
// ---------------------------------------------------------------------------
#define DECK_HOSTNAME "playdeck"     // reachable as playdeck.local
#define DECK_HTTP_PORT 80

// ---------------------------------------------------------------------------
// Display / power
// ---------------------------------------------------------------------------
#define SCREEN_W 320
#define SCREEN_H 240
#define BRIGHTNESS_ACTIVE 220
#define BRIGHTNESS_DIM    25
#define DIM_AFTER_MS      (5UL * 60UL * 1000UL)

// ---------------------------------------------------------------------------
// Limits (no PSRAM — keep these small)
// ---------------------------------------------------------------------------
#define MAX_SESSIONS     8
#define MAX_AGENTS       10   // coding assistants: Claude Code, Codex, ...
#define MAX_TASKS        12
#define MAX_PERMISSIONS  4
#define MAX_PROMPTS      8
#define PROMPT_LEN       64
#define SESSION_STALE_MS (60UL * 60UL * 1000UL)  // forget silent sessions after 1 h
