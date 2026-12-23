#include "deck_clock.h"
#include "deck_state.h"

Session sessions[MAX_SESSIONS];
UsageLimits usage;
Permission permissions[MAX_PERMISSIONS];
int focusedSession = -1;
uint32_t lastDoneFlash = 0;
volatile bool uiDirty = true;
uint32_t lastWakeMs = 0;
uint32_t lastCmdTaken = 0;

char prompts[MAX_PROMPTS][PROMPT_LEN] = {
  "Continue",
  "Run the tests and fix any failures",
  "Commit the changes",
  "Explain briefly what you just did",
  "Review your last change for bugs",
  "Stop and summarize where you are",
};
uint8_t promptCount = 6;

static uint16_t nextPermissionId = 1;

void copyStr(char* dst, size_t cap, const char* src) {
  if (!src) src = "";
  strncpy(dst, src, cap - 1);
  dst[cap - 1] = '\0';
}

Session* findSession(const char* sid) {
  for (auto& s : sessions) if (s.used && strcmp(s.sid, sid) == 0) return &s;
  return nullptr;
}

Session* findOrCreateSession(const char* sid) {
  int freeSlot = -1, oldest = 0;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (sessions[i].used && strcmp(sessions[i].sid, sid) == 0) return &sessions[i];
    if (!sessions[i].used && freeSlot < 0) freeSlot = i;
    if (sessions[i].lastSeen < sessions[oldest].lastSeen) oldest = i;
  }
  int slot = freeSlot >= 0 ? freeSlot : oldest;  // evict least recently seen
  Session& s = sessions[slot];
  memset(&s, 0, sizeof(Session));
  s.used = true;
  copyStr(s.sid, sizeof(s.sid), sid);
  s.ctxPct = -1;
  s.ctxK = 0;
  s.costUsd = -1;
  s.stateSince = deckMillis();
  s.lastSeen = deckMillis();
  if (focusedSession < 0 || !sessions[focusedSession].used) focusedSession = slot;
  return &s;
}

int sessionPromptCount(const Session* s) {
  return (s ? s->projPromptCount : 0) + promptCount;
}

const char* sessionPrompt(const Session* s, int i) {
  int p = s ? s->projPromptCount : 0;
  if (i < p) return s->projPrompts[i];
  i -= p;
  return (i >= 0 && i < promptCount) ? prompts[i] : "";
}

int sessionCount() {
  int n = 0;
  for (auto& s : sessions) n += s.used ? 1 : 0;
  return n;
}

static void refocus() {
  focusedSession = -1;
  uint32_t best = 0;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (sessions[i].used && (focusedSession < 0 || sessions[i].lastSeen > best)) {
      focusedSession = i;
      best = sessions[i].lastSeen;
    }
  }
}

void endSession(const char* sid) {
  for (auto& s : sessions) {
    if (s.used && strcmp(s.sid, sid) == 0) s.used = false;
  }
  refocus();
  uiDirty = true;
}

void focusNextSession(int dir) {
  if (sessionCount() < 2) return;
  int i = focusedSession < 0 ? 0 : focusedSession;
  for (int step = 0; step < MAX_SESSIONS; step++) {
    i = (i + dir + MAX_SESSIONS) % MAX_SESSIONS;
    if (sessions[i].used) { focusedSession = i; break; }
  }
  uiDirty = true;
}

Permission* addPermission(const char* sid, const char* project, const char* tool,
                          const char* detail, uint16_t timeoutS) {
  for (auto& p : permissions) {
    if (p.used) continue;
    memset(&p, 0, sizeof(Permission));
    p.used = true;
    p.id = nextPermissionId++;
    if (nextPermissionId == 0) nextPermissionId = 1;
    copyStr(p.sid, sizeof(p.sid), sid);
    copyStr(p.project, sizeof(p.project), project);
    copyStr(p.tool, sizeof(p.tool), tool);
    copyStr(p.detail, sizeof(p.detail), detail);
    p.decision = DEC_PENDING;
    p.createdAt = deckMillis();
    p.lastPoll = deckMillis();
    p.timeoutS = timeoutS;
    uiDirty = true;
    return &p;
  }
  return nullptr;  // queue full — the helper falls back to the terminal prompt
}

Permission* findPermission(uint16_t id) {
  for (auto& p : permissions) if (p.used && p.id == id) return &p;
  return nullptr;
}

Permission* frontPermission() {
  Permission* best = nullptr;
  for (auto& p : permissions) {
    if (p.used && p.decision == DEC_PENDING && (!best || p.createdAt < best->createdAt)) best = &p;
  }
  return best;
}

void decideFront(Decision d) {
  Permission* p = frontPermission();
  if (!p) return;
  p->decision = d;
  p->decidedAt = deckMillis();
  uiDirty = true;
}

void removePermission(uint16_t id) {
  Permission* p = findPermission(id);
  if (p) { p->used = false; uiDirty = true; }
}

char deckSolo[12] = "";

void stateResetAll() {
  memset(sessions, 0, sizeof(sessions));
  memset(permissions, 0, sizeof(permissions));
  focusedSession = -1;
  usage.pct5h = usage.pct7d = -1;
  usage.reset5hAt = usage.reset7dAt = 0;
  usage.updatedAt = 0;
}

void stateHousekeeping() {
  uint32_t now = deckMillis();
  for (auto& p : permissions) {
    if (!p.used) continue;
    bool abandoned = now - p.lastPoll > 15000;  // the hook stopped asking
    bool expired = p.decision == DEC_PENDING && now - p.createdAt > (uint32_t)p.timeoutS * 1000UL + 5000;
    bool collected = p.decision != DEC_PENDING && now - p.decidedAt > 30000;
    if (abandoned || expired || collected) { p.used = false; uiDirty = true; }
  }
  bool changed = false;
  for (auto& s : sessions) {
    if (s.used && now - s.lastSeen > SESSION_STALE_MS) { s.used = false; changed = true; }
  }
  if (changed) { refocus(); uiDirty = true; }
}

const char* stateLabel(SessionState s) {
  switch (s) {
    case ST_THINKING: return "Thinking";
    case ST_TOOL:     return "Working";
    case ST_WAITING:  return "Needs you";
    case ST_DONE:     return "Done";
    case ST_ERROR:    return "Error";
    default:          return "Idle";
  }
}
