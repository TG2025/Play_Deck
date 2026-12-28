// Signed HTTP API for the helper on the computer (plugin/scripts/playdeck.py).
//
// Protocol 2: a request can carry "agent", the assistant it is about; without it that is
// Claude Code. A helper checks "v" in the reply of /api/ping before it uses anything new.
//
// Every request is a POST with a JSON body and two headers:
//   X-Deck-Nonce: random hex (16–64 chars), never reused
//   X-Deck-Sig:   hex HMAC-SHA256(key = pairing code, "POST\n" + path + "\n" + nonce + "\n" + body)
// Every response carries
//   X-Deck-Sig:   hex HMAC-SHA256(key = pairing code, "RESP\n" + nonce + "\n" + body)
// so the helper can tell a real answer from the device apart from a spoofed one.
// The pairing code itself never crosses the network.

#include "deck_server.h"
#include "keyboard.h"
#include "deck_clock.h"
#include "deck_state.h"
#include "config.h"

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "mbedtls/md.h"
#include <time.h>
#include <sys/time.h>
#include "wifi_setup.h"
#include "ui.h"

static WebServer server(DECK_HTTP_PORT);
static Preferences prefs;

static NetState state = NET_SETUP;
static String ssid, password;
static uint32_t connectStarted = 0;
static uint32_t setupStarted = 0;
static uint8_t connectAttempts = 0;
static bool serverStarted = false;

static long tzOff = 0;            // seconds east of UTC, from the helper

static char token[13] = {0};       // 12 chars, no dashes — the HMAC key
static char tokenPretty[15] = {0}; // ABCD-EFGH-JKLM for the screen
static bool paired = false;
static uint32_t heardMs = 0, wrongCodeMs = 0;
static const uint32_t WRONG_CODE_SHOW_MS = 3UL * 60UL * 1000UL;  // the helper retries every 30 s

static String currentNonce;
static uint32_t recentNonces[128];  // several assistants poll every second
static uint8_t recentNonceIdx = 0;

// ---------------------------------------------------------------------------
// Pairing code
// ---------------------------------------------------------------------------
static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // 32 symbols, no 0/O/1/I

static void formatToken() {
  snprintf(tokenPretty, sizeof(tokenPretty), "%.4s-%.4s-%.4s", token, token + 4, token + 8);
}

void regeneratePairingCode() {
  for (int i = 0; i < 12; i++) token[i] = ALPHABET[esp_random() & 31];
  token[12] = '\0';
  formatToken();
  paired = false;
  heardMs = wrongCodeMs = 0;
  prefs.putString("token", token);
  prefs.putBool("paired", false);
  uiDirty = true;
}

const char* pairingCode() { return tokenPretty; }
bool isPaired() { return paired; }
uint32_t computerHeardMs() { return heardMs; }
uint32_t oldCodeMs() { return wrongCodeMs; }
bool oldCodeSeen() { return wrongCodeMs && deckMillis() - wrongCodeMs < WRONG_CODE_SHOW_MS; }

// ---------------------------------------------------------------------------
// Signing
// ---------------------------------------------------------------------------
static void hmacHex(const String& msg, char out[65]) {
  uint8_t mac[32];
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                  (const uint8_t*)token, strlen(token),
                  (const uint8_t*)msg.c_str(), msg.length(), mac);
  for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", mac[i]);
  out[64] = '\0';
}

static bool constantTimeEq(const char* a, const char* b, size_t n) {
  uint8_t diff = 0;
  for (size_t i = 0; i < n; i++) diff |= (uint8_t)(a[i] ^ b[i]);
  return diff == 0;
}

static uint32_t fnv1a(const String& s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
  return h;
}

static bool nonceSeen(const String& nonce) {
  uint32_t h = fnv1a(nonce);
  for (uint32_t r : recentNonces) if (r == h) return true;
  recentNonces[recentNonceIdx] = h;
  recentNonceIdx = (recentNonceIdx + 1) % 128;
  return false;
}

