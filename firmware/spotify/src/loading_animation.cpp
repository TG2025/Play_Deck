/*
 * Boot animation and the setup / connecting screens (see loading_animation.h).
 *
 * Animated screens are drawn like the Claude Deck does it: into a full-width band
 * sprite, one band at a time, and pushed, so nothing flickers. The band is 40 rows
 * (26 KB) and only exists while a logo screen is up; this firmware needs its heap
 * for TLS. Screens that don't move are drawn straight to the display.
 */

#include "loading_animation.h"
#include "boot_timeline.h"  // firmware/common: logo art, timeline, layout
#include "ui_style.h"
#include "display_manager.h"
#include "hardware.h"

static LGFX* tft = nullptr;
static LGFX_Sprite* band = nullptr;
static LGFX_Sprite* gearSprite = nullptr;
static const int BAND_H = 40;
static int oy = 0;  // y of the band being drawn

static AnimationState animState = ANIM_STOPPED;
static String message;
static uint32_t lastSpinFrame = 0;

static constexpr lgfx::textdatum_t TL = lgfx::textdatum_t::top_left;
static constexpr lgfx::textdatum_t TC = lgfx::textdatum_t::top_center;

// ---------------------------------------------------------------------------
// Band drawing helpers (screen coordinates; clipped to the current band)
// ---------------------------------------------------------------------------
static bool ensureSprites() {
  if (!tft) return false;
  if (!band) {
    band = new LGFX_Sprite(tft);
    band->setColorDepth(16);
    if (!band->createSprite(DISPLAY_WIDTH, BAND_H)) {
      delete band;
      band = nullptr;
      return false;
    }
  }
  if (!gearSprite) {
    gearSprite = new LGFX_Sprite(band);
    gearSprite->setColorDepth(1);
    gearSprite->createSprite(GEAR_W, GEAR_H);
    gearSprite->fillScreen(0);
    gearSprite->drawBitmap(0, 0, GEAR_BITS, GEAR_W, GEAR_H, 1);
    gearSprite->setPaletteColor(0, (uint16_t)0x0000);
  }
  return true;
}

static void freeSprites() {
  if (gearSprite) { gearSprite->deleteSprite(); delete gearSprite; gearSprite = nullptr; }
  if (band) { band->deleteSprite(); delete band; band = nullptr; }
}

static bool visible(int y, int h) { return y + h > oy && y < oy + BAND_H; }
// Hide everything drawn after this at or below screen row `y` (until clipEnd). A band
// that lies wholly below the line is skipped by the drawing helpers (`clipped`), since
// an empty clip rectangle does not stop every LovyanGFX call.
static bool clipped = false;
static void clipAbove(int y) {
  clipped = y <= oy;
  if (!clipped) band->setClipRect(0, 0, DISPLAY_WIDTH, y - oy);
}
static void clipEnd() {
  clipped = false;
  band->clearClipRect();
}

static void bandText(const char* s, int x, int y, const lgfx::IFont* font, uint16_t fg, lgfx::textdatum_t datum = TC) {
  band->setFont(font);
  if (!visible(y - 4, band->fontHeight() + 8)) return;
  band->setTextDatum(datum);
  band->setTextColor(fg);
  band->drawString(s, x, y - oy);
}

static void drawGear(int cx, int cy, float deg, float zoom, uint16_t color) {
  if (zoom < 0.05f || clipped) return;
  gearSprite->setPaletteColor(1, color);
  gearSprite->pushRotateZoom(band, cx, cy - oy, deg, zoom, zoom, 0);
}

static void drawToaster(int tx) {
  if (visible(LOGO_TY, TOASTER_H)) band->drawBitmap(tx, LOGO_TY - oy, TOASTER_BITS, TOASTER_W, TOASTER_H, C_TEXT);
}

// A lo-fi CD: 15x15 fat pixels, checkered greys with a yellow and a green glint and a
// thin shine. It turns in coarse steps, like a sprite with a handful of frames.
static const int CD_PX = 4, CD_CELLS = 15;
static const int CD_R = CD_PX * CD_CELLS / 2;
static const float CD_STEP = 22.5f;  // degrees per frame of the spin

