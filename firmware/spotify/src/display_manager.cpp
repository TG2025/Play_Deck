/*
 * Display Manager for Spotify Controller ESP32-S3
 * 
 * This file implements the display handling functionality for the
 * 240x320 ST7789VI SPI display in horizontal orientation.
 * 
 * Using LovyanGFX library for improved performance and features.
 */

#include "display_manager.h"
#include "ui_style.h"     // colours shared with the setup screens
#include "hardware.h"     // For DEBUG_MODE definition
#include <LittleFS.h>

// Instantiate LovyanGFX object
static LGFX tft;

// Current display state
static DisplayState currentDisplayState = DISPLAY_LOGO;
static DisplayState lastDisplayState = DISPLAY_LOGO; // Track last state to detect changes
static bool logoDrawn = false;

// Current cover art data
static const uint16_t* currentCoverArtData = nullptr;
static int currentCoverArtWidth = 0;
static int currentCoverArtHeight = 0;

// --- New Layout Constants (Moved Up) ---
#define PADDING 10
#define COVER_ART_DISPLAY_SIZE 140 // Reduced size to fit better

// Center the cover art
#define COVER_ART_X_POS ((DISPLAY_WIDTH - COVER_ART_DISPLAY_SIZE) / 2)
#define COVER_ART_Y_POS 50 // Moved down to give more space to title/artist

// Top Area
#define TITLE_TEXT_Y 5 // Moved up
#define ARTIST_TEXT_Y 30 // Increased spacing from title

// Bottom Area
#define VOLUME_BAR_Y 200 // Above progress bar
#define VOLUME_BAR_HEIGHT 6 // Thinner volume bar

#define PROGRESS_BAR_Y 215
#define PROGRESS_BAR_HEIGHT 8

#define TIME_TEXT_Y 228 // Bottom line

#define LIKE_ICON_X (DISPLAY_WIDTH - PADDING - 24) // Assuming 24x24 icon
#define LIKE_ICON_Y COVER_ART_Y_POS // Aligned with top of cover art
// --- End New Layout Constants ---

// For scrolling title
static String currentScrollingTitle = "";
static String lastDisplayedSongIdForCoverArt = ""; // Used to track if cover art needs refresh
static int16_t titleScrollPixelOffset = 0; // Current pixel offset for scrolling
static uint16_t titleTextWidthVal = 0;    // Full width of the title text
static unsigned long lastTitleScrollTime = 0; // Timestamp of the last scroll update
static bool titleRequiresScrolling = false;   // True if the current title needs to scroll
static const int16_t ACTUAL_TITLE_FONT_HEIGHT = 16; // Approx height for font size 2
static int16_t SCROLL_AREA_X_START_VAL = PADDING;
static int16_t SCROLL_AREA_WIDTH_VAL = 0; // Width of the scrollable area for the title
static LGFX_Sprite titleSprite(&tft);
static bool titleSpriteCreated = false;
const unsigned int TITLE_SCROLL_DELAY_MS = 40; // Delay between scroll steps (ms)
const int16_t TITLE_SCROLL_PIXELS_PER_STEP = 2; // Pixels to scroll per step
// Gap after text scrolls off left, before re-appearing from right
const int16_t TITLE_SCROLL_RESTART_GAP = DISPLAY_WIDTH / 4;

// Colors - using 16-bit RGB565 format
#define BACKGROUND_COLOR 0x0000 // Black
#define TEXT_COLOR 0xFFFF       // White
#define PROGRESS_BG_COLOR 0x4228 // Dark gray for progress bar background
#define PROGRESS_FG_COLOR 0x07E0 // Green for progress bar
#define VOLUME_BG_COLOR 0x4228  // Dark gray for volume bar background
#define VOLUME_FG_COLOR 0x07E0  // Green for volume bar
#define HEART_COLOR 0xF800      // Red for heart icon