// Returns true and fills `body` if the request is correctly signed.
static bool authenticate(String& body) {
  String nonce = server.header("X-Deck-Nonce");
  String sig = server.header("X-Deck-Sig");
  sig.toLowerCase();
  body = server.arg("plain");
  if (server.method() != HTTP_POST || nonce.length() < 16 || nonce.length() > 64 ||
      sig.length() != 64 || body.length() > 4096) {
    return false;
  }
  char expect[65];
  hmacHex("POST\n" + server.uri() + "\n" + nonce + "\n" + body, expect);
  if (!constantTimeEq(expect, sig.c_str(), 64)) {  // a helper, but paired with another code
    wrongCodeMs = max<uint32_t>(1, deckMillis());
    uiDirty = true;
    return false;
  }
  if (nonceSeen(nonce)) return false;

  currentNonce = nonce;
  if (!paired) {
    paired = true;
    prefs.putBool("paired", true);
    uiDirty = true;
  }
  return true;
}

static void reply(const String& body) {
  char sig[65];
  hmacHex("RESP\n" + currentNonce + "\n" + body, sig);
  server.sendHeader("X-Deck-Sig", sig);
  server.send(200, "application/json", body);
}

static void unauthorized() {
  server.send(401, "application/json", "{\"error\":\"unauthorized\"}");
}

// Every request carries ts (epoch ms) and tz (UTC offset): enough to run the clock
// screen even without NTP.
static void syncClock(JsonObject req) {
  if (!req["tz"].isNull()) {
    long tz = req["tz"];
    if (tz != tzOff && tz > -16 * 3600 && tz < 16 * 3600) {
      tzOff = tz;
      prefs.putLong("tz", tz);  // only written when it changes
    }
  }
  uint64_t ts = req["ts"] | (uint64_t)0;
  if (ts > 1700000000000ULL) {
    time_t sec = (time_t)(ts / 1000);
    time_t now = time(nullptr);
    if (now < 1700000000 || llabs((long long)now - (long long)sec) > 2) {
      struct timeval tv = {sec, (suseconds_t)((ts % 1000) * 1000)};
      settimeofday(&tv, nullptr);
    }
  }
}

long deckTzOffset() { return tzOff; }

// Wrap a handler: authenticate, parse JSON, run, reply.
template <typename F>
static void handleSigned(F fn, bool wakes = true) {
  String body;
  if (!authenticate(body)) { unauthorized(); return; }
  JsonDocument req;
  if (deserializeJson(req, body)) {
    reply("{\"error\":\"bad json\"}");
    return;
  }
  syncClock(req.as<JsonObject>());
  // Capture mode (debug "solo <prefix>"): only scripted sessions reach the screen
  const char* sid = req["sid"] | "";
  if (deckSolo[0] && *sid && strncmp(sid, deckSolo, strlen(deckSolo)) != 0) {
    reply("{\"ok\":true,\"ignored\":true}");
    return;
  }
  if (server.uri() != "/api/debug") heardMs = max<uint32_t>(1, deckMillis());  // debug tools aren't a helper
  if (wakes) lastWakeMs = deckMillis();  // news lights the screen; the helper's polling doesn't
  JsonDocument res;
  fn(req.as<JsonObject>(), res);
  String out;
  serializeJson(res, out);
  reply(out);
}

// ---------------------------------------------------------------------------
// Handlers
// ---------------------------------------------------------------------------
static SessionState parseState(const char* s) {
  if (!s) return ST_IDLE;
  if (!strcmp(s, "thinking")) return ST_THINKING;
  if (!strcmp(s, "tool")) return ST_TOOL;
  if (!strcmp(s, "waiting")) return ST_WAITING;
  if (!strcmp(s, "done")) return ST_DONE;
  if (!strcmp(s, "error")) return ST_ERROR;
  return ST_IDLE;
}

static int requestAgent(JsonObject req) {
  int a = agentFor(req["agent"] | "");
  agentSetOn(a, true);
  return a;
}

static void applyCommon(Session* s, JsonObject req) {
  s->lastSeen = deckMillis();
  if (req["send"].is<bool>()) s->canSend = req["send"];
  if (req["proj"].is<const char*>()) copyStr(s->project, sizeof(s->project), req["proj"]);
  if (req["model"].is<const char*>()) copyStr(s->model, sizeof(s->model), req["model"]);
  if (req["ui"].is<const char*>()) s->ui = strcmp(req["ui"], "vscode") ? UI_CLI : UI_VSCODE;
}

