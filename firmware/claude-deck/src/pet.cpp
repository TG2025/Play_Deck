#include "pet.h"

static PetFillFn fillFn = nullptr;
static PetColors col;

void petInit(PetFillFn fill, const PetColors& colors) {
  fillFn = fill;
  col = colors;
}

// ---------------------------------------------------------------------------
// Shape data: {column, row} pairs in the 14 x 11 grid
// ---------------------------------------------------------------------------
struct Cell { int8_t c, r; };

// Body rows 3-9. O = body, D = shade, H = highlight
static const char* const BODY[7] = {
  "..HHOOOOOOOO..",
  ".HOOOOOOOOOOD.",
  ".OOOOOOOOOOOD.",
  ".OOOOOOOOOOOD.",
  ".OOOOOOOOOOOD.",
  ".OOOOOOOOOOOD.",
  ".DDDDDDDDDDDD.",
};

#define CELLS(...) {__VA_ARGS__}
struct Shape { uint8_t n; Cell cells[16]; };

static const Shape EYE_SHAPES[] = {
  /* OPEN   */ {4, CELLS({4, 5}, {4, 6}, {9, 5}, {9, 6})},
  /* CLOSED */ {4, CELLS({3, 6}, {4, 6}, {9, 6}, {10, 6})},
  /* RIGHT  */ {4, CELLS({5, 5}, {5, 6}, {10, 5}, {10, 6})},
  /* LEFT   */ {4, CELLS({3, 5}, {3, 6}, {8, 5}, {8, 6})},
  /* UP     */ {4, CELLS({5, 4}, {5, 5}, {10, 4}, {10, 5})},
  /* DOWN   */ {4, CELLS({4, 6}, {4, 7}, {9, 6}, {9, 7})},
  /* HAPPY  */ {6, CELLS({3, 6}, {4, 5}, {5, 6}, {8, 6}, {9, 5}, {10, 6})},
  /* WIDE   */ {8, CELLS({3, 5}, {4, 5}, {3, 6}, {4, 6}, {9, 5}, {10, 5}, {9, 6}, {10, 6})},
  /* X (><) */ {6, CELLS({3, 4}, {4, 5}, {3, 6}, {10, 4}, {9, 5}, {10, 6})},
};
static const Shape MOUTH_SHAPES[] = {
  /* NONE  */ {0, {}},
  /* SMILE */ {4, CELLS({5, 7}, {6, 8}, {7, 8}, {8, 7})},
  /* O     */ {2, CELLS({6, 8}, {7, 8})},
  /* FROWN */ {4, CELLS({5, 8}, {6, 7}, {7, 7}, {8, 8})},
  /* FLAT  */ {2, CELLS({6, 8}, {7, 8})},
};
static const Shape ARM_SHAPES[] = {
  /* SIDE  */ {2, CELLS({0, 7}, {13, 7})},
  /* UP    */ {4, CELLS({0, 4}, {0, 5}, {13, 4}, {13, 5})},
  /* WAVE  */ {3, CELLS({0, 7}, {13, 4}, {13, 5})},
  /* SHRUG */ {2, CELLS({0, 6}, {13, 6})},
  /* NONE  */ {0, {}},
};
static const Shape LEG_SHAPES[] = {
  /* STAND */ {4, CELLS({2, 10}, {4, 10}, {9, 10}, {11, 10})},
  /* STEP  */ {4, CELLS({2, 10}, {9, 10}, {4, 9}, {11, 9})},
  /* TUCK  */ {2, CELLS({3, 10}, {10, 10})},
  /* NONE  */ {0, {}},
};
static const Shape SPARK_SHAPES[] = {
  /* PLUS  */ {8, CELLS({6, 0}, {7, 0}, {5, 1}, {6, 1}, {7, 1}, {8, 1}, {6, 2}, {7, 2})},
  /* SMALL */ {4, CELLS({6, 1}, {7, 1}, {6, 2}, {7, 2})},
  /* NONE  */ {0, {}},
};

const char* const PIX_HEART[6] = {".XX.XX.", "XXXXXXX", "XXXXXXX", ".XXXXX.", "..XXX..", "...X..."};
const char* const PIX_STAR[5] = {"..X..", ".XXX.", "XXXXX", ".XXX.", "..X.."};
const char* const PIX_BANG[6] = {".XX.", ".XX.", ".XX.", ".XX.", "....", ".XX."};

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
static int gx, gy, gb, gclip;

static void block(int c, int r, int dy, uint16_t color) {
  int px = gx + c * gb, py = gy + r * gb + dy;
  if (py >= gclip) return;
  int h = min(gb, gclip - py);
  fillFn(px, py, gb, h, color);
}

static void shape(const Shape& s, int squashPx, uint16_t color) {
  for (int i = 0; i < s.n; i++) {
    const Cell& k = s.cells[i];
    block(k.c, k.r, k.r <= 6 ? squashPx : 0, color);
  }
}