// Forward declaration for SPIFFS drawing function (defined later)
void showCoverArtFromSPIFFS(); 

// Forward declaration for scrolling function
void handleTitleScroll();

void setupDisplay() {
  Serial.println("Initializing display...");
  
  // Initialize the display
  tft.init();
  tft.setRotation(1); // Horizontal orientation rotated 180 degrees
  
  // Fill screen black IMMEDIATELY to minimize white flash
  // Use startWrite/endWrite for faster, atomic operation
  // tft.startWrite();
  tft.fillScreen(BACKGROUND_COLOR);
  // tft.endWrite();
  
  // Set initial brightness to 0 (OFF) to avoid flash
  // Backlight will be turned on after first frame is drawn
  tft.setBrightness(0);

  // Logo display is now handled by loading animation in main sketch
  // showLogoForDuration(5000); removed - using loading animation instead

  // Initialize scroll area width
  SCROLL_AREA_WIDTH_VAL = DISPLAY_WIDTH - (2 * PADDING);
  
  Serial.println("Display ready");
}

// Get pointer to display instance (for loading animation)
LGFX* getDisplayInstance() {
  return &tft;
}

void updateDisplay() {
  if (currentDisplayState != lastDisplayState) {
    lastDisplayState = currentDisplayState;
    logoDrawn = false;
    tft.fillScreen(BACKGROUND_COLOR);
    
    // Reset cover art cache if screen was cleared
    lastDisplayedSongIdForCoverArt = "";
  }
  switch (currentDisplayState) {
    case DISPLAY_LOGO:
      // Logo display handled by loading animation
      break;
    case DISPLAY_CONNECTING:
      // Assuming showConnectingStatus is called when needed and handles its own drawing
      // If not, it should be called here based on some trigger
      break;
    case DISPLAY_PLAYBACK:
      // This is where continuous updates for playback (like progress bar) would happen.
      // For now, showPlaybackInfo is called externally when data changes.
      // If we need to redraw playback info due to state change to DISPLAY_PLAYBACK:
      // This part needs careful thought on when to redraw everything vs. partial updates.
      // For now, let's assume showPlaybackInfo() is called when data is ready.
      if (titleRequiresScrolling) {
        handleTitleScroll();
      }
      break;
    case DISPLAY_VOLUME:
      break;
    case DISPLAY_MENU:
      // Menu is redrawn on demand by showMenuScreen() — nothing to do here.
      break;
    default:
      break;
  }
}

void showLogo() {
  // Legacy function - now handled by loading animation
  // Kept for compatibility, does nothing
  if (!logoDrawn) {
    tft.fillScreen(BACKGROUND_COLOR);
    logoDrawn = true;
    currentDisplayState = DISPLAY_LOGO;
  }
}

void showLogoForDuration(unsigned long durationMs) {
  // Legacy function - now handled by loading animation
  // Kept for compatibility, does nothing
  showLogo();
}

// Helper function to draw a heart shape
void drawHeart(int x, int y, int w, int h, uint16_t color) {
  int r = w / 4;
  int x1 = x + r;
  int y1 = y + r;
  int x2 = x + 3 * r;
  int y2 = y + r;
  
  tft.fillCircle(x1, y1, r, color);
  tft.fillCircle(x2, y2, r, color);
  tft.fillTriangle(x, y + r, x + w, y + r, x + w / 2, y + h, color);
}