static void onEvent(JsonObject req, JsonDocument& res) {
  const char* sid = req["sid"] | "";
  const char* st = req["st"] | "idle";
  if (!*sid) { res["error"] = "sid"; return; }

  if (!strcmp(st, "end")) {
    endSession(sid);
    res["ok"] = true;
    return;
  }

  Session* s = findOrCreateSession(sid, requestAgent(req));
  applyCommon(s, req);
  uint64_t ts = req["ts"] | (uint64_t)0;
  if (ts >= s->lastTs) {  // async hooks can arrive out of order
    s->lastTs = ts;
    SessionState ns = parseState(st);
    if (ns != s->state) s->stateSince = deckMillis();
    s->state = ns;
    copyStr(s->activity, sizeof(s->activity), req["txt"] | "");
    if (ns == ST_DONE || ns == ST_WAITING || ns == ST_ERROR) {
      lastDoneFlash = deckMillis();
      if (sessionShown(*s)) focusedSession = s - sessions;  // bring the session that needs attention forward
    }
  }
  uiDirty = true;
  res["ok"] = true;
}

static TaskStatus parseTaskStatus(const char* s) {
  if (s && s[0] == 'c') return TASK_DONE;
  if (s && s[0] == 'a') return TASK_ACTIVE;
  return TASK_PENDING;
}

static void onTasks(JsonObject req, JsonDocument& res) {
  const char* sid = req["sid"] | "";
  if (!*sid) { res["error"] = "sid"; return; }
  Session* s = findOrCreateSession(sid, requestAgent(req));
  applyCommon(s, req);
  uint64_t ts = req["ts"] | (uint64_t)0;
  if (ts >= s->lastTaskTs) {
    s->lastTaskTs = ts;
    s->taskCount = 0;
    JsonArray items = req["items"];
    for (JsonArray item : items) {
      if (s->taskCount >= MAX_TASKS) break;
      Task& t = s->tasks[s->taskCount++];
      copyStr(t.text, sizeof(t.text), item[0] | "");
      t.status = parseTaskStatus(item[1] | "p");
    }
    s->tasksDone = req["done"] | 0;
    s->tasksTotal = req["total"] | s->taskCount;
  }
  uiDirty = true;
  res["ok"] = true;
}

// Limits: pct, seconds until it resets, label. h5/d7 are Claude Code's older names for l1/l2.
static void applyLimit(Limit& l, JsonVariant pct, JsonVariant reset, JsonVariant label) {
  if (pct.isNull()) return;
  l.pct = constrain((int)pct, 0, 100);
  long r = reset | -1L;  // "seconds from now", so the deck needs no clock
  l.resetAt = r >= 0 ? deckMillis() + (uint32_t)r * 1000UL : 0;
  if (label.is<const char*>()) copyStr(l.label, sizeof(l.label), label);
}

static void onStatus(JsonObject req, JsonDocument& res) {
  const char* sid = req["sid"] | "";
  int agent = requestAgent(req);
  if (*sid) {
    Session* s = findOrCreateSession(sid, agent);
    applyCommon(s, req);
    if (!req["ctx"].isNull()) s->ctxPct = constrain((int)req["ctx"], 0, 100);
    if (!req["ctxk"].isNull()) s->ctxK = constrain((int)req["ctxk"], 0, 9999);
    if (!req["cost"].isNull()) s->costUsd = req["cost"];
  }
  Limit* l = agents[agent].limits;
  applyLimit(l[0], req["h5"], req["h5r"], JsonVariant());
  applyLimit(l[1], req["d7"], req["d7r"], JsonVariant());
  applyLimit(l[0], req["l1"], req["l1r"], req["l1n"]);
  applyLimit(l[1], req["l2"], req["l2r"], req["l2n"]);
  uiDirty = true;
  res["ok"] = true;
}

static void onPermission(JsonObject req, JsonDocument& res) {
  uint16_t timeoutS = req["timeout"] | 60;
  Permission* p = addPermission(req["sid"] | "", req["proj"] | "", req["tool"] | "?",
                                req["detail"] | "", timeoutS);
  if (!p) { res["id"] = 0; res["error"] = "busy"; return; }
  p->canAlways = req["always"] | false;
  p->agent = requestAgent(req);
  Session* s = findOrCreateSession(p->sid, p->agent);
  applyCommon(s, req);
  res["id"] = p->id;
}

