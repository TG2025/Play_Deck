/*
 * Configuration Manager for Spotify Controller ESP32-S3
 * 
 * New Implementation: Multi-profile support using JSON on LittleFS
 */

#include "config_manager.h"
#include <LittleFS.h>
#include "log.h"

// Internal helper to get the JSON document
// Returns a large enough capacity for reasonable usage
const int JSON_CAPACITY = 4096;

// ---- In-RAM cache of the active profile ----
// Guarded by a mutex: loadConfig() is called from both cores (Core 0 polling
// task, Core 1 loop/web handlers). Writers invalidate via writeConfigJson().
static SpotifyConfig s_configCache;
static bool s_configCacheValid = false;
static SemaphoreHandle_t s_configMutex = nullptr;

static void invalidateConfigCache() {
    if (s_configMutex) xSemaphoreTake(s_configMutex, portMAX_DELAY);
    s_configCacheValid = false;
    if (s_configMutex) xSemaphoreGive(s_configMutex);
}

bool initConfig() {
    LOGD("cfg", "initializing LittleFS");

    // Created once, before the polling task starts (single-threaded here)
    if (!s_configMutex) {
        s_configMutex = xSemaphoreCreateMutex();
    }
    invalidateConfigCache();

    if (!LittleFS.begin(true)) { // true = format if failed
        LOGE("cfg", "LittleFS mount failed");
        return false;
    }
    
    // Check if config file exists, if not create default
    if (!LittleFS.exists(CONFIG_FILENAME)) {
        LOGI("cfg", "creating default config file");
        File file = LittleFS.open(CONFIG_FILENAME, "w");
        if (!file) {
            LOGE("cfg", "failed to create config file");
            return false;
        }
        file.print("{\"wifi_networks\":[], \"accounts\":[]}");
        file.close();
    }
    
    LOGI("cfg", "LittleFS initialized");
    return true;
}

bool formatStorage() {
    LOGW("cfg", "formatting LittleFS");
    invalidateConfigCache();
    return LittleFS.format();
}

// Helper: Read the entire config file
bool readConfigJson(JsonDocument& doc) {
    File file = LittleFS.open(CONFIG_FILENAME, "r");
    if (!file) return false;
    
    DeserializationError error = deserializeJson(doc, file);
    file.close();
    
    if (error) {
        LOGW("cfg", "config parse failed: %s", error.c_str());
        return false;
    }
    return true;
}

// Helper: Write the entire config file.
// Atomic: write to a temp file then rename, so a power cut mid-write can't
// corrupt /config.json and lose every stored profile. Every writer funnels
// through here, so this is also the single cache-invalidation point.
bool writeConfigJson(const JsonDocument& doc) {
    const char* tmpName = "/config.tmp";

    File file = LittleFS.open(tmpName, "w");
    if (!file) {
        LOGE("cfg", "could not open temp config for writing");
        return false;
    }

    if (serializeJson(doc, file) == 0) {
        LOGE("cfg", "config write failed");
        file.close();
        LittleFS.remove(tmpName);
        return false;
    }
    file.close();

    LittleFS.remove(CONFIG_FILENAME); // rename can't overwrite an existing file
    if (!LittleFS.rename(tmpName, CONFIG_FILENAME)) {
        LOGE("cfg", "could not commit config (rename failed)");
        LittleFS.remove(tmpName);
        return false;
    }

    invalidateConfigCache();
    return true;
}

