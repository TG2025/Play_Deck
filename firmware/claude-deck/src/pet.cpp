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

// Body rows 0-9: a slice of toast, domed top and narrower body.
// O = crumb, C = crust, D = crust in shade, H = toasted spot, Y = butter, W = shine on the butter
static const int BODY_ROWS = 10, SPLIT = 7;  // rows above SPLIT move when it squashes
static const char* const BODY[BODY_ROWS] = {
  "...CCCCCCCC...",
  ".CCOOYYYYOOCD.",
  ".COOOYWYYOOOD.",
  ".COOOYYYYOOOD.",
  ".CCOOOYOOOODD.",
  "..COOOOOOOOD..",
  "..COOOOOOOOD..",
  "..COOOOOOOHD..",
  "..CHOOOOOOOD..",
  "..DDDDDDDDDD..",
};

#define CELLS(...) {__VA_ARGS__}
struct Shape { uint8_t n; Cell cells[16]; };

static const Shape EYE_SHAPES[] = {
  /* OPEN   */ {4, CELLS({4, 4}, {4, 5}, {9, 4}, {9, 5})},
  /* CLOSED */ {4, CELLS({3, 5}, {4, 5}, {9, 5}, {10, 5})},
  /* RIGHT  */ {4, CELLS({5, 4}, {5, 5}, {10, 4}, {10, 5})},
  /* LEFT   */ {4, CELLS({3, 4}, {3, 5}, {8, 4}, {8, 5})},
  /* UP     */ {4, CELLS({5, 2}, {5, 3}, {10, 2}, {10, 3})},
  /* DOWN   */ {4, CELLS({4, 4}, {4, 5}, {9, 4}, {9, 5})},
  /* HAPPY  */ {6, CELLS({3, 5}, {4, 4}, {5, 5}, {8, 5}, {9, 4}, {10, 5})},
  /* WIDE   */ {8, CELLS({3, 3}, {4, 3}, {3, 4}, {4, 4}, {9, 3}, {10, 3}, {9, 4}, {10, 4})},
  /* X (><) */ {6, CELLS({3, 3}, {4, 4}, {3, 5}, {10, 3}, {9, 4}, {10, 5})},
};
static const Shape MOUTH_SHAPES[] = {
  /* NONE  */ {0, {}},
  /* SMILE */ {4, CELLS({5, 7}, {6, 8}, {7, 8}, {8, 7})},
  /* O     */ {4, CELLS({6, 6}, {7, 6}, {6, 7}, {7, 7})},
  /* FROWN */ {4, CELLS({5, 8}, {6, 7}, {7, 7}, {8, 8})},
  /* FLAT  */ {2, CELLS({6, 7}, {7, 7})},
};
static const Shape ARM_SHAPES[] = {
  /* SIDE  */ {2, CELLS({1, 7}, {12, 7})},
  /* UP    */ {4, CELLS({1, 6}, {0, 5}, {12, 6}, {13, 5})},
  /* WAVE  */ {3, CELLS({1, 7}, {12, 6}, {13, 5})},
  /* SHRUG */ {2, CELLS({1, 6}, {12, 6})},
  /* NONE  */ {0, {}},
};
// Feet in the orange of the Playdeck's keys
static const Shape LEG_SHAPES[] = {
  /* STAND */ {4, CELLS({3, 10}, {4, 10}, {9, 10}, {10, 10})},
  /* STEP  */ {4, CELLS({2, 10}, {3, 10}, {10, 10}, {11, 10})},
  /* TUCK  */ {2, CELLS({4, 10}, {9, 10})},
  /* NONE  */ {0, {}},
};
// Steam: warm from the toaster. Drawn above the head, so only where there is room.
static const Shape SPARK_SHAPES[] = {
  /* PLUS  */ {6, CELLS({4, -2}, {5, -3}, {4, -4}, {8, -2}, {9, -3}, {8, -4})},
  /* SMALL */ {6, CELLS({5, -2}, {4, -3}, {5, -4}, {9, -2}, {8, -3}, {9, -4})},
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
    block(k.c, k.r, k.r < SPLIT ? squashPx : 0, color);
  }
}

void petDraw(int x, int y, int b, const PetPose& p, int clipBottom) {
  if (!fillFn) return;
  gx = x; gy = y + p.dy; gb = b; gclip = clipBottom;
  // Squash moves everything above row 7 down (flatten); stretch moves it up and
  // repeats row 7 to fill the gap.
  int sq = p.squash * b;
  for (int r = 0; r < BODY_ROWS; r++) {
    for (int c = 0; c < PET_COLS; c++) {
      char ch = BODY[r][c];
      if (ch == '.') continue;
      uint16_t color = ch == 'D' ? col.shade : ch == 'H' ? col.spot : ch == 'C' ? col.crust
                     : ch == 'Y' ? col.butter : ch == 'W' ? col.shine : col.body;
      block(c, r, r < SPLIT ? sq : 0, color);
      if (p.squash < 0 && r == SPLIT) block(c, r, sq, color);
    }
  }
  shape(ARM_SHAPES[p.arms], sq, col.crust);
  shape(LEG_SHAPES[p.legs], 0, col.feet);
  shape(SPARK_SHAPES[p.spark], sq, col.spark);
  shape(EYE_SHAPES[p.eyes], sq, col.eye);
  shape(MOUTH_SHAPES[p.mouth], sq, col.eye);
  if (p.blush) {
    block(3, 6, sq, col.blush);
    block(10, 6, sq, col.blush);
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
      if (t % 8000 < 2000) p.spark = (t / 500) % 2 ? SPARK_SMALL : SPARK_PLUS;
      break;
    }
    case MOOD_THINKING:
      p.eyes = blinking(t, 4100) ? EYES_CLOSED : EYES_UP;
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