static void onPermissionPoll(JsonObject req, JsonDocument& res) {
  Permission* p = findPermission(req["id"] | 0);
  if (!p) { res["decision"] = "gone"; return; }
  p->lastPoll = deckMillis();
  switch (p->decision) {
    case DEC_ALLOW: res["decision"] = "allow"; break;
    case DEC_DENY:  res["decision"] = "deny"; break;
    case DEC_DEFER: res["decision"] = "defer"; break;
    case DEC_ALWAYS: res["decision"] = "always"; break;
    default:        res["decision"] = "pending"; break;
  }
  if (p->decision != DEC_PENDING) removePermission(p->id);  // answer delivered
}

static void onPermissionCancel(JsonObject req, JsonDocument& res) {
  removePermission(req["id"] | 0);
  res["ok"] = true;
}

// The helper checks the connection. With "show", the deck says hello on its screen too.
static void onPing(JsonObject req, JsonDocument& res) {
  res["ok"] = true;
  res["v"] = 2;
  res["fw"] = FW_VERSION;
  res["sessions"] = sessionCount();
  if (req["show"] | false) {
    lastWakeMs = deckMillis();
    res["shown"] = uiShowPing(req["proj"] | "");
  }
  Session* s = findSession(req["sid"] | "");
  if (s) s->lastSeen = deckMillis();  // still open, however quiet
}

// The helper's background waiter asks for a command picked on the deck. Taking it
// clears it, so each command is delivered once. The asking also shows that the session is
// still open. "known": false asks the helper to introduce a session this deck doesn't have
// (it restarted); not when the list is full, or sessions would keep pushing each other out.
static void onCmdTake(JsonObject req, JsonDocument& res) {
  Session* s = findSession(req["sid"] | "");
  if (s) s->lastSeen = deckMillis();
  else if (sessionCount() < MAX_SESSIONS) res["known"] = false;
  if (!s || !s->pendingCmd[0]) { res["cmd"] = nullptr; return; }
  res["cmd"] = s->pendingCmd;
  s->pendingCmd[0] = '\0';
  lastCmdTaken = deckMillis();
  uiDirty = true;
}

// The same for all sessions of the helper's listener at once: {"sids": [...]}
static void onCmdPoll(JsonObject req, JsonDocument& res) {
  JsonObject cmds = res["cmds"].to<JsonObject>();
  JsonArray unknown = res["unknown"].to<JsonArray>();
  int room = MAX_SESSIONS - sessionCount();
  for (JsonVariant v : req["sids"].as<JsonArray>()) {
    const char* sid = v | "";
    Session* s = findSession(sid);
    if (!s) {
      if (*sid && room-- > 0) unknown.add(String(sid));
      continue;
    }
    s->lastSeen = deckMillis();
    if (!s->pendingCmd[0]) continue;
    cmds[String(sid)] = String(s->pendingCmd);
    s->pendingCmd[0] = '\0';
    lastCmdTaken = deckMillis();
    uiDirty = true;
  }
}

// Which assistants are connected on the computer, with their names, colours and keys
static void onAgents(JsonObject req, JsonDocument& res) {
  for (JsonObject o : req["agents"].as<JsonArray>()) {
    const char* id = o["id"] | "";
    if (!*id) continue;
    int i = agentFor(id);
    Agent& a = agents[i];
    if (strncmp(a.id, id, sizeof(a.id) - 1)) continue;  // no room for one more
    if (o["name"].is<const char*>()) copyStr(a.name, sizeof(a.name), o["name"]);
    if (o["color"].is<const char*>()) {
      uint32_t rgb = strtoul(o["color"], nullptr, 16);
      a.r = rgb >> 16; a.g = rgb >> 8; a.b = rgb;
    }
    static const char* const UIS[2] = {"cli", "vscode"};
    for (int ui = 0; ui < 2; ui++) {
      JsonObject k = o["keys"][UIS[ui]];
      if (k["talk"].is<const char*>()) kbParseKey(k["talk"], a.talk[ui]);
      if (k["stop"].is<const char*>()) kbParseKey(k["stop"], a.stop[ui]);
    }
    agentSetOn(i, o["on"] | true);
  }
  uiDirty = true;
  res["ok"] = true;
}

