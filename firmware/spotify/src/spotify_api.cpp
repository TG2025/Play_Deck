/*
 * Spotify API handling for Spotify Controller ESP32-S3
 * 
 * This file contains all the Spotify API-related functions and definitions
 * for the Spotify Controller project.
 */

#include "spotify_api.h"
#include "config_manager.h"
#include "wifi_manager.h"
#include "ap_server.h"
#include <base64.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "cert.h"
#include "log.h"

// Spotify authentication status
bool spotifyAuthenticated = false;

// Global authentication server
ESPWebServerSecure* authServer = nullptr;

// ---- Rate-limit (HTTP 429) gates, one per endpoint family ----
// Spotify penalizes endpoint families independently: a /me/library penalty
// can run for many hours (observed: ~22 h Retry-After) while /me/player
// works fine. A single global gate would freeze playback polling over a
// cosmetic liked-status penalty, so each family gets its own gate.
//
// Server Retry-After values are capped per scope: while capped-out we
// re-probe with a single request per window — negligible traffic, but the
// UI recovers promptly if the penalty lifts early, and a multi-hour value
// can't freeze the screen.
enum RateLimitScope { RL_PLAYER = 0, RL_LIBRARY = 1, RL_AUTH = 2 };
static unsigned long s_rateLimitedUntil[3] = {0, 0, 0};
static const unsigned long RL_CAP_MS[3] = {
  5UL * 60UL * 1000UL,   // RL_PLAYER: probe every 5 min so the UI recovers fast
  30UL * 60UL * 1000UL,  // RL_LIBRARY: liked status is cosmetic, probe slowly
  5UL * 60UL * 1000UL,   // RL_AUTH: accounts.spotify.com token endpoint
};

// Consecutive failed silent auth retries (setupSpotifyAuth refresh path).
// Core 1 uses this to escalate from "Reconnecting..." to the IP/QR screen.
static int s_authFailCount = 0;

static bool scopeRateLimited(RateLimitScope scope) {
  return (long)(millis() - s_rateLimitedUntil[scope]) < 0;
}

// Exported: the player scope — what polling and the UI countdown care about.
bool spotifyRateLimited() {
  return scopeRateLimited(RL_PLAYER);
}

int spotifyRateLimitSecondsLeft() {
  if (!scopeRateLimited(RL_PLAYER)) return 0;
  return (int)((s_rateLimitedUntil[RL_PLAYER] - millis()) / 1000) + 1;
}

int spotifyAuthFailCount() {
  return s_authFailCount;
}

// --- Account status (see SpotifyAccountIssue) ---
// Written from both cores; plain fixed buffers so a racing read can at worst
// see a half-updated name, never a dangling String.
static volatile SpotifyAccountIssue s_accountIssue = ACCOUNT_OK;
static char s_accountName[64] = "";
static char s_accountProduct[16] = "";

// main.cpp escalates to the login (IP/QR) screen at this many failed retries.
static const int AUTH_FAIL_ESCALATE = 5;

SpotifyAccountIssue spotifyAccountIssue() { return s_accountIssue; }
String spotifyAccountName() { return String(s_accountName); }
String spotifyAccountProduct() { return String(s_accountProduct); }

static void setAccountIssue(SpotifyAccountIssue issue) {
  if (s_accountIssue == issue) return;
  s_accountIssue = issue;
  static const char* kNames[] = {"ok", "premium required", "account not allowed", "login expired"};
  LOGI("auth", "account status: %s", kNames[issue]);
}

// Clear one specific issue (leaves any other issue in place).
static void clearAccountIssue(SpotifyAccountIssue issue) {
  if (s_accountIssue == issue) setAccountIssue(ACCOUNT_OK);
}

// Interpret a 403 body. PREMIUM_REQUIRED is explicit in player errors. For
// non-player calls (polling, profile) any other 403 means the account isn't
// allowed to use this app (not the owner, not in User Management). Player
// commands also return 403 for normal restrictions (e.g. no previous track),
// so they only ever flag Premium.
static void noteForbidden(const String& body, bool playerCommand) {
  if (body.indexOf("PREMIUM_REQUIRED") >= 0) {
    setAccountIssue(ACCOUNT_PREMIUM_REQUIRED);
  } else if (!playerCommand) {
    setAccountIssue(ACCOUNT_NOT_ALLOWED);
  }
}

// Record a 429 response for one endpoint family, honoring Retry-After
// (seconds) up to the scope's cap. Requires configureHttpsClient() to have
// been called so the header is collected.
static void noteRateLimit(HTTPClient& https, RateLimitScope scope) {
  long retrySec = 30;
  if (https.hasHeader("Retry-After")) {
    long fromHeader = https.header("Retry-After").toInt();
    if (fromHeader > 0) retrySec = fromHeader;
  }
  unsigned long waitMs = (unsigned long)retrySec * 1000UL;
  if (waitMs > RL_CAP_MS[scope]) waitMs = RL_CAP_MS[scope];
  s_rateLimitedUntil[scope] = millis() + waitMs + random(0, 2000);
  static const char* kScopeName[] = {"player", "library", "auth"};
  LOGW("api", "429 on %s endpoints - server asks %ld s, backing off %lu s",
       kScopeName[scope], retrySec, (unsigned long)(waitMs / 1000UL));
}

// Common setup for outbound HTTPS calls: certificate mode, timeouts (a stalled
// TLS handshake or read otherwise blocks Core 0 indefinitely), and Retry-After
// header collection for the 429 gate.
static void configureHttpsClient(WiFiClientSecure& client, HTTPClient& https) {
  client.setInsecure(); // Skip certificate validation for development
  client.setHandshakeTimeout(10); // seconds
  https.setConnectTimeout(10000); // ms
  https.setTimeout(10000);        // ms
  static const char* kCollectHeaders[] = {"Retry-After"};
  https.collectHeaders(kCollectHeaders, 1);
}

// Stack monitoring
void checkStack() {
  UBaseType_t uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);
  Serial.printf("Stack high water mark: %u\n", uxHighWaterMark);
}

// Spotify authentication setup
// Called repeatedly (boot, 30 s silent retries, 5 s OAuth-wait checks) —
// keep the steady-state output to one line per attempt at most.
void setupSpotifyAuth() {
  // Load configuration
  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("auth", "config load failed, cannot authenticate");
    return;
  }

  // Check if Spotify credentials are available
  if (config.spotifyClientId.length() == 0 || config.spotifyClientSecret.length() == 0) {
    LOGD("auth", "no Spotify credentials configured yet");
    return;
  }

  // Get device IP address
  String ipAddress = getIPAddress();
  if (ipAddress == "Not connected") {
    LOGW("auth", "no WiFi connection, cannot authenticate");
    return;
  }

  // Check if we already have a refresh token
  if (config.spotifyRefreshToken.length() > 0) {
    if (refreshSpotifyToken()) {
      spotifyAuthenticated = true;
      s_authFailCount = 0;
      LOGI("auth", "authenticated");
      // Once per boot/account: learn who is logged in (and whether they're
      // Premium) so the setup page and screen can say so.
      if (s_accountName[0] == '\0') {
        String name;
        fetchSpotifyDisplayName(name);
      }
    } else {
      spotifyAuthenticated = false;
      s_authFailCount++;
      LOGW("auth", "token refresh failed (attempt %d)", s_authFailCount);
    }
    return;
  }

  // No tokens yet — user must run the browser OAuth flow. Print the
  // instructions once per boot, not on every 5 s re-check.
  static bool instructionsPrinted = false;
  if (!instructionsPrinted) {
    instructionsPrinted = true;
    LOGI("auth", "authorization required - open https://%s and click 'Authenticate with Spotify'",
         getIPAddress().c_str());
  }

  // We'll set authenticated to false until the callback completes
  spotifyAuthenticated = false;
}

