/*
 * Display Manager for Spotify Controller ESP32-S3
 * 
 * This file contains the display handling functionality for the
 * 240x320 ST7789VI SPI display in horizontal orientation.
 * 
 * Using LovyanGFX library for improved performance and features.
 */

#ifndef DISPLAY_MANAGER_H
#define DISPLAY_MANAGER_H

#include <Arduino.h>
#include <vector>
#include "LGFX_Config.hpp"     // LovyanGFX configuration

// Display pin definitions are now in LGFX_Config.hpp
// These are kept for reference and compatibility
#define TFT_CS    10  // Chip select pin
#define TFT_DC    14  // Data/Command pin
#define TFT_RST   15  // Reset pin
#define TFT_BL    36  // Backlight control pin (PCB v3)

// Display dimensions (can still be useful for layout logic)
#define DISPLAY_WIDTH  320  // Width in horizontal orientation
#define DISPLAY_HEIGHT 240  // Height in horizontal orientation

// Display states
enum DisplayState {
  DISPLAY_LOGO,       // Show logo (boot/idle)
  DISPLAY_PLAYBACK,   // Show playback information
  DISPLAY_VOLUME,     // Show volume adjustment
  DISPLAY_CONNECTING, // Show connecting status
  DISPLAY_MENU        // Profile selection menu
};

// Color definitions (RGB565 format)
#define BACKGROUND_COLOR 0x0000 // Black
#define TEXT_COLOR 0xFFFF       // White
#define PROGRESS_BG_COLOR 0x4228 // Dark gray for progress bar background
#define PROGRESS_FG_COLOR 0x07E0 // Green for progress bar
#define VOLUME_BG_COLOR 0x4228  // Dark gray for volume bar background
#define VOLUME_FG_COLOR 0x07E0  // Green for volume bar
#define HEART_COLOR 0xF800      // Red for heart icon

// Cover art dimensions and position (can be adjusted)
#define COVER_ART_SIZE 200
#define COVER_ART_X 20
#define COVER_ART_Y 20

// Menu color definitions
#define MENU_HEADER_COLOR   0x0000  // Black header background
#define MENU_HEADER_BORDER  0x4228  // Dim grey separator line under header
#define MENU_SELECTED_COLOR 0xFFFF  // White selected row highlight
#define MENU_SELECTED_TEXT  0x0000  // Black text on white highlight
#define MENU_EMPTY_COLOR    0x4228  // Dim grey for "no items" message

// Function prototypes
void setupDisplay();
void showMenuScreen(const char* title, const std::vector<String>& items, int selectedIndex);
// Flash the selected row white→normal to confirm a button press (blocking ~120ms, acceptable in menu).
void menuFlashConfirm(int selectedIndex);
LGFX* getDisplayInstance(); // Get pointer to the display instance
void updateDisplay();
void showLogo();
void showLogoForDuration(unsigned long durationMs);
// Updated to 7-argument version with currentSongId for cover art tracking
void showPlaybackInfo(const String& title, const String& artist, int progressMs, int durationMs, bool isLiked, bool hasCoverArt, const String& currentSongId);
// Partial redraw of progress bar + elapsed time (local tick between polls)
void updateProgressTick(int progressMs, int durationMs);
// Amber rate-limit countdown on the playback screen (between the time texts)
void showRateLimitNotice(int secondsLeft);
void clearRateLimitNotice();
// One short amber line between the playback time fields (rate limit, account notices)
void showPlaybackNotice(const char* msg);
void clearPlaybackNotice();
// Full-screen account problem: amber title plus detail lines separated by '\n'
void showAccountProblem(const char* title, const char* details);
void showVolumeLevel(int volume);
void showConnectingStatus(const char* message);
void setDisplayState(DisplayState state);
DisplayState getDisplayState();
void clearCoverArtArea();

// Backlight control functions for PCB v3
void setBacklightOn();
void setBacklightOff();
void setBacklightBrightness(uint8_t brightness); // 0-255, using PWM
void setDisplaySleep(); // Turn off display and backlight to save power
void setDisplayWake();  // Turn on display and backlight
void testBacklightPin(); // Test function to verify backlight control is working

#endif // DISPLAY_MANAGER_H 