// The helper can replace the prompts in the Send list.
static void onPrompts(JsonObject req, JsonDocument& res) {
  // With "sid": that session's project prompts (an empty list clears them).
  // Without: the general prompts every session gets.
  const char* sid = req["sid"] | "";
  JsonArray items = req["items"];
  if (*sid && !items.isNull()) {
    Session* s = findOrCreateSession(sid, requestAgent(req));
    applyCommon(s, req);
    uint8_t n = 0;
    for (JsonVariant v : items) {
      const char* t = v | "";
      if (!*t || n >= MAX_PROMPTS) continue;
      copyStr(s->projPrompts[n++], PROMPT_LEN, t);
    }
    s->projPromptCount = n;
  } else if (!items.isNull()) {
    uint8_t n = 0;
    for (JsonVariant v : items) {
      const char* t = v | "";
      if (!*t || n >= MAX_PROMPTS) continue;
      copyStr(prompts[n++], PROMPT_LEN, t);
    }
    if (n) promptCount = n;
  }
  // Claude Code's voice keys, e.g. {"vscode": "tap cmd+d", "cli": "hold space"}
  JsonObject keys = req["keys"];
  if (keys["vscode"].is<const char*>()) res["vscode"] = kbParseKey(keys["vscode"], agents[0].talk[UI_VSCODE]);
  if (keys["cli"].is<const char*>()) res["cli"] = kbParseKey(keys["cli"], agents[0].talk[UI_CLI]);
  uiDirty = true;
  res["ok"] = true;
}

// Debug commands (see uiDebugCommand): used by tools/screenshot.py; a dev build has more
static void onDebug(JsonObject req, JsonDocument& res) {
  res["result"] = uiDebugCommand(req["cmd"] | "");
}

// Debug: the current screen as raw RGB565, streamed band by band. The request is signed
// like every other; the reply is only pixels, so it isn't.
static void onShot() {
  String body;
  if (!authenticate(body)) { unauthorized(); return; }
  server.setContentLength(SCREEN_W * SCREEN_H * 2);
  server.send(200, "application/octet-stream", "");
  uiScreenshot([](const uint8_t* data, size_t len) { server.sendContent((const char*)data, len); });
}

static void setupRoutes() {
  static const char* headerKeys[] = {"X-Deck-Nonce", "X-Deck-Sig"};
  server.collectHeaders(headerKeys, 2);

  // Unauthenticated discovery: says what this is, nothing more.
  server.on("/hello", HTTP_GET, []() {
    server.send(200, "application/json", "{\"app\":\"claude-deck\",\"name\":\"PlayDeck\",\"v\":1}");
  });

  server.on("/api/ping", HTTP_POST, []() {
    handleSigned(onPing, false);
  });
  server.on("/api/event", HTTP_POST, []() { handleSigned(onEvent); });
  server.on("/api/tasks", HTTP_POST, []() { handleSigned(onTasks); });
  server.on("/api/status", HTTP_POST, []() { handleSigned(onStatus); });
  server.on("/api/perm", HTTP_POST, []() { handleSigned(onPermission); });
  server.on("/api/perm/poll", HTTP_POST, []() { handleSigned(onPermissionPoll); });
  server.on("/api/perm/cancel", HTTP_POST, []() { handleSigned(onPermissionCancel); });
  server.on("/api/cmd/take", HTTP_POST, []() { handleSigned(onCmdTake, false); });
  server.on("/api/cmd/poll", HTTP_POST, []() { handleSigned(onCmdPoll, false); });
  server.on("/api/agents", HTTP_POST, []() { handleSigned(onAgents, false); });
  server.on("/api/prompts", HTTP_POST, []() { handleSigned(onPrompts); });
  server.on("/api/debug", HTTP_POST, []() { handleSigned(onDebug); });
  server.on("/api/shot", HTTP_POST, onShot);

  server.onNotFound([]() { server.send(404, "application/json", "{\"error\":\"not found\"}"); });
}