void showPlaybackInfo(const String& title, const String& artist, int progressMs, int durationMs, bool isLiked, bool hasCoverArt, const String& currentSongId) {
  // Handle state transition immediately to prevent race conditions with updateDisplay
  if (currentDisplayState != DISPLAY_PLAYBACK) {
      currentDisplayState = DISPLAY_PLAYBACK;
      lastDisplayState = DISPLAY_PLAYBACK; // Sync state to prevent updateDisplay from clearing screen
      logoDrawn = false;
      tft.fillScreen(BACKGROUND_COLOR);
      lastDisplayedSongIdForCoverArt = ""; // Force redraw of art
  }
  
  tft.setTextColor(TEXT_COLOR);

  bool songHasChanged = (currentSongId != lastDisplayedSongIdForCoverArt);

  if (songHasChanged) {
      lastDisplayedSongIdForCoverArt = currentSongId; // Update for next time
      // Clear the area *before* deciding to draw new art or placeholder
      // This ensures if the new song has NO art, the old art is gone.
      clearCoverArtArea(); 

      if (hasCoverArt) {
          // It's assumed that by this point, the correct /cover.jpg is already on SPIFFS
          // if hasCoverArt is true and songHasChanged is true.
          showCoverArtFromSPIFFS();
      } else {
          // If no cover art for the new song, draw a placeholder (area already cleared)
          tft.fillRect(COVER_ART_X_POS, COVER_ART_Y_POS, COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, 0x2124); // Dark placeholder
      }
  } else if (hasCoverArt && !LittleFS.exists("/cover.jpg")) {
      // This case handles if the song is the same, cover art was expected (hasCoverArt=true), 
      // but the file is missing (e.g. first load before image ready, or SPIFFS issue).
      // Ensure area is clear and draw placeholder.
      clearCoverArtArea();
      tft.fillRect(COVER_ART_X_POS, COVER_ART_Y_POS, COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, 0x2124);
  }
  // If songHasChanged is false and hasCoverArt is true, and /cover.jpg exists, we assume the correct art is already displayed and do nothing to it.

  // --- Title Handling --- 
  tft.setTextSize(2); 
  tft.setTextWrap(false); 
  int16_t w_title = tft.textWidth(title);

  // Clear title area (using your wider clearing)
  tft.fillRect(SCROLL_AREA_X_START_VAL - 10, TITLE_TEXT_Y, SCROLL_AREA_WIDTH_VAL + 20, ACTUAL_TITLE_FONT_HEIGHT, BACKGROUND_COLOR);

  if (w_title > SCROLL_AREA_WIDTH_VAL) { // Title is too long
      if (title != currentScrollingTitle || !titleRequiresScrolling) {
          currentScrollingTitle = title;
          titleTextWidthVal = w_title;
          titleScrollPixelOffset = 0;
          lastTitleScrollTime = millis();
      }
      titleRequiresScrolling = true;
      // Actual scroll drawing is in handleTitleScroll()
  } else { // Title fits statically
      if (titleSpriteCreated) {
        titleSprite.deleteSprite();
        titleSpriteCreated = false;
      }
      titleRequiresScrolling = false;
      currentScrollingTitle = "";
      tft.setTextColor(TEXT_COLOR);
      int16_t static_title_x = SCROLL_AREA_X_START_VAL + (SCROLL_AREA_WIDTH_VAL - w_title) / 2;
      tft.setCursor(static_title_x, TITLE_TEXT_Y);
      tft.print(title);
  }
  
  // --- Artist Name --- 
  // Ensure artist area is cleared before drawing, in case new artist name is shorter than old.
  // Calculate artist text bounds first to clear precisely.
  tft.setTextSize(1);
  // setTextWrap(false) is still in effect. If artist name can be very long and needs to wrap, add setTextWrap(true) here.
  int16_t w_artist = tft.textWidth(artist);
  int16_t h_artist = tft.fontHeight();
  // Clear artist text area: From PADDING to DISPLAY_WIDTH - PADDING. Y is ARTIST_TEXT_Y. Height approx ACTUAL_TITLE_FONT_HEIGHT/2 for text size 1.
  tft.fillRect(PADDING, ARTIST_TEXT_Y, DISPLAY_WIDTH - (2 * PADDING), h_artist + 2, BACKGROUND_COLOR); 
  int16_t artist_x = (DISPLAY_WIDTH - w_artist) / 2;
  tft.setCursor(max((int16_t)PADDING, artist_x), ARTIST_TEXT_Y);
  tft.println(artist); // println might add a newline; if only one line is desired, use print.

  // --- Bottom Area: Progress Bar & Time ---
  // Progress bar and time already handle their own clearing/drawing, so no major changes needed here for partial update.
  tft.setTextSize(1);
  int progressBarWidth = DISPLAY_WIDTH - (2 * PADDING); // Full width
  int progressBarX = PADDING; 
  
  // Progress Bar Background
  tft.fillRect(progressBarX, PROGRESS_BAR_Y, progressBarWidth, PROGRESS_BAR_HEIGHT, PROGRESS_BG_COLOR);
  // Progress Bar Foreground
  if (durationMs > 0 && progressMs <= durationMs) {
    int progressWidth = map(progressMs, 0, durationMs, 0, progressBarWidth);
    tft.fillRect(progressBarX, PROGRESS_BAR_Y, progressWidth, PROGRESS_BAR_HEIGHT, PROGRESS_FG_COLOR);
  }
  
  // Time Elapsed Text (Left)
  char timeStr[12];
  sprintf(timeStr, "%d:%02d", progressMs / 60000, (progressMs % 60000) / 1000);
  int16_t w_time = tft.textWidth(timeStr);
  int16_t h_time = tft.fontHeight();
  
  // Clear area for left time
  tft.fillRect(PADDING, TIME_TEXT_Y, 60, h_time, BACKGROUND_COLOR);
  
  tft.setCursor(PADDING, TIME_TEXT_Y);
  tft.setTextColor(TEXT_COLOR, BACKGROUND_COLOR);
  tft.print(timeStr);
  
  // Total Time Text (Right)
  sprintf(timeStr, "%d:%02d", durationMs / 60000, (durationMs % 60000) / 1000);
  w_time = tft.textWidth(timeStr);
  
  // Clear area for right time
  tft.fillRect(DISPLAY_WIDTH - PADDING - 60, TIME_TEXT_Y, 60, h_time, BACKGROUND_COLOR);
  
  tft.setCursor(DISPLAY_WIDTH - PADDING - w_time, TIME_TEXT_Y);
  tft.setTextColor(TEXT_COLOR, BACKGROUND_COLOR);
  tft.print(timeStr);

  // --- Liked Icon (Top Right) ---
  // Clear the area first - use a slightly larger box to ensure full erasure
  tft.fillRect(LIKE_ICON_X - 2, LIKE_ICON_Y - 2, 28, 28, BACKGROUND_COLOR);
  
  if (isLiked) {
     drawHeart(LIKE_ICON_X, LIKE_ICON_Y, 24, 24, HEART_COLOR);
  }
  // Volume bar is drawn by showVolumeLevel()
}