// Exchange authorization code for tokens
bool exchangeAuthCodeForTokens(String authCode) {
  // Load configuration
  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("auth", "config load failed, cannot exchange auth code");
    return false;
  }

  // Check if Spotify credentials are available
  if (config.spotifyClientId.length() == 0 || config.spotifyClientSecret.length() == 0) {
    LOGW("auth", "no Spotify credentials, cannot exchange auth code");
    return false;
  }

  // Create redirect URI
  String ipAddress = getIPAddress();

  // If we're in AP mode, use the AP IP address
  if (WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA) {
    ipAddress = getAPIPAddress();
  }

  String redirectUri = "https://" + ipAddress + "/callback";
  LOGI("auth", "exchanging auth code (redirect %s)", redirectUri.c_str());

  // Create HTTPS client objects
  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  if (!https.begin(client, "https://accounts.spotify.com/api/token")) {
    LOGE("auth", "HTTPS setup failed for token exchange");
    return false;
  }

  // Create authorization header with base64 encoded client ID and secret
  String credentials = config.spotifyClientId + ":" + config.spotifyClientSecret;
  String auth = "Basic " + base64::encode(credentials);
  https.addHeader("Authorization", auth);
  https.addHeader("Content-Type", "application/x-www-form-urlencoded");

  // Prepare request body (never logged — it contains the auth code)
  String requestBody = "grant_type=authorization_code&"
                      "code=" + urlEncode(authCode) + "&"
                      "redirect_uri=" + urlEncode(redirectUri);

  https.addHeader("Content-Length", String(requestBody.length()));
  int httpResponseCode = https.POST(requestBody);

  bool success = false;

  if (httpResponseCode == HTTP_CODE_OK) {
    String response = https.getString();

    // Parse JSON response
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, response);

    if (error) {
      LOGE("auth", "token response JSON parse failed: %s", error.c_str());
    } else {
      if (doc["access_token"].is<String>() && doc["refresh_token"].is<String>()) {
        String accessToken = doc["access_token"].as<String>();
        String refreshToken = doc["refresh_token"].as<String>();
        int expiresIn = doc["expires_in"].as<int>();

        // Store tokens in configuration
        config.spotifyRefreshToken = refreshToken;
        config.spotifyAccessToken = accessToken;
        config.tokenExpiresAt = millis() + (expiresIn * 1000);

        if (saveConfig(config)) {
          LOGI("auth", "tokens obtained, expires in %d s", expiresIn);
          success = true;
          spotifyAuthenticated = true;
          s_authFailCount = 0;

          // A fresh login replaces whatever account was logged in before.
          s_accountName[0] = '\0';
          s_accountProduct[0] = '\0';
          setAccountIssue(ACCOUNT_OK);

          // Learn who logged in (shown on the success page), and label the
          // stored account with the real Spotify display name, but only
          // overwrite an empty/placeholder name (don't clobber a user rename).
          String displayName;
          bool gotName = fetchSpotifyDisplayName(displayName);
          String activeId = getActiveAccountId();
          if (activeId.length() > 0) {
            if (gotName) {
              std::vector<SpotifyAccount> accts = getStoredAccounts();
              for (auto& a : accts) {
                if (a.id == activeId) {
                  if (a.name.length() == 0 || a.name.startsWith("New Account")) {
                    setAccountName(activeId, displayName);
                    LOGI("auth", "account named: %s", displayName.c_str());
                  }
                  break;
                }
              }
            }
          }
        } else {
          LOGE("auth", "failed to save tokens to configuration");
        }
      } else {
        LOGE("auth", "tokens missing in response");
      }
    }
  } else if (httpResponseCode == 429) {
    noteRateLimit(https, RL_AUTH);
  } else {
    LOGE("auth", "token exchange failed (%d): %s", httpResponseCode, https.getString().c_str());
  }

  // Cleanup
  https.end();

  return success;
}

// Helper function to URL encode strings
String urlEncode(String str) {
  String encodedString = "";
  char c;
  char code0;
  char code1;
  
  for (int i = 0; i < str.length(); i++) {
    c = str.charAt(i);
    if (c == ' ') {
      encodedString += '+';
    } else if (isalnum(c)) {
      encodedString += c;
    } else {
      code1 = (c & 0xf) + '0';
      if ((c & 0xf) > 9) {
        code1 = (c & 0xf) - 10 + 'A';
      }
      c = (c >> 4) & 0xf;
      code0 = c + '0';
      if (c > 9) {
        code0 = c - 10 + 'A';
      }
      encodedString += '%';
      encodedString += code0;
      encodedString += code1;
    }
  }
  
  return encodedString;
}

// Check if the access token is expired and needs to be refreshed.
// Runs on every poll and every command — logs only at DEBUG to keep the
// steady-state output quiet (the refresh itself announces at INFO).
bool isAccessTokenExpired() {
  // Load configuration
  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("auth", "config load failed in expiry check, assuming expired");
    return true; // Assume expired if we can't load the config
  }

  // Check if we have an access token
  if (config.spotifyAccessToken.length() == 0) {
    LOGD("auth", "no access token, needs refresh");
    return true;
  }

  // Check if the token is expired.
  // 60-second buffer; signed-difference compare stays correct across the
  // ~49.7-day millis() rollover (a plain > comparison does not).
  if (config.tokenExpiresAt == 0 ||
      (long)(millis() - (config.tokenExpiresAt - 60000UL)) >= 0) {
    LOGD("auth", "access token expired/expiring, needs refresh");
    return true;
  }

  return false;
}

// Function to send commands to Spotify API
void sendSpotifyCommand(String command) {
  // Check if authenticated
  if (!spotifyAuthenticated) {
    LOGW("cmd", "not authenticated, dropping '%s'", command.c_str());
    return;
  }

  // During an active player penalty every request just gets another 429
  // (and can prolong the penalty) — fail fast; the UI shows the countdown.
  if (spotifyRateLimited()) {
    LOGW("cmd", "'%s' suppressed - rate-limited for %d s", command.c_str(), spotifyRateLimitSecondsLeft());
    return;
  }

  // Load configuration to get the refresh token
  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("cmd", "config load failed, dropping '%s'", command.c_str());
    return;
  }

  // Check if we need to refresh the access token
  if (isAccessTokenExpired()) {
    if (!refreshSpotifyToken() || !loadConfig(config)) {
      LOGW("cmd", "token refresh failed, dropping '%s'", command.c_str());
      return;
    }
  }

  // Only next/previous go through this generic path now. Play/pause and
  // volume use sendSpotifyPlayPause()/sendSpotifyVolume() (single request
  // from locally tracked state, no pre-GET); LIKE uses sendSpotifyLikeForUri().
  String endpoint;
  if (command == SPOTIFY_CMD_PREVIOUS) {
    endpoint = "https://api.spotify.com/v1/me/player/previous";
  } else if (command == SPOTIFY_CMD_NEXT) {
    endpoint = "https://api.spotify.com/v1/me/player/next";
  } else {
    LOGW("cmd", "unsupported command '%s'", command.c_str());
    return;
  }

  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  if (!https.begin(client, endpoint)) {
    LOGE("cmd", "HTTPS setup failed for '%s'", command.c_str());
    return;
  }
  https.addHeader("Authorization", "Bearer " + config.spotifyAccessToken);
  https.addHeader("Content-Length", "0");
  int httpResponseCode = https.POST("");

  if (httpResponseCode == HTTP_CODE_OK || httpResponseCode == HTTP_CODE_NO_CONTENT || httpResponseCode == HTTP_CODE_ACCEPTED) {
    LOGI("cmd", "%s ok (%d)", command.c_str(), httpResponseCode);
    clearAccountIssue(ACCOUNT_PREMIUM_REQUIRED);
  } else {
    String body = https.getString();
    if (httpResponseCode == 429) {
      noteRateLimit(https, RL_PLAYER);
    } else if (httpResponseCode == HTTP_CODE_UNAUTHORIZED) {
      // Token rejected mid-session — drop auth so the silent retry refreshes.
      spotifyAuthenticated = false;
    } else if (httpResponseCode == HTTP_CODE_FORBIDDEN) {
      noteForbidden(body, true);
    }
    LOGW("cmd", "%s failed (%d): %s", command.c_str(), httpResponseCode, body.substring(0, 200).c_str());
  }

  // Cleanup
  https.end();
}

// Shared auth/config preamble for the direct command senders.
static bool prepareAuthorizedRequest(SpotifyConfig& config) {
  if (!spotifyAuthenticated) {
    LOGW("cmd", "not authenticated, dropping command");
    return false;
  }
  // Fail fast during an active player penalty (see sendSpotifyCommand).
  if (spotifyRateLimited()) {
    LOGW("cmd", "suppressed - rate-limited for %d s", spotifyRateLimitSecondsLeft());
    return false;
  }
  if (!loadConfig(config)) {
    LOGW("cmd", "config load failed, dropping command");
    return false;
  }
  if (isAccessTokenExpired()) {
    if (!refreshSpotifyToken() || !loadConfig(config)) {
      LOGW("cmd", "token refresh failed, dropping command");
      return false;
    }
  }
  return true;
}

// Send play or pause in a single request based on locally tracked state.
// If play hits 404 (no active device), fall back to transferring playback
// to the first available device — same recovery the old pre-GET path had.
bool sendSpotifyPlayPause(bool play) {
  SpotifyConfig config;
  if (!prepareAuthorizedRequest(config)) return false;

  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  String endpoint = play ? "https://api.spotify.com/v1/me/player/play"
                         : "https://api.spotify.com/v1/me/player/pause";
  if (!https.begin(client, endpoint)) {
    LOGE("cmd", "HTTPS setup failed for play/pause");
    return false;
  }
  https.addHeader("Authorization", "Bearer " + config.spotifyAccessToken);
  https.addHeader("Content-Length", "0");
  int code = https.PUT("");
  bool ok = (code >= 200 && code < 300);

  if (ok) {
    LOGI("cmd", "%s ok (%d)", play ? "play" : "pause", code);
    clearAccountIssue(ACCOUNT_PREMIUM_REQUIRED);
  } else if (code == HTTP_CODE_NOT_FOUND && play) {
    // No active device — pick the first available one and start there.
    https.end();
    LOGI("cmd", "no active device (404), transferring playback");
    String deviceId = getAvailableDevice(config.spotifyAccessToken);
    if (deviceId.length() > 0 && transferPlayback(deviceId, config.spotifyAccessToken)) {
      LOGI("cmd", "playback started on %s", deviceId.c_str());
      return true;
    }
    return false;
  } else {
    String body = https.getString();
    if (code == 429) {
      noteRateLimit(https, RL_PLAYER);
    } else if (code == HTTP_CODE_UNAUTHORIZED) {
      spotifyAuthenticated = false;
    } else if (code == HTTP_CODE_FORBIDDEN) {
      noteForbidden(body, true);
    }
    LOGW("cmd", "%s failed (%d): %s", play ? "play" : "pause", code, body.substring(0, 200).c_str());
  }
  https.end();
  return ok;
}

