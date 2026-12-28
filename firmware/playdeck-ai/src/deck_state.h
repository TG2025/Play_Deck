// What the deck knows about the coding assistants: sessions, tasks, usage, approvals.
// Everything here is touched only from loop() (Core 1), so no locking.
#pragma once

#include <Arduino.h>
#include "config.h"
#include "keyboard.h"

enum SessionState : uint8_t {
  ST_IDLE = 0,    // session open, nothing happening
  ST_THINKING,    // model is working
  ST_TOOL,        // running a tool
  ST_WAITING,     // needs the user (question / notification)
  ST_DONE,        // turn finished
  ST_ERROR,       // turn failed
};

enum TaskStatus : uint8_t { TASK_PENDING = 0, TASK_ACTIVE, TASK_DONE };

struct Task {
  char text[52];
  TaskStatus status;
};

// Plan limits are account-wide, so they belong to the assistant rather than a session.
struct Limit {
  char label[12];        // "5H LIMIT"; empty = the assistant has none
  int8_t pct = -1;       // -1 = unknown
  uint32_t resetAt = 0;  // millis() when it resets (0 = unknown)
};

// A coding assistant. The table starts with the known ones; the helper tells which are
// connected and can add or change some (/api/agents), so a new one needs no new firmware.
struct Agent {
  char id[14];           // "claude", "codex", ...; empty = free slot
  char name[16];
  uint8_t r, g, b;       // its accent colour
  bool on;               // connected on a computer, or heard from
  KeySpec talk[2];       // by KeyUi
  KeySpec stop[2];
  Limit limits[2];
};

struct Session {
  bool used;
  uint8_t agent;         // index into agents[]
  bool canSend;          // it takes prompts from the deck
  char sid[10];          // short session id from the helper
  char project[28];
  char model[24];
  SessionState state;
  char activity[120];
  uint64_t lastTs;       // client timestamp (ms) of the newest event applied
  uint64_t lastTaskTs;   // same, for task-list updates (hooks run async)
  uint32_t stateSince;   // millis() when state last changed
  uint32_t lastSeen;     // millis() of the last message for this session

  uint8_t taskCount;
  uint8_t tasksDone;     // totals can exceed taskCount (list is truncated)
  uint8_t tasksTotal;
  Task tasks[MAX_TASKS];

  int8_t ctxPct;         // -1 = unknown
  uint16_t ctxK;         // context tokens in thousands, when the % isn't known (0 = unknown)
  float costUsd;         // < 0 = unknown

  char pendingCmd[PROMPT_LEN];  // picked on the deck, waiting for the helper to fetch it
  uint8_t ui;            // KeyUi: terminal, or editor / desktop app (decides the keys)

  // The project's own prompts (.claude/playdeck.json), listed before the general ones
  uint8_t projPromptCount;
  char projPrompts[MAX_PROMPTS][PROMPT_LEN];
};

enum Decision : uint8_t { DEC_PENDING = 0, DEC_ALLOW, DEC_DENY, DEC_DEFER, DEC_ALWAYS };

struct Permission {
  bool used;
  uint16_t id;
  uint8_t agent;         // index into agents[]
  char sid[10];
  char project[28];
  char tool[28];
  char detail[640];
  Decision decision;
  uint32_t createdAt;
  uint32_t shownAt;      // when it reached the front of the queue (0 = not yet)
  uint32_t lastPoll;
  uint32_t decidedAt;
  uint16_t timeoutS;
  bool canAlways;        // "allow for session" is possible
};

extern Session sessions[MAX_SESSIONS];
extern Agent agents[MAX_AGENTS];
extern int8_t selectedAgent;   // whose sessions are shown; -1 = all
extern bool agentsChanged;     // the choice or the connected ones changed: save them
extern Permission permissions[MAX_PERMISSIONS];
extern int focusedSession;     // index into sessions[], -1 if none
extern uint32_t lastDoneFlash; // millis() of the last "turn finished" event
extern volatile bool uiDirty;  // something changed — redraw
extern uint32_t lastWakeMs;    // millis() of the last event or input (backlight)
extern uint32_t lastCmdTaken;  // millis() when the helper last fetched a deck command

// Prompts offered in the Send list (defaults, or sent by the helper)
extern char prompts[MAX_PROMPTS][PROMPT_LEN];
extern uint8_t promptCount;
// The Send list for a session: its project prompts, then the general prompts
int sessionPromptCount(const Session* s);
const char* sessionPrompt(const Session* s, int i);

int findAgent(const char* id);       // -1 if unknown
int agentFor(const char* id);        // finds or adds it; no id is Claude Code (older helpers)
void agentSetOn(int agent, bool on);
int agentsOn();                      // how many are connected
void selectAgent(int agent);         // -1 = all
int agentSessions(int agent, bool* needsYou = nullptr);  // -1 = all
bool sessionShown(const Session& s); // used, and of the selected assistant
int shownSessions();

Session* findOrCreateSession(const char* sid, int agent = 0);
Session* findSession(const char* sid);  // nullptr if unknown
void endSession(const char* sid);
int sessionCount();
void focusNextSession(int dir);

Permission* addPermission(const char* sid, const char* project, const char* tool,
                          const char* detail, uint16_t timeoutS);
Permission* findPermission(uint16_t id);
Permission* frontPermission();  // oldest pending, or nullptr
void decideFront(Decision d);
void removePermission(uint16_t id);

void stateHousekeeping();
void stateResetAll();             // forget every session, approval and usage figure (debug "reset")
extern char deckSolo[12];         // debug "solo <prefix>": ignore sessions whose id doesn't start with it       // expire stale sessions/approvals; call from loop()

const char* stateLabel(SessionState s);
void copyStr(char* dst, size_t cap, const char* src);