// Partial update: redraw only the progress bar and elapsed-time text.
// Called once per second from loop() with a locally extrapolated position so
// the bar keeps moving between polls (and during a 429 backoff) without a
// full showPlaybackInfo() repaint.
void updateProgressTick(int progressMs, int durationMs) {
  if (currentDisplayState != DISPLAY_PLAYBACK) return;

  int progressBarWidth = DISPLAY_WIDTH - (2 * PADDING);
  int progressBarX = PADDING;

  tft.fillRect(progressBarX, PROGRESS_BAR_Y, progressBarWidth, PROGRESS_BAR_HEIGHT, PROGRESS_BG_COLOR);
  if (durationMs > 0 && progressMs <= durationMs) {
    int progressWidth = map(progressMs, 0, durationMs, 0, progressBarWidth);
    tft.fillRect(progressBarX, PROGRESS_BAR_Y, progressWidth, PROGRESS_BAR_HEIGHT, PROGRESS_FG_COLOR);
  }

  tft.setTextSize(1);
  char timeStr[12];
  sprintf(timeStr, "%d:%02d", progressMs / 60000, (progressMs % 60000) / 1000);
  int16_t h_time = tft.fontHeight();
  tft.fillRect(PADDING, TIME_TEXT_Y, 60, h_time, BACKGROUND_COLOR);
  tft.setCursor(PADDING, TIME_TEXT_Y);
  tft.setTextColor(TEXT_COLOR, BACKGROUND_COLOR);
  tft.print(timeStr);
}