// Set absolute volume in a single request (target computed by the caller
// from locally tracked state). 403 = device doesn't support volume control.
bool sendSpotifyVolume(int volumePercent) {
  SpotifyConfig config;
  if (!prepareAuthorizedRequest(config)) return false;

  volumePercent = constrain(volumePercent, 0, 100);

  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  String endpoint = "https://api.spotify.com/v1/me/player/volume?volume_percent=" + String(volumePercent);
  if (!https.begin(client, endpoint)) {
    LOGE("cmd", "HTTPS setup failed for volume");
    return false;
  }
  https.addHeader("Authorization", "Bearer " + config.spotifyAccessToken);
  https.addHeader("Content-Length", "0");
  int code = https.PUT("");
  bool ok = (code >= 200 && code < 300);

  if (ok) {
    LOGI("cmd", "volume -> %d%% (%d)", volumePercent, code);
    clearAccountIssue(ACCOUNT_PREMIUM_REQUIRED);
  } else {
    String body = https.getString();
    if (code == 429) {
      noteRateLimit(https, RL_PLAYER);
    } else if (code == HTTP_CODE_UNAUTHORIZED) {
      spotifyAuthenticated = false;
    } else if (code == HTTP_CODE_FORBIDDEN) {
      noteForbidden(body, true);
    }
    LOGW("cmd", "volume -> %d%% failed (%d): %s", volumePercent, code, body.substring(0, 200).c_str());
  }
  https.end();
  return ok;
}

// Check if the device is accessible on the network
void checkNetworkAccessibility() {
  String stationIP = getIPAddress();
  String apIP = getAPIPAddress();
  
  Serial.println("\n=== Network Accessibility Check ===");
  Serial.println("Current mode: " + getWiFiModeString());
  
  Serial.println("Station Mode IP (when connected to WiFi): " + stationIP);
  Serial.println("AP Mode IP (when in setup mode): " + apIP);
  
  Serial.println("\nTo verify the device is accessible on your network, try:");
  Serial.println("1. Open a web browser on your computer/phone");
  
  if (WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA) {
    // Try to use AP_SSID if available, otherwise use a generic message
    Serial.println("2. Connect to the WiFi network: " + getAPSSID());
    Serial.println("3. Navigate to: https://" + apIP + "/test");
  } else if (WiFi.status() == WL_CONNECTED) {
    Serial.println("2. Make sure your computer/phone is on the same WiFi network as the device");
    Serial.println("3. Navigate to: https://" + stationIP + "/test");
  }
  
  Serial.println("4. You should see a 'Server Test' page");
  Serial.println("If you cannot access this page, check your network settings");
  Serial.println("=================================\n");
}

// Get the first available device ID
String getAvailableDevice(const String& accessToken) {
  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  if (!https.begin(client, "https://api.spotify.com/v1/me/player/devices")) {
    LOGE("cmd", "HTTPS setup failed for device list");
    return "";
  }

  https.addHeader("Authorization", "Bearer " + accessToken);
  int httpResponseCode = https.GET();
  String deviceId = "";

  if (httpResponseCode == HTTP_CODE_OK) {
    String response = https.getString();
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, response);

    if (!error) {
      JsonArray devices = doc["devices"];
      if (devices.size() > 0) {
        // Just pick the first one for now
        // Ideally we might want to prioritize "Smartphone" or "Computer"
        deviceId = devices[0]["id"].as<String>();
        String name = devices[0]["name"].as<String>();
        LOGI("cmd", "available device: %s", name.c_str());
      } else {
        LOGW("cmd", "no available devices");
      }
    } else {
      LOGW("cmd", "device list JSON parse failed: %s", error.c_str());
    }
  } else {
    LOGW("cmd", "device list failed (%d)", httpResponseCode);
  }

  https.end();
  return deviceId;
}

// Transfer playback to a specific device
bool transferPlayback(const String& deviceId, const String& accessToken) {
  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  if (!https.begin(client, "https://api.spotify.com/v1/me/player")) {
    LOGE("cmd", "HTTPS setup failed for playback transfer");
    return false;
  }

  https.addHeader("Authorization", "Bearer " + accessToken);
  https.addHeader("Content-Type", "application/json");

  // Create JSON body: {"device_ids": ["id"], "play": true}
  JsonDocument doc;
  JsonArray ids = doc["device_ids"].to<JsonArray>();
  ids.add(deviceId);
  doc["play"] = true;

  String requestBody;
  serializeJson(doc, requestBody);

  int httpResponseCode = https.PUT(requestBody);
  bool success = (httpResponseCode == HTTP_CODE_NO_CONTENT || httpResponseCode == HTTP_CODE_OK);

  if (success) {
    LOGD("cmd", "playback transferred to %s", deviceId.c_str());
  } else {
    LOGW("cmd", "playback transfer failed (%d)", httpResponseCode);
  }

  https.end();
  return success;
}

