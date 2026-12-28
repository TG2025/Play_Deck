#include "deck_clock.h"
#include "ui.h"
#include "config.h"
#include "deck_state.h"
#include "deck_server.h"
#include "wifi_setup.h"
#include "pet.h"
#include "keyboard.h"
#include "game.h"
#include "boot_timeline.h"  // shared with the Spotify firmware (firmware/common)
#include "LGFX_Config.hpp"
#include <time.h>

// ---------------------------------------------------------------------------
// Rendering
//
// The screen is drawn into a 320x60 band sprite, one band at a time, and pushed:
// flicker-free with 38 KB of RAM instead of the 150 KB a full frame would need.
// render(x, y, w, h) redraws only part of the screen the same way. The pet's zone
// is redrawn ~15 times a second; the rest only when something changes.
//
// Every screen keeps its parts in separate zones (constants below), and all pet
// effects stay inside the pet zone, so nothing ever overlaps.
// ---------------------------------------------------------------------------
static LGFX tft;
static LGFX_Sprite band(&tft);
static LGFX_Sprite gearSprite(&band);
static const int BAND_H = 60;
static int oy = 0;  // y of the band being drawn

static constexpr lgfx::textdatum_t TL = lgfx::textdatum_t::top_left;
static constexpr lgfx::textdatum_t TC = lgfx::textdatum_t::top_center;
static constexpr lgfx::textdatum_t TR = lgfx::textdatum_t::top_right;
static constexpr lgfx::textdatum_t MC = lgfx::textdatum_t::middle_center;

enum View : uint8_t { V_BOOT, V_APPROVAL, V_SETUP, V_CONNECTING, V_PAIR, V_TASKS, V_HOME, V_CLOCK, V_SEND, V_GAME, V_STATUS, V_PING, V_AGENTS };
enum Screen : uint8_t { SCR_HOME, SCR_TASKS, SCR_STATUS, SCR_SEND, SCR_GAME, SCR_AGENTS };
static Screen screen = SCR_HOME;
static int taskScroll = 0;
static int sendSel = 0;
static int agentSel = 0;             // row on the assistants screen; 0 = all
static uint32_t seenCmdTaken = 0;
static uint32_t noteUntil = 0;       // a short note under the bubble: why a button did nothing
static char noteText[36] = "";
static uint8_t noteBtn = 0;
static uint32_t talkSendUntil = 0;  // after talking, PLAY sends the message (Return) until then
static const uint32_t TALK_SEND_MS = 30000;
static uint32_t backDownAt = 0;     // BACK held on the home screen since (0 = not held)
static bool lastKbReady = false;
static bool talkPreview = false;  // debug "talkview": draw the listening screen without keys
static bool talkingNow() { return kbTalking() || talkPreview; }
static int detailScroll = 0;
static uint32_t pingUntil = 0;       // greeting a computer until then
static char pingFrom[28] = "";
static uint32_t testStart = 0;       // connection test on the status screen (0 = not run)
static uint32_t newCodeUntil = 0;    // holding the knob again before then makes a new code
static const uint32_t PING_MS = 6000, TEST_MS = 8000, NEW_CODE_MS = 5000;
static uint16_t lastFrontId = 0;
static bool dimmed = false;
static uint32_t lastDraw = 0, lastAnim = 0;
static View lastView = V_BOOT;
static int8_t forcedView = -1;  // debug: show a screen regardless of state

// Boot animation (timeline in firmware/common/boot_timeline.h)
static uint32_t bootStart = 0;
static bool booting = true;
static int32_t bootFreeze = -1;  // debug: show the boot animation at a fixed time

// Pet mood
static PetMood shownMood = MOOD_IDLE;
static uint32_t moodSince = 0;
static PetMood reaction = MOOD_COUNT;  // one-shot reaction overriding the state mood
static uint32_t reactionUntil = 0;
static PetMood forcedMood = MOOD_COUNT;  // debug override
static int32_t forcedT = -1;
static uint32_t knobTimes[10];
static uint8_t knobIdx = 0;

// Palette
static uint16_t C_BG, C_PANEL, C_TEXT, C_MUTED, C_FAINT, C_ORANGE, C_ORANGE_D, C_ORANGE_H, C_KEYCAP,
    C_EYE, C_BLUE, C_GREEN, C_YELLOW, C_RED, C_PINK, C_LAPTOP, C_LAPTOP_D, C_SCREEN;

static void initPalette() {
  C_BG       = tft.color565(0, 0, 0);
  C_PANEL    = tft.color565(34, 34, 38);
  C_TEXT     = tft.color565(236, 236, 236);
  C_MUTED    = tft.color565(150, 150, 158);
  C_FAINT    = tft.color565(70, 70, 78);
  C_ORANGE   = tft.color565(217, 119, 87);   // the deck's own accent
  C_ORANGE_D = tft.color565(172, 84, 58);
  C_ORANGE_H = tft.color565(240, 158, 128);
  C_KEYCAP   = tft.color565(254, 93, 3);     // the PlayDeck's orange keys: Melty's feet, confetti
  C_EYE      = tft.color565(22, 18, 18);
  C_BLUE     = tft.color565(96, 156, 235);
  C_GREEN    = tft.color565(92, 184, 112);
  C_YELLOW   = tft.color565(232, 186, 64);
  C_RED      = tft.color565(229, 83, 83);
  C_PINK     = tft.color565(246, 120, 150);
  C_LAPTOP   = tft.color565(110, 110, 118);
  C_LAPTOP_D = tft.color565(70, 70, 78);
  C_SCREEN   = tft.color565(26, 26, 30);
}

static uint16_t lerpColor(uint16_t a, uint16_t b, float t) {
  t = constrain(t, 0.0f, 1.0f);
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  return ((int)(ar + (br - ar) * t) << 11) | ((int)(ag + (bg - ag) * t) << 5) | (int)(ab + (bb - ab) * t);
}

static uint16_t agentColor(int i) {
  const Agent& a = agents[i];
  return tft.color565(a.r, a.g, a.b);
}
static const char* agentName(const Session* s) {
  return agents[s ? s->agent : max<int>(0, selectedAgent)].name;
}
// With one assistant its name would only take space
static bool severalAgents() { return agentsOn() > 1; }

static uint16_t stateColor(const Session& s) {
  switch (s.state) {
    case ST_THINKING: return agentColor(s.agent);
    case ST_TOOL:     return C_BLUE;
    case ST_WAITING:  return C_YELLOW;
    case ST_DONE:     return C_GREEN;
    case ST_ERROR:    return C_RED;
    default:          return C_MUTED;
  }
}

static uint32_t animNow() { return deckMillis(); }
bool deckClockFrozen = false;  // see deck_clock.h
uint32_t deckClockNow = 0;
time_t deckWallBase = 0;
uint32_t deckWallBaseAt = 0;

// ---------------------------------------------------------------------------
// Drawing helpers (screen coordinates; clipped to the current band)
// ---------------------------------------------------------------------------
static bool visible(int y, int h) { return y + h > oy && y < oy + BAND_H; }

static void rect(int x, int y, int w, int h, uint16_t c) {
  if (w > 0 && h > 0 && visible(y, h)) band.fillRect(x, y - oy, w, h, c);
}
static void rrect(int x, int y, int w, int h, int r, uint16_t c) {
  if (visible(y, h)) band.fillRoundRect(x, y - oy, w, h, r, c);
}
static void rrectOutline(int x, int y, int w, int h, int r, int thick, uint16_t c, uint16_t fill) {
  if (!visible(y, h)) return;
  band.fillRoundRect(x, y - oy, w, h, r, c);
  band.fillRoundRect(x + thick, y + thick - oy, w - 2 * thick, h - 2 * thick, max(1, r - thick), fill);
}
static void circle(int x, int y, int r, uint16_t c) {
  if (visible(y - r, 2 * r + 1)) band.fillCircle(x, y - oy, r, c);
}
static void ring(int x, int y, int r, int thick, uint16_t c) {
  if (visible(y - r, 2 * r + 1)) band.fillArc(x, y - oy, r - thick + 1, r, 0, 360, c);
}
static void arc(int x, int y, int r0, int r1, float a0, float a1, uint16_t c) {
  if (visible(y - r1, 2 * r1 + 1)) band.fillArc(x, y - oy, r0, r1, a0, a1, c);
}
static void wideLine(int x0, int y0, int x1, int y1, float r, uint16_t c) {
  if (visible(min(y0, y1) - 3, abs(y1 - y0) + 7)) band.drawWideLine(x0, y0 - oy, x1, y1 - oy, r, c);
}
static void triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
  int top = min(y0, min(y1, y2)), bot = max(y0, max(y1, y2));
  if (visible(top, bot - top + 1)) band.fillTriangle(x0, y0 - oy, x1, y1 - oy, x2, y2 - oy, c);
}
static void bitmap(int x, int y, const uint8_t* bits, int w, int h, uint16_t c) {
  if (visible(y, h)) band.drawBitmap(x, y - oy, bits, w, h, c);
}
// Hide everything drawn after this at or below screen row `y` (until clipEnd).
static void clipAbove(int y) { band.setClipRect(0, 0, SCREEN_W, max(0, y - oy)); }
static void clipEnd() { band.clearClipRect(); }

static void text(const char* s, int x, int y, const lgfx::IFont* font, uint16_t fg,
                 lgfx::textdatum_t datum = TL) {
  band.setFont(font);
  if (!visible(y - 4, band.fontHeight() + 8)) return;
  band.setTextDatum(datum);
  band.setTextColor(fg);
  band.drawString(s, x, y - oy);
}

static int textWidth(const char* s, const lgfx::IFont* font) {
  band.setFont(font);
  return band.textWidth(s);
}

// Truncate to fit `maxW` pixels, adding "..." when cut.
static void textFit(const char* s, int x, int y, int maxW, const lgfx::IFont* font, uint16_t fg,
                    lgfx::textdatum_t datum = TL) {
  if (maxW <= 0) return;
  band.setFont(font);
  if (band.textWidth(s) <= maxW) { text(s, x, y, font, fg, datum); return; }
  char buf[160];
  copyStr(buf, sizeof(buf), s);
  int n = strlen(buf);
  while (n > 0) {
    buf[--n] = '\0';
    char tmp[164];
    snprintf(tmp, sizeof(tmp), "%s...", buf);
    if (band.textWidth(tmp) <= maxW) { text(tmp, x, y, font, fg, datum); return; }
  }
}

// Word-wrap into fixed lines. Returns the number of lines produced.
static const int WRAP_MAX_LINES = 40;
static char wrapLines[WRAP_MAX_LINES][72];