// Rate-limit notice: small amber line centered between the elapsed/total
// time texts. Redrawn ~1 Hz by loop() while Spotify rate-limits the player
// endpoints; cleared when the gate lifts.
void showRateLimitNotice(int secondsLeft) {
  char msg[28];
  snprintf(msg, sizeof(msg), "rate limited - %ds", secondsLeft);
  showPlaybackNotice(msg);
}

void showPlaybackNotice(const char* msg) {
  if (currentDisplayState != DISPLAY_PLAYBACK) return;

  tft.setTextSize(1);

  int areaX = PADDING + 60; // between the two 60 px time fields
  int areaW = DISPLAY_WIDTH - 2 * (PADDING + 60);
  tft.fillRect(areaX, TIME_TEXT_Y, areaW, tft.fontHeight(), BACKGROUND_COLOR);

  int16_t w = tft.textWidth(msg);
  tft.setCursor((DISPLAY_WIDTH - w) / 2, TIME_TEXT_Y);
  tft.setTextColor(0xFD20, BACKGROUND_COLOR); // amber
  tft.print(msg);
  tft.setTextColor(TEXT_COLOR, BACKGROUND_COLOR);
}

void clearRateLimitNotice() {
  clearPlaybackNotice();
}

void clearPlaybackNotice() {
  if (currentDisplayState != DISPLAY_PLAYBACK) return;
  tft.setTextSize(1);
  int areaX = PADDING + 60;
  int areaW = DISPLAY_WIDTH - 2 * (PADDING + 60);
  tft.fillRect(areaX, TIME_TEXT_Y, areaW, tft.fontHeight(), BACKGROUND_COLOR);
}

void showVolumeLevel(int volume) {
  // Volume bar removed
}

// Leave the display the way the playback screens expect it.
static void restoreTextDefaults() {
  tft.setFont(&fonts::Font0);
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TEXT_COLOR);
}

// One centred status line on an otherwise empty screen (same font as the setup screens).
void showConnectingStatus(const char* message) {
  // Handle state transition
  if (currentDisplayState != DISPLAY_CONNECTING) {
      currentDisplayState = DISPLAY_CONNECTING;
      lastDisplayState = DISPLAY_CONNECTING; // Sync state
      logoDrawn = false;
      tft.fillScreen(BACKGROUND_COLOR);
  }

  tft.setFont(&fonts::DejaVu18);
  tft.setTextSize(1);
  int h = tft.fontHeight();
  int y = (DISPLAY_HEIGHT - h) / 2;
  tft.fillRect(0, y - 2, DISPLAY_WIDTH, h + 4, BACKGROUND_COLOR);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_TEXT);
  tft.drawString(message, DISPLAY_WIDTH / 2, y);
  restoreTextDefaults();
}

void showAccountProblem(const char* title, const char* details) {
  // Same state as the connecting screen: the next playback update repaints
  // the full playback screen once the problem is fixed.
  currentDisplayState = DISPLAY_CONNECTING;
  lastDisplayState = DISPLAY_CONNECTING;
  logoDrawn = false;
  tft.fillScreen(BACKGROUND_COLOR);

  // Same header as the setup screens: title top left, amber because it needs attention
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  tft.setFont(&fonts::DejaVu18);
  tft.setTextColor(C_YELLOW);
  tft.drawString(title, 12, 12);
  tft.fillRect(12, 40, DISPLAY_WIDTH - 24, 1, C_PANEL);

  // One line per '\n'. Lines too wide for the normal size drop to the small one.
  tft.setTextColor(C_TEXT);
  int y = 56;
  const char* p = details;
  char line[64];
  while (p && *p) {
    const char* nl = strchr(p, '\n');
    size_t len = nl ? (size_t)(nl - p) : strlen(p);
    if (len >= sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, p, len);
    line[len] = '\0';
    tft.setFont(&fonts::DejaVu12);
    if (tft.textWidth(line) > DISPLAY_WIDTH - 24) tft.setFont(&fonts::DejaVu9);
    tft.drawString(line, 12, y);
    y += 18;
    p = nl ? nl + 1 : nullptr;
  }
  restoreTextDefaults();
}