// Escape text from Spotify (display names) before putting it in HTML.
static String htmlEscape(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

// Inline-styled boxes so they work on every page regardless of its CSS.
static const char* kOkBoxStyle =
    "text-align:left;background:#E8F5E9;border-left:4px solid #4CAF50;"
    "padding:14px 16px;border-radius:6px;margin:0 0 20px 0;font-size:15px;color:#222;";
static const char* kWarnBoxStyle =
    "text-align:left;background:#FFF3E0;border-left:4px solid #FF5500;"
    "padding:14px 16px;border-radius:6px;margin:0 0 20px 0;font-size:15px;color:#222;";

// "Connected as X" plus, if Spotify reported an account problem, what it
// means and how to fix it. Empty when there is nothing to say.
static String accountStatusHtml() {
  String html;
  String name = spotifyAccountName();
  SpotifyAccountIssue issue = spotifyAccountIssue();

  if (spotifyAuthenticated && name.length() > 0 && issue == ACCOUNT_OK) {
    html += "<div style=\"" + String(kOkBoxStyle) + "\">Connected to Spotify as <strong>" +
            htmlEscape(name) + "</strong>.</div>";
  }

  if (issue == ACCOUNT_PREMIUM_REQUIRED) {
    html += "<div style=\"" + String(kWarnBoxStyle) + "\"><strong>Spotify Premium required.</strong> ";
    if (name.length() > 0) {
      html += "The account <strong>" + htmlEscape(name) + "</strong> is not on Premium. ";
    } else {
      html += "The logged-in account is not on Premium. ";
    }
    html += "Spotify only lets apps control playback on Premium accounts. "
            "Log in again below and choose your Premium account. Spotify shows which "
            "account you're using before you accept.</div>";
  } else if (issue == ACCOUNT_NOT_ALLOWED) {
    html += "<div style=\"" + String(kWarnBoxStyle) + "\"><strong>This Spotify account can't use your app.</strong> ";
    if (name.length() > 0) {
      html += "(" + htmlEscape(name) + ") ";
    }
    html += "A personal Spotify app only works for the account that created it and up to "
            "5 accounts you add. Either log in again with the account that owns the app, or "
            "open the <a href=\"https://developer.spotify.com/dashboard\" target=\"_blank\">"
            "Developer Dashboard</a>, open your app, and add this account under "
            "<strong>User Management</strong>.</div>";
  } else if (issue == ACCOUNT_LOGIN_EXPIRED) {
    html += "<div style=\"" + String(kWarnBoxStyle) + "\"><strong>Spotify login expired.</strong> "
            "Spotify ends app logins after about 6 months, or when access is removed in your "
            "Spotify account settings. Log in again below to keep using the device.</div>";
  }
  return html;
}

// Start a simple test web server
bool startTestServer() {
  // Delete any existing server
  if (authServer != nullptr) {
    authServer->stop();
    delete authServer;
    authServer = nullptr;
    Serial.println("Stopped existing server");
  }
  
  // Create a new HTTPS server
  Serial.println("Creating new HTTPS server on port 443...");
  authServer = new ESPWebServerSecure(443);

  if (authServer == nullptr) {
    Serial.println("Failed to create HTTPS server");
    return false;
  }

  // Load embedded ECDSA certificate and private key
  authServer->setServerKeyAndCert(SERVER_KEY_DER, SERVER_KEY_DER_LEN,
                                  SERVER_CERT_DER, SERVER_CERT_DER_LEN);
  
  // Print current WiFi mode
  Serial.println("Current WiFi mode: " + getWiFiModeString());
  
  // Set up routes
  Serial.println("Setting up server routes...");
  
  // Test route
  authServer->on("/test", HTTP_GET, []() {
    Serial.println("Test route accessed!");
    String html = "<html><head>"
                  "<meta name='viewport' content='width=device-width, initial-scale=1.0'>"
                  "<style>"
                  "* { box-sizing: border-box; margin: 0; padding: 0; }"
                  "body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif; "
                  "       color: #333; line-height: 1.6; padding: 20px; max-width: 800px; margin: 0 auto; background-color: #ffffff; }"
                  "h1 { font-size: 28px; margin-bottom: 20px; font-weight: 600; color: #000000; }"
                  "p { margin-bottom: 15px; color: #333333; }"
                  "a { color: #FF5500; text-decoration: none; }"
                  "a:hover { text-decoration: underline; }"
                  ".card { background-color: #fff; border-radius: 8px; padding: 20px; margin-bottom: 20px; "
                  "       box-shadow: 0 2px 10px rgba(0,0,0,0.05); }"
                  ".btn { display: inline-block; background-color: #FF5722; color: white; padding: 10px 15px; "
                  "      border-radius: 4px; text-decoration: none; font-weight: 500; transition: all 0.3s ease; }"
                  ".btn:hover { background-color: #E64A19; transform: translateY(-2px); box-shadow: 0 2px 5px rgba(0,0,0,0.2); }"
                  ".info-row { display: flex; margin-bottom: 10px; }"
                  ".info-label { font-weight: 500; min-width: 120px; }"
                  ".success-badge { display: inline-block; background-color: #4CAF50; color: white; padding: 3px 8px; "
                  "                 border-radius: 12px; font-size: 14px; margin-left: 10px; }"
                  "@media (max-width: 600px) {"
                  "  body { padding: 15px; }"
                  "  h1 { font-size: 24px; }"
                  "  .info-row { flex-direction: column; }"
                  "  .info-label { margin-bottom: 5px; }"
                  "}"
                  "</style>"
                  "</head><body>"
                  "<div class='card'>"
                  "<h1>Server Test <span class='success-badge'>Working</span></h1>"
                  "<p>The test server is working correctly!</p>"
                  
                  "<div class='info-row'><span class='info-label'>WiFi Mode:</span> <span>" + getWiFiModeString() + "</span></div>"
                  "<div class='info-row'><span class='info-label'>Station IP:</span> <span>" + getIPAddress() + "</span></div>"
                  "<div class='info-row'><span class='info-label'>AP IP:</span> <span>" + getAPIPAddress() + "</span></div>"
                  "<div class='info-row'><span class='info-label'>Uptime:</span> <span>" + String(millis() / 1000) + " seconds</span></div>"
                  
                  "<p style='margin-top: 20px;'><a href='/' class='btn'>Go to home page</a></p>"
                  "</div>"
                  "</body></html>";
    authServer->sendHeader("Connection", "close");
    authServer->send(200, "text/html", html);
  });

  // Root route with Spotify credential form
  authServer->on("/", HTTP_GET, []() {
    Serial.println("Root route accessed!");
    
    // Load configuration
    SpotifyConfig config;
    if (!loadConfig(config)) {
      authServer->sendHeader("Connection", "close");
      authServer->send(500, "text/html", "<html><body><h1>Error</h1><p>Failed to load configuration.</p></body></html>");
      return;
    }

    // Check if Spotify credentials are configured
    if (config.spotifyClientId.length() == 0 || config.spotifyClientSecret.length() == 0) {
      // Show Spotify credentials input form
      Serial.println("Spotify credentials not configured, showing input form");
      String credFormHtml = "<!DOCTYPE html>"
                  "<html>"
                  "<head>"
                  "<title>Spotify Setup - Step 2</title>"
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                  "<style>"
                  "body {"
                  "  font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif;"
                  "  margin: 0;"
                  "  padding: 0;"
                  "  background-color: #FFFFFF;"
                  "  color: #000000;"
                  "  line-height: 1.6;"
                  "}"
                  "h1 {"
                  "  color: #000000;"
                  "  text-align: center;"
                  "  font-weight: 300;"
                  "  margin-top: 40px;"
                  "  margin-bottom: 10px;"
                  "  font-size: 28px;"
                  "}"
                  ".subtitle {"
                  "  text-align: center;"
                  "  color: #666;"
                  "  margin-bottom: 30px;"
                  "  font-size: 16px;"
                  "}"
                  ".container {"
                  "  max-width: 500px;"
                  "  margin: 0 auto;"
                  "  background-color: #F5F5F5;"
                  "  padding: 30px;"
                  "  border-radius: 12px;"
                  "  box-shadow: 0 4px 20px rgba(0,0,0,0.1);"
                  "}"
                  "label {"
                  "  display: block;"
                  "  margin-top: 15px;"
                  "  margin-bottom: 8px;"
                  "  font-weight: 400;"
                  "  color: #333333;"
                  "  font-size: 14px;"
                  "}"
                  "input {"
                  "  width: 100%;"
                  "  padding: 12px;"
                  "  margin-bottom: 20px;"
                  "  border: 1px solid #CCCCCC;"
                  "  border-radius: 6px;"
                  "  background-color: #FFFFFF;"
                  "  color: #000000;"
                  "  box-sizing: border-box;"
                  "  font-size: 16px;"
                  "}"
                  "input:focus {"
                  "  outline: none;"
                  "  border-color: #FF5500;"
                  "  box-shadow: 0 0 0 2px rgba(255,85,0,0.2);"
                  "}"
                  "button {"
                  "  background-color: #FF5500;"
                  "  color: white;"
                  "  border: none;"
                  "  padding: 14px 20px;"
                  "  border-radius: 6px;"
                  "  cursor: pointer;"
                  "  font-size: 16px;"
                  "  width: 100%;"
                  "  font-weight: 500;"
                  "  transition: background-color 0.2s;"
                  "  margin-top: 10px;"
                  "}"
                  "button:hover {"
                  "  background-color: #FF7730;"
                  "}"
                  ".info {"
                  "  background-color: #F0F0F0;"
                  "  padding: 20px;"
                  "  border-radius: 6px;"
                  "  margin-top: 30px;"
                  "  font-size: 14px;"
                  "  border-left: 3px solid #FF5500;"
                  "}"
                  ".info a {"
                  "  color: #FF5500;"
                  "  text-decoration: none;"
                  "  font-weight: 500;"
                  "}"
                  ".info a:hover {"
                  "  text-decoration: underline;"
                  "}"
                  "ol {"
                  "  padding-left: 20px;"
                  "  margin: 10px 0;"
                  "}"
                  "li {"
                  "  margin-bottom: 8px;"
                  "  color: #444444;"
                  "}"
                  ".highlight {"
                  "  font-family: monospace;"
                  "  background: #FFFFFF;"
                  "  padding: 2px 6px;"
                  "  border-radius: 3px;"
                  "  font-size: 13px;"
                  "}"
                  "</style>"
                  "</head>"
                  "<body>"
                  "<div class=\"container\">"
                  "<h1>Spotify Setup</h1>"
                  "<p class=\"subtitle\">Step 2: Configure Spotify API</p>"
                  "<form method=\"post\" action=\"/save-spotify\">"
                  "<div>"
                  "<label for=\"clientId\">Spotify Client ID</label>"
                  "<input type=\"text\" id=\"clientId\" name=\"clientId\" placeholder=\"Enter your Spotify Client ID\" required>"
                  "</div>"
                  "<div>"
                  "<label for=\"clientSecret\">Spotify Client Secret</label>"
                  "<input type=\"password\" id=\"clientSecret\" name=\"clientSecret\" placeholder=\"Enter your Spotify Client Secret\" required>"
                  "</div>"
                  "<button type=\"submit\">Continue to Authorization</button>"
                  "</form>"
                  "<div class=\"info\">"
                  "<p><strong>Before you start:</strong> you need <strong>Spotify Premium</strong>. "
                  "Spotify only lets apps control playback on Premium accounts, and the "
                  "Spotify app you create below must be owned by a Premium account.</p>"
                  "<p><strong>How to get your Spotify credentials:</strong></p>"
                  "<ol>"
                  "<li>Open the <a href=\"https://developer.spotify.com/dashboard\" target=\"_blank\">Spotify Developer Dashboard</a> "
                  "and log in with your <strong>Premium</strong> account.</li>"
                  "<li>Click <strong>Create app</strong>. Any name and description will do.</li>"
                  "<li>Under <strong>Redirect URIs</strong>, paste this address exactly and click <strong>Add</strong>:"
                  "<div style=\"display:flex;gap:6px;margin:6px 0;\">"
                  "<input id=\"redir\" readonly value=\"https://" + getIPAddress() + "/callback\" "
                  "style=\"margin:0;font-family:monospace;font-size:13px;padding:8px;\" onclick=\"this.select()\">"
                  "<button type=\"button\" onclick=\"copyRedir(this)\" "
                  "style=\"width:auto;margin:0;padding:8px 12px;font-size:14px;\">Copy</button>"
                  "</div></li>"
                  "<li>Tick <strong>Web API</strong>, agree to the terms, and click <strong>Save</strong>.</li>"
                  "<li>Open the app's <strong>Settings</strong>, copy the <strong>Client ID</strong>, "
                  "click <strong>View client secret</strong>, and paste both above.</li>"
                  "</ol>"
                  "<p><strong>Using a different Spotify account on this device?</strong> "
                  "Add it in the app under <strong>User Management</strong> (up to 5 accounts). "
                  "It also needs Premium.</p>"
                  "<p style=\"color:#666;\">If your router gives this device a new IP address, "
                  "add the new redirect address in the Dashboard as well.</p>"
                  "</div>"
                  "<script>"
                  "function copyRedir(b){var i=document.getElementById('redir');i.select();"
                  "var done=function(){b.textContent='Copied';setTimeout(function(){b.textContent='Copy';},1500);};"
                  "if(navigator.clipboard&&window.isSecureContext){navigator.clipboard.writeText(i.value).then(done,function(){document.execCommand('copy');done();});}"
                  "else{document.execCommand('copy');done();}}"
                  "</script>"
                  "</div>"
                  "</body>"
                  "</html>";
      authServer->sendHeader("Connection", "close");
      authServer->send(200, "text/html", credFormHtml);
      return;
    }

    // Spotify credentials exist, show OAuth authorization page
    // Determine the redirect URI based on WiFi mode
    String ipAddress = WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA ?
                      getAPIPAddress() : getIPAddress();
    String redirectUri = "https://" + ipAddress + "/callback";
    
    // Construct the Spotify authorization URL
    String spotifyAuthUrl = "https://accounts.spotify.com/authorize"
                           "?response_type=code"
                           "&client_id=" + config.spotifyClientId +
                           "&redirect_uri=" + urlEncode(redirectUri) +
                           "&scope=user-modify-playback-state%20user-read-currently-playing%20user-read-playback-state%20user-library-modify%20user-library-read%20user-follow-modify%20user-follow-read%20playlist-modify-public%20playlist-read-private%20user-read-private"
                           "&show_dialog=true";
    
    String html = "<!DOCTYPE html>"
                  "<html>"
                  "<head>"
                  "<title>Spotify Authentication</title>"
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                  "<style>"
                  "body {"
                  "  font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif;"
                  "  margin: 0;"
                  "  padding: 0;"
                  "  background-color: #FFFFFF;"
                  "  color: #000000;"
                  "  line-height: 1.6;"
                  "}"
                  "h1 {"
                  "  color: #000000;"
                  "  text-align: center;"
                  "  font-weight: 300;"
                  "  margin-top: 40px;"
                  "  margin-bottom: 30px;"
                  "  font-size: 28px;"
                  "}"
                  ".container {"
                  "  max-width: 500px;"
                  "  margin: 0 auto;"
                  "  background-color: #F5F5F5;"
                  "  padding: 30px;"
                  "  border-radius: 12px;"
                  "  box-shadow: 0 4px 20px rgba(0,0,0,0.1);"
                  "  text-align: center;"
                  "}"
                  "p {"
                  "  color: #333333;"
                  "  margin-bottom: 25px;"
                  "  font-size: 16px;"
                  "}"
                  ".auth-btn {"
                  "  display: inline-block;"
                  "  background-color: #FF5500;"
                  "  color: white;"
                  "  padding: 15px 30px;"
                  "  text-decoration: none;"
                  "  border-radius: 6px;"
                  "  font-weight: 500;"
                  "  font-size: 16px;"
                  "  transition: background-color 0.2s;"
                  "  margin-bottom: 25px;"
                  "}"
                  ".auth-btn:hover {"
                  "  background-color: #FF7730;"
                  "}"
                  ".redirect-info {"
                  "  font-size: 14px;"
                  "  color: #777777;"
                  "  margin-top: 30px;"
                  "}"
                  ".logo {"
                  "  font-size: 40px;"
                  "  margin-bottom: 20px;"
                  "  color: #FF5500;"
                  "}"
                  ".permissions-info {"
                  "  text-align: left;"
                  "  background: #FFFFFF;"
                  "  padding: 20px;"
                  "  border-radius: 8px;"
                  "  margin: 20px 0;"
                  "  border-left: 4px solid #FF5500;"
                  "}"
                  ".permissions-info ul {"
                  "  padding-left: 20px;"
                  "  margin: 10px 0;"
                  "  list-style-type: none;"
                  "}"
                  ".permissions-info li {"
                  "  margin-bottom: 8px;"
                  "  color: #444444;"
                  "  padding-left: 20px;"
                  "  position: relative;"
                  "}"
                  ".permissions-info li:before {"
                  "  content: '- ';"
                  "  position: absolute;"
                  "  left: 0;"
                  "  color: #FF5500;"
                  "  font-weight: bold;"
                  "}"
                  ".logo {"
                  "  width: 64px;"
                  "  height: 64px;"
                  "  margin: 0 auto 20px;"
                  "  background-color: #FF5500;"
                  "  border-radius: 50%;"
                  "  display: flex;"
                  "  align-items: center;"
                  "  justify-content: center;"
                  "  font-size: 32px;"
                  "  color: white;"
                  "}"
                  "</style>"
                  "</head>"
                  "<body>"
                  "<div class=\"container\">"
                  "<h1>Connect to Spotify</h1>"
                  + accountStatusHtml() +
                  "<p>Authorize your Play Deck to control your Spotify playback</p>"
                  "<a href=\"" + spotifyAuthUrl + "\" class=\"auth-btn\">" +
                  (spotifyAuthenticated ? "Log in with a different account" : "Authenticate with Spotify") +
                  "</a>"
                  "<p style=\"font-size:14px;color:#666;\">Log in with your <strong>Premium</strong> account: the one that "
                  "created your Spotify app, or one added under User Management. Spotify shows which "
                  "account you're using before you accept; use \"Not you?\" to switch.</p>"
                  "<div class=\"permissions-info\">"
                  "<p style=\"margin: 0 0 10px 0; font-weight: 500;\">This app will be able to:</p>"
                  "<ul>"
                  "<li>View your currently playing track</li>"
                  "<li>Control playback (play, pause, skip)</li>"
                  "<li>Add/remove songs from your library</li>"
                  "</ul>"
                  "</div>"
                  "<div class=\"redirect-info\">"
                  "<p>After authorization, you'll be redirected back to this device</p>"
                  "<p style=\"font-size: 12px; color: #999;\">Redirect URI: " + redirectUri + "</p>"
                  "</div>"
                  "</div>"
                  "</body>"
                  "</html>";

    authServer->sendHeader("Connection", "close");
    authServer->send(200, "text/html", html);
  });

  // Save Spotify credentials route
  authServer->on("/save-spotify", HTTP_POST, []() {
    // Get form data
    String clientId = authServer->arg("clientId");
    String clientSecret = authServer->arg("clientSecret");
    LOGI("auth", "credentials submitted via web form");
    
    // Validate
    if (clientId.length() == 0 || clientSecret.length() == 0) {
      String errorHtml = "<html><body><h1>Error</h1><p>Both Client ID and Client Secret are required. <a href='/'>Go back</a></p></body></html>";
      authServer->sendHeader("Connection", "close");
      authServer->send(400, "text/html", errorHtml);
      return;
    }
    
    // Load existing config
    SpotifyConfig config;
    if (!loadConfig(config)) {
      authServer->sendHeader("Connection", "close");
      authServer->send(500, "text/html", "<html><body><h1>Error</h1><p>Failed to load configuration.</p></body></html>");
      return;
    }

    // Update Spotify credentials
    config.spotifyClientId = clientId;
    config.spotifyClientSecret = clientSecret;
    config.isConfigured = true; // Now fully configured (WiFi + Spotify)
    
    // Save updated config
    if (!saveConfig(config)) {
      authServer->sendHeader("Connection", "close");
      authServer->send(500, "text/html", "<html><body><h1>Error</h1><p>Failed to save credentials. <a href='/'>Try again</a></p></body></html>");
      return;
    }
    
    Serial.println("Spotify credentials saved successfully");
    
    // Redirect to root (which will now show OAuth button)
    String html = "<!DOCTYPE html>"
                  "<html>"
                  "<head>"
                  "<title>Credentials Saved</title>"
                  "<meta http-equiv=\"refresh\" content=\"2;url=/\">"
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                  "<style>"
                  "body {"
                  "  font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif;"
                  "  text-align: center;"
                  "  margin-top: 50px;"
                  "  color: #333;"
                  "}"
                  ".success-icon { font-size: 48px; color: #4CAF50; margin-bottom: 20px; }"
                  "h1 { font-weight: 300; }"
                  "</style>"
                  "</head>"
                  "<body>"
                  "<h1>Credentials Saved!</h1>"
                  "<p>Redirecting to authorization...</p>"
                  "</body>"
                  "</html>";

    authServer->sendHeader("Connection", "close");
    authServer->send(200, "text/html", html);
  });

  // Callback route
  authServer->on("/callback", HTTP_GET, []() {
    LOGI("auth", "OAuth callback received");

    // Check if we received an authorization code
    if (authServer->arg("code") == "") {
      LOGW("auth", "callback without authorization code");
      authServer->sendHeader("Connection", "close");
      authServer->send(400, "text/html", "<html><body><h1>Error</h1><p>No authorization code received. Please try again.</p><p><a href='/'>Go back to home</a></p></body></html>");
      return;
    }
    
    // Get the authorization code (never logged — it grants account access)
    String authCode = authServer->arg("code");

    // Exchange the authorization code for tokens
    bool success = exchangeAuthCodeForTokens(authCode);

    if (success) {
      
      // Name the account that logged in, so a wrong-account login is
      // obvious right here, plus any problem Spotify already reported.
      bool problem = spotifyAccountIssue() != ACCOUNT_OK;
      String name = spotifyAccountName();
      String html = "<html><head><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"></head>"
                    "<body style=\"font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Helvetica,Arial,sans-serif;"
                    "max-width:500px;margin:40px auto;padding:0 20px;line-height:1.5;\">";
      if (!problem) {
        html += "<h1>Success!</h1>";
        if (name.length() > 0) {
          html += "<p>Logged in as <strong>" + htmlEscape(name) + "</strong>.</p>";
        } else {
          html += "<p>Spotify authorization successful!</p>";
        }
        html += "<p>Your device is now fully configured and ready to use. "
                "You can close this page and start using your Spotify Controller.</p>";
      } else {
        html += "<h1>Almost there</h1>" + accountStatusHtml() +
                "<p><a href=\"/\">Back to the setup page</a></p>";
      }
      html += "</body></html>";

      authServer->sendHeader("Connection", "close");
      authServer->send(200, "text/html", html);
      
      // Set the authenticated flag
      spotifyAuthenticated = true;
      LOGI("auth", "OAuth complete, device ready");
    } else {
      LOGW("auth", "auth code exchange failed");
      authServer->sendHeader("Connection", "close");
      authServer->send(500, "text/html", "<html><body><h1>Error</h1><p>Failed to complete Spotify authorization. Please try again.</p><p><a href='/'>Go back to home</a></p></body></html>");
    }
  });
  
  // Catch-all handler
  authServer->onNotFound([]() {
    Serial.println("Unknown route accessed: " + authServer->uri());
    String html = "<html><head>"
                  "<meta name='viewport' content='width=device-width, initial-scale=1.0'>"
                  "<style>"
                  "* { box-sizing: border-box; margin: 0; padding: 0; }"
                  "body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif; "
                  "       color: #333; line-height: 1.6; padding: 20px; max-width: 800px; margin: 0 auto; background-color: #ffffff; }"
                  "h1 { font-size: 28px; margin-bottom: 20px; font-weight: 600; color: #000000; }"
                  "p { margin-bottom: 15px; color: #333333; }"
                  "a { color: #FF5500; text-decoration: none; }"
                  "a:hover { text-decoration: underline; }"
                  ".card { background-color: #fff; border-radius: 8px; padding: 20px; margin-bottom: 20px; "
                  "       box-shadow: 0 2px 10px rgba(0,0,0,0.05); }"
                  ".btn { display: inline-block; background-color: #FF5722; color: white; padding: 10px 15px; "
                  "      border-radius: 4px; text-decoration: none; font-weight: 500; transition: all 0.3s ease; }"
                  ".btn:hover { background-color: #E64A19; transform: translateY(-2px); box-shadow: 0 2px 5px rgba(0,0,0,0.2); }"
                  ".not-found { text-align: center; padding: 30px 0; }"
                  ".not-found-code { font-size: 72px; font-weight: 700; color: #ddd; margin-bottom: 10px; }"
                  ".not-found-text { font-size: 20px; color: #666; margin-bottom: 30px; }"
                  ".requested-path { font-family: monospace; background: #f5f5f5; padding: 8px 12px; "
                  "                  border-radius: 4px; word-break: break-all; margin: 15px 0; }"
                  "</style>"
                  "</head><body>"
                  "<div class='card'>"
                  "<div class='not-found'>"
                  "<div class='not-found-code'>404</div>"
                  "<div class='not-found-text'>Page Not Found</div>"
                  "</div>"
                  "<p>The requested page was not found on this server.</p>"
                  "<p>Requested path: <span class='requested-path'>" + authServer->uri() + "</span></p>"
                  "<p><a href='/' class='btn'>Go to home page</a></p>"
                  "</div>"
                  "</body></html>";
    authServer->sendHeader("Connection", "close");
  authServer->send(404, "text/html", html);
  });

  // Start the server
  authServer->begin();
  Serial.println("HTTPS server started on port 443");

  // Print IP address information
  Serial.println("Server accessible at:");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("- Station mode: https://" + getIPAddress());
  }
  if (WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA) {
    Serial.println("- AP mode: https://" + getAPIPAddress());
  }
  
  // Print network information
  printAllIPAddresses();
  checkNetworkConnectivity();
  
  return true;
}