static int wrapText(const char* s, int maxW, const lgfx::IFont* font) {
  band.setFont(font);
  int count = 0;
  char line[72] = "";
  int lineLen = 0;
  const char* p = s;

  auto flush = [&]() {
    if (count < WRAP_MAX_LINES) copyStr(wrapLines[count++], sizeof(wrapLines[0]), line);
    line[0] = '\0';
    lineLen = 0;
  };

  while (*p && count < WRAP_MAX_LINES) {
    if (*p == '\n') { flush(); p++; continue; }
    const char* w = p;
    while (*p && *p != ' ' && *p != '\n') p++;
    int wlen = p - w;
    bool space = (*p == ' ');
    if (space) p++;

    char cand[72];
    snprintf(cand, sizeof(cand), "%s%.*s", line, wlen, w);
    if (lineLen + wlen < (int)sizeof(line) - 1 && band.textWidth(cand) <= maxW) {
      copyStr(line, sizeof(line), cand);
      lineLen = strlen(line);
    } else {
      if (lineLen > 0) flush();
      while (wlen > 0 && count < WRAP_MAX_LINES) {  // word longer than a line: hard-break
        int take = 0;
        char piece[72];
        while (take < wlen && take < (int)sizeof(piece) - 1) {
          snprintf(piece, sizeof(piece), "%.*s", take + 1, w);
          if (band.textWidth(piece) > maxW) break;
          take++;
        }
        if (take == 0) take = 1;
        snprintf(line, sizeof(line), "%.*s", take, w);
        lineLen = take;
        w += take;
        wlen -= take;
        if (wlen > 0) flush();
      }
    }
    if (space && lineLen > 0 && lineLen < (int)sizeof(line) - 2) {
      line[lineLen++] = ' ';
      line[lineLen] = '\0';
    }
  }
  if (lineLen > 0 && count < WRAP_MAX_LINES) flush();
  return count;
}

// Print up to `maxLines` wrapped lines; the last one gets "..." if text was cut.
static void textBlock(const char* s, int x, int y, int maxW, int lineH, int maxLines,
                      const lgfx::IFont* font, uint16_t fg) {
  int lines = wrapText(s, maxW, font);
  for (int i = 0; i < lines && i < maxLines; i++) {
    if (i == maxLines - 1 && lines > maxLines) {
      char buf[80];
      snprintf(buf, sizeof(buf), "%s %s", wrapLines[i], wrapLines[i + 1]);
      textFit(buf, x, y + i * lineH, maxW, font, fg);
    } else {
      text(wrapLines[i], x, y + i * lineH, font, fg);
    }
  }
}

static void fmtDuration(uint32_t ms, char* out, size_t cap) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(out, cap, "%lus", (unsigned long)s);
  else if (s < 3600) snprintf(out, cap, "%lum %02lus", (unsigned long)(s / 60), (unsigned long)(s % 60));
  else if (s < 86400) snprintf(out, cap, "%luh %02lum", (unsigned long)(s / 3600), (unsigned long)((s / 60) % 60));
  else snprintf(out, cap, "%lud %luh", (unsigned long)(s / 86400), (unsigned long)((s / 3600) % 24));
}

// ---------------------------------------------------------------------------
// Pictograms: the four buttons sit in a 2x2 square on the device and have no labels,
// so hints show that square with the button to press filled in.
//   0 PLAY = top left   1 LIKE = top right   2 BACK = bottom left   3 SKIP = bottom right
// ---------------------------------------------------------------------------
static const int PICTO = 21;  // size of the 2x2 pictogram

static void pictogram(int x, int y, int btn, uint16_t color) {
  const int cell = 9, gap = 3;
  for (int i = 0; i < 4; i++) {
    int px = x + (i % 2) * (cell + gap), py = y + (i / 2) * (cell + gap);
    if (i == btn) rrect(px, py, cell, cell, 2, color);
    else rrectOutline(px, py, cell, cell, 2, 1, C_FAINT, C_BG);
  }
}

static void buttonHint(int x, int y, int btn, const char* label, uint16_t color) {
  pictogram(x, y, btn, color);
  text(label, x + PICTO + 7, y + 4, &fonts::DejaVu12, color);
}

enum KnobKind : uint8_t { KNOB_TURN, KNOB_PRESS, KNOB_HOLD };

static void knobIcon(int x, int y, KnobKind kind, uint16_t color) {
  ring(x + 9, y + 9, 9, 2, color);
  if (kind == KNOB_TURN) {
    arc(x + 9, y + 9, 11, 12, 200, 340, color);
    rect(x + 8, y + 3, 2, 6, color);
  } else if (kind == KNOB_PRESS) {
    circle(x + 9, y + 9, 3, color);
  } else {
    ring(x + 9, y + 9, 5, 2, color);
  }
}

static void knobHint(int x, int y, KnobKind kind, const char* label, uint16_t color) {
  knobIcon(x, y, kind, color);
  text(label, x + 25, y + 3, &fonts::DejaVu12, color);
}

// ---------------------------------------------------------------------------
// Pet helpers
// ---------------------------------------------------------------------------
static void petFill(int x, int y, int w, int h, uint16_t c) { rect(x, y, w, h, c); }

static PetMood moodForState(SessionState s) {
  switch (s) {
    case ST_THINKING: return MOOD_THINKING;
    case ST_TOOL:     return MOOD_WORKING;
    case ST_WAITING:  return MOOD_ATTENTION;
    case ST_DONE:     return MOOD_DONE;
    case ST_ERROR:    return MOOD_ERROR;
    default:          return MOOD_IDLE;
  }
}

static void react(PetMood m, uint32_t ms) {
  reaction = m;
  reactionUntil = deckMillis() + ms;
}

// Pick the mood to show and track when it started (animations run from that time).
static PetMood currentMood(SessionState s, uint32_t& t) {
  uint32_t now = deckMillis();
  PetMood m = moodForState(s);
  if (reaction != MOOD_COUNT && (int32_t)(reactionUntil - now) > 0) m = reaction;
  else reaction = MOOD_COUNT;
  if (talkingNow()) m = MOOD_HAPPY;  // listening
  if (forcedMood != MOOD_COUNT) m = forcedMood;
  if (m != shownMood) {
    shownMood = m;
    moodSince = now;
  }
  t = (forcedMood != MOOD_COUNT && forcedT >= 0) ? (uint32_t)forcedT : now - moodSince;
  return m;
}

static void sparkBurst(int cx, int cy, int r0, int r1, uint16_t c) {
  for (int i = 0; i < 8; i++) {
    float a = i * PI / 4;
    wideLine(cx + cosf(a) * r0, cy + sinf(a) * r0, cx + cosf(a) * r1, cy + sinf(a) * r1, 1, c);
  }
}

static void spinner(int cx, int cy, int r, float deg, uint16_t c) {
  for (int i = 0; i < 4; i++) {
    float a = (deg + i * 45) * PI / 180;
    float dx = cosf(a) * r, dy = sinf(a) * r;
    wideLine(cx - dx, cy - dy, cx + dx, cy + dy, 1.2f, c);
  }
}

// ---------------------------------------------------------------------------
// Home: pet stage on the left, speech bubble on the right, tasks + usage below.
//
//   header   y   0..28
//   pet zone x   0..119, y 30..152   (pet 84x66 at x 22, feet on y 150; effects only in here)
//   bubble   x 122..311, y 36..123   (tail reaches left to x 109)
//   panel    y 156..239              (tasks, current task, three gauges)
// ---------------------------------------------------------------------------
static const int PZ_X = 0, PZ_Y = 30, PZ_W = 120, PZ_H = 123;
static const int PET_B = 6, PET_X = 22, GROUND_Y = 150;
static const int PET_TOP = GROUND_Y - PET_ROWS * PET_B;  // 84
static const int BUB_X = 122, BUB_Y = 36, BUB_W = 190, BUB_H = 88;

static void drawLaptop(uint32_t t) {
  int x = PET_X, gy = GROUND_Y;
  rect(x + 2 * PET_B, gy - 22, 10 * PET_B, 14, C_LAPTOP_D);      // lid
  rect(x + 3 * PET_B, gy - 20, 8 * PET_B, 10, C_SCREEN);         // screen
  int lines = (t / 300) % 4;                                     // code being typed
  for (int i = 0; i < lines && i < 3; i++) rect(x + 3 * PET_B + 3, gy - 18 + i * 3, 10 + (i * 13) % 24, 2, C_GREEN);
  if ((t / 400) % 2) rect(x + 3 * PET_B + 3 + ((lines * 9) % 30), gy - 18 + min(lines, 2) * 3, 4, 2, C_GREEN);
  rect(x, gy - 8, PET_COLS * PET_B, 4, C_LAPTOP);                // keyboard
}

static void drawConfetti(uint32_t t) {
  // Falls inside x 4..115, y 32..75: above the pet's head even when it hops
  static const uint16_t* colors[] = {&C_KEYCAP, &C_YELLOW, &C_GREEN, &C_BLUE, &C_PINK, &C_TEXT};
  for (int i = 0; i < 18; i++) {
    uint32_t seed = i * 2654435761u;
    int x = 4 + seed % 108;
    int y = 32 + ((seed >> 8) % 40 + t / (18 + i % 5)) % 40;
    int w = 3 + (seed >> 16) % 3;
    rect(x, y, w, 2 + (i % 2), *colors[i % 6]);
  }
}

static void drawPetStage(SessionState state, uint16_t accent) {
  uint32_t t;
  PetMood m = currentMood(state, t);
  PetPose pose = petPose(m, t);

  for (int x = 8; x < 312; x += 6) rect(x, GROUND_Y + 1, 2, 1, C_FAINT);  // ground

  switch (m) {
    case MOOD_THINKING: {
      spinner(88, 52, 10, t * 0.36f, accent);
      int dots = (t / 300) % 4;  // thought dots rise from the head towards the spark
      if (dots > 0) circle(80, 78, 2, C_FAINT);
      if (dots > 1) circle(84, 69, 3, C_MUTED);
      break;
    }
    case MOOD_ATTENTION:
      if ((t / 300) % 2 == 0) petPixmap(PIX_BANG, 6, 58, 54, 3, C_YELLOW);
      break;
    case MOOD_DONE:
      if (t < 3500) drawConfetti(t);
      break;
    case MOOD_ERROR:  // a sweat drop left of the head (x 10..13, clear of pet and bubble)
      rect(10, 100 + (t / 250) % 6, 4, 6, C_BLUE);
      rect(11, 97 + (t / 250) % 6, 2, 3, C_BLUE);
      break;
    case MOOD_HEART: {
      int rise = min<uint32_t>(t, 2500) * 34 / 2500;
      petPixmap(PIX_HEART, 6, 92, 74 - rise, 3, C_PINK);    // x 92..112
      petPixmap(PIX_HEART, 6, 4, 86 - rise, 2, C_RED);      // x 4..17
      break;
    }
    case MOOD_DIZZY:
      for (int i = 0; i < 3; i++) {
        float a = t * 0.008f + i * 2.094f;
        petPixmap(PIX_STAR, 5, 64 + cosf(a) * 46 - 5, 62 + sinf(a) * 8 - 5, 2, C_YELLOW);
      }
      break;
    default:
      break;
  }

  petDraw(PET_X, PET_TOP, PET_B, pose);
  if (m == MOOD_WORKING) drawLaptop(t);
}

static void speechBubble(int x, int y, int w, int h, int tailY) {
  // outline, tail, then the inside (which also opens the tail into the bubble)
  rrect(x, y, w, h, 10, C_TEXT);
  triangle(x - 13, tailY + 8, x + 2, tailY - 4, x + 2, tailY + 6, C_TEXT);
  rrect(x + 2, y + 2, w - 4, h - 4, 8, C_BG);
  triangle(x - 8, tailY + 5, x + 4, tailY - 1, x + 4, tailY + 4, C_BG);
}

