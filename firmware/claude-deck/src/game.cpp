#include "deck_clock.h"
#include "game.h"
#include <Preferences.h>

Game game;
bool gameAutoplay = false;

static const float GRAVITY = 1900;     // px/s^2
static const float JUMP_V = 600;       // px/s: apex ~95 px, ~0.63 s in the air
static const float SPEED_START = 150;  // px/s
static const float SPEED_MAX = 340;
static const float SPEED_STEP = 6;     // per bug cleared
static const int BEETLE_W = 9 * GAME_BLOCK, BEETLE_H = 6 * GAME_BLOCK;
static const int MOTH_W = 9 * GAME_BLOCK, MOTH_H = 5 * GAME_BLOCK;
static const int MOTH_Y = 62;          // moth's bottom, px above the ground: hits a jumping pet
static const int MOTHS_FROM = 8;       // score at which moths start appearing

static void saveBest() {
  Preferences p;
  if (p.begin("game", false)) {
    p.putUShort("best", game.best);
    p.end();
  }
}

void gameBegin() {
  Preferences p;
  if (p.begin("game", true)) {
    game.best = p.getUShort("best", 0);
    p.end();
  }
  gameReset();
}

void gameReset() {
  uint16_t best = game.best;
  memset(&game, 0, sizeof(game));
  game.best = best;
  game.phase = GAME_READY;
  game.speed = SPEED_START;
  game.nextBugIn = 260;
  game.phaseSince = deckMillis();
}

void gamePause() { game.lastStep = 0; }

void gamePress() {
  uint32_t now = deckMillis();
  switch (game.phase) {
    case GAME_READY:
      game.phase = GAME_RUN;
      game.phaseSince = now;
      game.lastStep = now;
      game.vy = JUMP_V;  // start with a hop
      break;
    case GAME_RUN:
      if (game.height <= 0.5f) game.vy = JUMP_V;
      break;
    case GAME_OVER:
      if (now - game.phaseSince > 600) gameReset();  // don't restart from the press that crashed
      break;
  }
}

void gamePetBox(int& x, int& y, int& w, int& h) {
  // The body without the spark on top and the arm tips: a forgiving box
  x = GAME_PET_X + 2 * GAME_BLOCK;
  w = 10 * GAME_BLOCK;
  h = 7 * GAME_BLOCK;
  y = GAME_GROUND - (int)game.height - h;
}

void gameBugBox(const GameBug& b, int& x, int& y, int& w, int& h) {
  if (b.kind == BUG_MOTH) {
    x = (int)b.x + GAME_BLOCK;
    w = MOTH_W - 2 * GAME_BLOCK;
    h = MOTH_H - GAME_BLOCK;
    y = GAME_GROUND - MOTH_Y - h;
  } else {
    x = (int)b.x + GAME_BLOCK;
    w = BEETLE_W - 2 * GAME_BLOCK;
    h = BEETLE_H - GAME_BLOCK;
    y = GAME_GROUND - h;
  }
}

static bool overlap(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
  return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static void spawn() {
  for (auto& b : game.bugs) {
    if (b.used) continue;
    b.used = true;
    b.passed = false;
    b.x = 330;
    b.kind = (game.score >= MOTHS_FROM && random(100) < 30) ? BUG_MOTH : BUG_BEETLE;
    // Next gap: at least one full jump plus a margin at the current speed
    float jump = game.speed * (2 * JUMP_V / GRAVITY);
    game.nextBugIn = jump + 40 + random(0, 220);
    return;
  }
}

void gameStep(uint32_t now) {
  if (game.phase != GAME_RUN) return;
  if (!game.lastStep) { game.lastStep = now; return; }
  float dt = (now - game.lastStep) / 1000.0f;
  game.lastStep = now;
  if (dt > 0.05f) dt = 0.05f;  // a slow frame shouldn't teleport anything

  // Autopilot for recordings: jump just before a beetle, never into a moth
  if (gameAutoplay && game.height <= 0.5f) {
    int px, py, pw, ph;
    gamePetBox(px, py, pw, ph);
    for (auto& b : game.bugs) {
      if (!b.used || b.kind != BUG_BEETLE) continue;
      int bx, by, bw, bh;
      gameBugBox(b, bx, by, bw, bh);
      float gap = bx - (px + pw);
      if (gap >= 0 && gap <= game.speed * 0.12f + 4) { game.vy = JUMP_V; break; }
    }
  }

  // Pet
  if (game.height > 0 || game.vy > 0) {
    game.vy -= GRAVITY * dt;
    game.height += game.vy * dt;
    if (game.height <= 0) { game.height = 0; game.vy = 0; }
  }

  // World
  float dx = game.speed * dt;
  game.scroll += dx;
  game.nextBugIn -= dx;
  if (game.nextBugIn <= 0) spawn();

  int px, py, pw, ph;
  gamePetBox(px, py, pw, ph);
  for (auto& b : game.bugs) {
    if (!b.used) continue;
    b.x -= dx;
    if (b.x < -40) { b.used = false; continue; }
    int bx, by, bw, bh;
    gameBugBox(b, bx, by, bw, bh);
    if (overlap(px, py, pw, ph, bx, by, bw, bh)) {
      game.phase = GAME_OVER;
      game.phaseSince = now;
      if (game.score > game.best) {
        game.best = game.score;
        saveBest();
      }
      return;
    }
    if (!b.passed && bx + bw < px) {
      b.passed = true;
      game.score++;
      game.speed = min(SPEED_MAX, game.speed + SPEED_STEP);
    }
  }
}