// Function to refresh the Spotify access token
bool refreshSpotifyToken() {
  // A rejected refresh token never works again; only a new login (or an
  // account switch) clears this. Don't keep hammering the token endpoint.
  if (s_accountIssue == ACCOUNT_LOGIN_EXPIRED) {
    return false;
  }
  if (scopeRateLimited(RL_AUTH)) {
    LOGD("auth", "token refresh skipped (rate-limited)");
    return false;
  }

  // Load configuration
  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("auth", "config load failed, cannot refresh token");
    return false;
  }

  // Check if we have a refresh token
  if (config.spotifyRefreshToken.length() == 0) {
    LOGD("auth", "no refresh token stored");
    return false;
  }

  // Create HTTPS client objects
  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  if (!https.begin(client, "https://accounts.spotify.com/api/token")) {
    LOGE("auth", "HTTPS setup failed for token refresh");
    return false;
  }

  // Create authorization header with base64 encoded client ID and secret
  String credentials = config.spotifyClientId + ":" + config.spotifyClientSecret;
  String auth = "Basic " + base64::encode(credentials);
  https.addHeader("Authorization", auth);
  https.addHeader("Content-Type", "application/x-www-form-urlencoded");

  // Prepare request body (never logged — it contains the refresh token)
  String requestBody = "grant_type=refresh_token&"
                      "refresh_token=" + urlEncode(config.spotifyRefreshToken);

  https.addHeader("Content-Length", String(requestBody.length()));
  int httpResponseCode = https.POST(requestBody);

  bool success = false;

  if (httpResponseCode == HTTP_CODE_OK) {
    String response = https.getString();

    // Parse JSON response
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, response);

    if (error) {
      LOGE("auth", "refresh response JSON parse failed: %s", error.c_str());
    } else {
      if (doc["access_token"].is<String>()) {
        String accessToken = doc["access_token"].as<String>();
        int expiresIn = doc["expires_in"].as<int>();

        // Store the access token and expiration time
        config.spotifyAccessToken = accessToken;
        config.tokenExpiresAt = millis() + (expiresIn * 1000);

        // Check if we got a new refresh token
        if (doc["refresh_token"].is<String>()) {
          String newRefreshToken = doc["refresh_token"].as<String>();
          config.spotifyRefreshToken = newRefreshToken;
          LOGD("auth", "rotated refresh token received");
        }

        // Store the updated configuration
        if (saveConfig(config)) {
          LOGI("auth", "token refreshed, expires in %d s", expiresIn);
          success = true;
          spotifyAuthenticated = true;
          clearAccountIssue(ACCOUNT_LOGIN_EXPIRED);
        } else {
          LOGE("auth", "failed to save refreshed token");
        }
      } else {
        LOGE("auth", "access token missing in refresh response");
      }
    }
  } else if (httpResponseCode == 429) {
    noteRateLimit(https, RL_AUTH);
  } else {
    String body = https.getString();
    LOGW("auth", "token refresh failed (%d): %s", httpResponseCode, body.c_str());
    // 400 invalid_grant: the refresh token expired (Spotify caps them at
    // 180 days) or access was revoked. Retrying can't help — go straight to
    // the login screen instead of after several silent retries.
    if (httpResponseCode == 400 && body.indexOf("invalid_grant") >= 0) {
      setAccountIssue(ACCOUNT_LOGIN_EXPIRED);
      spotifyAuthenticated = false;
      if (s_authFailCount < AUTH_FAIL_ESCALATE) s_authFailCount = AUTH_FAIL_ESCALATE;
    }
  }

  // Cleanup
  https.end();

  return success;
}

