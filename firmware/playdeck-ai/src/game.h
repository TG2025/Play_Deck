// Bug Hop: a small side-scroller to play while Claude works. The pet runs along
// the ground and jumps over bugs; later, moths fly at head height and you must
// NOT jump into them. Logic only; ui.cpp draws it.
#pragma once

#include <Arduino.h>

static const int GAME_GROUND = 206;  // screen y of the ground line (the pet's feet)
static const int GAME_PET_X = 36;    // pet's left edge
static const int GAME_BLOCK = 3;     // pet and bug pixel size
static const int GAME_MAX_BUGS = 4;

enum GamePhase : uint8_t { GAME_READY, GAME_RUN, GAME_OVER };
enum BugKind : uint8_t { BUG_BEETLE, BUG_MOTH };

struct GameBug {
  bool used;
  BugKind kind;
  float x;
  bool passed;
};

struct Game {
  GamePhase phase;
  float height;     // pet's feet above the ground, px
  float vy;         // px/s, up is positive
  float speed;      // scroll speed, px/s
  float scroll;     // total px scrolled (ground pattern)
  float nextBugIn;  // px until the next bug spawns
  uint16_t score;   // bugs cleared
  uint16_t best;
  uint32_t lastStep;
  uint32_t phaseSince;
  GameBug bugs[GAME_MAX_BUGS];
};

extern Game game;

void gameBegin();               // load the best score
void gameReset();               // back to the "press to start" state
void gameStep(uint32_t now);    // advance physics; call while the game is on screen
void gamePause();               // the game left the screen: don't count that time
void gamePress();               // any jump button
extern bool gameAutoplay;       // debug "autoplay on": jumps by itself (for recordings)

// Hit boxes, for drawing and tests
void gamePetBox(int& x, int& y, int& w, int& h);
void gameBugBox(const GameBug& b, int& x, int& y, int& w, int& h);