void setDisplayState(DisplayState state) {
  if (currentDisplayState != state) {
    currentDisplayState = state;
    logoDrawn = false;
  }
}

DisplayState getDisplayState() {
  return currentDisplayState;
}

void clearCoverArtArea() {
  tft.fillRect(COVER_ART_X_POS, COVER_ART_Y_POS, COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, BACKGROUND_COLOR);
}

void showCoverArtFromSPIFFS() {
  if (LittleFS.exists("/cover.jpg")) {
    int16_t draw_x = COVER_ART_X_POS;
    int16_t draw_y = COVER_ART_Y_POS;
    
    // Open file and read into buffer for LovyanGFX
    File file = LittleFS.open("/cover.jpg", "r");
    if (file) {
      size_t fileSize = file.size();
      uint8_t* jpgBuffer = (uint8_t*)malloc(fileSize);
      
      if (jpgBuffer) {
        file.read(jpgBuffer, fileSize);
        file.close();
        
        // Draw JPEG from buffer with scaling to fit within COVER_ART_DISPLAY_SIZE
        tft.drawJpg(jpgBuffer, fileSize, draw_x, draw_y, 
                    COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, 
                    0, 0, 0.5f, 0.5f);
        
        free(jpgBuffer);
      } else {
        file.close();
        tft.fillRect(COVER_ART_X_POS, COVER_ART_Y_POS, COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, 0x2124);
      }
    } else {
      tft.fillRect(COVER_ART_X_POS, COVER_ART_Y_POS, COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, 0x2124);
    }
  } else {
    tft.fillRect(COVER_ART_X_POS, COVER_ART_Y_POS, COVER_ART_DISPLAY_SIZE, COVER_ART_DISPLAY_SIZE, 0x2124);
  }
}

// Old showCoverArt and updateCoverArt that took pixel data are removed/commented out.

// The following function is no longer needed as cover art is drawn from SPIFFS.
// Remove the entire function block below.
/*
void updateCoverArt(const uint16_t* imageData, int width, int height) {
  if (currentDisplayState == DISPLAY_PLAYBACK) {
    if (LittleFS.exists("/cover.jpg")) { // Check if new art is presumably on SPIFFS
        showCoverArtFromSPIFFS();
    } else {
        clearCoverArtArea(); 
    }
  }
}
*/

// The following function is no longer needed as cover art is drawn from SPIFFS.
// Remove the entire function block below.
/*
void showCoverArt(const uint16_t* imageData, int width, int height) {
  if (imageData == nullptr || width <= 0 || height <= 0) { // Basic validation
    Serial.println("Invalid cover art data or dimensions for showCoverArt");
    // Optionally, draw a placeholder or clear the area
    clearCoverArtArea(); 
    return;
  }

  // Clear the cover art area (optional, might be part of a larger screen clear)
  // clearCoverArtArea(); 

  // Calculate position to center the image if its dimensions are less than COVER_ART_SIZE
  // Or use fixed position if COVER_ART_X, COVER_ART_Y define top-left of where art should be drawn
  int x_pos = COVER_ART_X;
  int y_pos = COVER_ART_Y;
  if (width < COVER_ART_SIZE) {
      x_pos += (COVER_ART_SIZE - width) / 2;
  }
  if (height < COVER_ART_SIZE) {
      y_pos += (COVER_ART_SIZE - height) / 2;
  }

  // Draw the image directly using drawRGBBitmap (compatible with TFT_eSPI)
  // tft.drawRGBBitmap(x_pos, y_pos, imageData, width, height); // This line caused an error as drawRGBBitmap is not in TFT_eSPI
   tft.pushImage(x_pos, y_pos, width, height, imageData); // Corrected to use pushImage
}
*/