// Liked-status cache, shared between getCurrentPlaybackInfo() and sendSpotifyLikeForUri().
// File scope so a successful library write can pre-populate it and avoid a 1–2 s flicker
// of the heart icon while the next periodic re-check is pending.
static String s_lastTrackIdChecked = "";
static bool s_lastLikedStatus = false;
static unsigned long s_lastLikedCheckTime = 0;

// Last track whose cover art was downloaded — file scope so resetPlaybackCaches()
// can clear it on account switch (forces a fresh download for the new account).
static String s_lastDownloadedTrackId = "";
static bool s_coverTrackIdLoaded = false;

// Clear per-track caches so a profile switch starts clean (no stale heart state,
// forces cover re-fetch). Safe to call from Core 1 — these are plain statics read
// by the Core 0 poll; a transiently stale read just triggers one extra check.
void resetPlaybackCaches() {
  s_lastTrackIdChecked = "";
  s_lastLikedStatus = false;
  s_lastLikedCheckTime = 0;
  s_lastDownloadedTrackId = "";
  // Account status belongs to the previous account
  s_accountName[0] = '\0';
  s_accountProduct[0] = '\0';
  setAccountIssue(ACCOUNT_OK);
  s_authFailCount = 0;
}

// Fetch the current account's Spotify display name (GET /v1/me). One call,
// made only at auth time, so it's negligible against the rate-limit budget.
// Returns true and fills `out` on success.
bool fetchSpotifyDisplayName(String& out) {
  SpotifyConfig config;
  if (!loadConfig(config) || config.spotifyAccessToken.length() == 0) return false;

  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  if (!https.begin(client, "https://api.spotify.com/v1/me")) {
    LOGE("auth", "HTTPS setup failed for profile fetch");
    return false;
  }
  https.addHeader("Authorization", "Bearer " + config.spotifyAccessToken);

  int code = https.GET();
  bool ok = false;
  if (code == HTTP_CODE_OK) {
    String response = https.getString();
    JsonDocument doc;
    JsonDocument filter;
    filter["display_name"] = true;
    filter["id"] = true;
    filter["product"] = true; // needs the user-read-private scope; absent on older logins
    if (!deserializeJson(doc, response, DeserializationOption::Filter(filter))) {
      out = doc["display_name"].as<String>();
      if (out.length() == 0) out = doc["id"].as<String>(); // no display name set
      ok = (out.length() > 0);
      strlcpy(s_accountName, out.c_str(), sizeof(s_accountName));
      String product = doc["product"].isNull() ? String("") : doc["product"].as<String>();
      strlcpy(s_accountProduct, product.c_str(), sizeof(s_accountProduct));
      LOGI("auth", "logged in as %s (%s)", s_accountName,
           product.length() ? product.c_str() : "subscription unknown");
      // We're allowed in; and if Spotify told us the plan, we know about Premium
      // before the first button press.
      clearAccountIssue(ACCOUNT_NOT_ALLOWED);
      if (product == "premium") {
        clearAccountIssue(ACCOUNT_PREMIUM_REQUIRED);
      } else if (product.length() > 0) {
        setAccountIssue(ACCOUNT_PREMIUM_REQUIRED);
      }
    }
  } else {
    String body = https.getString();
    if (code == HTTP_CODE_FORBIDDEN) noteForbidden(body, false);
    LOGW("auth", "profile fetch failed (%d): %s", code, body.substring(0, 200).c_str());
  }
  https.end();
  return ok;
}

