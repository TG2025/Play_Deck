#include <Arduino.h>
/*
 * Spotify Controller for ESP32-S3
 * 
 * This project is an adaptation of the original Spotify Controller for ESP32 with PSRAM,
 * redesigned to work on an ESP32-S3 with 8MB flash memory and no PSRAM.
 * 
 * Hardware:
 * - ESP32-S3 with 8MB flash memory
 * - 4 push buttons (GPIO48, GPIO34, GPIO47, GPIO33)
 * - 1 rotary encoder (2-pin, GPIO26, GPIO21)
 * - 240x320 SPI display with ST7789VI driver in horizontal orientation
 * 
 * Created: March 2025
 */

// Include required libraries
#include <ArduinoJson.h>
#include <esp_task_wdt.h> // Fix for watchdog errors
#include "hardware.h"
#include "spotify_api.h"
#include "wifi_manager.h"
#include "config_manager.h"
#include "ap_server.h"
#include "display_manager.h" // This will bring in LovyanGFX
#include "loading_animation.h" // Boot animation, connecting and setup screens
#include <Preferences.h>       // named here so PlatformIO links it for wifi_store.h
#include "wifi_store.h"        // WiFi network shared with the Claude Deck firmware (firmware/common)
#include "log.h"

#ifndef FW_VERSION
#define FW_VERSION "dev"  // release builds set this from the git tag
#endif

// Global configuration
SpotifyConfig config;

// Global TFT object is now within display_manager.cpp (LGFX tft instance)

// Device operation modes
enum OperationMode {
  MODE_SETUP,      // Initial setup mode (AP mode)
  MODE_CONNECTING, // Connecting to WiFi
  MODE_MENU,       // Profile selection menu (knob long-press)
  MODE_NORMAL      // Normal operation mode
};

OperationMode currentMode = MODE_SETUP;

// FreeRTOS handles
SemaphoreHandle_t playbackStateMutex;
QueueHandle_t commandQueue;
SpotifyPlaybackState sharedPlaybackState;
volatile bool newDataAvailable = false;

// Set once esp_task_wdt_init() has run (end of setup()). The polling task
// starts earlier — attempting esp_task_wdt_add() before init makes the IDF
// print "TWDT was never initialized" errors every iteration.
volatile bool wdtReady = false;

// Command enum for queue
enum SpotifyCommandType {
  CMD_PLAY_PAUSE,
  CMD_PREVIOUS,
  CMD_NEXT,
  CMD_LIKE,
  CMD_VOLUME_UP,
  CMD_VOLUME_DOWN
};

// Forward declarations (the Arduino IDE generated these automatically for .ino files)
void onConfigurationCompleted(const SpotifyConfig& newConfig);
void onKnobLongPress();
void onKnobPress();
void enterSetupMode();
void connectToWiFi();
void onPlayPausePressed();
void onPreviousPressed();
void onNextPressed();
void onLikePressed();
void onVolumeUp();
void onVolumeDown();
void onEncoderVolumeUp();
void onEncoderVolumeDown();
void drawMenu();
void enterMenuMode();
void exitMenuMode();
void onMenuUp();
void onMenuDown();
void menuSelectItem();
void menuGoBack();
void updatePlaybackInfo();
void updatePlaybackDisplay(const SpotifyPlaybackState& state);

// Take over the WiFi network the Claude Deck firmware saved on this deck (or this
// firmware, before its settings were erased), so switching firmware doesn't mean
// setting WiFi up again. A network already stored here keeps its place; one that
// is new becomes the active network, since it is the one that last worked.
static void importSharedWifi() {
  String ssid, password;
  if (!sharedWifiLoad(ssid, password)) return;
  for (const WifiNetwork& n : getStoredNetworks()) {
    if (n.ssid == ssid) {
      if (n.password != password) addWifiNetwork(ssid, password);  // updates the password
      return;
    }
  }
  LOGI("wifi", "taking over shared network %s", ssid.c_str());
  if (addWifiNetwork(ssid, password)) setActiveWifiNetwork(ssid);
}

// Helper to convert enum to string command
String getCommandString(SpotifyCommandType cmd) {
  switch(cmd) {
    case CMD_PLAY_PAUSE: return SPOTIFY_CMD_PLAY_PAUSE;
    case CMD_PREVIOUS: return SPOTIFY_CMD_PREVIOUS;
    case CMD_NEXT: return SPOTIFY_CMD_NEXT;
    case CMD_LIKE: return SPOTIFY_CMD_LIKE;
    case CMD_VOLUME_UP: return SPOTIFY_CMD_VOLUME_UP;
    case CMD_VOLUME_DOWN: return SPOTIFY_CMD_VOLUME_DOWN;
    default: return "";
  }
}