static void gauge(int x, int y, int w, const char* label, int pct, uint32_t resetAt, int kTokens = 0) {
  text(label, x, y, &fonts::DejaVu9, C_MUTED);
  int by = y + 14;
  rrect(x, by, w, 7, 3, C_PANEL);
  if (pct < 0) {
    char k[12];
    if (kTokens > 0) snprintf(k, sizeof(k), "%dk", kTokens);  // size of the window unknown
    text(kTokens > 0 ? k : "--", x + w, y, &fonts::DejaVu9, kTokens > 0 ? C_TEXT : C_FAINT, TR);
    return;
  }
  uint16_t c = pct >= 85 ? C_RED : pct >= 60 ? C_YELLOW : C_GREEN;
  rrect(x, by, max(7, w * pct / 100), 7, 3, c);
  char buf[16];
  snprintf(buf, sizeof(buf), "%d%%", pct);
  text(buf, x + w, y, &fonts::DejaVu9, C_TEXT, TR);
  if (resetAt) {
    int32_t left = (int32_t)(resetAt - deckMillis());
    if (left > 0) {
      fmtDuration(left, buf, sizeof(buf));
      text(buf, x + w, by + 10, &fonts::DejaVu9, C_FAINT, TR);
    }
  }
}

static void usageRow(int y, const Session* s) {
  gauge(12, y, 88, "CONTEXT", s->ctxPct, 0, s->ctxK);
  const Limit* l = agents[s->agent].limits;
  bool cost = s->costUsd >= 0 && !l[0].label[0];  // no plan limits: show what the session cost
  if (cost) {
    char buf[16];
    snprintf(buf, sizeof(buf), "$%.2f", s->costUsd);
    text("COST", 116, y, &fonts::DejaVu9, C_MUTED);
    text(buf, 116, y + 13, &fonts::DejaVu12, C_TEXT);
  }
  for (int i = 0; i < 2; i++) {
    if (l[i].label[0]) gauge(116 + i * 104, y, 88, l[i].label, l[i].pct, l[i].resetAt);
  }
}

static void showNote(int btn, const char* s) {
  noteBtn = btn;
  copyStr(noteText, sizeof(noteText), s);
  noteUntil = max<uint32_t>(1, deckMillis() + 2500);
  uiDirty = true;
}

// Another assistant, not the one shown, that waits for the user; -1 if none
static int waitingElsewhere() {
  if (selectedAgent < 0) return -1;
  for (int i = 0; i < MAX_AGENTS; i++) {
    bool needsYou;
    if (i != selectedAgent && agentSessions(i, &needsYou) && needsYou) return i;
  }
  return -1;
}

// Up to three small button hints spread over the 190 px under the bubble
struct SmallHint { int btn; const char* label; uint16_t color; };
static void smallHints(const SmallHint* h, int n) {
  int w[3], total = 0;
  for (int i = 0; i < n; i++) { w[i] = PICTO + 3 + textWidth(h[i].label, &fonts::DejaVu9); total += w[i]; }
  int gap = n > 1 ? (BUB_W - total) / (n - 1) : 0, x = BUB_X;
  for (int i = 0; i < n; i++) {
    pictogram(x, 128, h[i].btn, h[i].color);
    text(h[i].label, x + PICTO + 3, 134, &fonts::DejaVu9, h[i].color);
    x += w[i] + gap;
  }
}

static Session* focused() {
  if (focusedSession < 0 || !sessions[focusedSession].used) return nullptr;
  return &sessions[focusedSession];
}

static void drawHome() {
  Session* s = focused();
  if (!s) return;
  uint32_t now = deckMillis();
  uint16_t sc = stateColor(*s), accent = agentColor(s->agent);

  // Header: state pill, project, session dots, time in state
  const char* label = stateLabel(s->state);
  int pw = textWidth(label, &fonts::DejaVu12) + 20;
  rrect(10, 6, pw, 20, 10, sc);
  text(label, 10 + pw / 2, 10, &fonts::DejaVu12, C_BG, TC);

  char buf[48];
  fmtDuration(now - s->stateSince, buf, sizeof(buf));
  int ew = textWidth(buf, &fonts::DejaVu12);
  text(buf, 310, 10, &fonts::DejaVu12, C_MUTED, TR);

  int n = shownSessions();
  int dotsW = n > 1 ? n * 10 + 6 : 0;
  int px = 10 + pw + 10;
  int projMax = 310 - ew - 10 - dotsW - px;
  const char* proj = s->project[0] ? s->project : agentName(s);
  textFit(proj, px, 10, projMax, &fonts::DejaVu12, C_TEXT);
  if (n > 1) {
    int dx = px + min(textWidth(proj, &fonts::DejaVu12), projMax) + 10;
    int idx = 0;
    for (int i = 0; i < MAX_SESSIONS; i++) {
      if (!sessionShown(sessions[i])) continue;
      circle(dx + idx * 10 + 3, 16, 3, i == focusedSession ? C_TEXT : C_FAINT);
      idx++;
    }
  }

  // Pet + what it's doing
  drawPetStage(s->state, accent);
  speechBubble(BUB_X, BUB_Y, BUB_W, BUB_H, 98);
  if (talkingNow()) {
    circle(BUB_X + 20, BUB_Y + 21, 6, C_RED);
    text("Listening...", BUB_X + 34, BUB_Y + 12, &fonts::DejaVu18, C_TEXT);
    snprintf(buf, sizeof(buf), "Speak now. Keep %s focused.", s->ui == UI_VSCODE ? agentName(s) : "the terminal");
    textBlock(buf, BUB_X + 12, BUB_Y + 40, BUB_W - 24, 17, 2, &fonts::DejaVu12, C_MUTED);
  } else {
    bool quiet = s->state == ST_IDLE, named = severalAgents();
    if (named) {  // first line: whose session this is, and whether another one waits
      text(agentName(s), BUB_X + 12, BUB_Y + 8, &fonts::DejaVu9, accent);
      int other = waitingElsewhere();
      if (other >= 0) {
        snprintf(buf, sizeof(buf), "%s waits", agents[other].name);
        int x = BUB_X + BUB_W - 12;
        circle(x - textWidth(buf, &fonts::DejaVu9) - 7, BUB_Y + 13, 3, C_YELLOW);
        text(buf, x, BUB_Y + 8, &fonts::DejaVu9, C_YELLOW, TR);
      }
    }
    textBlock(s->activity[0] ? s->activity : "...", BUB_X + 12, BUB_Y + (named ? 25 : 10), BUB_W - 24, 17,
              named ? 3 : 4, &fonts::DejaVu12, quiet ? C_MUTED : C_TEXT);
  }

  // Under the bubble (x 122..311, y 128..149): talk state, a prompt waiting to be fetched, or hints
  if (talkingNow()) {
    buttonHint(BUB_X, 128, BTN_TALK, "Release to stop", C_RED);
  } else if (noteUntil && (int32_t)(noteUntil - now) > 0) {
    buttonHint(BUB_X, 128, noteBtn, noteText, C_RED);
  } else if (talkSendUntil) {
    buttonHint(BUB_X, 128, BTN_SEND, "Send", C_GREEN);
    buttonHint(BUB_X + 80, 128, BTN_TALK, "Hold: more", C_FAINT);
  } else if (s->pendingCmd[0]) {
    pictogram(BUB_X, 128, BTN_SEND, C_YELLOW);
    snprintf(buf, sizeof(buf), "Queued: %s", s->pendingCmd);
    textFit(buf, BUB_X + PICTO + 7, 132, BUB_W - PICTO - 7, &fonts::DejaVu12, C_YELLOW);
  } else {
    // What the buttons do here. Talk also works while it's busy, unlabelled.
    bool busy = s->state == ST_THINKING || s->state == ST_TOOL;
    const Agent& a = agents[s->agent];
    bool talk = kbReady() && a.talk[s->ui].code, stop = kbReady() && a.stop[s->ui].code;
    SmallHint h[3];
    int n = 0;
    if (s->canSend) h[n++] = {BTN_SEND, "Send", C_FAINT};
    if (busy) {
      if (stop) h[n++] = {BTN_STOP, "Stop", backDownAt ? C_RED : C_FAINT};
      h[n++] = {BTN_GAME, "Game", C_FAINT};
      smallHints(h, n);
    } else if (severalAgents()) {
      if (talk) h[n++] = {BTN_TALK, "Talk", C_FAINT};
      h[n++] = {BTN_BACK, "Switch", C_FAINT};
      smallHints(h, n);
    } else {
      if (s->canSend) buttonHint(BUB_X, 128, BTN_SEND, talk ? "Send" : "Send a prompt", C_FAINT);
      if (talk) buttonHint(BUB_X + 80, 128, BTN_TALK, "Hold: talk", C_FAINT);
    }
  }

  // Tasks
  rect(12, 156, 296, 1, C_PANEL);
  text("Tasks", 12, 160, &fonts::DejaVu12, C_MUTED);
  if (s->tasksTotal > 0) {
    rrect(62, 163, 200, 8, 4, C_PANEL);
    int fw = 200 * s->tasksDone / s->tasksTotal;
    if (fw > 0) rrect(62, 163, max(fw, 8), 8, 4, accent);
    snprintf(buf, sizeof(buf), "%d/%d", s->tasksDone, s->tasksTotal);
    text(buf, 308, 160, &fonts::DejaVu12, C_TEXT, TR);
    const char* current = nullptr;
    for (int i = 0; i < s->taskCount; i++) {
      if (s->tasks[i].status == TASK_ACTIVE) { current = s->tasks[i].text; break; }
    }
    if (current) {
      rect(14, 182, 6, 6, accent);
      textFit(current, 26, 178, 282, &fonts::DejaVu12, C_TEXT);
    } else if (s->tasksDone == s->tasksTotal) {
      textFit("All tasks complete", 26, 178, 282, &fonts::DejaVu12, C_MUTED);
    }
  } else {
    text("no task list", 62, 160, &fonts::DejaVu12, C_FAINT);
  }

  usageRow(198, s);
}

// ---------------------------------------------------------------------------
// Clock: nothing running. The pet sleeps in the toaster.
//   time y 14..58, date y 66..78, toaster x 86..234 y 132..232, zzz x 238..280 y 74..124
// ---------------------------------------------------------------------------
static long tzOffset() { return deckTzOffset(); }

static bool clockValid() { return time(nullptr) > 1700000000; }

static const int CLK_TX = 86, CLK_TY = 129;  // the art has 3 blank rows on top

