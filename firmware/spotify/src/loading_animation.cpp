/*
 * Loading Animation Implementation
 * 
 * Simple startup animation: gear pops out of toaster once, then stays static
 */

#include "loading_animation.h"
#include "assets.h"
#include "display_manager.h"

// Animation state
static LGFX* tftDisplay = nullptr;
static LGFX_Sprite* toasterSprite = nullptr;
static LGFX_Sprite* gearSprite = nullptr;
static LGFX_Sprite* messageSprite = nullptr;
static AnimationState currentAnimState = ANIM_STOPPED;
static String currentMessage = "";
static bool animationPlayed = false; // Track if startup animation already played

// Scrolling text state
static int16_t messageScrollOffset = 0;
static unsigned long lastMessageScrollTime = 0;
static bool messageNeedsScrolling = false;
static int16_t messageTextWidth = 0;
static unsigned long messagePauseUntil = 0; // non-blocking pause between scroll cycles

// Display dimensions
#define DISPLAY_WIDTH 320
#define DISPLAY_HEIGHT 240

// Positioning
#define GEAR_FINAL_Y_OFFSET -50    // Final position of gear (above toaster)
#define TOASTER_Y_OFFSET 10

// Message display parameters
#define MESSAGE_Y_POS (DISPLAY_HEIGHT - 35)
#define MESSAGE_FONT_SIZE 2
#define MESSAGE_PADDING 10
#define MESSAGE_MAX_WIDTH (DISPLAY_WIDTH - (2 * MESSAGE_PADDING))
#define MESSAGE_SCROLL_SPEED 2
#define MESSAGE_SCROLL_DELAY_MS 50
#define MESSAGE_SCROLL_PAUSE_MS 2000

// Pop-out animation parameters
#define POP_ANIMATION_FRAMES 50       // Number of frames for gear to pop out (increased for slower, smoother animation)
#define POP_ANIMATION_DELAY_MS 60     // Delay between frames (milliseconds, increased for slower movement)

// Initialize animation system
void initLoadingAnimation(LGFX* display) {
  tftDisplay = display;
  
  // Create toaster sprite
  toasterSprite = new LGFX_Sprite(tftDisplay);
  toasterSprite->setColorDepth(1);
  toasterSprite->createSprite(TOASTER_WIDTH, TOASTER_HEIGHT);
  toasterSprite->fillSprite(0);
  toasterSprite->drawBitmap(0, 0, image_toaster_high_res_1_bits, TOASTER_WIDTH, TOASTER_HEIGHT, 0xFFFF);
  
  // Create gear sprite
  gearSprite = new LGFX_Sprite(tftDisplay);
  gearSprite->setColorDepth(1);
  gearSprite->createSprite(GEAR_WIDTH, GEAR_HEIGHT);
  gearSprite->fillSprite(0);
  gearSprite->drawBitmap(0, 0, image_gear_high_res_bits, GEAR_WIDTH, GEAR_HEIGHT, 0xFFFF);
  
  // Create message sprite
  messageSprite = new LGFX_Sprite(tftDisplay);
  messageSprite->setColorDepth(16);
  messageSprite->createSprite(MESSAGE_MAX_WIDTH, 30);
  
  Serial.println("Loading animation initialized (simple pop-out)");
}

