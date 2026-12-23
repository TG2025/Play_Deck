// The Claude Deck pet: an orange pixel-art critter with a spark on its head.
//
// It's drawn from a 14 x 11 grid of square blocks (rows 0-2: spark, 3-9: body,
// 10: legs). Every pose is the same body with different eyes, mouth, arms and legs,
// so new moods need no bitmaps. Drawing goes through a fill callback set by the UI,
// which takes care of clipping to the band being rendered.
#pragma once

#include <Arduino.h>

static const int PET_COLS = 14;
static const int PET_ROWS = 11;

enum PetMood : uint8_t {
  MOOD_IDLE = 0,
  MOOD_THINKING,
  MOOD_WORKING,
  MOOD_ATTENTION,   // approval or question waiting
  MOOD_DONE,
  MOOD_ERROR,
  MOOD_HEART,       // reaction: approved quickly
  MOOD_DENIED,      // reaction: denied
  MOOD_DIZZY,       // reaction: knob spun fast
  MOOD_SLEEP,       // tucked into the toaster
  MOOD_HAPPY,       // boot animation / pairing screen
  MOOD_COUNT
};

enum PetEyes : uint8_t { EYES_OPEN, EYES_CLOSED, EYES_RIGHT, EYES_LEFT, EYES_UP, EYES_DOWN, EYES_HAPPY, EYES_WIDE, EYES_X };
enum PetMouth : uint8_t { MOUTH_NONE, MOUTH_SMILE, MOUTH_O, MOUTH_FROWN, MOUTH_FLAT };
enum PetArms : uint8_t { ARMS_SIDE, ARMS_UP, ARMS_WAVE, ARMS_SHRUG, ARMS_NONE };
enum PetLegs : uint8_t { LEGS_STAND, LEGS_STEP, LEGS_TUCK, LEGS_NONE };
enum PetSpark : uint8_t { SPARK_PLUS, SPARK_SMALL, SPARK_NONE };

struct PetPose {
  PetEyes eyes = EYES_OPEN;
  PetMouth mouth = MOUTH_NONE;
  PetArms arms = ARMS_SIDE;
  PetLegs legs = LEGS_STAND;
  PetSpark spark = SPARK_PLUS;
  int8_t squash = 0;   // >0 flattens the body by that many rows, <0 stretches it
  bool blush = false;
  int8_t dy = 0;       // pixel offset for hops (negative = up)
};

typedef void (*PetFillFn)(int x, int y, int w, int h, uint16_t color);

struct PetColors {
  uint16_t body, shade, light, spark, eye, blush;
};

void petInit(PetFillFn fill, const PetColors& colors);

// The pose for `mood`, `t` ms after the mood started.
PetPose petPose(PetMood mood, uint32_t t);

// Draw at grid top-left (x, y) with `b`-pixel blocks. Nothing at or below `clipBottom`
// is drawn (used to make the pet disappear into the toaster slot).
void petDraw(int x, int y, int b, const PetPose& pose, int clipBottom = 32767);

// Small pixel patterns for effects ('X' = filled)
extern const char* const PIX_HEART[6];  // 7 x 6
extern const char* const PIX_STAR[5];   // 5 x 5
extern const char* const PIX_BANG[6];   // 4 x 6
void petPixmap(const char* const* rows, int nRows, int x, int y, int b, uint16_t color);

const char* moodName(PetMood m);
PetMood moodFromName(const char* name);  // MOOD_COUNT if unknown