static void drawClock() {
  if (clockValid()) {
    time_t t = deckTime() + tzOffset();
    struct tm tmv;
    gmtime_r(&t, &tmv);
    char buf[48];
    strftime(buf, sizeof(buf), "%H:%M", &tmv);
    text(buf, SCREEN_W / 2, 14, &fonts::DejaVu40, C_TEXT, TC);
    strftime(buf, sizeof(buf), "%a %d %b", &tmv);
    char line[64];
    if (selectedAgent >= 0) snprintf(line, sizeof(line), "%s  -  no %s sessions", buf, agents[selectedAgent].name);
    else snprintf(line, sizeof(line), "%s  -  no sessions", buf);
    if (oldCodeSeen()) text("Reconnect: run /playdeck:setup", SCREEN_W / 2, 66, &fonts::DejaVu12, C_YELLOW, TC);
    else if (waitingElsewhere() >= 0) {
      snprintf(line, sizeof(line), "%s needs you", agents[waitingElsewhere()].name);
      text(line, SCREEN_W / 2, 66, &fonts::DejaVu12, C_YELLOW, TC);
    } else text(line, SCREEN_W / 2, 66, &fonts::DejaVu12, C_MUTED, TC);
  } else {
    text("Waiting for your computer", SCREEN_W / 2, 18, &fonts::DejaVu18, C_TEXT, TC);
    char buf[64];
    snprintf(buf, sizeof(buf), "%s.local  /  %s", DECK_HOSTNAME, netIP().c_str());
    text(buf, SCREEN_W / 2, 50, &fonts::DejaVu12, C_MUTED, TC);
  }

  uint32_t t;
  PetMood m = currentMood(ST_IDLE, t);
  if (forcedMood == MOOD_COUNT) m = MOOD_SLEEP;
  PetPose pose = petPose(m, m == MOOD_SLEEP ? deckMillis() : t);
  if (m == MOOD_SLEEP) {
    // only the head pokes out of the slot: rows 3-6 above the toaster's top edge
    petDraw(CLK_TX + 32, CLK_TY + 3 - 7 * PET_B - 6, PET_B, pose, CLK_TY + TOASTER_SLOT_Y);
    int k = (deckMillis() / 700) % 4;
    if (k >= 1) text("z", 238, 108, &fonts::DejaVu12, C_FAINT);
    if (k >= 2) text("z", 248, 92, &fonts::DejaVu18, C_MUTED);
    if (k >= 3) text("Z", 262, 74, &fonts::DejaVu24, C_TEXT);
  }
  bitmap(CLK_TX, CLK_TY, TOASTER_BITS, TOASTER_W, TOASTER_H, C_TEXT);
  if (clockValid()) buttonHint(12, 96, BTN_GAME, "Bug Hop", C_FAINT);
  if (clockValid() && severalAgents()) buttonHint(12, 124, BTN_BACK, "Switch", C_FAINT);
}

// ---------------------------------------------------------------------------
// Bug Hop (game.cpp has the rules)
//   bar y 0..27 (title, score) | session line y 32..50 | playfield y 52..239, ground y 206
// ---------------------------------------------------------------------------
static const char* const PIX_BEETLE[6] = {  // round shell split down the middle
  "..X...X..",
  "...XXX...",
  ".XXX.XXX.",
  "XXXX.XXXX",
  ".XXX.XXX.",
  "X.X...X.X",
};
static const char* const PIX_MOTH_UP[5] = {
  "XX.....XX",
  "XXX...XXX",
  ".XXXXXXX.",
  "...XXX...",
  "..X...X..",
};
static const char* const PIX_MOTH_DOWN[5] = {
  ".........",
  "...XXX...",
  "XXXXXXXXX",
  "XXX...XXX",
  "XX.....XX",
};

static void drawGame() {
  uint32_t now = deckMillis();
  char buf[40];

  // Bar: title and score
  text("Bug Hop", 12, 6, &fonts::DejaVu18, C_TEXT);
  snprintf(buf, sizeof(buf), "%u", game.score);
  text(buf, 310, 4, &fonts::DejaVu18, C_TEXT, TR);
  int sw = textWidth(buf, &fonts::DejaVu18);
  snprintf(buf, sizeof(buf), "best %u", game.best);
  text(buf, 310 - sw - 10, 9, &fonts::DejaVu12, C_MUTED, TR);

  // What the assistant is doing: a quiet line, a banner when it needs you
  Session* s = focused();
  if (s) {
    bool done = s->state == ST_DONE, waiting = s->state == ST_WAITING || s->state == ST_ERROR;
    if (done || waiting) {
      uint16_t c = done ? C_GREEN : C_YELLOW;
      rrect(8, 31, 304, 20, 6, c);
      snprintf(buf, sizeof(buf), done ? "%s is done - BACK to see" : "%s needs you - BACK to see", agentName(s));
      text(buf, 160, 35, &fonts::DejaVu12, C_BG, TC);
    } else {
      uint16_t c = stateColor(*s);
      const char* label = stateLabel(s->state);
      int pw = textWidth(label, &fonts::DejaVu9) + 12;
      rrect(12, 34, pw, 14, 7, c);
      text(label, 12 + pw / 2, 36, &fonts::DejaVu9, C_BG, TC);
      textFit(s->activity, 12 + pw + 8, 36, 300 - pw - 20, &fonts::DejaVu9, C_FAINT);
    }
  }

  // Ground: a line plus pebbles that scroll
  rect(0, GAME_GROUND + 1, SCREEN_W, 1, C_PANEL);
  int off = (int)game.scroll;
  for (int i = 0; i < 12; i++) {
    int x = ((i * 53 + 17) - off) % 340;
    if (x < 0) x += 340;
    rect(x - 10, GAME_GROUND + 6 + (i * 7) % 18, 2 + i % 3, 1, C_FAINT);
  }

  // Bugs
  for (auto& b : game.bugs) {
    if (!b.used) continue;
    if (b.kind == BUG_MOTH) {
      bool up = ((now / 140) % 2) == 0;
      petPixmap(up ? PIX_MOTH_UP : PIX_MOTH_DOWN, 5, (int)b.x, GAME_GROUND - 62 - 5 * GAME_BLOCK,
                GAME_BLOCK, C_YELLOW);
    } else {
      petPixmap(PIX_BEETLE, 6, (int)b.x, GAME_GROUND - 6 * GAME_BLOCK, GAME_BLOCK, C_GREEN);
    }
  }

  // The pet
  PetPose pose;
  pose.eyes = EYES_RIGHT;
  if (game.phase == GAME_READY) {
    pose = petPose(MOOD_HAPPY, now - game.phaseSince);
  } else if (game.phase == GAME_OVER) {
    pose.eyes = EYES_X;
    pose.mouth = MOUTH_O;
    pose.arms = ARMS_UP;
  } else if (game.height > 0.5f) {
    pose.legs = LEGS_TUCK;
    pose.arms = ARMS_UP;
    pose.mouth = MOUTH_SMILE;
  } else {
    pose.legs = ((int)(game.scroll / 14) % 2) ? LEGS_STEP : LEGS_STAND;
  }
  petDraw(GAME_PET_X, GAME_GROUND - PET_ROWS * GAME_BLOCK - (int)game.height, GAME_BLOCK, pose);

  // Messages
  if (game.phase == GAME_READY) {
    text("Press any button to jump", 160, 86, &fonts::DejaVu12, C_TEXT, TC);
    text("Jump over beetles. Moths fly high: stay down.", 160, 106, &fonts::DejaVu9, C_MUTED, TC);
    buttonHint(110, 128, BTN_BACK, "back", C_FAINT);
  } else if (game.phase == GAME_OVER) {
    text("Bugged!", 160, 76, &fonts::DejaVu24, C_RED, TC);
    snprintf(buf, sizeof(buf), game.score >= game.best && game.score ? "New best: %u" : "Score %u",
             game.score);
    text(buf, 160, 106, &fonts::DejaVu12, C_TEXT, TC);
    if (now - game.phaseSince > 600) {
      text("Press to play again", 160, 126, &fonts::DejaVu9, C_MUTED, TC);
    }
  }
}

// ---------------------------------------------------------------------------
// Tasks
// ---------------------------------------------------------------------------
static void drawTasks() {
  Session* s = focused();
  char buf[48];
  text("Tasks", 12, 8, &fonts::DejaVu18, C_TEXT);
  uint32_t t;
  PetMood m = currentMood(s ? s->state : ST_IDLE, t);
  (void)m;
  PetPose pose;
  pose.eyes = (deckMillis() / 3000) % 2 ? EYES_RIGHT : EYES_OPEN;
  petDraw(12 + textWidth("Tasks", &fonts::DejaVu18) + 10, 6, 2, pose);  // 28x22, y 6..27
  rect(12, 34, 296, 1, C_PANEL);

  if (!s || s->taskCount == 0) {
    text("No task list yet", SCREEN_W / 2, 90, &fonts::DejaVu18, C_TEXT, TC);
    snprintf(buf, sizeof(buf), "%s shows one when it plans", agentName(s));
    text(buf, SCREEN_W / 2, 122, &fonts::DejaVu12, C_MUTED, TC);
    text("multi-step work", SCREEN_W / 2, 140, &fonts::DejaVu12, C_MUTED, TC);
    knobHint(12, 214, KNOB_PRESS, "back", C_MUTED);
    return;
  }
  snprintf(buf, sizeof(buf), "%d/%d done", s->tasksDone, s->tasksTotal);
  text(buf, 310, 12, &fonts::DejaVu12, C_MUTED, TR);

  const int ROWS = 7, ROW_H = 25, Y0 = 44;
  int maxScroll = max(0, (int)s->taskCount - ROWS);
  taskScroll = constrain(taskScroll, 0, maxScroll);
  for (int r = 0; r < ROWS; r++) {
    int i = taskScroll + r;
    if (i >= s->taskCount) break;
    const Task& tk = s->tasks[i];
    int y = Y0 + r * ROW_H;
    if (tk.status == TASK_DONE) {
      circle(20, y + 7, 6, C_GREEN);
      wideLine(17, y + 7, 19, y + 10, 0.8f, C_BG);
      wideLine(19, y + 10, 23, y + 4, 0.8f, C_BG);
    } else if (tk.status == TASK_ACTIVE) {
      circle(20, y + 7, 6, agentColor(s->agent));
    } else {
      ring(20, y + 7, 6, 2, C_MUTED);
    }
    textFit(tk.text, 34, y + 1, 274, &fonts::DejaVu12, tk.status == TASK_DONE ? C_MUTED : C_TEXT);
  }
  knobHint(12, 214, KNOB_TURN, "scroll", C_MUTED);
  knobHint(96, 214, KNOB_PRESS, "back", C_MUTED);
  if (s->tasksTotal > s->taskCount) {
    snprintf(buf, sizeof(buf), "+%d more", s->tasksTotal - s->taskCount);
    text(buf, 308, 217, &fonts::DejaVu12, C_FAINT, TR);
  }
}