// Task for Spotify polling and command execution
void spotifyPollingTask(void * parameter) {
  LOGI("task", "polling task started on core 0");
  SpotifyCommandType receivedCmd;

  // Adaptive polling state: fast while playing or recently used, slow when idle.
  bool lastIsPlaying = false;
  bool lastHasTrack = false;
  unsigned long lastInteractionMs = 0;
  bool wdtSubscribed = false;

  for(;;) {
    // Subscribe to the task watchdog once it's initialized (end of setup()),
    // then feed it every iteration. A hung network call now reboots the
    // device instead of freezing it forever.
    if (!wdtSubscribed) {
      if (wdtReady) {
        wdtSubscribed = (esp_task_wdt_add(NULL) == ESP_OK);
      }
    } else {
      esp_task_wdt_reset();
    }

    // Pick the poll interval. This doubles as the command-queue wait, so a
    // button press still wakes this task instantly regardless of the value.
    //
    // Budget: Spotify dev-mode apps carry roughly a ~30k-requests/rolling-day
    // quota (two field incidents: ~43k requests in 8 h and ~33.5k in 9.3 h,
    // both answered with multi-hour 429 penalties). 1 s polling alone is
    // 86k/day — guaranteed to trip it. 4 s passive playback worst-cases at
    // ~23k/day including liked-checks; the 1 s window after interaction
    // keeps the device feeling instant while it's actually being used.
    static const unsigned long POLL_FAST_MS    = 1000;   // within interaction window
    static const unsigned long POLL_PLAYING_MS = 4000;   // passive playback (progress bar ticks locally)
    static const unsigned long POLL_PAUSED_MS  = 10000;  // track loaded but paused
    static const unsigned long POLL_IDLE_MS    = 30000;  // nothing playing
    static const unsigned long FAST_WINDOW_MS  = 30000;  // after last button/knob input

    unsigned long pollIntervalMs;
    if (millis() - lastInteractionMs < FAST_WINDOW_MS) pollIntervalMs = POLL_FAST_MS;
    else if (!spotifyAuthenticated)           pollIntervalMs = 1000;  // auth retry pacing is internal (30 s)
    else if (spotifyRateLimited())            pollIntervalMs = 1000;  // polls no-op cheaply; resume promptly
    else if (lastIsPlaying)                   pollIntervalMs = POLL_PLAYING_MS;
    else if (lastHasTrack)                    pollIntervalMs = POLL_PAUSED_MS;
    else                                      pollIntervalMs = POLL_IDLE_MS;

    if (xQueueReceive(commandQueue, &receivedCmd, pollIntervalMs / portTICK_PERIOD_MS) == pdTRUE) {
       if (currentMode == MODE_NORMAL && spotifyAuthenticated) {
          lastInteractionMs = millis();

          // --- Volume: coalesce queued ticks into one absolute PUT ---
          if (receivedCmd == CMD_VOLUME_UP || receivedCmd == CMD_VOLUME_DOWN) {
             int targetVolume = -1;
             if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                int v = sharedPlaybackState.volumePercent;
                v += (receivedCmd == CMD_VOLUME_UP) ? 10 : -10;
                // Drain any further queued volume ticks (fast knob spin)
                SpotifyCommandType nextCmd;
                while (xQueuePeek(commandQueue, &nextCmd, 0) == pdTRUE &&
                       (nextCmd == CMD_VOLUME_UP || nextCmd == CMD_VOLUME_DOWN)) {
                   xQueueReceive(commandQueue, &nextCmd, 0);
                   v += (nextCmd == CMD_VOLUME_UP) ? 10 : -10;
                }
                v = constrain(v, 0, 100);
                sharedPlaybackState.volumePercent = v;
                targetVolume = v;
                newDataAvailable = true;
                xSemaphoreGive(playbackStateMutex);
             }
             if (targetVolume >= 0) {
                sendSpotifyVolume(targetVolume);
             }
             continue;
          }

          // --- Like: snapshot URI + intent, optimistic flip, revert on failure ---
          if (receivedCmd == CMD_LIKE) {
             String likeItemUri = "";
             bool likeIntent = false;
             if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                likeItemUri = sharedPlaybackState.itemUri;
                likeIntent = !sharedPlaybackState.isLiked;
                sharedPlaybackState.isLiked = likeIntent;
                newDataAvailable = true;
                xSemaphoreGive(playbackStateMutex);
             }
             LOGD("task", "cmd: like");
             if (!sendSpotifyLikeForUri(likeItemUri, likeIntent)) {
                // Revert the optimistic flip so the heart matches reality
                if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                   sharedPlaybackState.isLiked = !likeIntent;
                   newDataAvailable = true;
                   xSemaphoreGive(playbackStateMutex);
                }
             }
             continue;
          }

          // --- Play/pause: optimistic flip, single direct PUT (no pre-GET) ---
          if (receivedCmd == CMD_PLAY_PAUSE) {
             bool playIntent = false;
             if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                sharedPlaybackState.isPlaying = !sharedPlaybackState.isPlaying;
                playIntent = sharedPlaybackState.isPlaying;
                newDataAvailable = true;
                xSemaphoreGive(playbackStateMutex);
             }
             LOGD("task", "cmd: play-pause");
             if (sendSpotifyPlayPause(playIntent)) {
                lastIsPlaying = playIntent;
             } else {
                // Failed or suppressed (rate limit) — revert the optimistic
                // flip; polls may be gated, so nothing else would correct it.
                if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                   sharedPlaybackState.isPlaying = !playIntent;
                   newDataAvailable = true;
                   xSemaphoreGive(playbackStateMutex);
                }
                lastIsPlaying = !playIntent;
             }

             // Confirm with a single poll shortly after
             vTaskDelay(100 / portTICK_PERIOD_MS);
             SpotifyPlaybackState newState;
             if (getCurrentPlaybackInfo(newState)) {
                lastIsPlaying = newState.isPlaying;
                lastHasTrack = newState.trackId.length() > 0;
                if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                   sharedPlaybackState = newState;
                   newDataAvailable = true;
                   xSemaphoreGive(playbackStateMutex);
                }
             }
             continue;
          }

          // --- Next/previous: send, then poll aggressively until track changes ---
          if (receivedCmd == CMD_NEXT || receivedCmd == CMD_PREVIOUS) {
             String oldTrackId = "";
             if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                oldTrackId = sharedPlaybackState.trackId;
                xSemaphoreGive(playbackStateMutex);
             }
             String cmdStr = getCommandString(receivedCmd);
             LOGD("task", "cmd: %s", cmdStr.c_str());
             sendSpotifyCommand(cmdStr);

             // For track changes, Spotify API lags. Poll until change or timeout.
             SpotifyPlaybackState newState;
             int attempts = 0;
             const int MAX_ATTEMPTS = 5;
             while (attempts < MAX_ATTEMPTS) {
                vTaskDelay(300 / portTICK_PERIOD_MS);
                if (getCurrentPlaybackInfo(newState)) {
                   lastIsPlaying = newState.isPlaying;
                   lastHasTrack = newState.trackId.length() > 0;
                   if (newState.trackId != oldTrackId) {
                      LOGD("task", "track change after %d attempts", attempts + 1);
                      if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                         sharedPlaybackState = newState;
                         newDataAvailable = true;
                         xSemaphoreGive(playbackStateMutex);
                      }
                      break;
                   } else {
                      LOGD("task", "track unchanged, retry %d/%d", attempts + 1, MAX_ATTEMPTS);
                   }
                }
                attempts++;
             }
             continue;
          }
       }
    } else {
       // Timeout occurred - time to poll
       if (currentMode == MODE_NORMAL) {
          // Silent auth recovery: if tokens are on disk but spotifyAuthenticated
          // is false, the boot-time refreshSpotifyToken() on Core 1 failed
          // (typical after long inactivity: slow DNS or TLS handshake on the
          // first call after WiFi reassociates). Retry from Core 0 so the UI
          // eventually populates without any new screen or status message.
          if (!spotifyAuthenticated) {
             static unsigned long lastAuthRetry = 0;
             if (millis() - lastAuthRetry > 30000 &&
                 hasSpotifyTokens() && hasSpotifyCredentials()) {
                lastAuthRetry = millis();
                setupSpotifyAuth();
             }
          }
          if (spotifyAuthenticated) {
             SpotifyPlaybackState newState;
             if (getCurrentPlaybackInfo(newState)) {
                lastIsPlaying = newState.isPlaying;
                lastHasTrack = newState.trackId.length() > 0;
                if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
                  sharedPlaybackState = newState;
                  newDataAvailable = true;
                  xSemaphoreGive(playbackStateMutex);
                }
             }
          }
       }
    }
  }
}