// Helper function to draw message text (with scrolling support)
void drawMessage(const char* message) {
  if (!tftDisplay || !messageSprite || !message || strlen(message) == 0) return;
  
  tftDisplay->setTextSize(MESSAGE_FONT_SIZE);
  int16_t textWidth = tftDisplay->textWidth(message);
  
  // Clear message area on screen
  tftDisplay->fillRect(MESSAGE_PADDING, MESSAGE_Y_POS - 5, 
                       MESSAGE_MAX_WIDTH, 
                       30, 
                       ANIMATION_BG_COLOR);
  
  // Check if message needs scrolling
  if (textWidth > MESSAGE_MAX_WIDTH) {
    // Message is too long - enable scrolling
    messageNeedsScrolling = true;
    messageTextWidth = textWidth;
    messageScrollOffset = 0;
    messagePauseUntil = 0;
    lastMessageScrollTime = millis();
    
    // Draw initial position using sprite
    messageSprite->fillSprite(ANIMATION_BG_COLOR);
    messageSprite->setTextSize(MESSAGE_FONT_SIZE);
    messageSprite->setTextColor(0xFFFF);
    messageSprite->setTextWrap(false);
    messageSprite->setCursor(0, 5);
    messageSprite->print(message);
    messageSprite->pushSprite(tftDisplay, MESSAGE_PADDING, MESSAGE_Y_POS - 5);
  } else {
    // Message fits - center it and disable scrolling
    messageNeedsScrolling = false;
    int16_t textX = (MESSAGE_MAX_WIDTH - textWidth) / 2;
    
    // Draw centered text on sprite
    messageSprite->fillSprite(ANIMATION_BG_COLOR);
    messageSprite->setTextSize(MESSAGE_FONT_SIZE);
    messageSprite->setTextColor(0xFFFF);
    messageSprite->setTextWrap(false);
    messageSprite->setCursor(textX, 5);
    messageSprite->print(message);
    messageSprite->pushSprite(tftDisplay, MESSAGE_PADDING, MESSAGE_Y_POS - 5);
  }
}

// Helper function to update scrolling message
void updateMessageScroll() {
  if (!messageNeedsScrolling || currentMessage.length() == 0 || !messageSprite) return;
  
  unsigned long now = millis();

  // Non-blocking pause between scroll cycles — a delay() here used to freeze
  // buttons and the web server on Core 1 for 2 s at a time.
  if ((long)(now - messagePauseUntil) < 0) return;

  // Check if it's time to scroll
  if (now - lastMessageScrollTime >= MESSAGE_SCROLL_DELAY_MS) {
    lastMessageScrollTime = now;
    
    // Draw text on sprite (perfect clipping, no overflow)
    messageSprite->fillSprite(ANIMATION_BG_COLOR); // Clear sprite
    messageSprite->setTextSize(MESSAGE_FONT_SIZE);
    messageSprite->setTextColor(0xFFFF);
    messageSprite->setTextWrap(false);
    
    // Calculate position (scroll from right to left)
    int16_t textX = -messageScrollOffset;
    
    // Draw message at scrolled position on sprite
    messageSprite->setCursor(textX, 5);
    messageSprite->print(currentMessage.c_str());
    
    // Push sprite to display (perfectly clipped, no overflow possible)
    messageSprite->pushSprite(tftDisplay, MESSAGE_PADDING, MESSAGE_Y_POS - 5);
    
    // Update scroll offset
    messageScrollOffset += MESSAGE_SCROLL_SPEED;
    
    // Reset scroll when the END of the message has fully scrolled into view
    // This happens when: scroll_offset >= (text_width - sprite_width)
    // At this point, the last character is at the right edge of the sprite
    if (messageScrollOffset >= (messageTextWidth - MESSAGE_MAX_WIDTH)) {
      messageScrollOffset = 0;  // Start from beginning again
      messagePauseUntil = now + MESSAGE_SCROLL_PAUSE_MS;  // Pause before restarting (non-blocking)
    }
  }
}