// Start with basic implementation of loadConfig (Legacy API)
// Served from the in-RAM cache when valid — this runs several times per
// second from both cores, and re-parsing the JSON file each call fragments
// the heap on this no-PSRAM chip.
bool loadConfig(SpotifyConfig& config) {
    if (s_configMutex) xSemaphoreTake(s_configMutex, portMAX_DELAY);

    if (s_configCacheValid) {
        config = s_configCache;
        if (s_configMutex) xSemaphoreGive(s_configMutex);
        return true;
    }

    JsonDocument doc;
    if (!readConfigJson(doc)) {
        if (s_configMutex) xSemaphoreGive(s_configMutex);
        LOGW("cfg", "config JSON load failed");
        return false;
    }

    // Parse into a fresh struct so absent fields end up empty/zero instead
    // of inheriting whatever the caller's struct contained.
    SpotifyConfig parsed;

    // 1. Load Active WiFi
    String activeSSID = doc["active_wifi"] | "";
    JsonArray networks = doc["wifi_networks"];

    if (activeSSID.length() > 0) {
        for (JsonObject net : networks) {
            if (net["ssid"] == activeSSID) {
                parsed.wifiSSID = net["ssid"].as<String>();
                parsed.wifiPassword = net["password"].as<String>();
                break;
            }
        }
    }

    // If no active one found but list not empty, take the first one
    if (parsed.wifiSSID.length() == 0 && networks.size() > 0) {
       parsed.wifiSSID = networks[0]["ssid"].as<String>();
       parsed.wifiPassword = networks[0]["password"].as<String>();
       // Update active? Maybe later.
    }

    // 2. Load Active Account
    String activeId = doc["active_account"] | "";
    JsonArray accounts = doc["accounts"];
    bool accountFound = false;

    if (activeId.length() > 0) {
        for (JsonObject acc : accounts) {
            if (acc["id"] == activeId) {
                parsed.spotifyClientId     = acc["client_id"].as<String>();
                parsed.spotifyClientSecret = acc["client_secret"].as<String>();
                parsed.spotifyRefreshToken = acc["refresh_token"].as<String>();
                parsed.spotifyAccessToken  = acc["access_token"].as<String>();
                parsed.tokenExpiresAt      = acc["token_expires"];
                parsed.isConfigured        = true;
                accountFound = true;
                break;
            }
        }
    }

    // Fallback only when no active_account is set AND no match was found — never
    // fall back just because the matched account has empty credentials (new account slot).
    if (!accountFound && accounts.size() > 0) {
        JsonObject acc = accounts[0];
        parsed.spotifyClientId     = acc["client_id"].as<String>();
        parsed.spotifyClientSecret = acc["client_secret"].as<String>();
        parsed.spotifyRefreshToken = acc["refresh_token"].as<String>();
        parsed.spotifyAccessToken  = acc["access_token"].as<String>();
        parsed.tokenExpiresAt      = acc["token_expires"];
        parsed.isConfigured        = true;
    }

    s_configCache = parsed;
    s_configCacheValid = true;
    config = parsed;

    if (s_configMutex) xSemaphoreGive(s_configMutex);
    return true; // We always return true unless file sys error, "empty" config is valid state
}

