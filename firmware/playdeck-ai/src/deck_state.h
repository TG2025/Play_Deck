// What the deck knows about Claude Code: sessions, tasks, usage, approvals.
// Everything here is touched only from loop() (Core 1), so no locking.
#pragma once

#include <Arduino.h>
#include "config.h"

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

struct Session {
  bool used;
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
  uint8_t ui;            // KeyUi: which Claude Code surface (decides the voice key)

  // The project's own prompts (.claude/playdeck.json), listed before the general ones
  uint8_t projPromptCount;
  char projPrompts[MAX_PROMPTS][PROMPT_LEN];
};

// Plan limits are account-wide, so they're global rather than per session.
struct UsageLimits {
  int8_t pct5h = -1;
  uint32_t reset5hAt = 0;  // millis() when the window resets (0 = unknown)
  int8_t pct7d = -1;
  uint32_t reset7dAt = 0;
  uint32_t updatedAt = 0;
};

enum Decision : uint8_t { DEC_PENDING = 0, DEC_ALLOW, DEC_DENY, DEC_DEFER, DEC_ALWAYS };

struct Permission {
  bool used;
  uint16_t id;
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
  bool canAlways;        // Claude Code offered a rule, so "allow for session" is possible
};

extern Session sessions[MAX_SESSIONS];
extern UsageLimits usage;
extern Permission permissions[MAX_PERMISSIONS];
extern int focusedSession;     // index into sessions[], -1 if none
extern uint32_t lastDoneFlash; // millis() of the last "turn finished" event
extern volatile bool uiDirty;  // something changed — redraw
extern uint32_t lastWakeMs;    // millis() of the last event or input (backlight)
extern uint32_t lastCmdTaken;  // millis() when the helper last fetched a deck command

// Prompts offered in the "Send to Claude" list (defaults, or sent by the helper)
extern char prompts[MAX_PROMPTS][PROMPT_LEN];
extern uint8_t promptCount;
// The Send list for a session: its project prompts, then the general prompts
int sessionPromptCount(const Session* s);
const char* sessionPrompt(const Session* s, int i);

Session* findOrCreateSession(const char* sid);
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