// The connected assistants and the chosen one survive a restart
static void loadAgents() {
  String on = prefs.getString("agents", "");
  for (int from = 0; from < (int)on.length();) {
    int to = on.indexOf(',', from);
    if (to < 0) to = on.length();
    int i = agentFor(on.substring(from, to).c_str());
    if (to > from) agents[i].on = true;
    from = to + 1;
  }
  int chosen = findAgent(prefs.getString("agent", "").c_str());
  selectedAgent = chosen >= 0 && agents[chosen].on ? chosen : -1;
}

static void saveAgents() {
  agentsChanged = false;
  if (deckSolo[0]) return;  // capture mode
  String on;
  for (auto& a : agents) if (a.id[0] && a.on) on += (on.length() ? "," : "") + String(a.id);
  if (prefs.getString("agents", "") != on) prefs.putString("agents", on);
  String chosen = selectedAgent >= 0 ? agents[selectedAgent].id : "";
  if (prefs.getString("agent", "") != chosen) prefs.putString("agent", chosen);
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
static void startConnect() {
  Serial.printf("[net] connecting to %s\n", ssid.c_str());
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), password.c_str());
  connectStarted = millis();
  state = NET_CONNECTING;
  uiDirty = true;
}

void netBegin() {
  prefs.begin("claudedeck", false);
  tzOff = prefs.getLong("tz", 0);
  String saved = prefs.getString("token", "");
  if (saved.length() == 12) {
    copyStr(token, sizeof(token), saved.c_str());
    formatToken();
    paired = prefs.getBool("paired", false);
  } else {
    regeneratePairingCode();
  }
  loadAgents();
  setupRoutes();

  if (!wifiLoadSaved(ssid, password)) {
    Serial.println("[net] no WiFi saved, starting setup");
    netStartSetup();
    return;
  }
  WiFi.setHostname(DECK_HOSTNAME);  // must come before mode()/begin() on core 3.x
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);  // lower latency for approvals
  startConnect();
}

void netStartSetup() {
  if (state == NET_SETUP && setupStarted) return;
  if (serverStarted) { server.stop(); serverStarted = false; }
  MDNS.end();
  state = NET_SETUP;
  setupStarted = millis();
  wifiSetupBegin();
}

void netRetry() { ESP.restart(); }  // simplest clean way out of AP mode

bool netHasSavedWifi() { return ssid.length() > 0; }

void netLoop() {
  if (agentsChanged) saveAgents();
  if (state == NET_SETUP) {
    wifiSetupLoop();
    // A saved network that was just temporarily down: try it again after 10 minutes.
    if (netHasSavedWifi() && millis() - setupStarted > 10UL * 60UL * 1000UL) netRetry();
    return;
  }
  bool up = WiFi.status() == WL_CONNECTED;

  if (state == NET_CONNECTING && up) {
    Serial.printf("[net] online at %s (%s.local)\n", WiFi.localIP().toString().c_str(), DECK_HOSTNAME);
    connectAttempts = 0;
    MDNS.end();
    if (MDNS.begin(DECK_HOSTNAME)) {
      MDNS.addService("http", "tcp", DECK_HTTP_PORT);
      MDNS.addServiceTxt("http", "tcp", "app", "claude-deck");
    }
    if (!serverStarted) { server.begin(); serverStarted = true; }
    configTime(0, 0, "pool.ntp.org", "time.google.com");  // UTC; the helper sends the offset
    state = NET_ONLINE;
    uiDirty = true;
  } else if (state == NET_ONLINE && !up) {
    Serial.println("[net] WiFi lost");
    state = NET_CONNECTING;
    connectStarted = millis();
    uiDirty = true;
  } else if (state == NET_CONNECTING && millis() - connectStarted > 30000) {
    // Never connected since boot after two tries: the password is probably wrong.
    if (++connectAttempts >= 2 && !isPaired()) netStartSetup();
    else startConnect();  // auto-reconnect stalled; kick it
  }

  if (serverStarted) server.handleClient();
}

NetState netState() { return state; }
const char* netSSID() { return ssid.c_str(); }
String netIP() { return state == NET_ONLINE ? WiFi.localIP().toString() : String(""); }