// ---------------------------------------------------------------------------
// Approval
//   header y 0..34 (countdown ring right) | tool + project y 42..76, mini pet x 214..256
//   detail box y 78..169 | button hints y 180..201 | knob hint y 212..230
// ---------------------------------------------------------------------------
static void drawApproval(Permission* p) {
  uint32_t now = deckMillis();
  uint16_t accent = agentColor(p->agent);
  rect(0, 0, SCREEN_W, 34, accent);
  text("Approve?", 12, 8, &fonts::DejaVu18, C_BG);

  int queued = 0;
  for (auto& q : permissions) queued += (q.used && q.decision == DEC_PENDING) ? 1 : 0;
  char buf[48];
  if (queued > 1) {
    snprintf(buf, sizeof(buf), "+%d queued", queued - 1);
    text(buf, 118, 11, &fonts::DejaVu12, C_BG);
  }
  int32_t total = (int32_t)p->timeoutS * 1000;
  int32_t left = max<int32_t>(0, total - (int32_t)(now - p->createdAt));
  ring(288, 17, 12, 3, lerpColor(accent, C_BG, 0.3f));
  arc(288, 17, 10, 12, -90, -90 + 360.0f * left / max<int32_t>(1, total), C_BG);
  snprintf(buf, sizeof(buf), "%ld", (long)((left + 999) / 1000));
  text(buf, 288, 17, &fonts::DejaVu9, C_BG, MC);

  // Mini pet asking for attention: zone x 210..279, y 36..77
  uint32_t t;
  currentMood(ST_WAITING, t);
  PetPose pose = petPose(MOOD_ATTENTION, t);
  pose.dy = pose.dy / 3;
  petDraw(214, 41, 3, pose);
  if ((t / 300) % 2 == 0) petPixmap(PIX_BANG, 6, 262, 42, 3, C_YELLOW);

  textFit(p->tool, 12, 42, 190, &fonts::DejaVu18, C_TEXT);
  int px = 12;
  if (severalAgents() || p->agent) {  // who is asking
    const char* name = agents[p->agent].name;
    text(name, px, 64, &fonts::DejaVu12, accent);
    px += textWidth(name, &fonts::DejaVu12) + 8;
  }
  textFit(p->project, px, 64, 202 - px, &fonts::DejaVu12, C_MUTED);

  const int LINE_H = 16, Y0 = 84, VISIBLE = 5;
  int lines = wrapText(p->detail, 288, &fonts::DejaVu12);
  int maxScroll = max(0, lines - VISIBLE);
  detailScroll = constrain(detailScroll, 0, maxScroll);
  rrect(8, 78, 304, VISIBLE * LINE_H + 12, 8, C_PANEL);
  for (int i = 0; i < VISIBLE && detailScroll + i < lines; i++) {
    text(wrapLines[detailScroll + i], 16, Y0 + i * LINE_H, &fonts::DejaVu12, C_TEXT);
  }
  if (maxScroll > 0) {
    int trackH = VISIBLE * LINE_H;
    int thumbH = max(12, trackH * VISIBLE / lines);
    int thumbY = Y0 + (trackH - thumbH) * detailScroll / maxScroll;
    rect(305, thumbY, 3, thumbH, C_MUTED);
  }

  // Hints in a 2x2 grid laid out like the buttons themselves (y 176..219)
  bool armed = p->shownAt && now - p->shownAt >= APPROVAL_ARM_MS;
  struct { int btn; const char* label; uint16_t color; bool show; } hints[4] = {
    {BTN_ALLOW, "Allow", C_GREEN, true},
    {BTN_ALWAYS, "Allow for session", C_GREEN, p->canAlways},
    {BTN_DENY, "Deny", C_RED, true},
    {BTN_DEFER, "On computer", C_MUTED, true},
  };
  for (auto& h : hints) {
    if (!h.show) continue;
    int x = (h.btn % 2) ? 150 : 12, y = (h.btn / 2) ? 199 : 176;
    buttonHint(x, y, h.btn, h.label, armed ? h.color : C_FAINT);
  }
  if (maxScroll > 0) knobIcon(290, 199, KNOB_TURN, C_FAINT);  // the knob scrolls
}

// ---------------------------------------------------------------------------
// Send: pick a prompt with the knob. The helper on the computer fetches it and passes it
// on (right away when the assistant is idle, after the turn when busy).
//   title y 8..30 | rows y 42..191 (6 x 25) | status y 196 | hints y 214..232
// ---------------------------------------------------------------------------
static int sendItemCount(Session* s) { return sessionPromptCount(s) + (s && s->pendingCmd[0] ? 1 : 0); }

static void drawSend() {
  Session* s = focused();
  char title[32];
  snprintf(title, sizeof(title), "Send to %s", agentName(s));
  text(title, 12, 8, &fonts::DejaVu18, C_TEXT);
  if (s) textFit(s->project, 310, 12, 290 - textWidth(title, &fonts::DejaVu18), &fonts::DejaVu12, C_MUTED, TR);
  rect(12, 34, 296, 1, C_PANEL);

  bool queued = s && s->pendingCmd[0];
  int n = sendItemCount(s);
  sendSel = constrain(sendSel, 0, max(0, n - 1));
  const int ROWS = 6, ROW_H = 25, Y0 = 42;
  int first = constrain(sendSel - ROWS + 1, 0, max(0, n - ROWS));
  for (int r = 0; r < ROWS && first + r < n; r++) {
    int i = first + r, y = Y0 + r * ROW_H;
    const char* label = (queued && i == 0) ? "Cancel the queued command" : sessionPrompt(s, i - (queued ? 1 : 0));
    bool sel = i == sendSel;
    if (sel) {
      rrect(8, y, 304, 22, 6, C_PANEL);
      rect(8, y + 4, 3, 14, (s ? agentColor(s->agent) : C_ORANGE));
    }
    bool fromProject = s && i - (queued ? 1 : 0) >= 0 && i - (queued ? 1 : 0) < s->projPromptCount;
    if (fromProject) circle(15, y + 11, 2, (s ? agentColor(s->agent) : C_ORANGE));  // from the project's .claude/playdeck.json
    textFit(label, 22, y + 5, 282, &fonts::DejaVu12,
            (queued && i == 0) ? C_YELLOW : sel ? C_TEXT : C_MUTED);
  }
  if (s && (s->state == ST_THINKING || s->state == ST_TOOL)) {
    text("Busy: it gets this when the turn ends", 12, 196, &fonts::DejaVu9, C_FAINT);
  }
  knobHint(12, 214, KNOB_TURN, "choose", C_MUTED);
  knobHint(96, 214, KNOB_PRESS, "send", C_MUTED);
  buttonHint(176, 214, BTN_BACK, "back", C_MUTED);
}

static void sendSelected() {
  Session* s = focused();
  if (!s) return;
  bool queued = s->pendingCmd[0];
  if (queued && sendSel == 0) {
    s->pendingCmd[0] = '\0';  // cancel
  } else {
    int i = sendSel - (queued ? 1 : 0);
    if (i < 0 || i >= sessionPromptCount(s)) return;
    copyStr(s->pendingCmd, sizeof(s->pendingCmd), sessionPrompt(s, i));
    react(MOOD_HAPPY, 1200);
  }
  screen = SCR_HOME;
}

// ---------------------------------------------------------------------------
// Assistants: whose sessions the deck shows. Short press of BACK on the home or clock
// screen. Approvals from every assistant always come up, whatever is chosen here.
//   title y 8..30 | rows y 42..191 (6 x 25) | note y 196 | hints y 214..232
// ---------------------------------------------------------------------------
// Row 0 is "All", then the connected ones. Returns the index in agents[], or -1.
static int agentOfRow(int row) {
  if (row <= 0) return -1;
  for (int i = 0; i < MAX_AGENTS; i++) if (agents[i].id[0] && agents[i].on && --row == 0) return i;
  return -1;
}

static void openAgents() {
  screen = SCR_AGENTS;
  agentSel = 0;
  for (int r = 1; r <= agentsOn(); r++) if (agentOfRow(r) == selectedAgent) agentSel = r;
}

static void drawAgents() {
  text("Assistants", 12, 8, &fonts::DejaVu18, C_TEXT);
  rect(12, 34, 296, 1, C_PANEL);
  int n = agentsOn() + 1;
  agentSel = constrain(agentSel, 0, n - 1);
  const int ROWS = 6, ROW_H = 25, Y0 = 42;
  int first = constrain(agentSel - ROWS + 1, 0, max(0, n - ROWS));
  for (int r = 0; r < ROWS && first + r < n; r++) {
    int row = first + r, y = Y0 + r * ROW_H, a = agentOfRow(row);
    uint16_t c = a < 0 ? C_TEXT : agentColor(a);
    bool sel = row == agentSel, needsYou;
    if (sel) {
      rrect(8, y, 304, 22, 6, C_PANEL);
      rect(8, y + 4, 3, 14, c);
    }
    if (a >= 0) circle(24, y + 11, 5, c);
    else for (int i = 0; i < 4; i++) rect(19 + (i % 2) * 6, y + 6 + (i / 2) * 6, 4, 4, c);
    text(a < 0 ? "All" : agents[a].name, 38, y + 5, &fonts::DejaVu12, sel ? C_TEXT : C_MUTED);
    char buf[24];
    int count = agentSessions(a, &needsYou);
    if (needsYou) copyStr(buf, sizeof(buf), "Needs you");
    else if (count) snprintf(buf, sizeof(buf), "%d session%s", count, count == 1 ? "" : "s");
    else copyStr(buf, sizeof(buf), "no sessions");
    text(buf, 302, y + 5, &fonts::DejaVu12, needsYou ? C_YELLOW : count ? C_TEXT : C_FAINT, TR);
  }
  if (n <= 2) text("Connect more of them on the computer: see the guide", 12, 196, &fonts::DejaVu9, C_FAINT);
  knobHint(12, 214, KNOB_TURN, "choose", C_MUTED);
  knobHint(96, 214, KNOB_PRESS, "show", C_MUTED);
  buttonHint(176, 214, BTN_BACK, "back", C_MUTED);
}

// ---------------------------------------------------------------------------
// Pairing
// ---------------------------------------------------------------------------
// Pet on the pairing and status screens: zone x 248..303, y 162..205 (hints start at y 212)
static void cornerPet(PetMood mood) {
  uint32_t t;
  currentMood(ST_IDLE, t);
  PetPose pose = petPose(mood, deckMillis());
  pose.spark = SPARK_NONE;  // no room for steam under the text above
  petDraw(248, 162, 4, pose);
}

static void drawPair() {
  text("Pair with your computer", 12, 10, &fonts::DejaVu18, C_TEXT);
  text("In Claude Code run (others: see the guide):", 12, 42, &fonts::DejaVu12, C_MUTED);
  rrect(8, 60, 304, 26, 6, C_PANEL);
  text("/playdeck:setup", 16, 66, &fonts::DejaVu12, C_TEXT);

  if (kbReady()) {
    text("Plugged in by USB: you don't need the code", SCREEN_W / 2, 98, &fonts::DejaVu12, C_GREEN, TC);
  } else {
    text("Pairing code, if it asks", SCREEN_W / 2, 98, &fonts::DejaVu12, C_MUTED, TC);
  }
  text(pairingCode(), SCREEN_W / 2, 118, &fonts::DejaVu24, C_ORANGE, TC);
  char buf[80];
  snprintf(buf, sizeof(buf), "%s   %s.local", netIP().c_str(), DECK_HOSTNAME);
  text(buf, 12, 160, &fonts::DejaVu12, C_MUTED);
  circle(16, 188, 4, C_YELLOW);
  text(oldCodeSeen() ? "A computer has an old code" : "Waiting for your computer", 26, 181,
       &fonts::DejaVu12, C_YELLOW);

  cornerPet(MOOD_IDLE);
  buttonHint(12, 212, BTN_DEFER, "WiFi setup", C_MUTED);
}

// ---------------------------------------------------------------------------
// Status: what is connected right now (hold the knob for 3 seconds)
//   title y 10 | facts y 40..121 (4 rows of 22) | message y 132..147 | code y 162..200 |
//   hints y 212..232
// ---------------------------------------------------------------------------
static void statusRow(int row, uint16_t dot, const char* label, const char* value) {
  int y = 40 + row * 22;
  circle(16, y + 7, 4, dot);
  text(label, 28, y, &fonts::DejaVu12, C_MUTED);
  textFit(value, 108, y, 200, &fonts::DejaVu12, C_TEXT);
}