static void drawCD(int cx, int cy, float r, float deg) {
  if (r < CD_PX || clipped || !visible(cy - CD_R, 2 * CD_R)) return;
  float turn = floorf(deg / CD_STEP) * CD_STEP;
  float rc = r / CD_PX;  // radius in fat pixels; smaller while the disc grows
  const int mid = CD_CELLS / 2;
  for (int j = 0; j < CD_CELLS; j++) {
    int y = cy - CD_R + j * CD_PX;
    if (!visible(y, CD_PX)) continue;
    for (int i = 0; i < CD_CELLS; i++) {
      int dx = i - mid, dy = j - mid;
      float d = sqrtf(dx * dx + dy * dy);
      if (d > rc) continue;
      bool odd = (i + j) & 1;
      uint16_t c;
      if (d < 0.5f) c = C_DISC_HI;          // hub
      else if (d < 1.5f) c = C_BG;          // hole
      else if (d > rc - 0.9f) c = C_DISC_R; // rim
      else {
        float a = fmodf(atan2f(dy, dx) * 180 / PI - turn + 3600000.0f, 180.0f);  // both halves alike
        if (a < 24)       c = odd ? C_DISC_A : C_DISC_HI;
        else if (a < 50)  c = odd ? C_DISC_B : C_DISC;
        else if (a > 104 && a < 118) c = C_DISC_HI;
        else              c = odd ? C_DISC : C_DISC_D;
      }
      band->fillRect(cx - CD_R + i * CD_PX, y - oy, CD_PX, CD_PX, c);
    }
  }
}

// Beamed eighth notes in the same fat pixels, drawn as an outline like the toaster.
static const int NOTE_W = 8, NOTE_H = 8;
static const uint8_t NOTE_BITS[NOTE_H] = {
  0b00111111,
  0b00111111,
  0b00100001,
  0b00100001,
  0b00100001,
  0b01100011,
  0b11100111,
  0b11000110,
};

static bool noteCell(int i, int j) {
  return i >= 0 && j >= 0 && i < NOTE_W && j < NOTE_H && (NOTE_BITS[j] & (0x80 >> i));
}

static void drawNote(int x, int y) {
  const int LINE = CD_PX / 2, N = 2;  // outline width; N outline dots per fat pixel
  if (!visible(y - LINE, NOTE_H * CD_PX + 2 * LINE)) return;
  auto inside = [](int u, int v) { return u >= 0 && v >= 0 && noteCell(u / N, v / N); };
  for (int v = -1; v <= NOTE_H * N; v++) {
    for (int u = -1; u <= NOTE_W * N; u++) {
      if (inside(u, v)) continue;
      bool edge = false;
      for (int k = 0; k < 9 && !edge; k++) edge = inside(u + k % 3 - 1, v + k / 3 - 1);
      if (edge) band->fillRect(x + u * LINE, y + v * LINE - oy, LINE, LINE, C_TEXT);
    }
  }
}

static void glintBurst(int cx, int cy, int r0, int r1, uint16_t c) {
  if (clipped || !visible(cy - r1 - 2, 2 * r1 + 5)) return;
  for (int i = 0; i < 8; i++) {
    float a = i * PI / 4 + PI / 8;
    band->drawWideLine(cx + cosf(a) * r0, cy + sinf(a) * r0 - oy, cx + cosf(a) * r1, cy + sinf(a) * r1 - oy, 1, c);
  }
}

// Draw rows y..y+h of a screen: `draw` is called once per band with `oy` set.
template <typename F>
static void render(int y, int h, F draw) {
  tft->startWrite();
  for (oy = (y / BAND_H) * BAND_H; oy < y + h; oy += BAND_H) {
    band->fillScreen(C_BG);
    draw();
    clipEnd();
    int top = max(oy, y), bot = min(oy + BAND_H, y + h);
    // only the rows that belong to the region (full width: the band rows are contiguous)
    tft->pushImage(0, top, DISPLAY_WIDTH, bot - top, (const lgfx::swap565_t*)band->getBuffer() + (top - oy) * DISPLAY_WIDTH);
  }
  tft->endWrite();
}