void petDraw(int x, int y, int b, const PetPose& p, int clipBottom) {
  if (!fillFn) return;
  gx = x; gy = y + p.dy; gb = b; gclip = clipBottom;
  // Squash moves everything above row 7 down (flatten); stretch moves it up and
  // repeats row 7 to fill the gap.
  int sq = p.squash * b;
  for (int r = 0; r < 7; r++) {
    for (int c = 0; c < PET_COLS; c++) {
      char ch = BODY[r][c];
      if (ch == '.') continue;
      uint16_t color = ch == 'D' ? col.shade : ch == 'H' ? col.light : col.body;
      int row = r + 3;
      block(c, row, row <= 6 ? sq : 0, color);
      if (p.squash < 0 && row == 7) block(c, 7, sq, color);
    }
  }
  shape(ARM_SHAPES[p.arms], sq, col.body);
  shape(LEG_SHAPES[p.legs], 0, col.shade);
  shape(SPARK_SHAPES[p.spark], sq, col.spark);
  shape(EYE_SHAPES[p.eyes], sq, col.eye);
  shape(MOUTH_SHAPES[p.mouth], sq, col.eye);
  if (p.blush) {
    block(2, 7, 0, col.blush);
    block(11, 7, 0, col.blush);
  }
}

void petPixmap(const char* const* rows, int nRows, int x, int y, int b, uint16_t color) {
  if (!fillFn) return;
  for (int r = 0; r < nRows; r++) {
    for (int c = 0; rows[r][c]; c++) {
      if (rows[r][c] == 'X') fillFn(x + c * b, y + r * b, b, b, color);
    }
  }
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------
static int hopPx(uint32_t phase, uint32_t period, int height) {
  return -(int)(height * sinf(PI * (float)(phase % period) / period));
}

static bool blinking(uint32_t t, uint32_t every = 3700) { return t % every < 140; }

PetPose petPose(PetMood mood, uint32_t t) {
  PetPose p;
  switch (mood) {
    case MOOD_IDLE: {
      uint32_t cyc = t % 12000;
      if (cyc >= 6000 && cyc < 7400) p.eyes = EYES_RIGHT;
      else if (cyc >= 7400 && cyc < 8800) p.eyes = EYES_LEFT;
      if (cyc >= 6000 && cyc < 8800) p.legs = (t / 300) % 2 ? LEGS_STEP : LEGS_STAND;
      if (blinking(t)) p.eyes = EYES_CLOSED;
      uint32_t hop = t % 9000;
      if (hop >= 4000 && hop < 4360) {
        p.dy = hopPx(hop - 4000, 360, 10);
        p.legs = LEGS_TUCK;
      }
      p.spark = t % 2400 < 200 ? SPARK_SMALL : SPARK_PLUS;
      break;
    }
    case MOOD_THINKING:
      p.eyes = blinking(t, 4100) ? EYES_CLOSED : EYES_UP;
      p.spark = (t / 400) % 2 ? SPARK_SMALL : SPARK_PLUS;
      break;
    case MOOD_WORKING:
      p.eyes = blinking(t, 4300) ? EYES_CLOSED : EYES_DOWN;
      p.arms = ARMS_NONE;  // hands are on the laptop
      break;
    case MOOD_ATTENTION:
      p.eyes = EYES_WIDE;
      p.mouth = MOUTH_O;
      p.arms = (t / 400) % 2 ? ARMS_UP : ARMS_WAVE;
      p.dy = hopPx(t, 800, 8);
      p.legs = p.dy < -2 ? LEGS_TUCK : LEGS_STAND;
      break;
    case MOOD_DONE:
      p.eyes = EYES_HAPPY;
      p.mouth = MOUTH_SMILE;
      if (t < 3000) {
        p.arms = ARMS_UP;
        p.dy = hopPx(t, 600, 8);
        p.legs = p.dy < -2 ? LEGS_TUCK : LEGS_STAND;
      } else if (blinking(t)) {
        p.eyes = EYES_CLOSED;
      }
      break;
    case MOOD_ERROR:
      p.eyes = EYES_CLOSED;
      p.mouth = MOUTH_FROWN;
      p.arms = ARMS_NONE;
      p.spark = SPARK_SMALL;
      break;
    case MOOD_HEART:
      p.eyes = EYES_HAPPY;
      p.mouth = MOUTH_SMILE;
      p.blush = true;
      if (t < 400) p.dy = hopPx(t, 400, 8);
      break;
    case MOOD_DENIED:
      p.mouth = MOUTH_FLAT;
      p.arms = (t / 350) % 2 ? ARMS_SHRUG : ARMS_SIDE;
      break;
    case MOOD_DIZZY:
      p.eyes = EYES_X;
      p.mouth = MOUTH_O;
      p.arms = ARMS_SHRUG;
      p.squash = (t / 200) % 2;
      break;
    case MOOD_SLEEP:
      p.eyes = EYES_CLOSED;
      p.arms = ARMS_NONE;
      p.legs = LEGS_NONE;
      p.spark = SPARK_NONE;
      p.dy = (t / 1600) % 2 ? -2 : 0;  // slow breathing
      break;
    case MOOD_HAPPY:
      p.eyes = blinking(t) ? EYES_CLOSED : EYES_HAPPY;
      p.mouth = MOUTH_SMILE;
      p.arms = (t / 300) % 2 ? ARMS_WAVE : ARMS_SIDE;
      break;
    default:
      break;
  }
  return p;
}

static const char* const MOOD_NAMES[MOOD_COUNT] = {
  "idle", "thinking", "working", "attention", "done", "error",
  "heart", "denied", "dizzy", "sleep", "happy"};

const char* moodName(PetMood m) { return m < MOOD_COUNT ? MOOD_NAMES[m] : "?"; }

PetMood moodFromName(const char* name) {
  for (int i = 0; i < MOOD_COUNT; i++) {
    if (!strcmp(name, MOOD_NAMES[i])) return (PetMood)i;
  }
  return MOOD_COUNT;
}