// Legacy saveConfig - smarter now
bool saveConfig(const SpotifyConfig& config) {
    JsonDocument doc;
    readConfigJson(doc); // Ignore error, start fresh if needed
    
    bool changed = false;
    
    // 1. Handle WiFi
    if (config.wifiSSID.length() > 0) {
        JsonArray networks = doc["wifi_networks"];
        bool found = false;
        for (JsonObject net : networks) {
            if (net["ssid"] == config.wifiSSID) {
                net["password"] = config.wifiPassword; // Update password
                found = true;
                break;
            }
        }
        if (!found) {
            JsonObject newNet = networks.createNestedObject();
            newNet["ssid"] = config.wifiSSID;
            newNet["password"] = config.wifiPassword;
        }
        
        doc["active_wifi"] = config.wifiSSID;
        changed = true;
    }
    
    // 2. Handle Spotify
    if (config.spotifyClientId.length() > 0) {
        JsonArray accounts = doc["accounts"];
        // We need a unique ID. If client ID is the same, assume it's the same app.
        // But users might have multiple accounts on same Client ID?
        // For simplicity, let's use Client ID or a generated combo as ID if not provided.
        // In legacy flow, we don't have "Account Name" or separate IDs.
        // We will assume Client ID is key for now or just update the "Default" account.
        
        String targetId = "default";
        
        // Try to identify account by Client ID
        for (JsonObject acc : accounts) {
             if (acc["client_id"] == config.spotifyClientId) {
                 targetId = acc["id"].as<String>();
                 break;
             }
        }
        
        // If we are updating the current active account
        String activeId = doc["active_account"] | "";
        if (activeId.length() > 0) {
             targetId = activeId;
        }

        bool accountFound = false;
        for (JsonObject acc : accounts) {
            if (acc["id"] == targetId) {
                acc["client_id"] = config.spotifyClientId;
                acc["client_secret"] = config.spotifyClientSecret;
                acc["refresh_token"] = config.spotifyRefreshToken;
                acc["access_token"] = config.spotifyAccessToken;
                acc["token_expires"] = config.tokenExpiresAt;
                accountFound = true;
                break;
            }
        }
        
        if (!accountFound) {
            JsonObject newAcc = accounts.createNestedObject();
            newAcc["id"] = "user_" + String(random(1000, 9999));
            newAcc["name"] = "Default Account"; 
            newAcc["client_id"] = config.spotifyClientId;
            newAcc["client_secret"] = config.spotifyClientSecret;
            newAcc["refresh_token"] = config.spotifyRefreshToken;
            newAcc["access_token"] = config.spotifyAccessToken;
            newAcc["token_expires"] = config.tokenExpiresAt;
            doc["active_account"] = newAcc["id"];
        }
        
        changed = true;
    }
    
    if (changed) {
        return writeConfigJson(doc);
    }
    return true;
}

// New API Implementations

bool addWifiNetwork(String ssid, String password) {
    JsonDocument doc;
    readConfigJson(doc);
    JsonArray networks = doc["wifi_networks"];
    
    for (JsonObject net : networks) {
        if (net["ssid"] == ssid) {
            net["password"] = password; // Update
            return writeConfigJson(doc); // Save
        }
    }
    
    JsonObject newNet = networks.createNestedObject();
    newNet["ssid"] = ssid;
    newNet["password"] = password;
    return writeConfigJson(doc);
}

bool removeWifiNetwork(String ssid) {
    JsonDocument doc;
    readConfigJson(doc);
    JsonArray networks = doc["wifi_networks"];
    
    for (int i = 0; i < networks.size(); i++) {
        if (networks[i]["ssid"] == ssid) {
            networks.remove(i);
            return writeConfigJson(doc);
        }
    }
    return false;
}

std::vector<WifiNetwork> getStoredNetworks() {
    std::vector<WifiNetwork> result;
    JsonDocument doc;
    if (readConfigJson(doc)) {
        JsonArray networks = doc["wifi_networks"];
        for (JsonObject net : networks) {
            WifiNetwork n;
            n.ssid = net["ssid"].as<String>();
            n.password = net["password"].as<String>();
            result.push_back(n);
        }
    }
    return result;
}

std::vector<SpotifyAccount> getStoredAccounts() {
    std::vector<SpotifyAccount> result;
    JsonDocument doc;
    if (readConfigJson(doc)) {
        JsonArray accounts = doc["accounts"];
        for (JsonObject acc : accounts) {
            SpotifyAccount a;
            a.id = acc["id"].as<String>();
            a.name = acc["name"].as<String>();
            a.clientId = acc["client_id"].as<String>();
            // Don't necessarily expose secrets/tokens if not needed
            // a.clientSecret = acc["client_secret"].as<String>(); 
            result.push_back(a);
        }
    }
    return result;
}