bool testServerRunning = false;
int lastVolumePercent = -1;

// Non-blocking WiFi success state
static bool wifiSuccessShown = false;
static unsigned long wifiSuccessStartTime = 0;
static bool ipScreenShown = false;

// Reconnect cycle: list of stored networks to try on WiFi loss
static std::vector<WifiNetwork> reconnectCandidates;
static int reconnectCandidateIdx = -1;

// Setup-mode WiFi retry: after a WiFi-loss fallback into AP mode, retry the
// stored networks periodically so a transient router outage doesn't strand
// the device in setup mode forever.
static unsigned long setupModeRetryTimer = 0;

// Last playback state actually rendered on Core 1 — used to repaint the
// screen immediately after screen-clearing transitions (menu exit, WiFi
// reconnect) instead of waiting for the next successful poll, and as the
// base for the local progress-bar tick between polls.
static SpotifyPlaybackState lastShownState;
static bool lastShownValid = false;
static unsigned long lastShownSyncMs = 0;

// ---- Menu state ----
#include <vector>
enum MenuStep { MENU_STEP_WIFI, MENU_STEP_SPOTIFY };
static MenuStep menuStep = MENU_STEP_WIFI;
static int menuSelectedIndex = 0;
static std::vector<WifiNetwork> menuWifiList;
static std::vector<SpotifyAccount> menuAccountList;
static String menuSelectedWifiSSID = "";
static bool menuNeedsRedraw = false;
static unsigned long menuActivityMs = 0; // last menu interaction, for auto-exit timeout

// Function prototypes (ensure these are consistent if changed elsewhere)
void onConfigurationCompleted(const SpotifyConfig& newConfig);
void enterSetupMode();
void connectToWiFi();
void enterMenuMode();
void exitMenuMode();
void menuSelectItem();
void menuGoBack();
void onMenuUp();
void onMenuDown();
void drawMenu();
void onKnobPress();
void onKnobLongPress();
void onLikeLongPressed();
// void updatePlaybackInfo(); // Removed, handled by task
void updatePlaybackDisplay(const SpotifyPlaybackState& state); // Added this if it was missing before

void onPlayPausePressed();
void onPreviousPressed();
void onNextPressed();
void onLikePressed();
void onVolumeUp();
void onVolumeDown();

void setup() {
  // Disable the watchdog timer immediately to prevent boot loops
  // caused by slow initialization or library conflicts
  esp_task_wdt_deinit();
  
  Serial.begin(115200);
  Serial.println("\n=== PlayDeck (Spotify firmware " FW_VERSION ") starting ===");

  // Initialize configuration system (LittleFS handles all storage including cover art)
  if (!initConfig()) {
    LOGE("cfg", "config init failed, formatting storage");
    if (formatStorage()) {
      if (!initConfig()) {
        LOGW("sys", "config init failed after format - setup mode");
        enterSetupMode();
        return;
      }
    } else {
      LOGE("sys", "storage error - setup mode");
      enterSetupMode();
      return;
    }
  }
  
  // Garbage-collect abandoned "+ New Account" placeholders (empty creds/token,
  // not the active one) left behind by backing out of the menu.
  int pruned = pruneEmptyAccounts();
  if (pruned > 0) LOGI("cfg", "pruned %d empty account placeholder(s)", pruned);

  setupButtons();
  setupEncoder();

  // Create mutex for shared data protection
  playbackStateMutex = xSemaphoreCreateMutex();
  
  // Create command queue
  commandQueue = xQueueCreate(10, sizeof(SpotifyCommandType));

  // Create background task for Spotify polling pinned to Core 0
  // This ensures network operations don't block the UI on Core 1
  xTaskCreatePinnedToCore(
    spotifyPollingTask,   /* Task function. */
    "SpotifyTask",        /* name of task. */
    8192,                 /* Stack size of task */
    NULL,                 /* parameter of the task */
    1,                    /* priority of the task */
    NULL,                 /* Task handle to keep track of created task */
    0);                   /* pin task to core 0 */
  
  // Display setup is now fully handled by display_manager's setupDisplay()
  setupDisplay(); 
  
  // Boot animation, connecting and setup screens
  initLoadingAnimation(getDisplayInstance());
  
  // Set WiFi status callback for real-time connection updates
  setWiFiStatusCallback([](const char* msg) {
    updateLoadingMessage(msg);
  });
  
  setButtonCallbacks(
    onPlayPausePressed,
    onPreviousPressed,
    onNextPressed,
    onLikePressed,
    onVolumeUp,
    onVolumeDown
  );
  setEncoderCallbacks(onEncoderVolumeUp, onEncoderVolumeDown);
  setEncoderSwitchCallbacks(onKnobPress, onKnobLongPress);
  setLikeLongPressCallback(onLikeLongPressed); // long-press Like = delete account in menu

  setConfigCompletedCallback(onConfigurationCompleted);
  
  // Three possible states:
  // 1. No WiFi config -> AP setup mode
  // 2. Has WiFi, no Spotify -> connect to WiFi, show the Spotify login QR code
  // 3. Fully configured -> connect and authenticate
  importSharedWifi();
  bool haveWifi = hasWiFiConfig() && loadConfig(config) && config.wifiSSID.length() > 0;

  if (haveWifi) {
    // Start connecting now, so it happens underneath the boot animation
    // (non-blocking: handleWiFiConnection() advances it).
    LOGI("sys", "WiFi configured, connecting");
    currentMode = MODE_CONNECTING;
    setupWiFi();
    playBootAnimation(handleWiFiConnection);
    char msg[64];
    snprintf(msg, sizeof(msg), "Connecting to %s", config.wifiSSID.c_str());
    startLoadingAnimation(ANIM_WIFI_CONNECTING, msg);
  } else {
    LOGI("sys", "no WiFi config - setup mode");
    playBootAnimation();
    enterSetupMode();
  }

  // Re-enable the task watchdog now that slow library init is done (it was
  // deinited at the top of setup()). The polling task subscribes itself and
  // feeds it once per iteration; a hung network call on Core 0 then reboots
  // the device instead of freezing it forever. 120 s covers the worst
  // legitimate case of several sequential network timeouts in one iteration.
  esp_task_wdt_config_t wdtConfig = {};
  wdtConfig.timeout_ms = 120000;
  wdtConfig.idle_core_mask = 0;
  wdtConfig.trigger_panic = true;
  esp_task_wdt_init(&wdtConfig);
  wdtReady = true;
}