// Leave the display the way the playback screens expect it.
static void restoreTextDefaults() {
  tft->setFont(&fonts::Font0);
  tft->setTextSize(1);
  tft->setTextDatum(TL);
  tft->setTextColor(0xFFFF);
}

// Cut `s` to fit `maxW` pixels in the current font, adding "..." when cut.
static String fitText(lgfx::LGFXBase* g, const char* s, int maxW) {
  String out(s);
  if (g->textWidth(out.c_str()) <= maxW) return out;
  while (out.length() > 0) {
    out.remove(out.length() - 1);
    String t = out + "...";
    if (g->textWidth(t.c_str()) <= maxW) return t;
  }
  return out;
}

// ---------------------------------------------------------------------------
// Boot animation. Timeline and layout: firmware/common/boot_timeline.h.
// ---------------------------------------------------------------------------
static const float CD_SPIN = 0.45f;      // degrees per ms
static const uint32_t CD_WORDMARK_T = BOOT_T_SLIDE + 100;
static const uint32_t NOTE_T = BOOT_T_SLIDE + 250;
static const uint32_t CD_BOOT_MS = 3700 + BOOT_HOLD_MS;
// The note rises from behind the CD to its upper right, then bobs.
static const int NOTE_X = LOGO_TX + TOASTER_W / 2 + CD_R + 4, NOTE_Y = 20;

// The CD in the toaster's slot, lower half hidden.
static void drawSlotCD(float r, float deg) {
  clipAbove(LOGO_SLOT_Y);
  drawCD(LOGO_TX + TOASTER_W / 2, GEAR_CY, r, deg);
  clipEnd();
}

static void drawBoot(uint32_t t) {
  const int cx = LOGO_TX + TOASTER_W / 2;

  // Gear: pops out, spins up, turns silver, shrinks
  if (t >= BOOT_T_GEAR && t < BOOT_T_SHRINK + 350) {
    clipAbove(LOGO_SLOT_Y);
    drawGear(cx, bootGearCY(t), bootGearSpin(t), bootGearZoom(t), lerpColor(C_TEXT, C_DISC, bootGearTint(t)));
    clipEnd();
  }
  // Note first, so the CD hides it while it rises
  if (t >= NOTE_T) {
    float n = easeOut((t - NOTE_T) / 350.0f);
    int bob = t >= NOTE_T + 350 && ((t - NOTE_T - 350) / 250) % 2 ? CD_PX : 0;
    int x0 = cx - NOTE_W * CD_PX / 2, y0 = GEAR_CY - CD_R + 6;
    clipAbove(LOGO_SLOT_Y);
    drawNote(x0 + (int)((NOTE_X - x0) * n), y0 + (int)((NOTE_Y - y0) * n) + bob);
    clipEnd();
  }
  // CD: grows where the gear was and keeps spinning there
  if (t >= BOOT_T_SHRINK) {
    drawSlotCD(CD_R * easeOut((t - BOOT_T_SHRINK) / 450.0f), (t - BOOT_T_SHRINK) * CD_SPIN);
  }
  if (t >= BOOT_T_BURST && t < BOOT_T_SLIDE) {
    float p = (t - BOOT_T_BURST) / 300.0f;
    clipAbove(LOGO_TY);  // rays stop short of the toaster's top edge
    glintBurst(cx, GEAR_CY, CD_R + 4 + 8 * p, CD_R + 10 + 22 * p, lerpColor(C_RAY, C_BG, p * p));
    clipEnd();
  }

  drawToaster(LOGO_TX);

  if (t >= CD_WORDMARK_T) {
    float f = (t - CD_WORDMARK_T) / (float)BOOT_FADE_MS;
    bandText("PlayDeck", DISPLAY_WIDTH / 2, BOOT_TITLE_Y, &fonts::DejaVu24, lerpColor(C_BG, C_TEXT, f));
    bandText("by Toasty Gear", DISPLAY_WIDTH / 2, BOOT_SUB_Y, &fonts::DejaVu12, lerpColor(C_BG, C_MUTED, f));
  }
}