// Extract the id portion of a Spotify URI ("spotify:<type>:<id>") — empty if malformed.
static String spotifyIdFromUri(const String& uri) {
  int last = uri.lastIndexOf(':');
  if (last < 0 || last + 1 >= (int)uri.length()) return "";
  return uri.substring(last + 1);
}

// Save or remove a Spotify URI from the user's library in a single round-trip.
// Refreshes the access token if needed. Returns true on 2xx, false otherwise.
bool sendSpotifyLikeForUri(const String& itemUri, bool likeIt) {
  if (itemUri.length() == 0) {
    LOGW("cmd", "like skipped: no URI (ad/local file?)");
    return false;
  }

  // Fail fast during an active library penalty — the caller reverts the
  // optimistic heart immediately instead of after a doomed round-trip.
  if (scopeRateLimited(RL_LIBRARY)) {
    LOGW("cmd", "like suppressed - library endpoints rate-limited");
    return false;
  }

  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("cmd", "config load failed, dropping like");
    return false;
  }
  if (isAccessTokenExpired()) {
    if (!refreshSpotifyToken() || !loadConfig(config)) {
      LOGW("cmd", "token refresh failed, dropping like");
      return false;
    }
  }

  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  String endpoint = "https://api.spotify.com/v1/me/library?uris=" + urlEncode(itemUri);
  if (!https.begin(client, endpoint)) {
    LOGE("cmd", "HTTPS setup failed for like");
    return false;
  }
  https.addHeader("Authorization", "Bearer " + config.spotifyAccessToken);
  https.addHeader("Content-Length", "0");

  int code;
  if (likeIt) {
    code = https.PUT("");
  } else {
    code = https.sendRequest("DELETE", "");
  }

  bool ok = (code >= 200 && code < 300);
  if (!ok) {
    if (code == 429) {
      noteRateLimit(https, RL_LIBRARY);
    }
    LOGW("cmd", "%s failed (%d)", likeIt ? "like" : "unlike", code);
  } else {
    LOGI("cmd", "%s ok (%d)", likeIt ? "like" : "unlike", code);
    // Pre-populate the polling cache so the next getCurrentPlaybackInfo() doesn't
    // overwrite the optimistic UI value with stale data.
    String id = spotifyIdFromUri(itemUri);
    if (id.length() > 0) {
      s_lastTrackIdChecked = id;
      s_lastLikedStatus = likeIt;
      s_lastLikedCheckTime = millis();
    }
  }
  https.end();
  return ok;
}

// Helper function to check if a track is liked
bool checkIfTrackIsLiked(const String& trackId, const String& accessToken) {
  // While the library scope is rate-limited, serve the cached status for
  // the same track; report unknown (false) for a new one.
  if (scopeRateLimited(RL_LIBRARY)) {
    return (trackId == s_lastTrackIdChecked) ? s_lastLikedStatus : false;
  }

  // Create HTTPS client objects
  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  // Connect to Spotify API (uses /me/library/contains — /me/tracks/contains is deprecated)
  String trackUri = "spotify:track:" + trackId;
  String endpoint = "https://api.spotify.com/v1/me/library/contains?uris=" + urlEncode(trackUri);
  if (!https.begin(client, endpoint)) {
    LOGE("api", "HTTPS setup failed for liked-check");
    return false;
  }
  
  // Create authorization header with the access token
  https.addHeader("Authorization", "Bearer " + accessToken);
  
  // Send GET request to check if track is liked
  int httpResponseCode = https.GET();
  
  if (httpResponseCode == HTTP_CODE_OK) {
    String response = https.getString();
    
    // Parse JSON response
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, response);
    
    if (!error && doc.is<JsonArray>() && doc.size() > 0) {
      bool isLiked = doc[0].as<bool>();
      https.end();
      return isLiked;
    } else {
      LOGW("api", "liked-check response invalid");
      https.end();
      return false;
    }
  } else {
    if (httpResponseCode == 429) {
      noteRateLimit(https, RL_LIBRARY);
    } else {
      LOGW("api", "liked-check failed (%d)", httpResponseCode);
    }
    https.end();
    return s_lastLikedStatus;
  }
}

/**
 * Get current playback information from Spotify
 * 
 * @param state Reference to a SpotifyPlaybackState struct to populate with data
 * @return true if successful, false if there was an error
 */