enum TestResult : uint8_t { TEST_NONE, TEST_WAITING, TEST_OK, TEST_OLD_CODE, TEST_NO_ANSWER };

// An open session calls the deck every few seconds, so a test only has to
// watch for the next signed request.
static TestResult testResult(uint32_t& ms) {
  if (!testStart) return TEST_NONE;
  uint32_t heard = computerHeardMs();
  ms = heard - testStart;
  if (heard && (int32_t)ms > 0) return TEST_OK;
  if (oldCodeMs() && (int32_t)(oldCodeMs() - testStart) > 0) return TEST_OLD_CODE;
  return deckMillis() - testStart < TEST_MS ? TEST_WAITING : TEST_NO_ANSWER;
}

static uint32_t testHeardMs = 0;  // the answer's time, kept while later requests come in

static void drawStatus() {
  char buf[80], ago[16];
  uint32_t now = deckMillis();
  text("Status", 12, 10, &fonts::DejaVu18, C_TEXT);
  text(FW_VERSION, 308, 14, &fonts::DejaVu12, C_FAINT, TR);

  uint32_t heard = computerHeardMs();
  int n = sessionCount();
  if (heard) {
    fmtDuration(now - heard, ago, sizeof(ago));
    snprintf(buf, sizeof(buf), "heard %s ago", ago);
  }
  bool live = heard && now - heard < 20000;
  // Silence is normal with no session open
  statusRow(0, live ? C_GREEN : n ? C_YELLOW : C_FAINT, "Computer", heard ? buf : "not heard since start");
  if (n) {
    int len = snprintf(buf, sizeof(buf), "%d: ", n);
    for (int i = 0, k = 0; i < MAX_AGENTS && len < (int)sizeof(buf); i++) {
      if (agentSessions(i)) len += snprintf(buf + len, sizeof(buf) - len, k++ ? ", %s" : "%s", agents[i].name);
    }
  }
  statusRow(1, n ? C_GREEN : C_FAINT, "Sessions", n ? buf : "none open");
  snprintf(buf, sizeof(buf), "%s  %s", netIP().c_str(), netSSID());
  statusRow(2, C_GREEN, "WiFi", buf);
  statusRow(3, kbReady() ? C_GREEN : C_FAINT, "USB", kbReady() ? "connected" : "off (talk and stop need it)");

  const char* msg = nullptr;
  uint16_t mc = C_MUTED;
  uint32_t ms = 0;
  TestResult test = testHeardMs ? TEST_OK : testResult(ms);
  if (testHeardMs) ms = testHeardMs;
  if ((int32_t)(newCodeUntil - now) > 0) {
    msg = "Hold again: new code, disconnects all";
    mc = C_RED;
  } else if (test == TEST_WAITING) {
    msg = "Testing...";
  } else if (test == TEST_OK && ms > TEST_MS) {  // heard after the test had given up
    msg = "Connected";
    mc = C_GREEN;
  } else if (test == TEST_OK) {
    snprintf(buf, sizeof(buf), "Connected: answered in %lu.%lu s", (unsigned long)(ms / 1000), (unsigned long)(ms / 100 % 10));
    msg = buf;
    mc = C_GREEN;
  } else if (test == TEST_OLD_CODE || oldCodeSeen()) {
    msg = "Old code in use: run /playdeck:setup";
    mc = C_YELLOW;
  } else if (test == TEST_NO_ANSWER) {
    bool busy = false;  // Claude Code is quiet while it works on a prompt sent from the deck
    for (const Session& s : sessions) busy |= s.used && (s.state == ST_THINKING || s.state == ST_TOOL);
    msg = busy ? "Busy working: test again later"
        : n ? "No answer: run /playdeck:setup" : "No answer: is a session open?";
    mc = C_YELLOW;
  }
  if (msg) text(msg, 12, 134, &fonts::DejaVu12, mc);

  text("Pairing code", 12, 162, &fonts::DejaVu9, C_MUTED);
  text(pairingCode(), 12, 178, &fonts::DejaVu18, C_ORANGE);
  cornerPet(test == TEST_OK ? MOOD_HAPPY : test == TEST_WAITING ? MOOD_THINKING : MOOD_IDLE);

  buttonHint(12, 212, BTN_SEND, "Test", C_TEXT);
  knobHint(76, 212, KNOB_PRESS, "back", C_MUTED);
  knobHint(140, 212, KNOB_HOLD, "new code", C_MUTED);
  buttonHint(250, 212, BTN_DEFER, "WiFi", C_MUTED);
}

// ---------------------------------------------------------------------------
// Ping: a computer says hello. Pet x 118..202, y 40..105 | text y 126..190
// ---------------------------------------------------------------------------
bool uiShowPing(const char* from) {
  if (booting || frontPermission() || kbTalking()) return false;
  copyStr(pingFrom, sizeof(pingFrom), from);
  pingUntil = max<uint32_t>(1, deckMillis() + PING_MS);
  uiDirty = true;
  return true;
}

static bool pinging() { return pingUntil && (int32_t)(pingUntil - deckMillis()) > 0; }

static void drawPing() {
  uint32_t t = deckMillis();
  PetPose pose = petPose(MOOD_HAPPY, t);
  pose.arms = (t / 250) % 2 ? ARMS_WAVE : ARMS_UP;
  pose.spark = SPARK_NONE;
  petDraw(118, 42, PET_B, pose);
  text("Hello!", SCREEN_W / 2, 126, &fonts::DejaVu24, C_TEXT, TC);
  textFit(pingFrom[0] ? pingFrom : "Your computer", SCREEN_W / 2, 160, 296, &fonts::DejaVu18, C_ORANGE, TC);
  circle(112, 200, 4, C_GREEN);
  text("Connected", 124, 193, &fonts::DejaVu12, C_GREEN);
}

// ---------------------------------------------------------------------------
// WiFi setup + connecting
// ---------------------------------------------------------------------------
static void drawSetup() {
  text("WiFi setup", 12, 12, &fonts::DejaVu18, C_TEXT);
  // The vendored LovyanGFX draws QR codes inverted (white modules) with their own
  // black quiet zone, so no backing box is needed.
  const int QR = 132, QX = 12, QY = 50;
  if (visible(QY, QR)) band.qrcode(wifiSetupQR().c_str(), QX, QY - oy, QR, 3);

  int x = QX + QR + 18;
  text("1. Scan, or join:", x, 50, &fonts::DejaVu12, C_MUTED);
  text(wifiSetupSSID(), x, 68, &fonts::DejaVu12, C_TEXT);
  text("Password:", x, 90, &fonts::DejaVu12, C_MUTED);
  text(wifiSetupPassword(), x, 106, &fonts::DejaVu18, C_ORANGE);
  text("2. The setup page", x, 136, &fonts::DejaVu12, C_MUTED);
  text("opens by itself, or", x, 152, &fonts::DejaVu12, C_MUTED);
  text("go to 192.168.4.1", x, 168, &fonts::DejaVu12, C_TEXT);

  rect(0, 204, SCREEN_W, 1, C_PANEL);
  if (netHasSavedWifi()) knobHint(12, 212, KNOB_PRESS, "retry the saved network", C_MUTED);
}

static void drawGear(int cx, int cy, float deg, float zoom, uint16_t color) {
  if (zoom < 0.05f) return;
  gearSprite.setPaletteColor(1, color);
  gearSprite.pushRotateZoom(&band, cx, cy - oy, deg, zoom, zoom, 0);
}

// Toaster with the gear half out of the slot (the Toasty Gear logo), gear turning slowly.
static void drawLogo(int tx, float gearDeg, float gearRise, float zoom, uint16_t gearColor) {
  int cy = GEAR_IN_CY + (int)((GEAR_CY - GEAR_IN_CY) * gearRise);
  clipAbove(LOGO_SLOT_Y);  // the gear's lower half stays inside the toaster
  drawGear(tx + TOASTER_W / 2, cy, gearDeg, zoom, gearColor);
  clipEnd();
  bitmap(tx, LOGO_TY, TOASTER_BITS, TOASTER_W, TOASTER_H, C_TEXT);
}

static void drawConnecting() {
  drawLogo(LOGO_TX, deckMillis() * 0.03f, 1.0f, 1.0f, C_TEXT);
  char buf[64];
  snprintf(buf, sizeof(buf), "Connecting to %s", netSSID());
  textFit(buf, SCREEN_W / 2, STATUS_TEXT_Y, 300, &fonts::DejaVu12, C_MUTED, TC);
  knobHint(84, 212, KNOB_HOLD, "hold 3 s: change WiFi", C_FAINT);
}

// ---------------------------------------------------------------------------
// Boot animation (non-blocking; any input skips it). The timeline and layout are shared
// with the Spotify firmware: see firmware/common/boot_timeline.h. Here the gear turns
// into a spark and the pet climbs out of the slot.
// ---------------------------------------------------------------------------
static const int BOOT_PET_LAND_X = 204, BOOT_PET_LAND_Y = BOOT_BASE_Y - PET_ROWS * PET_B;  // feet on the toaster's baseline
static const int BOOT_PET_OUT_Y = LOGO_TY + 3 - PET_ROWS * PET_B - 2;  // fully out, 2 px above the slot

static void drawBoot(uint32_t t) {
  int tx = bootToasterX(t);
  int slotX = tx + TOASTER_W / 2 - PET_COLS * PET_B / 2;  // pet centred on the slot

  // Gear
  if (t >= BOOT_T_GEAR && t < BOOT_T_SHRINK + 350) {
    clipAbove(LOGO_SLOT_Y);
    drawGear(tx + TOASTER_W / 2, bootGearCY(t), bootGearSpin(t), bootGearZoom(t),
             lerpColor(C_TEXT, C_ORANGE_H, bootGearTint(t)));
    clipEnd();
  }
  if (t >= BOOT_T_BURST && t < BOOT_T_SLIDE) {
    float p = (t - BOOT_T_BURST) / 300.0f;
    clipAbove(LOGO_TY);  // rays stop short of the toaster's top edge
    sparkBurst(tx + TOASTER_W / 2, GEAR_CY, 8 + 18 * p, 16 + 24 * p, C_ORANGE_H);
    spinner(tx + TOASTER_W / 2, GEAR_CY, (int)(10 * (1 - p)), t * 0.5f, C_ORANGE);
    clipEnd();
  }

  // Pet
  if (t >= BOOT_T_SLIDE && t < BOOT_T_HOP) {
    float e = easeOut((t - BOOT_T_SLIDE) / 600.0f);
    int y = (LOGO_SLOT_Y + 4) + (int)((BOOT_PET_OUT_Y - (LOGO_SLOT_Y + 4)) * e);
    PetPose pose;
    pose.eyes = e < 0.7f ? EYES_WIDE : EYES_HAPPY;
    pose.legs = LEGS_TUCK;
    petDraw(slotX, y, PET_B, pose, LOGO_SLOT_Y);
  } else if (t >= BOOT_T_HOP && t < BOOT_T_LAND) {
    float h = (t - BOOT_T_HOP) / 600.0f;
    int x0 = BOOT_TX_END + TOASTER_W / 2 - PET_COLS * PET_B / 2;
    PetPose pose;
    pose.eyes = EYES_HAPPY;
    pose.mouth = MOUTH_SMILE;
    pose.arms = ARMS_UP;
    pose.legs = LEGS_TUCK;
    petDraw(bootHopX(h, x0, BOOT_PET_LAND_X), bootHopY(h, BOOT_PET_OUT_Y, BOOT_PET_LAND_Y), PET_B, pose);
  } else if (t >= BOOT_T_LAND) {
    PetPose pose = petPose(MOOD_HAPPY, t - BOOT_T_LAND);
    if (t < BOOT_T_LAND + 150) pose.squash = 1;
    petDraw(BOOT_PET_LAND_X, BOOT_PET_LAND_Y, PET_B, pose);
  }

  bitmap(tx, LOGO_TY, TOASTER_BITS, TOASTER_W, TOASTER_H, C_TEXT);

  if (t >= BOOT_T_WORDMARK) {
    float f = (t - BOOT_T_WORDMARK) / (float)BOOT_FADE_MS;
    text("Playdeck AI", SCREEN_W / 2, BOOT_TITLE_Y, &fonts::DejaVu24, lerpColor(C_BG, C_TEXT, f), TC);
    text("by Toasty Gear", SCREEN_W / 2, BOOT_SUB_Y, &fonts::DejaVu12, lerpColor(C_BG, C_MUTED, f), TC);
  }
}