// --- New Function: Handle Title Scrolling ---
void handleTitleScroll() {
  if (!titleRequiresScrolling) return;

  if (millis() - lastTitleScrollTime >= TITLE_SCROLL_DELAY_MS) {
    lastTitleScrollTime = millis();

    if (!titleSpriteCreated) {
      titleSprite.createSprite(SCROLL_AREA_WIDTH_VAL, ACTUAL_TITLE_FONT_HEIGHT);
      titleSpriteCreated = true;
    }

    titleSprite.fillSprite(BACKGROUND_COLOR);
    titleSprite.setTextWrap(false);
    titleSprite.setTextSize(2);
    titleSprite.setTextColor(TEXT_COLOR);
    titleSprite.setCursor(-titleScrollPixelOffset, 0);
    titleSprite.print(currentScrollingTitle);

    titleSprite.pushSprite(SCROLL_AREA_X_START_VAL, TITLE_TEXT_Y);

    // Update the scroll offset
    titleScrollPixelOffset += TITLE_SCROLL_PIXELS_PER_STEP;

    // If the text has scrolled completely off the left side (i.e., offset > text width),
    // reset its position to start from the left edge again.
    if (titleScrollPixelOffset > titleTextWidthVal) {
      titleScrollPixelOffset = 0; // Reset to start from the left edge of the scroll area.
    }
  }
}
// --- End New Function --- 

// ======================================
// Menu Screen
// ======================================

// Layout constants shared by menu functions (file-scope so flash helper can use them)
static const int MENU_HEADER_H = 30;
static const int MENU_ITEM_H   = 42;
static const int MENU_VISIBLE  = 5;

// Cached menu state so menuFlashConfirm can redraw without extra arguments
static std::vector<String> menuCachedItems;
static int menuCachedScrollOffset = 0;

static void drawMenuRow(int row, int idx, bool isSelected) {
  int y = MENU_HEADER_H + row * MENU_ITEM_H;

  tft.fillRect(0, y, DISPLAY_WIDTH, MENU_ITEM_H - 1,
               isSelected ? MENU_SELECTED_COLOR : BACKGROUND_COLOR);

  tft.setTextSize(2);
  tft.setTextColor(isSelected ? MENU_SELECTED_TEXT : TEXT_COLOR);

  String label = menuCachedItems[idx];
  while (label.length() > 1 && tft.textWidth(label.c_str()) > DISPLAY_WIDTH - 2 * PADDING) {
    label = label.substring(0, label.length() - 1);
  }
  tft.setCursor(PADDING, y + (MENU_ITEM_H - 16) / 2);
  tft.print(label);
}

