#include "deck_clock.h"
#include "deck_state.h"

// Names as plain text and an accent colour, never logos. Keys: talk and stop, each for the
// terminal and for an editor or desktop app; {} = none. The helper can change all of it.
static const KeySpec K_NONE = {}, K_ESC = {false, 0, 0x29, 1}, K_ESC2 = {false, 0, 0x29, 2};
static const KeySpec K_SPACE = {true, 0, 0x2C, 1}, K_CMD_D = {false, 0x08, 0x07, 1};
Agent agents[MAX_AGENTS] = {
  {"claude", "Claude", 217, 119, 87, false, {K_SPACE, K_CMD_D}, {K_ESC, K_ESC},
   {{"5H LIMIT"}, {"7 DAYS"}}},
  {"codex", "Codex", 138, 124, 246, false, {K_NONE, K_NONE}, {K_ESC, K_ESC}, {}},
  {"copilot", "Copilot", 214, 104, 186, false, {K_NONE, K_NONE}, {K_ESC2, K_ESC2}, {}},
  {"antigravity", "Antigravity", 64, 196, 208, false, {K_NONE, K_NONE}, {K_ESC, K_ESC}, {}},
  {"grok", "Grok Build", 200, 200, 206, false, {K_NONE, K_NONE}, {K_ESC, K_ESC}, {}},
  {"gemini", "Gemini CLI", 110, 130, 255, false, {K_NONE, K_NONE}, {K_ESC, K_ESC}, {}},
  {"opencode", "OpenCode", 176, 208, 96, false, {K_NONE, K_NONE}, {K_ESC2, K_ESC2}, {}},
};
int8_t selectedAgent = -1;
bool agentsChanged = false;

Session sessions[MAX_SESSIONS];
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

// ---------------------------------------------------------------------------
// Assistants
// ---------------------------------------------------------------------------
int findAgent(const char* id) {
  for (int i = 0; i < MAX_AGENTS; i++) if (agents[i].id[0] && !strcmp(agents[i].id, id)) return i;
  return -1;
}

int agentFor(const char* id) {
  if (!id || !*id) return 0;
  char key[sizeof(agents[0].id)];
  copyStr(key, sizeof(key), id);
  int i = findAgent(key);
  if (i >= 0) return i;
  // New to this firmware: a free slot, or one of an assistant nobody uses here
  for (i = 1; i < MAX_AGENTS && agents[i].id[0]; i++) {}
  if (i == MAX_AGENTS) for (i = MAX_AGENTS - 1; i > 0 && (agents[i].on || agentSessions(i)); i--) {}
  if (!i) return 0;
  Agent& a = agents[i];
  a = Agent();
  copyStr(a.id, sizeof(a.id), key);
  copyStr(a.name, sizeof(a.name), key);
  a.r = a.g = a.b = 190;
  return i;
}

void agentSetOn(int agent, bool on) {
  if (agents[agent].on == on) return;
  agents[agent].on = on;
  if (!on && selectedAgent == agent) selectAgent(-1);
  agentsChanged = true;
  uiDirty = true;
}

int agentsOn() {
  int n = 0;
  for (auto& a : agents) n += a.id[0] && a.on ? 1 : 0;
  return n;
}

int agentSessions(int agent, bool* needsYou) {
  int n = 0;
  if (needsYou) *needsYou = false;
  for (auto& s : sessions) {
    if (!s.used || (agent >= 0 && s.agent != agent)) continue;
    n++;
    if (needsYou && (s.state == ST_WAITING || s.state == ST_ERROR)) *needsYou = true;
  }
  return n;
}

bool sessionShown(const Session& s) { return s.used && (selectedAgent < 0 || s.agent == selectedAgent); }

int shownSessions() { return agentSessions(selectedAgent); }

// ---------------------------------------------------------------------------
// Sessions
// ---------------------------------------------------------------------------
static void refocus();

static bool sessionWaits(const Session& s) {
  if (s.state == ST_WAITING) return true;
  for (auto& p : permissions) if (p.used && p.decision == DEC_PENDING && !strcmp(p.sid, s.sid)) return true;
  return false;
}

Session* findOrCreateSession(const char* sid, int agent) {
  int freeSlot = -1, oldest = -1, oldestAny = 0;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (sessions[i].used && strcmp(sessions[i].sid, sid) == 0) return &sessions[i];
    if (!sessions[i].used && freeSlot < 0) freeSlot = i;
    if (sessions[i].lastSeen < sessions[oldestAny].lastSeen) oldestAny = i;
    if (!sessionWaits(sessions[i]) && (oldest < 0 || sessions[i].lastSeen < sessions[oldest].lastSeen)) oldest = i;
  }
  // Full: the least recently seen goes, but not one that waits for the user
  int slot = freeSlot >= 0 ? freeSlot : oldest >= 0 ? oldest : oldestAny;
  Session& s = sessions[slot];
  memset(&s, 0, sizeof(Session));
  s.used = true;
  s.agent = agent;
  s.canSend = true;
  copyStr(s.sid, sizeof(s.sid), sid);
  s.ctxPct = -1;
  s.ctxK = 0;
  s.costUsd = -1;
  s.stateSince = deckMillis();
  s.lastSeen = deckMillis();
  if (focusedSession < 0 || !sessionShown(sessions[focusedSession])) refocus();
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
    if (sessionShown(sessions[i]) && (focusedSession < 0 || sessions[i].lastSeen > best)) {
      focusedSession = i;
      best = sessions[i].lastSeen;
    }
  }
}

void selectAgent(int agent) {
  if (agent != selectedAgent) agentsChanged = true;
  selectedAgent = agent;
  if (focusedSession < 0 || !sessionShown(sessions[focusedSession])) refocus();
  uiDirty = true;
}

void endSession(const char* sid) {
  for (auto& s : sessions) {
    if (s.used && strcmp(s.sid, sid) == 0) s.used = false;
  }
  if (focusedSession < 0 || !sessionShown(sessions[focusedSession])) refocus();
  uiDirty = true;
}

void focusNextSession(int dir) {
  if (shownSessions() < 2) return;
  int i = focusedSession < 0 ? 0 : focusedSession;
  for (int step = 0; step < MAX_SESSIONS; step++) {
    i = (i + dir + MAX_SESSIONS) % MAX_SESSIONS;
    if (sessionShown(sessions[i])) { focusedSession = i; break; }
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
  selectedAgent = -1;
  for (auto& a : agents) for (auto& l : a.limits) { l.pct = -1; l.resetAt = 0; }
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
  if (changed) {
    if (focusedSession < 0 || !sessionShown(sessions[focusedSession])) refocus();
    uiDirty = true;
  }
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