// Start the loading animation
void startLoadingAnimation(AnimationState state, const char* message) {
  if (!tftDisplay) {
    Serial.println("Error: Display not initialized for animation");
    return;
  }
  
  currentAnimState = state;

  if (message) {
    currentMessage = String(message);
  } else {
    currentMessage = "";
  }

  // Recreate sprites if stopLoadingAnimation() previously deleted them
  if (!toasterSprite) {
    toasterSprite = new LGFX_Sprite(tftDisplay);
    toasterSprite->setColorDepth(1);
    toasterSprite->createSprite(TOASTER_WIDTH, TOASTER_HEIGHT);
    toasterSprite->fillSprite(0);
    toasterSprite->drawBitmap(0, 0, image_toaster_high_res_1_bits, TOASTER_WIDTH, TOASTER_HEIGHT, 0xFFFF);
  }
  if (!gearSprite) {
    gearSprite = new LGFX_Sprite(tftDisplay);
    gearSprite->setColorDepth(1);
    gearSprite->createSprite(GEAR_WIDTH, GEAR_HEIGHT);
    gearSprite->fillSprite(0);
    gearSprite->drawBitmap(0, 0, image_gear_high_res_bits, GEAR_WIDTH, GEAR_HEIGHT, 0xFFFF);
  }
  if (!messageSprite) {
    messageSprite = new LGFX_Sprite(tftDisplay);
    messageSprite->setColorDepth(16);
    messageSprite->createSprite(MESSAGE_MAX_WIDTH, 30);
  }

  // Clear screen
  tftDisplay->fillScreen(ANIMATION_BG_COLOR);
  
  // Turn on backlight at full brightness for the animation
  setBacklightOn();
  
  // Calculate final positions
  int toasterX = (DISPLAY_WIDTH - TOASTER_WIDTH) / 2;
  int toasterY = (DISPLAY_HEIGHT - TOASTER_HEIGHT) / 2 + TOASTER_Y_OFFSET;
  int gearCenterX = DISPLAY_WIDTH / 2;
  int gearFinalCenterY = (DISPLAY_HEIGHT / 2) + GEAR_FINAL_Y_OFFSET;
  int gearFinalX = gearCenterX - (GEAR_WIDTH / 2);
  int gearFinalY = gearFinalCenterY - (GEAR_HEIGHT / 2);
  
  // Play pop-out animation only on first startup
  if (!animationPlayed && gearSprite && toasterSprite) {
    // Draw toaster first (it stays in place)
    toasterSprite->pushSprite(tftDisplay, toasterX, toasterY);
    
    // Set clipping region to only show gear above the toaster
    // This masks the gear so it only appears when emerging from the top
    tftDisplay->setClipRect(0, 0, DISPLAY_WIDTH, toasterY);
    
    // Animate gear popping out from toaster
    // Start position: inside toaster (below visible area)
    int gearStartY = toasterY + TOASTER_HEIGHT; // Start below toaster
    
    for (int frame = 0; frame <= POP_ANIMATION_FRAMES; frame++) {
      // Calculate current Y position (ease-out effect)
      // We calculate distance from FINAL position to avoid integer truncation issues near the end
      // causing a 1-pixel jump (holding the penultimate pixel too long).
      // Logic: Start at bottom, move UP to FinalY.
      float progress = (float)frame / POP_ANIMATION_FRAMES;
      float remainingFactor = pow(1.0 - progress, 3); // Cubic part
      
      // Calculate offset from the final position (positive value reducing to 0)
      int offsetFromTarget = (int)((gearStartY - gearFinalY) * remainingFactor);
      int currentGearY = gearFinalY + offsetFromTarget;
      
      // Clear previous gear position
      if (frame > 0) {
        float prevProgress = (float)(frame - 1) / POP_ANIMATION_FRAMES;
        float prevRemainingFactor = pow(1.0 - prevProgress, 3);
        int prevOffsetFromTarget = (int)((gearStartY - gearFinalY) * prevRemainingFactor);
        int prevGearY = gearFinalY + prevOffsetFromTarget;
        
        // Clear the previous gear position (only the visible part above toaster due to clip rect)
        tftDisplay->fillRect(gearFinalX, prevGearY, GEAR_WIDTH, GEAR_HEIGHT, ANIMATION_BG_COLOR);
      }
      
      // Draw gear at current position (clipping will hide any part below toasterY)
      gearSprite->pushSprite(tftDisplay, gearFinalX, currentGearY);
      
      delay(POP_ANIMATION_DELAY_MS);
    }
    
    // Clear clipping region
    tftDisplay->clearClipRect();
    
    animationPlayed = true;
  } else {
    // Just draw static sprites (no animation)
    // Draw gear first, then toaster on top to mask any overlap
    if (gearSprite) {
      gearSprite->pushSprite(tftDisplay, gearFinalX, gearFinalY);
    }
    if (toasterSprite) {
      toasterSprite->pushSprite(tftDisplay, toasterX, toasterY);
    }
  }
  
  // Draw initial message if provided
  if (message && strlen(message) > 0) {
    drawMessage(message);
  }
  
  Serial.println("Loading animation started (static display)");
}

// Update animation (now just handles message scrolling)
void updateLoadingAnimation() {
  if (currentAnimState == ANIM_STOPPED || !tftDisplay) {
    return;
  }
  
  // Update scrolling message if needed
  updateMessageScroll();
}