void showMenuScreen(const char* title, const std::vector<String>& items, int selectedIndex) {
  currentDisplayState = DISPLAY_MENU;
  lastDisplayState    = DISPLAY_MENU;

  // Cache items for use by menuFlashConfirm
  menuCachedItems = items;

  // Compute scroll offset so selected item is always visible
  menuCachedScrollOffset = 0;
  if (selectedIndex >= MENU_VISIBLE) {
    menuCachedScrollOffset = selectedIndex - MENU_VISIBLE + 1;
  }

  // Batch all SPI writes into one transaction — eliminates flicker on encoder ticks
  tft.startWrite();

  tft.fillScreen(BACKGROUND_COLOR);

  // --- Header bar ---
  tft.fillRect(0, 0, DISPLAY_WIDTH, MENU_HEADER_H, MENU_HEADER_COLOR);
  tft.drawFastHLine(0, MENU_HEADER_H - 1, DISPLAY_WIDTH, MENU_HEADER_BORDER);
  tft.setTextColor(TEXT_COLOR);
  tft.setTextSize(2);
  int16_t titleW = tft.textWidth(title);
  tft.setCursor((DISPLAY_WIDTH - titleW) / 2, 7);
  tft.print(title);

  // --- Item list ---
  if (items.empty()) {
    tft.setTextColor(MENU_EMPTY_COLOR);
    tft.setTextSize(1);
    const char* msg = "No profiles stored";
    int16_t w = tft.textWidth(msg);
    tft.setCursor((DISPLAY_WIDTH - w) / 2, DISPLAY_HEIGHT / 2);
    tft.print(msg);
    tft.endWrite();
    return;
  }

  for (int row = 0; row < MENU_VISIBLE; row++) {
    int idx = row + menuCachedScrollOffset;
    if (idx >= (int)items.size()) break;
    drawMenuRow(row, idx, idx == selectedIndex);
  }

  // Scroll indicator: thin bar on the right edge when list overflows
  if ((int)items.size() > MENU_VISIBLE) {
    int trackH  = DISPLAY_HEIGHT - MENU_HEADER_H;
    int thumbH  = max(8, trackH * MENU_VISIBLE / (int)items.size());
    int thumbY  = MENU_HEADER_H + trackH * menuCachedScrollOffset / (int)items.size();
    tft.fillRect(DISPLAY_WIDTH - 4, MENU_HEADER_H, 4, trackH, PROGRESS_BG_COLOR);
    tft.fillRect(DISPLAY_WIDTH - 4, thumbY, 4, thumbH, TEXT_COLOR);
  }

  tft.endWrite();
}

void menuFlashConfirm(int selectedIndex) {
  int row = selectedIndex - menuCachedScrollOffset;
  if (row < 0 || row >= MENU_VISIBLE) return;

  int y = MENU_HEADER_H + row * MENU_ITEM_H;

  // Flash: invert the row (black text on white) briefly
  tft.startWrite();
  tft.fillRect(0, y, DISPLAY_WIDTH, MENU_ITEM_H - 1, TEXT_COLOR);
  tft.setTextSize(2);
  tft.setTextColor(BACKGROUND_COLOR);
  String label = menuCachedItems[selectedIndex];
  while (label.length() > 1 && tft.textWidth(label.c_str()) > DISPLAY_WIDTH - 2 * PADDING) {
    label = label.substring(0, label.length() - 1);
  }
  tft.setCursor(PADDING, y + (MENU_ITEM_H - 16) / 2);
  tft.print(label);
  tft.endWrite();

  delay(120);

  // Restore normal selected appearance
  tft.startWrite();
  drawMenuRow(row, selectedIndex, true);
  tft.endWrite();
}

// ======================================
// Backlight Control Functions
// ======================================

void setBacklightOn() {
  tft.setBrightness(255);
}

void setBacklightOff() {
  tft.setBrightness(0);
}

void setBacklightBrightness(uint8_t brightness) {
  tft.setBrightness(brightness);
}

void setDisplaySleep() {
  // Turn off display to save power
  tft.sleep();
  setBacklightOff();
}

void setDisplayWake() {
  // Wake up display
  tft.wakeup();
  setBacklightOn();
  // Refresh the current display state
  logoDrawn = false;
  tft.fillScreen(BACKGROUND_COLOR);
}

void testBacklightPin() {
  Serial.println("Testing backlight...");
  for (int i = 0; i < 3; i++) {
    setBacklightBrightness(255);
    delay(500);
    setBacklightBrightness(0);
    delay(500);
  }
  setBacklightBrightness(128); // Set to 50% after test
} 