static bool anyButtonDown() {
  return !digitalRead(BUTTON_1_PIN) || !digitalRead(BUTTON_2_PIN) || !digitalRead(BUTTON_3_PIN) ||
         !digitalRead(BUTTON_4_PIN) || !digitalRead(ENCODER_SW_PIN);
}

void playBootAnimation(void (*pump)()) {
  if (!ensureSprites()) return;
  animState = ANIM_STOPPED;
  uint32_t start = millis();
  bool lit = false;
  for (;;) {
    uint32_t t = millis() - start;
    if (t >= CD_BOOT_MS) break;
    render(0, DISPLAY_HEIGHT, [t]() { drawBoot(t); });
    if (!lit) { setBacklightOn(); lit = true; }  // only once there is a frame to show
    if (pump) pump();
    if (t > 300 && anyButtonDown()) {
      // wait for the release so the press doesn't also act as a playback button
      uint32_t held = millis();
      while (anyButtonDown() && millis() - held < 1500) delay(10);
      delay(30);
      break;
    }
    delay(1);
  }
  // Sprites stay: the logo screen comes next (it frees them when it stops).
}

// ---------------------------------------------------------------------------
// Logo screen: toaster, CD spinning in the slot, status line
// ---------------------------------------------------------------------------
static void drawLogoScreen() {
  drawSlotCD(CD_R, (millis() % 8000) * CD_SPIN);  // 8 s = 10 whole turns
  drawToaster(LOGO_TX);
  if (message.length() && visible(STATUS_TEXT_Y - 4, 24)) {
    band->setFont(&fonts::DejaVu12);
    bandText(fitText(band, message.c_str(), 300).c_str(), DISPLAY_WIDTH / 2, STATUS_TEXT_Y, &fonts::DejaVu12, C_MUTED);
  }
}

void initLoadingAnimation(LGFX* display) { tft = display; }

void startLoadingAnimation(AnimationState state, const char* msg) {
  if (!tft) return;
  message = msg ? msg : "";
  if (!ensureSprites()) {
    // No memory for the band: plain status line, no logo.
    tft->fillScreen(C_BG);
    tft->setFont(&fonts::DejaVu12);
    tft->setTextDatum(TC);
    tft->setTextColor(C_MUTED);
    tft->drawString(message.c_str(), DISPLAY_WIDTH / 2, STATUS_TEXT_Y);
    restoreTextDefaults();
    animState = state;
    setBacklightOn();
    return;
  }
  animState = state;
  render(0, DISPLAY_HEIGHT, drawLogoScreen);
  lastSpinFrame = millis();
  setBacklightOn();
}

void updateLoadingAnimation() {
  if (animState == ANIM_STOPPED || !band) return;
  if (millis() - lastSpinFrame < 66) return;  // ~15 frames a second
  lastSpinFrame = millis();
  render(GEAR_CY - 40, LOGO_SLOT_Y - (GEAR_CY - 40), drawLogoScreen);  // the CD above the slot
}

void stopLoadingAnimation() {
  bool was = animState != ANIM_STOPPED;
  animState = ANIM_STOPPED;
  message = "";
  freeSprites();
  if (tft && was) tft->fillScreen(C_BG);
}

bool isAnimationRunning() { return animState != ANIM_STOPPED; }