static uint32_t bootTime() { return bootFreeze >= 0 ? (uint32_t)bootFreeze : deckMillis() - bootStart; }

// ---------------------------------------------------------------------------
// Screen selection + rendering
// ---------------------------------------------------------------------------
static View currentView() {
  if (booting) return V_BOOT;
  if (forcedView >= 0) return (View)forcedView;
  if (frontPermission()) return V_APPROVAL;
  if (netState() == NET_SETUP) return V_SETUP;
  if (netState() != NET_ONLINE) return V_CONNECTING;
  if (pinging()) return V_PING;
  if (!isPaired()) return V_PAIR;
  if (screen == SCR_STATUS) return V_STATUS;
  if (screen == SCR_TASKS) return V_TASKS;
  if (screen == SCR_SEND && focused()) return V_SEND;
  if (screen == SCR_GAME) return V_GAME;
  if (screen == SCR_AGENTS) return V_AGENTS;
  return focused() ? V_HOME : V_CLOCK;
}

struct Rect { int x, y, w, h; };

// The part of each screen that animates (redrawn ~15x a second).
static bool animRect(View v, Rect& r) {
  switch (v) {
    case V_BOOT:       r = {0, 0, SCREEN_W, SCREEN_H}; return true;
    case V_HOME:       r = {PZ_X, PZ_Y, PZ_W, PZ_H}; return true;
    case V_APPROVAL:   r = {210, 36, 70, 42}; return true;
    case V_PAIR:
    case V_STATUS:     r = {246, 162, 64, 46}; return true;
    case V_PING:       r = {0, 30, SCREEN_W, 84}; return true;
    case V_CLOCK:      r = {110, 72, 190, 64}; return true;
    case V_CONNECTING: r = {LOGO_TX + 30, 28, 90, 54}; return true;
    case V_GAME:       r = {0, 0, SCREEN_W, SCREEN_H}; return true;
    default:           return false;
  }
}

static void drawView(View v) {
  switch (v) {
    case V_BOOT:       drawBoot(bootTime()); break;
    case V_APPROVAL:   drawApproval(frontPermission()); break;
    case V_SETUP:      drawSetup(); break;
    case V_CONNECTING: drawConnecting(); break;
    case V_PAIR:       drawPair(); break;
    case V_TASKS:      drawTasks(); break;
    case V_HOME:       drawHome(); break;
    case V_CLOCK:      drawClock(); break;
    case V_SEND:       drawSend(); break;
    case V_GAME:       drawGame(); break;
    case V_STATUS:     drawStatus(); break;
    case V_PING:       drawPing(); break;
    case V_AGENTS:     drawAgents(); break;
  }
}

// Redraw screen rows y..y+h. Each pass draws a full-width band from scratch and sends
// only the rows that belong to the region (full width: the band rows are contiguous).
static void render(int y, int h) {
  View v = currentView();
  tft.startWrite();
  for (int by = y; by < y + h; by += BAND_H) {
    oy = by;
    int bh = min(BAND_H, y + h - by);
    band.fillScreen(C_BG);
    drawView(v);
    band.clearClipRect();
    tft.pushImage(0, by, SCREEN_W, bh, (const lgfx::swap565_t*)band.getBuffer());
  }
  tft.endWrite();
  oy = 0;
}

static void renderAll() { render(0, SCREEN_H); }

// ---------------------------------------------------------------------------
// Debug (tools/screenshot.py):
//   boot              replay the boot animation      boot <ms>  freeze it at that time
//   mood <name> [ms]  force a pet mood, optionally frozen at <ms>     mood off
// ---------------------------------------------------------------------------
// The panel can't be read back on this board (no MISO), so a screenshot renders the
// frame exactly like render() does (full-width bands drawn from scratch) and streams
// the same bytes render() pushes.
void uiScreenshot(void (*sink)(const uint8_t* data, size_t len)) {
  View v = currentView();
  for (oy = 0; oy < SCREEN_H; oy += BAND_H) {
    band.fillScreen(C_BG);
    drawView(v);
    band.clearClipRect();
    sink((const uint8_t*)band.getBuffer(), SCREEN_W * BAND_H * 2);
  }
  oy = 0;
}

const char* uiDebugCommand(const char* line) {
  static char result[48];
  char cmd[16] = "", arg[16] = "";
  long n = -1;
  int got = sscanf(line, "%15s %15s %ld", cmd, arg, &n);
  if (got < 1) return "empty";
  uiDirty = true;
  if (!strcmp(cmd, "boot")) {
    booting = true;
    bootStart = deckMillis();
    bootFreeze = got >= 2 ? atol(arg) : -1;
    snprintf(result, sizeof(result), "boot %ld", (long)bootFreeze);
  } else if (!strcmp(cmd, "mood")) {
    PetMood m = got >= 2 ? moodFromName(arg) : MOOD_COUNT;
    forcedMood = m;
    forcedT = got >= 3 ? n : -1;
    snprintf(result, sizeof(result), "mood %s", m == MOOD_COUNT ? "off" : moodName(m));
  } else if (!strcmp(cmd, "screen")) {
    static const char* const NAMES[] = {"boot", "approval", "setup", "connecting", "pair", "tasks", "home", "clock", "send", "game", "status", "ping", "agents"};
    forcedView = -1;
    for (int i = 1; i < 13; i++) if (!strcmp(arg, NAMES[i])) forcedView = i;
    snprintf(result, sizeof(result), "screen %s", forcedView < 0 ? "auto" : NAMES[forcedView]);
  } else if (!strcmp(cmd, "heap")) {
    snprintf(result, sizeof(result), "free %lu min %lu block %lu", (unsigned long)ESP.getFreeHeap(),
             (unsigned long)ESP.getMinFreeHeap(), (unsigned long)ESP.getMaxAllocHeap());
#ifdef DECK_DEV  // capture/test commands that act on the deck: dev build only (env playdeck_ai_dev)
  } else if (!strcmp(cmd, "clock")) {  // clock freeze | clock +<ms> | clock off (frame-by-frame captures)
    if (!strcmp(arg, "freeze")) { deckClockNow = millis(); deckClockFrozen = true; }
    else if (!strcmp(arg, "off")) { deckClockFrozen = false; deckWallBase = 0; }
    else if (!strcmp(arg, "at") && n >= 0) {  // clock at HHMM: the clock screen shows this time today
      time_t now = time(nullptr);
      time_t midnight = now - ((now + tzOffset()) % 86400);
      deckWallBase = midnight + (n / 100) * 3600 + (n % 100) * 60;
      deckWallBaseAt = deckMillis();
    }
    else if (arg[0] == '+' && deckClockFrozen) deckClockNow += atol(arg + 1);
    snprintf(result, sizeof(result), "clock %s %lu", deckClockFrozen ? "frozen" : "live", (unsigned long)deckMillis());
  } else if (!strcmp(cmd, "solo")) {  // solo <sid prefix> | solo off
    copyStr(deckSolo, sizeof(deckSolo), strcmp(arg, "off") ? arg : "");
    kbMuted = deckSolo[0] != 0;  // scripted presses must never type on the computer
    snprintf(result, sizeof(result), "solo %s", deckSolo[0] ? deckSolo : "off");
  } else if (!strcmp(cmd, "press") || !strcmp(cmd, "release")) {  // press <0..3>: a button
    InputEvent e = {cmd[0] == 'p' ? IN_BUTTON : IN_BUTTON_UP, (int8_t)constrain(atoi(arg), 0, 3)};
    uiHandleInput(e);
    snprintf(result, sizeof(result), "%s %d", cmd, e.value);
  } else if (!strcmp(cmd, "knob")) {  // knob +1 / knob -1
    uiHandleInput({IN_KNOB, (int8_t)(atoi(arg) < 0 ? -1 : 1)});
    snprintf(result, sizeof(result), "knob %s", arg);
  } else if (!strcmp(cmd, "knobhold")) {
    uiHandleInput({IN_KNOB_LONG, 0});
    snprintf(result, sizeof(result), "knobhold");
  } else if (!strcmp(cmd, "knobpress")) {
    uiHandleInput({IN_KNOB_PRESS, 0});
    snprintf(result, sizeof(result), "knobpress");
  } else if (!strcmp(cmd, "reset")) {
    stateResetAll();
    screen = SCR_HOME;
    reaction = MOOD_COUNT;
    gameReset();
    snprintf(result, sizeof(result), "reset");
  } else if (!strcmp(cmd, "autoplay")) {
    gameAutoplay = !strcmp(arg, "on");
    snprintf(result, sizeof(result), "autoplay %s", gameAutoplay ? "on" : "off");
  } else if (!strcmp(cmd, "jump")) {  // Bug Hop: as if a button was pressed
    screen = SCR_GAME;
    gamePress();
    snprintf(result, sizeof(result), "game phase %d score %u", game.phase, game.score);
  } else if (!strcmp(cmd, "talkview")) {
    talkPreview = !talkPreview;
    snprintf(result, sizeof(result), "talkview %s, usb %s", talkPreview ? "on" : "off", kbReady() ? "ready" : "not ready");
  } else if (!strcmp(cmd, "queue")) {  // queue <prompt #>: as if picked on the Send screen
    Session* s = focused();
    if (!s || got < 2 || atoi(arg) < 0 || atoi(arg) >= sessionPromptCount(s)) return "queue: no session or bad #";
    copyStr(s->pendingCmd, sizeof(s->pendingCmd), sessionPrompt(s, atoi(arg)));
    snprintf(result, sizeof(result), "queued %.38s", s->pendingCmd);
#endif
  } else {
    return "commands: boot [ms] | mood <name|off> [ms] | screen <name|auto> | heap";
  }
  return result;
}