// Stop the animation
void stopLoadingAnimation() {
  currentAnimState = ANIM_STOPPED;
  currentMessage = "";
  messageNeedsScrolling = false;
  messageScrollOffset = 0;
  
  // Clean up sprites
  if (messageSprite) {
    messageSprite->deleteSprite();
    delete messageSprite;
    messageSprite = nullptr;
  }
  
  if (toasterSprite) {
    toasterSprite->deleteSprite();
    delete toasterSprite;
    toasterSprite = nullptr;
  }
  
  if (gearSprite) {
    gearSprite->deleteSprite();
    delete gearSprite;
    gearSprite = nullptr;
  }
  
  // Clear screen
  if (tftDisplay) {
    tftDisplay->fillScreen(ANIMATION_BG_COLOR);
  }
  
  Serial.println("Loading animation stopped");
}

// Check if animation is running
bool isAnimationRunning() {
  return currentAnimState != ANIM_STOPPED;
}

// Update message without restarting animation
void updateAnimationMessage(const char* message) {
  if (!tftDisplay || currentAnimState == ANIM_STOPPED) return;
  
  currentMessage = String(message);
  messageScrollOffset = 0;  // Reset scroll position for new message
  lastMessageScrollTime = millis();
  drawMessage(message);
}

// Alias function for clarity
void updateLoadingMessage(const char* message) {
  updateAnimationMessage(message);
}

// Show IP address screen with QR code for authentication
void showIPAddressScreen(const char* ipAddress, const char* headline) {
  if (!tftDisplay) {
    Serial.println("Error: Display not initialized");
    return;
  }
  
  // Stop any running animation first
  if (currentAnimState != ANIM_STOPPED) {
    stopLoadingAnimation();
  }
  
  // Clear screen with black background
  tftDisplay->fillScreen(0x0000);
  
  // Build the URL for QR code
  String url = "https://" + String(ipAddress);
  
  // Calculate QR code size and position (centered)
  int qrSize = 180;  // QR code size in pixels (increased from 120)
  int qrX = (DISPLAY_WIDTH - qrSize) / 2;
  int qrY = 20;  // Position from top (moved up slightly)
  
  // Set color to white for inverted QR code (white modules on black background)
  tftDisplay->setColor(0x0000);
  
  // Draw QR code using LovyanGFX built-in function
  tftDisplay->qrcode(url.c_str(), qrX, qrY, qrSize, 6);  // version 6 for URL

  
  // Draw title text above QR code
  tftDisplay->setTextSize(2);
  tftDisplay->setTextColor(0xFFFF);  // White text
  tftDisplay->setTextDatum(TC_DATUM);  // Top center alignment
  if (strcmp(headline, "Scan QR Code") != 0) {
    tftDisplay->setTextColor(0xFD20);  // amber: something needs attention
  }
  tftDisplay->drawString(headline, DISPLAY_WIDTH / 2, 5);
  tftDisplay->setTextColor(0xFFFF);
  
  // Draw IP address below QR code
  tftDisplay->setTextSize(2);  // Smaller text (reduced from 2)
  tftDisplay->setTextDatum(TC_DATUM);
  int ipY = qrY + qrSize - 0;  // Closer to QR code
  tftDisplay->drawString("Or Visit:", DISPLAY_WIDTH / 2, ipY);
  
  // Draw the IP address (smaller text)
  tftDisplay->setTextSize(2);  // Reduced from 3
  tftDisplay->setTextColor(0xFFFF);  // White for IP
  tftDisplay->setTextDatum(TC_DATUM);
  tftDisplay->drawString(ipAddress, DISPLAY_WIDTH / 2, ipY + 20);
  
  // // Draw instruction at bottom
  // tftDisplay->setTextSize(2);
  // tftDisplay->setTextColor(0xFFFF);
  // tftDisplay->setTextDatum(TC_DATUM);
  // tftDisplay->drawString("To Log In To Spotify", DISPLAY_WIDTH / 2, DISPLAY_HEIGHT - 15);
  
  Serial.println("IP address screen displayed: " + url);
}