bool addSpotifyAccount(SpotifyAccount account) {
    JsonDocument doc;
    readConfigJson(doc);
    JsonArray accounts = doc["accounts"];
    
    // Check if ID exists
    for (JsonObject acc : accounts) {
        if (acc["id"] == account.id) {
            // Update
            acc["name"] = account.name;
            acc["client_id"] = account.clientId;
            acc["client_secret"] = account.clientSecret;
            acc["refresh_token"] = account.refreshToken;
            return writeConfigJson(doc);
        }
    }
    
    JsonObject newAcc = accounts.createNestedObject();
    newAcc["id"] = account.id;
    newAcc["name"] = account.name;
    newAcc["client_id"] = account.clientId;
    newAcc["client_secret"] = account.clientSecret;
    newAcc["refresh_token"] = account.refreshToken;
    newAcc["access_token"] = "";
    newAcc["token_expires"] = 0;
    
    // Set as active if it's the first one
    if (accounts.size() == 1) {
        doc["active_account"] = account.id;
    }
    
    return writeConfigJson(doc);
}

bool removeSpotifyAccount(String id) {
    JsonDocument doc;
    readConfigJson(doc);
    JsonArray accounts = doc["accounts"];

    for (int i = 0; i < accounts.size(); i++) {
        if (accounts[i]["id"] == id) {
            accounts.remove(i);
            // If we deleted the active account, repoint to the first remaining
            // one (or clear) so loadConfig() has a consistent target.
            if (doc["active_account"] == id) {
                if (accounts.size() > 0) {
                    doc["active_account"] = accounts[0]["id"];
                } else {
                    doc["active_account"] = "";
                }
            }
            return writeConfigJson(doc);
        }
    }
    return false;
}

bool setAccountName(String id, String name) {
    JsonDocument doc;
    readConfigJson(doc);
    JsonArray accounts = doc["accounts"];

    for (JsonObject acc : accounts) {
        if (acc["id"] == id) {
            acc["name"] = name;
            return writeConfigJson(doc);
        }
    }
    return false;
}

// Remove abandoned "+ New Account" placeholders (no credentials, no token) —
// except the active one, which may be an onboarding flow in progress across a
// reboot. Returns the number removed.
int pruneEmptyAccounts() {
    JsonDocument doc;
    if (!readConfigJson(doc)) return 0;

    String activeId = doc["active_account"] | "";
    JsonArray accounts = doc["accounts"];

    int removed = 0;
    for (int i = (int)accounts.size() - 1; i >= 0; i--) {
        JsonObject acc = accounts[i];
        String clientId = acc["client_id"] | "";
        String refresh  = acc["refresh_token"] | "";
        String id       = acc["id"] | "";
        if (clientId.length() == 0 && refresh.length() == 0 && id != activeId) {
            accounts.remove(i);
            removed++;
        }
    }

    if (removed > 0) writeConfigJson(doc);
    return removed;
}

String getActiveAccountId() {
    JsonDocument doc;
    if (!readConfigJson(doc)) return "";
    return doc["active_account"] | "";
}

String getActiveWifiSSID() {
    JsonDocument doc;
    if (!readConfigJson(doc)) return "";
    return doc["active_wifi"] | "";
}

bool setActiveAccount(String id) {
    JsonDocument doc;
    readConfigJson(doc);
    doc["active_account"] = id;
    return writeConfigJson(doc);
}

bool setActiveWifiNetwork(String ssid) {
    JsonDocument doc;
    readConfigJson(doc);
    doc["active_wifi"] = ssid;
    return writeConfigJson(doc);
}

// Helpers wrappers
bool isConfigured() {
    SpotifyConfig c;
    loadConfig(c);
    return c.isConfigured;
}

bool hasWiFiConfig() {
    SpotifyConfig c;
    loadConfig(c);
    return c.wifiSSID.length() > 0;
}

bool hasSpotifyCredentials() {
    SpotifyConfig c;
    loadConfig(c);
    return c.spotifyClientId.length() > 0;
}

bool hasSpotifyTokens() {
    SpotifyConfig c;
    loadConfig(c);
    return c.spotifyRefreshToken.length() > 0;
}

bool clearConfig() {
    invalidateConfigCache();
    return LittleFS.remove(CONFIG_FILENAME);
    // Alternatively: overwrite with empty arrays
}

void printConfig(const SpotifyConfig& config) {
   // Legacy debug printer
   Serial.println("Active Config (from JSON): " + config.wifiSSID);
}