// ---------------------------------------------------------------------------
// Public
// ---------------------------------------------------------------------------
void uiBegin() {
  tft.init();
  tft.setRotation(1);  // same orientation as the Spotify firmware
  tft.setBrightness(0);
  initPalette();
  tft.fillScreen(C_BG);
  band.setColorDepth(16);
  if (!band.createSprite(SCREEN_W, BAND_H)) Serial.println("[ui] band sprite alloc failed");

  gearSprite.setColorDepth(1);
  gearSprite.createSprite(GEAR_W, GEAR_H);
  gearSprite.fillScreen(0);
  gearSprite.drawBitmap(0, 0, GEAR_BITS, GEAR_W, GEAR_H, 1);

  PetColors melty;
  melty.body   = tft.color565(240, 196, 124);
  melty.crust  = tft.color565(150, 84, 34);
  melty.shade  = tft.color565(108, 58, 22);
  melty.spot   = tft.color565(214, 158, 88);
  melty.butter = tft.color565(255, 226, 80);
  melty.shine  = tft.color565(255, 246, 180);
  melty.feet   = C_KEYCAP;
  melty.spark  = C_FAINT;
  melty.eye    = C_EYE;
  melty.blush  = tft.color565(255, 140, 110);
  petInit(petFill, melty);

  bootStart = deckMillis();
  renderAll();
  lastWakeMs = deckMillis();
}

static void wake() {
  lastWakeMs = deckMillis();
  if (dimmed) {
    dimmed = false;
    tft.setBrightness(BRIGHTNESS_ACTIVE);
  }
}

static void endBoot() {
  booting = false;
  bootFreeze = -1;
  tft.setBrightness(BRIGHTNESS_ACTIVE);
  uiDirty = true;
}

static void startTest() {
  testStart = max<uint32_t>(1, deckMillis());
  testHeardMs = 0;
}

static void openStatus() {
  screen = SCR_STATUS;
  testStart = testHeardMs = newCodeUntil = 0;
}

void uiHandleInput(const InputEvent& e) {
  // Releases only matter for hold-to-talk, wherever the screen is by then
  if (e.type == IN_BUTTON_UP) {
    if (e.value == BTN_BACK && backDownAt) {  // let go before STOP_HOLD_MS: a short press
      backDownAt = 0;
      if (screen == SCR_HOME && !frontPermission()) openAgents();
      uiDirty = true;
    }
    if (e.value == BTN_TALK && kbTalking()) {
      kbTalkStop();
      talkSendUntil = deckMillis() + TALK_SEND_MS;
      uiDirty = true;
    }
    return;
  }
  bool wasDimmed = dimmed;
  wake();
  if (wasDimmed) return;  // the first touch only wakes the screen
  uiDirty = true;

  if (booting) { endBoot(); return; }

  Permission* p = frontPermission();
  if (p) {
    if (e.type == IN_KNOB) detailScroll += e.value;
    if (e.type == IN_BUTTON) {
      uint32_t now = deckMillis();
      bool armed = p->shownAt && now - p->shownAt >= APPROVAL_ARM_MS;
      if (!armed) return;
      if (e.value == BTN_ALLOW) {
        if (now - p->shownAt < 5000) react(MOOD_HEART, 2500);  // quick answer: hearts
        decideFront(DEC_ALLOW);
      } else if (e.value == BTN_DENY) {
        react(MOOD_DENIED, 2000);
        decideFront(DEC_DENY);
      } else if (e.value == BTN_DEFER) {
        decideFront(DEC_DEFER);
      } else if (e.value == BTN_ALWAYS && p->canAlways) {
        react(MOOD_HEART, 2500);
        decideFront(DEC_ALWAYS);
      }
    }
    return;
  }

  if (netState() == NET_SETUP) {
    if (e.type == IN_KNOB_PRESS && netHasSavedWifi()) netRetry();
    return;
  }
  if (netState() == NET_CONNECTING) {
    if (e.type == IN_KNOB_LONG) netStartSetup();
    return;
  }
  if (pinging()) { pingUntil = 0; return; }  // any input ends the greeting
  if (!isPaired()) {  // the pairing screen; it makes way by itself
    if (e.type == IN_BUTTON && e.value == BTN_DEFER) netStartSetup();
    return;
  }
  if (e.type == IN_KNOB_LONG) {
    if (screen != SCR_STATUS) {
      openStatus();
    } else if ((int32_t)(newCodeUntil - deckMillis()) > 0) {
      newCodeUntil = 0;
      screen = SCR_HOME;  // where the deck goes once a computer uses the new code
      regeneratePairingCode();
    } else {
      newCodeUntil = deckMillis() + NEW_CODE_MS;
    }
    return;
  }
  switch (screen) {
    case SCR_HOME:
      if (e.type == IN_KNOB) {
        focusNextSession(e.value);
        // Spinning the knob fast makes the pet dizzy: 10 detents within a second
        uint32_t now = deckMillis();
        knobTimes[knobIdx] = now;
        knobIdx = (knobIdx + 1) % 10;
        if (now - knobTimes[knobIdx] < 1000 && knobTimes[knobIdx] != 0) {
          react(MOOD_DIZZY, 2200);
          memset(knobTimes, 0, sizeof(knobTimes));
        }
      }
      if (e.type == IN_KNOB_PRESS) { screen = SCR_TASKS; taskScroll = 0; }
      if (e.type == IN_BUTTON && e.value == BTN_SEND && talkSendUntil) {
        // Just talked: PLAY presses Return, which sends the dictated message
        talkSendUntil = 0;
        if (kbPressEnter()) react(MOOD_HAPPY, 1200);
        break;
      }
      if (e.type == IN_BUTTON && e.value == BTN_SEND && focused()) {
        if (focused()->canSend) { screen = SCR_SEND; sendSel = 0; }
        else showNote(BTN_SEND, "Can't send to this one");
      }
      if (e.type == IN_BUTTON && e.value == BTN_GAME) {
        screen = SCR_GAME;
        if (game.phase == GAME_OVER) gameReset();
        break;
      }
      if (e.type == IN_BUTTON && e.value == BTN_BACK) {
        backDownAt = max<uint32_t>(1, deckMillis());  // short: switch (above). Held: stop, in uiLoop
      }
      if (e.type == IN_BUTTON && e.value == BTN_TALK && focused()) {
        talkSendUntil = 0;
        const KeySpec& key = agents[focused()->agent].talk[focused()->ui];
        if (!kbTalkStart(key)) {
          showNote(BTN_TALK, key.code ? "Talk needs the USB cable" : "No voice input here");
          react(MOOD_DENIED, 1500);
        }
      }
      break;
    case SCR_GAME:
      if (e.type == IN_BUTTON && e.value == BTN_BACK) { screen = SCR_HOME; gamePause(); }
      else if (e.type == IN_BUTTON || e.type == IN_KNOB_PRESS) gamePress();
      break;
    case SCR_SEND:
      if (e.type == IN_KNOB) sendSel += e.value;
      if (e.type == IN_KNOB_PRESS || (e.type == IN_BUTTON && e.value == BTN_SEND)) sendSelected();
      if (e.type == IN_BUTTON && e.value == BTN_BACK) screen = SCR_HOME;
      break;
    case SCR_AGENTS:
      if (e.type == IN_KNOB) agentSel = constrain(agentSel + e.value, 0, agentsOn());
      if (e.type == IN_KNOB_PRESS || (e.type == IN_BUTTON && e.value == BTN_SEND)) {
        selectAgent(agentOfRow(agentSel));
        screen = SCR_HOME;
      }
      if (e.type == IN_BUTTON && e.value == BTN_BACK) screen = SCR_HOME;
      break;
    case SCR_TASKS:
      if (e.type == IN_KNOB) taskScroll += e.value;
      if (e.type == IN_KNOB_PRESS) screen = SCR_HOME;
      break;
    case SCR_STATUS:
      newCodeUntil = 0;
      if (e.type == IN_KNOB_PRESS || (e.type == IN_BUTTON && e.value == BTN_BACK)) screen = SCR_HOME;
      if (e.type == IN_BUTTON && e.value == BTN_SEND) startTest();
      if (e.type == IN_BUTTON && e.value == BTN_DEFER) netStartSetup();
      break;
  }
}

void uiLoop() {
  uint32_t now = deckMillis();

  if (booting) {
    uint32_t t = bootTime();
    if (bootFreeze < 0) {
      // fade the backlight in over the first 250 ms
      tft.setBrightness(t < 250 ? BRIGHTNESS_ACTIVE * t / 250 : BRIGHTNESS_ACTIVE);
      if (t >= BOOT_MS) { endBoot(); return; }
    }
    if (now - lastAnim >= 30) {
      lastAnim = now;
      renderAll();
    }
    return;
  }

  // A new approval reached the front: arm timer, reset scroll, wake up.
  Permission* p = frontPermission();
  uint16_t frontId = p ? p->id : 0;
  if (frontId != lastFrontId) {
    lastFrontId = frontId;
    detailScroll = 0;
    if (p && !p->shownAt) p->shownAt = now;
    uiDirty = true;
  }

  if (dimmed && now - lastWakeMs < DIM_AFTER_MS) {  // an event arrived while dimmed
    dimmed = false;
    tft.setBrightness(BRIGHTNESS_ACTIVE);
  }
  if (!dimmed && !p && now - lastWakeMs > DIM_AFTER_MS) {
    dimmed = true;
    tft.setBrightness(BRIGHTNESS_DIM);
  }

  if (backDownAt && now - backDownAt >= STOP_HOLD_MS) {  // BACK held: interrupt the assistant
    backDownAt = 0;
    Session* s = focused();
    if (s && screen == SCR_HOME && !frontPermission()) {
      const KeySpec& key = agents[s->agent].stop[s->ui];
      if (kbPress(key)) react(MOOD_ATTENTION, 1500);
      else showNote(BTN_STOP, key.code ? "Stop needs the USB cable" : "Can't stop this one");
    }
    uiDirty = true;
  }
  if (talkSendUntil && ((int32_t)(talkSendUntil - now) <= 0 || !kbReady())) {
    talkSendUntil = 0;
    uiDirty = true;
  }
  if (kbReady() != lastKbReady || (noteUntil && (int32_t)(noteUntil - now) <= 0)) {
    lastKbReady = kbReady();
    if ((int32_t)(noteUntil - now) <= 0) noteUntil = 0;
    uiDirty = true;
  }

  if (lastCmdTaken != seenCmdTaken) {  // the computer just picked up a prompt from the deck
    seenCmdTaken = lastCmdTaken;
    react(MOOD_DONE, 1500);
  }

  uint32_t answered;
  if (testStart && !testHeardMs && testResult(answered) == TEST_OK) {
    testHeardMs = answered;
    uiDirty = true;
  }

  View v = currentView();
  if (v != lastView) { lastView = v; uiDirty = true; }
  if (v == V_GAME) gameStep(now);
  else gamePause();

  // Full redraw on change, and once a second for timers (QR screen: rarely, it's slow).
  uint32_t interval = v == V_SETUP ? 5000 : 1000;
  if (p && now - p->shownAt < APPROVAL_ARM_MS + 100) interval = 100;  // hints light up
  if (uiDirty || now - lastDraw >= interval) {
    uiDirty = false;
    lastDraw = now;
    lastAnim = now;
    renderAll();
    return;
  }

  // In between, animate just the pet's zone (slower while dimmed).
  Rect r;
  uint32_t frameMs = dimmed ? 250u : v == V_GAME ? 30u : 66u;
  if (animRect(v, r) && now - lastAnim >= frameMs) {
    lastAnim = now;
    render(r.y, r.h);
  }
}