bool getCurrentPlaybackInfo(SpotifyPlaybackState& state) {
  // Skip entirely while rate-limited — polling through the penalty extends it.
  if (spotifyRateLimited()) {
    return false;
  }

  // Load configuration
  SpotifyConfig config;
  if (!loadConfig(config)) {
    LOGW("poll", "config load failed");
    return false;
  }

  // Check if access token is available
  if (config.spotifyAccessToken.length() == 0) {
    LOGD("poll", "no access token yet");
    return false;
  }

  // Check if access token is expired and refresh if needed
  if (isAccessTokenExpired()) {
    if (!refreshSpotifyToken()) {
      LOGD("poll", "skipping poll, token refresh failed");
      return false;
    }

    // Reload config with new token
    if (!loadConfig(config)) {
      LOGW("poll", "config reload failed after token refresh");
      return false;
    }
  }
  
  // Create HTTPS client objects
  WiFiClientSecure client;
  HTTPClient https;
  configureHttpsClient(client, https);

  // /me/player (not /currently-playing): same payload plus device.volume_percent,
  // which keeps the locally tracked volume real without a second request.
  if (!https.begin(client, "https://api.spotify.com/v1/me/player?additional_types=track,episode&market=from_token")) {
    LOGE("poll", "HTTPS setup failed");
    return false;
  }
  https.addHeader("Authorization", "Bearer " + config.spotifyAccessToken);
  
  int httpResponseCode = https.GET();
  state.hasCoverArt = false; // Reset flag

  if (httpResponseCode == HTTP_CODE_OK || httpResponseCode == HTTP_CODE_NO_CONTENT) {
    clearAccountIssue(ACCOUNT_NOT_ALLOWED);
  }

  if (httpResponseCode == HTTP_CODE_OK) {
    String response = https.getString();
    JsonDocument doc;
    // Parse only the fields we use — the full /me/player payload is several
    // KB of JSON and this runs on every poll on a no-PSRAM heap.
    JsonDocument filter;
    filter["is_playing"] = true;
    filter["progress_ms"] = true;
    filter["device"]["volume_percent"] = true;
    filter["item"]["name"] = true;
    filter["item"]["id"] = true;
    filter["item"]["type"] = true;
    filter["item"]["duration_ms"] = true;
    filter["item"]["artists"][0]["name"] = true;
    filter["item"]["album"]["images"] = true;
    DeserializationError error = deserializeJson(doc, response, DeserializationOption::Filter(filter));

    if (error) {
      LOGW("poll", "JSON parse failed: %s", error.c_str());
      https.end();
      return false;
    }

    // Volume comes from the device object (present even when no item is
    // loaded). Carry the last known value forward when a device doesn't
    // report it, so the optimistic volume math always has a real base.
    static int s_lastKnownVolume = 50;
    if (!doc["device"]["volume_percent"].isNull()) {
      s_lastKnownVolume = doc["device"]["volume_percent"].as<int>();
    }
    state.volumePercent = s_lastKnownVolume;

    if (doc["item"] && !doc["item"].isNull()) {
      state.title = doc["item"]["name"].as<String>();
      JsonArray artists = doc["item"]["artists"].as<JsonArray>();
      if (artists.size() > 0) {
        state.artist = artists[0]["name"].as<String>();
      }
      state.progressMs = doc["progress_ms"].as<int>();
      state.durationMs = doc["item"]["duration_ms"].as<int>();
      state.isPlaying = doc["is_playing"].as<bool>();
      
      // Get track ID for identifying unique tracks. With market=from_token,
      // item.id is already the regionally-relinked playable id.
      String trackId;
      if (!doc["item"]["id"].isNull()) {
        trackId = doc["item"]["id"].as<String>();
      }
      state.trackId = trackId;

      // Build the full Spotify URI (track or episode) from item.type so /me/library
      // gets the right URI scheme. Empty for ads / local files (no id).
      String itemType = doc["item"]["type"].as<String>();
      if (trackId.length() > 0 && (itemType == "track" || itemType == "episode")) {
        state.itemUri = "spotify:" + itemType + ":" + trackId;
      } else {
        state.itemUri = "";
      }
      
      // OPTIMIZATION: Check if liked status changed
      // We check on track change OR periodically to support remote like/unlike.
      // Cache is at file scope so sendSpotifyLikeForUri() can update it post-PUT/DELETE
      // and avoid the optimistic UI flickering back to the stale value on the next poll.
      const unsigned long LIKED_CHECK_INTERVAL = 60000; // Re-check every 60 s if track hasn't changed (remote like/unlike is rare; the 2 s interval cost ~1800 req/h)
      
      bool shouldCheck = false;
      if (trackId != s_lastTrackIdChecked) {
          shouldCheck = true;
      } else if (millis() - s_lastLikedCheckTime > LIKED_CHECK_INTERVAL) {
          shouldCheck = true;
      }

      if (shouldCheck) {
         state.isLiked = checkIfTrackIsLiked(trackId, config.spotifyAccessToken);
         s_lastTrackIdChecked = trackId;
         s_lastLikedStatus = state.isLiked;
         s_lastLikedCheckTime = millis();
      } else {
         state.isLiked = s_lastLikedStatus;
      }

      // Handle Cover Art
      JsonArray images = doc["item"]["album"]["images"].as<JsonArray>();
      state.coverArtUrl = ""; // Default to no URL
      if (images.size() > 0) {
        // Select the best image URL: aim for one around 300px, or the largest available if smaller
        // Spotify provides image array sorted from largest to smallest typically
        String selectedImageUrl = "";
        int bestWidth = 0;

        // First, look for an image with width around 300 (e.g., index 1 if 640, 300, 64 are provided)
        for (JsonObject image : images) {
            int currentWidth = image["width"].as<int>();
            if (currentWidth == 300) {
                selectedImageUrl = image["url"].as<String>();
                bestWidth = currentWidth;
                break; // Found a 300px image
            }
        }
        // If no 300px image, take the first one (largest available) if not already selected
        if (selectedImageUrl.isEmpty() && images.size() > 0) {
            selectedImageUrl = images[0]["url"].as<String>();
            bestWidth = images[0]["width"].as<int>();
        }
        // As a last resort if the loop logic somehow failed to pick one, but images exist, take the smallest.
        // This helps ensure we get *something* if logic above has edge cases.
        if (selectedImageUrl.isEmpty() && images.size() > 0) { 
            selectedImageUrl = images[images.size() - 1]["url"].as<String>();
            bestWidth = images[images.size() - 1]["width"].as<int>();
        }

        state.coverArtUrl = selectedImageUrl;
        // Serial.printf("Selected cover art URL: %s (width: %dpx)\n", state.coverArtUrl.c_str(), bestWidth);

        // Only download cover art if the track has changed.
        // s_lastDownloadedTrackId is file scope so resetPlaybackCaches() can
        // clear it on account switch.

        // Initialize from file on first run to persist across reboots
        if (!s_coverTrackIdLoaded) {
            if (LittleFS.exists("/last_track_id.txt")) {
                File f = LittleFS.open("/last_track_id.txt", "r");
                if (f) {
                    s_lastDownloadedTrackId = f.readString();
                    s_lastDownloadedTrackId.trim(); // Remove any whitespace
                    f.close();
                    LOGD("cover", "last cached track: %s", s_lastDownloadedTrackId.c_str());
                }
            }
            s_coverTrackIdLoaded = true;
        }

        if (!state.coverArtUrl.isEmpty()) {
          // Check if we need to download:
          // 1. Track changed
          // 2. OR Track is same but cover file is missing (deleted or corrupted)
          bool needDownload = (trackId != s_lastDownloadedTrackId) || !LittleFS.exists("/cover.jpg");

          if (needDownload) {
            // New track or missing file - download cover art
            if (downloadCoverArtToSPIFFS(state.coverArtUrl, "/cover.jpg")) {
              state.hasCoverArt = true;
              s_lastDownloadedTrackId = trackId; // Update last downloaded track

              // Save new track ID to storage
              File f = LittleFS.open("/last_track_id.txt", "w");
              if (f) {
                  f.print(trackId);
                  f.close();
              }
            } else {
              LOGW("cover", "download failed for track %s", trackId.c_str());
              state.hasCoverArt = false;
            }
          } else {
            // Same track and file exists - use existing cover art from SPIFFS
            // Serial.println("Same track playing, using cached cover art from SPIFFS");
            state.hasCoverArt = true;
          }
        } else {
          state.hasCoverArt = false;
        }
      }
      https.end();
      return true;
    } else {
      // Nothing loaded in the player — valid idle state, polled repeatedly,
      // so log at DEBUG only.
      LOGD("poll", "no item in player");
      state.title = "Nothing Playing";
      state.artist = "";
      state.trackId = "";
      state.itemUri = "";
      state.isPlaying = false;
      // ... reset other fields ...
      https.end();
      return true; // Still true, but with no track info
    }
  } else if (httpResponseCode == HTTP_CODE_NO_CONTENT) {
    // 204: no active device — valid idle state, polled repeatedly (DEBUG only)
    LOGD("poll", "no active device (204)");
    state.title = "Nothing Playing";
    state.artist = "";
    state.trackId = "";
    state.itemUri = "";
    state.isPlaying = false;
    // ... reset other fields ...
    https.end();
    return true; // Valid response, just nothing to show
  } else if (httpResponseCode == HTTP_CODE_UNAUTHORIZED) {
    // Token rejected mid-session (revoked, rotated, or stale despite the
    // expiry check). Drop auth so the polling task's retry path will refresh.
    LOGW("poll", "401 - invalidating auth for silent retry");
    spotifyAuthenticated = false;
    https.end();
    return false;
  } else if (httpResponseCode == 429) {
    noteRateLimit(https, RL_PLAYER);
    https.end();
    return false;
  } else {
    String body = https.getString();
    if (httpResponseCode == HTTP_CODE_FORBIDDEN) noteForbidden(body, false);
    LOGW("poll", "playback state failed (%d): %s", httpResponseCode, body.substring(0, 200).c_str());
    https.end();
    return false;
  }
}

// New function to download cover art to SPIFFS
bool downloadCoverArtToSPIFFS(const String& url, const char* filename) {
  if (url.isEmpty()) {
    LOGD("cover", "no URL, skipping download");
    return false;
  }

  LOGD("cover", "downloading %s", url.c_str());

  HTTPClient http;
  WiFiClientSecure client; // Use WiFiClientSecure for HTTPS
  configureHttpsClient(client, http);

  http.begin(client, url);
  int httpCode = http.GET();

  if (httpCode != HTTP_CODE_OK) {
    LOGW("cover", "GET failed (%d): %s", httpCode, http.errorToString(httpCode).c_str());
    http.end();
    return false;
  }

  // Download to a temp file and rename on success: the display task on the
  // other core reads this file, so writing in place risks drawing a torn,
  // half-written JPEG.
  const char* tmpName = "/cover.tmp";
  File coverFile = LittleFS.open(tmpName, FILE_WRITE);
  if (!coverFile) {
    LOGE("cover", "failed to open temp file for writing");
    http.end();
    return false;
  }

  int len = http.getSize();
  uint8_t buff[128] = {0};
  WiFiClient* stream = http.getStreamPtr();
  size_t totalWritten = 0;

  // Hard deadline: a stalled stream otherwise parks this task forever
  // (this loop used to be unbounded — polling would freeze permanently).
  const unsigned long deadline = millis() + 15000;
  bool timedOut = false;

  while (http.connected() && (len > 0 || len == -1)) {
    if ((long)(millis() - deadline) > 0) {
      timedOut = true;
      break;
    }
    size_t size = stream->available();
    if (size) {
      int c = stream->readBytes(buff, ((size > sizeof(buff)) ? sizeof(buff) : size));
      coverFile.write(buff, c);
      totalWritten += c;
      if (len > 0) {
        len -= c;
      }
    }
    delay(1); // Yield
  }
  coverFile.close();
  http.end();

  // Incomplete: timed out, or connection dropped with bytes still expected
  if (timedOut || len > 0) {
    LOGW("cover", "download %s after %u bytes",
         timedOut ? "timed out" : "incomplete", (unsigned)totalWritten);
    LittleFS.remove(tmpName);
    return false;
  }

  LittleFS.remove(filename); // ensure rename can't fail on an existing file
  if (!LittleFS.rename(tmpName, filename)) {
    LOGE("cover", "failed to move cover art into place");
    LittleFS.remove(tmpName);
    return false;
  }

  LOGI("cover", "downloaded (%u bytes)", (unsigned)totalWritten);
  return true;
}