void loop() {
  handleButtons();
  handleEncoder();
  
  // Handle non-blocking WiFi state machine
  handleWiFiConnection();
  
  // Update loading animation if active
  updateLoadingAnimation();
  
  switch (currentMode) {
    case MODE_SETUP:
      handleAPClient();
      // Retry stored networks every 5 min — but not while someone is
      // connected to the AP (they're actively configuring the device).
      if (millis() - setupModeRetryTimer > 300000) {
        setupModeRetryTimer = millis();
        if (hasWiFiConfig() && WiFi.softAPgetStationNum() == 0) {
          LOGI("wifi", "setup mode: retrying stored networks");
          stopAPMode();
          reconnectCandidates = getStoredNetworks();
          reconnectCandidateIdx = 0;
          if (!reconnectCandidates.empty()) {
            setActiveWifiNetwork(reconnectCandidates[0].ssid);
            loadConfig(config);
          }
          currentMode = MODE_CONNECTING;
          connectToWiFi();
        }
      }
      break;
    case MODE_CONNECTING:
      // WiFi state machine is advanced by handleWiFiConnection() at the top of loop()
      if (isWiFiConnected()) {
        // Show success message first time
        if (!wifiSuccessShown) {
          LOGD("wifi", "connected, showing success message");
          updateLoadingMessage("WiFi connected!");
          sharedWifiSave(config.wifiSSID, config.wifiPassword);  // the Claude Deck firmware reads this
          wifiSuccessStartTime = millis();
          wifiSuccessShown = true;
        }
        
        // Wait 1.5 seconds before proceeding (non-blocking)
        if (millis() - wifiSuccessStartTime >= 1500) {
          LOGI("sys", "mode -> NORMAL");
          stopLoadingAnimation(); // Stop animation
          currentMode = MODE_NORMAL;
          reconnectCandidateIdx = -1;
          reconnectCandidates.clear();
          
          // Start server
          testServerRunning = startTestServer();
          if (testServerRunning) {
            checkNetworkAccessibility();
            
            // Check if already authenticated
            setupSpotifyAuth();
            if (spotifyAuthenticated) {
              LOGD("sys", "Spotify ready");
              // Repaint the last playback screen right away (reconnect case) —
              // otherwise the screen stays black until the next successful poll.
              if (lastShownValid) {
                updatePlaybackDisplay(lastShownState);
              }
            } else {
              // Will show IP screen in MODE_NORMAL once
              LOGD("sys", "not authenticated yet - will show IP screen");
            }
          }
          
          // Reset flag for next connection
          wifiSuccessShown = false;
        }
      } else if (getWiFiConnectionState() == WIFI_STATE_FAILED) {
        // Try the next stored network before giving up
        if (reconnectCandidateIdx >= 0 &&
            reconnectCandidateIdx + 1 < (int)reconnectCandidates.size()) {
          reconnectCandidateIdx++;
          String nextSSID = reconnectCandidates[reconnectCandidateIdx].ssid;
          LOGW("wifi", "failed, trying next stored network: %s", nextSSID.c_str());
          setActiveWifiNetwork(nextSSID);
          loadConfig(config);
          char tryMsg[48];
          snprintf(tryMsg, sizeof(tryMsg), "Trying %s...", nextSSID.c_str());
          updateLoadingMessage(tryMsg);
          connectToWiFi();
        } else {
          // All stored networks exhausted — show two messages 1.5 s apart, then
          // enter setup mode. Non-blocking phase machine (the loading animation
          // already advances at the top of loop()), so buttons/web stay live.
          static int wifiFailPhase = 0;
          static unsigned long wifiFailPhaseStart = 0;
          if (wifiFailPhase == 0) {
            reconnectCandidateIdx = -1;
            reconnectCandidates.clear();
            LOGW("wifi", "all stored networks failed - setup mode");
            updateLoadingMessage("WiFi connection failed");
            wifiFailPhaseStart = millis();
            wifiFailPhase = 1;
          } else if (wifiFailPhase == 1 && millis() - wifiFailPhaseStart >= 1500) {
            updateLoadingMessage("No networks available");
            wifiFailPhaseStart = millis();
            wifiFailPhase = 2;
          } else if (wifiFailPhase == 2 && millis() - wifiFailPhaseStart >= 1500) {
            wifiFailPhase = 0; // reset for next time
            enterSetupMode();
          }
        }
      }
      break;
    case MODE_MENU:
      if (menuNeedsRedraw) {
        menuNeedsRedraw = false;
        drawMenu();
      }
      // Auto-exit after 30 s of inactivity so a forgotten menu doesn't leave
      // the playback screen frozen.
      if (millis() - menuActivityMs > 30000) {
        LOGD("ui", "menu idle timeout, exiting");
        exitMenuMode();
      }
      break;
    case MODE_NORMAL:
      if (!isWiFiConnected()) {
        LOGW("wifi", "connection lost, starting reconnect cycle");
        reconnectCandidates = getStoredNetworks();
        reconnectCandidateIdx = 0;
        if (!reconnectCandidates.empty()) {
          setActiveWifiNetwork(reconnectCandidates[0].ssid);
          loadConfig(config);
        }
        currentMode = MODE_CONNECTING;
        connectToWiFi(); // starts loading animation internally
        if (!reconnectCandidates.empty()) {
          char reconnMsg[48];
          snprintf(reconnMsg, sizeof(reconnMsg), "Reconnecting to %s...", reconnectCandidates[0].ssid.c_str());
          updateLoadingMessage(reconnMsg);
        }
      }
      if (testServerRunning && authServer != nullptr) {
        authServer->handleClient();
      } else if (!testServerRunning) {
        static unsigned long lastRetryTime = 0;
        if (millis() - lastRetryTime > 30000) { 
          testServerRunning = startTestServer();
          if (testServerRunning) {
             checkNetworkAccessibility();
          }
          lastRetryTime = millis();
        }
      }
      if (spotifyAuthenticated) {
        // Fully authenticated - normal playback control
        ipScreenShown = false; // reset so a future auth loss redraws its screens

        // Account not allowed to use this Spotify app: every request is
        // refused, so replace the (frozen) playback screen with what to do.
        // Redrawn if something else took the screen (e.g. after the menu).
        static bool accountProblemShown = false;
        bool accountNotAllowed = (spotifyAccountIssue() == ACCOUNT_NOT_ALLOWED);
        if (accountNotAllowed) {
          if (!accountProblemShown || getDisplayState() != DISPLAY_CONNECTING) {
            accountProblemShown = true;
            String details = "This Spotify account isn't allowed to use your\n"
                             "Spotify app. Add it under User Management in\n"
                             "the Developer Dashboard, or log in again with\n"
                             "the account that created the app:\n\n"
                             "https://" + getIPAddress();
            showAccountProblem("Account not allowed", details.c_str());
          }
        } else if (accountProblemShown) {
          accountProblemShown = false;
          if (lastShownValid) {
            updatePlaybackDisplay(lastShownState);
          }
        }

        // Check if new data is available from the background task
        if (newDataAvailable && !accountNotAllowed) {
          SpotifyPlaybackState localState;
          bool gotData = false;
          
          // copy shared state to local variable protected by mutex
          if (xSemaphoreTake(playbackStateMutex, 0) == pdTRUE) { // Try to take mutex without blocking
             localState = sharedPlaybackState;
             newDataAvailable = false;
             gotData = true;
             xSemaphoreGive(playbackStateMutex);
          }
          
          if (gotData) {
             updatePlaybackDisplay(localState);
          }
        }
        
        // Locally advance the progress bar between polls so the UI stays
        // smooth at slower poll intervals and during a 429 backoff.
        static unsigned long lastProgressTickMs = 0;
        static bool noticeVisible = false;
        if (millis() - lastProgressTickMs >= 1000) {
          lastProgressTickMs = millis();
          if (lastShownValid && lastShownState.isPlaying &&
              lastShownState.durationMs > 0 &&
              getDisplayState() == DISPLAY_PLAYBACK) {
            int est = lastShownState.progressMs + (int)(millis() - lastShownSyncMs);
            if (est > lastShownState.durationMs) est = lastShownState.durationMs;
            updateProgressTick(est, lastShownState.durationMs);
          }

          // Surface an active player-endpoint rate limit on screen — without
          // this the playback display silently freezes and buttons feel dead.
          // Same spot: a non-Premium account (playback shows, buttons don't work).
          if (getDisplayState() == DISPLAY_PLAYBACK) {
            if (spotifyRateLimited()) {
              showRateLimitNotice(spotifyRateLimitSecondsLeft());
              noticeVisible = true;
            } else if (spotifyAccountIssue() == ACCOUNT_PREMIUM_REQUIRED) {
              showPlaybackNotice("Spotify Premium required");
              noticeVisible = true;
            } else if (noticeVisible) {
              noticeVisible = false;
              clearPlaybackNotice();
            }
          }
        }
      } else {
        // Not fully authenticated yet - need to check what's missing
        // Could be: 1) No Spotify credentials, or 2) No OAuth tokens
        
        if (!hasSpotifyCredentials()) {
          // Missing Spotify Client ID/Secret - show message on IP screen
          if (!ipScreenShown) {
            LOGI("ui", "showing IP/QR screen (credentials needed)");
            String ipAddr = getIPAddress();
            showIPAddressScreen(ipAddr.c_str());
            ipScreenShown = true;
          }
          
          // Check if credentials were added
          static unsigned long lastCredsCheck = 0;
          if (millis() - lastCredsCheck > 3000) { // Check every 3 seconds
            lastCredsCheck = millis();
            if (hasSpotifyCredentials()) {
              LOGI("auth", "credentials entered, reloading config");
              loadConfig(config); // Reload to get new credentials
              ipScreenShown = false; // Will re-show with new instructions
            }
          }
        } else if (!hasSpotifyTokens()) {
          // Has credentials but no OAuth tokens - show IP screen for OAuth
          if (!ipScreenShown) {
            LOGI("ui", "showing IP/QR screen (OAuth needed)");
            String ipAddr = getIPAddress();
            showIPAddressScreen(ipAddr.c_str());
            ipScreenShown = true;
          }
          
          // Check if auth completed (user might have authenticated via browser)
          static unsigned long lastAuthCheck = 0;
          if (millis() - lastAuthCheck > 5000) { // Check every 5 seconds
            lastAuthCheck = millis();
            setupSpotifyAuth(); // Re-check authentication
            if (spotifyAuthenticated) {
              LOGI("auth", "OAuth completed");
              ipScreenShown = false; // Reset for next time
            }
          }
        } else {
          // Credentials AND tokens exist but auth is down (token refresh
          // failing). Previously nothing was drawn here — black screen.
          // Show status; escalate to the IP/QR screen if the silent retries
          // on Core 0 (every 30 s) keep failing.
          static String limboMsgShown = "";
          if (spotifyAuthFailCount() >= 5) {
            if (!ipScreenShown) {
              bool expired = (spotifyAccountIssue() == ACCOUNT_LOGIN_EXPIRED);
              if (expired) {
                LOGW("auth", "Spotify login expired - showing IP screen for re-auth");
              } else {
                LOGW("auth", "retries exhausted - showing IP screen for re-auth");
              }
              String ipAddr = getIPAddress();
              showIPAddressScreen(ipAddr.c_str(), expired ? "Spotify login expired" : LOGIN_HEADLINE);
              ipScreenShown = true;
              limboMsgShown = "";
            }
          } else {
            char msg[48];
            if (spotifyRateLimited()) {
              // Coarse 10 s steps so the text isn't redrawn every second
              int waitSec = ((spotifyRateLimitSecondsLeft() + 9) / 10) * 10;
              snprintf(msg, sizeof(msg), "Spotify rate limit - %ds", waitSec);
            } else {
              snprintf(msg, sizeof(msg), "Reconnecting to Spotify...");
            }
            if (getDisplayState() != DISPLAY_CONNECTING || limboMsgShown != msg) {
              limboMsgShown = msg;
              showConnectingStatus(msg);
            }
          }
        }
      }
      break;
  }
  
  // Periodic heap telemetry for long-run soak tests (fragmentation watch)
  static unsigned long lastHeapLog = 0;
  if (millis() - lastHeapLog > 300000) {
    lastHeapLog = millis();
    LOGI("sys", "heap free=%u min=%u largest=%u",
         ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
  }

  updateDisplay(); // Call display update
  delay(10); // Small delay
}

// Callback for when configuration is completed
void onConfigurationCompleted(const SpotifyConfig& newConfig) {
  LOGI("sys", "configuration completed");
  
  // Copy the new configuration
  config = newConfig;
  
  // Print the configuration (for debugging)
  if (DEBUG_MODE) {
    printConfig(config);
  }
  
  // Connect to WiFi
  LOGD("sys", "transitioning from AP mode to station mode");
  currentMode = MODE_CONNECTING;
  
  // AP mode should already be stopped by the time this is called
  // Just give a brief moment for WiFi hardware to settle
  delay(200);
  
  // Start loading animation for WiFi connection
  startLoadingAnimation(ANIM_WIFI_CONNECTING, "Connecting to WiFi...");
  
  // Connect to WiFi
  LOGI("wifi", "connecting to %s", config.wifiSSID.c_str());
  connectToWiFi();
  
  // Non-blocking connection - check status in loop
}

void onKnobLongPress() {
  if (currentMode == MODE_NORMAL) enterMenuMode();
  else if (currentMode == MODE_MENU) menuGoBack(); // back one level / exit
}

void onKnobPress() {
  if (currentMode == MODE_MENU) menuSelectItem();
}

// Long-press the Like button on an account row to delete that account.
void onLikeLongPressed() {
  if (currentMode != MODE_MENU || menuStep != MENU_STEP_SPOTIFY) return;
  // The trailing "+ New Account" row isn't a real account
  if (menuSelectedIndex < 0 || menuSelectedIndex >= (int)menuAccountList.size()) return;

  String id = menuAccountList[menuSelectedIndex].id;
  LOGI("ui", "menu: deleting account %s", id.c_str());
  menuFlashConfirm(menuSelectedIndex);
  removeSpotifyAccount(id);

  // Refresh the list and keep the selection in range
  menuAccountList = getStoredAccounts();
  int maxIndex = (int)menuAccountList.size(); // includes "+ New Account" slot
  if (menuSelectedIndex > maxIndex) menuSelectedIndex = maxIndex;
  menuActivityMs = millis();
  menuNeedsRedraw = true;
}

// Enter setup mode
void enterSetupMode() {
  LOGI("sys", "mode -> SETUP");

  // The loading animation may be stopped (e.g. entering setup from the menu
  // while in MODE_NORMAL) — restart it, otherwise updateLoadingMessage() is a
  // no-op and the old screen (the menu) stays visible.
  if (!isAnimationRunning()) {
    startLoadingAnimation(ANIM_WIFI_CONNECTING, "Starting WiFi setup...");
  }
  updateLoadingMessage("Starting WiFi setup...");
  
  // Stop any existing server
  if (authServer != nullptr) {
    authServer->stop();
    delete authServer;
    authServer = nullptr;
    LOGD("sys", "stopped auth server");
    testServerRunning = false;
  }
  
  // Stop any existing connections
  LOGD("wifi", "disconnecting");
  WiFi.disconnect(true);
  // Short delay to ensure disconnect completes with yields
  for (int i = 0; i < 5; i++) {
    delay(100);
    yield();
  }
  
  // Start AP mode
  LOGD("sys", "starting AP mode");
  
  if (startAPMode()) {
    currentMode = MODE_SETUP;
    setupModeRetryTimer = millis(); // arm the periodic stored-network retry
    LOGI("sys", "AP \"%s\" up at %s", getAPSSID().c_str(), getAPIPAddress().c_str());
    
    // QR code, hotspot name and password (same screen as the Claude Deck firmware)
    showWifiSetupScreen(getAPSSID().c_str(), getAPPassword().c_str(),
                        hasWiFiConfig() ? "Saved networks are retried every 5 minutes" : nullptr);

    // Print network information
    checkNetworkConnectivity();
  } else {
    LOGE("sys", "failed to enter setup mode");
    updateLoadingMessage("Setup mode failed!");
    // Use smaller delays with yields to prevent watchdog timeout
    for (int i = 0; i < 20; i++) {
      delay(100);
      yield();
    }
    stopLoadingAnimation();
  }
}

// Connect to WiFi
void connectToWiFi() {
  // Logo screen with the network's name, as on the Claude Deck
  char connMsg[64];
  if (config.wifiSSID.length() > 0) snprintf(connMsg, sizeof(connMsg), "Connecting to %s", config.wifiSSID.c_str());
  else snprintf(connMsg, sizeof(connMsg), "Connecting to WiFi...");
  startLoadingAnimation(ANIM_WIFI_CONNECTING, connMsg);
  
  // Ensure we have valid WiFi credentials
  if (config.wifiSSID.length() == 0) {
    LOGW("wifi", "no credentials, entering setup mode");
    updateLoadingMessage("WiFi not configured");
    // Use smaller delays with yields to prevent watchdog timeout
    for (int i = 0; i < 20; i++) {
      delay(100);
      yield();
    }
    enterSetupMode();
    return;
  }
  
  // Start non-blocking WiFi connection
  setupWiFi();
}

// Button callback implementations
// Playback buttons only act in NORMAL mode. In MENU the knob drives navigation;
// gating here also stops presses from queuing up and firing later in NORMAL.
void onPlayPausePressed() {
  if (currentMode != MODE_NORMAL) return;
  SpotifyCommandType cmd = CMD_PLAY_PAUSE;
  xQueueSend(commandQueue, &cmd, 0);
}

void onPreviousPressed() {
  if (currentMode != MODE_NORMAL) return;
  SpotifyCommandType cmd = CMD_PREVIOUS;
  xQueueSend(commandQueue, &cmd, 0);
}

void onNextPressed() {
  if (currentMode != MODE_NORMAL) return;
  SpotifyCommandType cmd = CMD_NEXT;
  xQueueSend(commandQueue, &cmd, 0);
}

void onLikePressed() {
  if (currentMode != MODE_NORMAL) return;
  SpotifyCommandType cmd = CMD_LIKE;
  xQueueSend(commandQueue, &cmd, 0);
}

void onVolumeUp() {
  SpotifyCommandType cmd = CMD_VOLUME_UP;
  xQueueSend(commandQueue, &cmd, 0);
}

void onVolumeDown() {
  SpotifyCommandType cmd = CMD_VOLUME_DOWN;
  xQueueSend(commandQueue, &cmd, 0);
}

void onEncoderVolumeUp() {
  if (currentMode == MODE_NORMAL && spotifyAuthenticated) {
    SpotifyCommandType cmd = CMD_VOLUME_UP;
    xQueueSend(commandQueue, &cmd, 0);
  }
}

void onEncoderVolumeDown() {
  if (currentMode == MODE_NORMAL && spotifyAuthenticated) {
    SpotifyCommandType cmd = CMD_VOLUME_DOWN;
    xQueueSend(commandQueue, &cmd, 0);
  }
}

// ======================================
// Profile Selection Menu
// ======================================

void drawMenu() {
  if (menuStep == MENU_STEP_WIFI) {
    String activeSSID = getActiveWifiSSID();
    std::vector<String> labels;
    for (auto& n : menuWifiList) {
      labels.push_back(n.ssid == activeSSID ? n.ssid + " *" : n.ssid);
    }
    labels.push_back("+ Add WiFi (setup)");
    showMenuScreen("Select WiFi", labels, menuSelectedIndex);
  } else {
    String activeId = getActiveAccountId();
    std::vector<String> labels;
    for (auto& a : menuAccountList) {
      String label = a.name.length() > 0 ? a.name : a.id;
      if (a.id == activeId) label += " *";
      labels.push_back(label);
    }
    labels.push_back("+ New Account");
    showMenuScreen("Select Account", labels, menuSelectedIndex);
  }
}

void enterMenuMode() {
  if (currentMode == MODE_MENU) return;
  LOGD("ui", "entering profile menu");
  menuStep = MENU_STEP_WIFI;
  menuSelectedIndex = 0;
  menuSelectedWifiSSID = "";
  menuWifiList = getStoredNetworks();
  menuNeedsRedraw = true;
  menuActivityMs = millis();
  currentMode = MODE_MENU;
  setDisplayState(DISPLAY_MENU);
  setEncoderCallbacks(onMenuUp, onMenuDown);
}

void exitMenuMode() {
  LOGD("ui", "exiting profile menu, no change");
  setEncoderCallbacks(onEncoderVolumeUp, onEncoderVolumeDown);
  currentMode = MODE_NORMAL;
  // Repaint the playback screen immediately from the last rendered state —
  // waiting for the next successful poll leaves a black screen if polling
  // is failing (e.g. rate-limited). showPlaybackInfo() handles the display
  // state transition and full clear internally.
  if (lastShownValid) {
    updatePlaybackDisplay(lastShownState);
  } else {
    setDisplayState(DISPLAY_PLAYBACK);
  }
  newDataAvailable = true;
}

void onMenuUp() {
  if (menuSelectedIndex > 0) {
    menuSelectedIndex--;
    menuNeedsRedraw = true;
  }
  menuActivityMs = millis();
}

void onMenuDown() {
  int listSize = (menuStep == MENU_STEP_WIFI)
                 ? (int)menuWifiList.size() + 1     // +1 for "+ Add WiFi"
                 : (int)menuAccountList.size() + 1; // +1 for "+ New Account"
  if (menuSelectedIndex < listSize - 1) {
    menuSelectedIndex++;
    menuNeedsRedraw = true;
  }
  menuActivityMs = millis();
}

void menuSelectItem() {
  menuActivityMs = millis();
  if (menuStep == MENU_STEP_WIFI) {
    // Trailing "+ Add WiFi" row → launch AP setup mode to onboard a new network.
    // This disconnects the current WiFi (control stops until reconfigured); the
    // setup-mode retry auto-recovers to a stored network if the user backs out.
    if (menuSelectedIndex == (int)menuWifiList.size()) {
      LOGI("ui", "menu: add WiFi -> setup mode");
      menuFlashConfirm(menuSelectedIndex);
      setEncoderCallbacks(onEncoderVolumeUp, onEncoderVolumeDown); // leave menu cleanly
      enterSetupMode();
      return;
    }
    menuFlashConfirm(menuSelectedIndex);
    menuSelectedWifiSSID = menuWifiList[menuSelectedIndex].ssid;
    LOGD("ui", "menu: WiFi selected: %s", menuSelectedWifiSSID.c_str());
    // Advance to Spotify account selection
    menuAccountList = getStoredAccounts();
    menuStep = MENU_STEP_SPOTIFY;
    menuSelectedIndex = 0;
    menuNeedsRedraw = true;
    return;
  }

  // --- Account step ---
  menuFlashConfirm(menuSelectedIndex);

  // Capture what's active now, before we change anything.
  String prevWifi = getActiveWifiSSID();
  String prevAcct = getActiveAccountId();
  bool newAccountSelected = (menuSelectedIndex == (int)menuAccountList.size());

  // Resolve the target account id (creating a placeholder for "+ New Account").
  String targetId;
  if (newAccountSelected) {
    LOGD("ui", "menu: new account requested");
    SpotifyAccount newAcc;
    newAcc.id = "user_" + String(millis());
    int newAccCount = 0;
    for (auto& a : menuAccountList) {
      if (a.name.startsWith("New Account")) newAccCount++;
    }
    newAcc.name = "New Account " + String(newAccCount + 1);
    newAcc.clientId = "";
    newAcc.clientSecret = "";
    newAcc.refreshToken = "";
    addSpotifyAccount(newAcc);
    targetId = newAcc.id;
  } else {
    targetId = menuAccountList[menuSelectedIndex].id;
    LOGD("ui", "menu: account selected: %s", targetId.c_str());
  }

  bool wifiUnchanged = (menuSelectedWifiSSID == prevWifi);

  // (1) Nothing changed and already streaming → just close the menu.
  if (!newAccountSelected && wifiUnchanged && targetId == prevAcct && spotifyAuthenticated) {
    LOGI("ui", "menu: no change, exiting");
    exitMenuMode();
    return;
  }

  // Commit the new active selection.
  setActiveWifiNetwork(menuSelectedWifiSSID);
  setActiveAccount(targetId);
  loadConfig(config);

  // A real switch: drop auth, clear per-track caches and the last-shown
  // playback so the previous account's track doesn't linger on screen.
  spotifyAuthenticated = false;
  ipScreenShown = false;
  lastShownValid = false;
  resetPlaybackCaches();
  setEncoderCallbacks(onEncoderVolumeUp, onEncoderVolumeDown);

  if (wifiUnchanged) {
    // (2) Fast switch: same network → keep WiFi + authServer, just re-auth.
    // Do the first poll here on Core 1 (Core 0 is parked on its queue wait and
    // may be in a slow-poll tier) so the new account's track paints at once
    // instead of briefly flashing the previous account's.
    LOGI("ui", "menu: fast account switch (same WiFi)");
    currentMode = MODE_NORMAL;
    showConnectingStatus("Switching...");
    setupSpotifyAuth(); // refreshes token for the new account if it has one
    if (spotifyAuthenticated) {
      SpotifyPlaybackState st;
      if (getCurrentPlaybackInfo(st)) {
        if (xSemaphoreTake(playbackStateMutex, portMAX_DELAY) == pdTRUE) {
          sharedPlaybackState = st;
          xSemaphoreGive(playbackStateMutex);
        }
        updatePlaybackDisplay(st); // paints now, refreshes lastShownState
      }
    }
    // If not authenticated (new account needs OAuth), the NORMAL loop's
    // not-authenticated branch shows the IP/QR screen.
  } else {
    // (3) WiFi changed → full teardown + reconnect.
    LOGI("ui", "menu: switching WiFi, full reconnect");
    if (authServer != nullptr) {
      authServer->stop();
      delete authServer;
      authServer = nullptr;
    }
    testServerRunning = false;
    currentMode = MODE_CONNECTING;
    connectToWiFi();
  }
}

void menuGoBack() {
  menuActivityMs = millis();
  if (menuStep == MENU_STEP_SPOTIFY) {
    menuStep = MENU_STEP_WIFI;
    menuSelectedIndex = 0;
    menuNeedsRedraw = true;
  } else {
    exitMenuMode();
  }
}

// ======================================

/*
// Deprecated: Polling is now handled by spotifyPollingTask
void updatePlaybackInfo() {
  SpotifyPlaybackState state;
  if (getCurrentPlaybackInfo(state)) {
    // Update display with current playback info
    showPlaybackInfo(state.title, state.artist, state.progressMs, state.durationMs, state.isLiked, state.hasCoverArt, state.trackId);
    
    // Update volume display if needed
    if (state.volumePercent != lastVolumePercent) {
      showVolumeLevel(state.volumePercent);
      lastVolumePercent = state.volumePercent;
    }
  } else {
    // Handle error or no active playback
    Serial.println("Failed to get playback info or no active playback");
  }
}
*/

// When receiving playback state from Spotify
void updatePlaybackDisplay(const SpotifyPlaybackState& state) {
  // One INFO line per track change; per-poll repaints stay silent
  static String lastLoggedTrackId = "<none>";
  if (state.trackId != lastLoggedTrackId) {
    lastLoggedTrackId = state.trackId;
    if (state.trackId.length() > 0) {
      LOGI("ui", "now playing: %s - %s", state.artist.c_str(), state.title.c_str());
    } else {
      LOGI("ui", "playback idle");
    }
  }

  // Update the display with the received playback information
  showPlaybackInfo(
    state.title,
    state.artist,
    state.progressMs,
    state.durationMs,
    state.isLiked,
    state.hasCoverArt,
    state.trackId
  );
  
  lastVolumePercent = state.volumePercent;

  // Cache what we rendered: used for instant repaint after screen-clearing
  // transitions and as the base for the local progress tick between polls.
  lastShownState = state;
  lastShownValid = true;
  lastShownSyncMs = millis();
}