void updateAnimationMessage(const char* msg) {
  if (!tft || animState == ANIM_STOPPED) return;
  message = msg ? msg : "";
  if (band) {
    render(STATUS_TEXT_Y - 4, 24, drawLogoScreen);
  } else {
    tft->fillRect(0, STATUS_TEXT_Y - 4, DISPLAY_WIDTH, 24, C_BG);
    tft->setFont(&fonts::DejaVu12);
    tft->setTextDatum(TC);
    tft->setTextColor(C_MUTED);
    tft->drawString(message.c_str(), DISPLAY_WIDTH / 2, STATUS_TEXT_Y);
    restoreTextDefaults();
  }
}

void updateLoadingMessage(const char* msg) { updateAnimationMessage(msg); }

// ---------------------------------------------------------------------------
// Setup screens (static, drawn straight to the display). Same layout as the Claude
// Deck's WiFi setup screen: title, QR code on the left, numbered steps on the right.
// ---------------------------------------------------------------------------
static const int QR = 132, QX = 12, QY = 50, COL_X = QX + QR + 18;

static void label(const char* s, int x, int y, const lgfx::IFont* font, uint16_t c) {
  tft->setFont(font);
  tft->setTextDatum(TL);
  tft->setTextColor(c);
  tft->drawString(s, x, y);
}

static void setupFrame(const char* title, uint16_t titleColor, const char* qr, int qrVersion, const char* footer) {
  if (animState != ANIM_STOPPED) {
    animState = ANIM_STOPPED;
    message = "";
  }
  freeSprites();
  tft->fillScreen(C_BG);
  label(title, 12, 12, &fonts::DejaVu18, titleColor);
  // The vendored LovyanGFX draws QR codes inverted (white modules) with their own
  // black quiet zone, so no backing box is needed.
  tft->qrcode(qr, QX, QY, QR, qrVersion);
  tft->fillRect(0, 204, DISPLAY_WIDTH, 1, C_PANEL);
  if (footer && *footer) {
    tft->setFont(&fonts::DejaVu12);
    label(fitText(tft, footer, 296).c_str(), 12, 214, &fonts::DejaVu12, C_MUTED);
  }
  setBacklightOn();
}

void showWifiSetupScreen(const char* ssid, const char* password, const char* footer) {
  if (!tft) return;
  String qr = String("WIFI:T:WPA;S:") + ssid + ";P:" + password + ";;";
  setupFrame("WiFi setup", C_TEXT, qr.c_str(), 3, footer);
  label("1. Scan, or join:", COL_X, 50, &fonts::DejaVu12, C_MUTED);
  label(ssid, COL_X, 68, &fonts::DejaVu12, C_TEXT);
  label("Password:", COL_X, 90, &fonts::DejaVu12, C_MUTED);
  label(password, COL_X, 106, &fonts::DejaVu18, C_ACCENT);
  label("2. The setup page", COL_X, 136, &fonts::DejaVu12, C_MUTED);
  label("opens by itself, or", COL_X, 152, &fonts::DejaVu12, C_MUTED);
  label("go to 192.168.4.1", COL_X, 168, &fonts::DejaVu12, C_TEXT);
  restoreTextDefaults();
}

void showIPAddressScreen(const char* ipAddress, const char* headline) {
  if (!tft) return;
  String url = "https://" + String(ipAddress);
  bool attention = strcmp(headline, LOGIN_HEADLINE) != 0;  // e.g. "Spotify login expired"
  setupFrame(headline, attention ? C_YELLOW : C_TEXT, url.c_str(), 3, "Use a phone or computer on the same WiFi");
  label("1. Scan, or open:", COL_X, 50, &fonts::DejaVu12, C_MUTED);
  label("https://", COL_X, 68, &fonts::DejaVu12, C_TEXT);
  label(ipAddress, COL_X, 84, &fonts::DejaVu12, C_ACCENT);
  label("2. Follow the page", COL_X, 114, &fonts::DejaVu12, C_MUTED);
  label("to sign in with", COL_X, 130, &fonts::DejaVu12, C_MUTED);
  label("Spotify Premium", COL_X, 146, &fonts::DejaVu12, C_TEXT);
  restoreTextDefaults();
  Serial.println("Login screen displayed: " + url);
}
