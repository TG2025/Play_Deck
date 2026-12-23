/*
 * Configuration Manager for Spotify Controller ESP32-S3
 * 
 * This file contains functions for managing device configuration,
 * including storing and retrieving settings from non-volatile memory.
 */

#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <vector>

// Configuration using JSON on LittleFS
#define CONFIG_FILENAME "/config.json"

// Structures for multi-profile support
struct WifiNetwork {
    String ssid;
    String password;
};

struct SpotifyAccount {
    String id;              // Unique identifier (or username)
    String name;            // Display name
    String clientId;
    String clientSecret;
    String refreshToken;
    String accessToken;     // Optional to store
    unsigned long tokenExpiresAt;
};

// Legacy support structure (what the rest of the app expects)
// Member defaults matter: instances are stack-allocated all over the code
// and partially populated, so uninitialized scalars would leak garbage.
struct SpotifyConfig {
    bool isConfigured = false;
    String wifiSSID;
    String wifiPassword;
    String spotifyClientId;
    String spotifyClientSecret;
    String spotifyRefreshToken;
    String spotifyAccessToken;
    unsigned long tokenExpiresAt = 0;
};

// Function prototypes
bool initConfig();
bool formatStorage(); // Added back for compatibility
bool saveConfig(const SpotifyConfig& config); // LEGACY NAME: Updates the currently active account/network
bool loadConfig(SpotifyConfig& config); // Loads the ACTIVE profile

// New Multi-Profile API
bool addWifiNetwork(String ssid, String password);
bool removeWifiNetwork(String ssid);
std::vector<WifiNetwork> getStoredNetworks();

bool addSpotifyAccount(SpotifyAccount account);
bool removeSpotifyAccount(String id);
bool setAccountName(String id, String name);   // update one account's display name only
int  pruneEmptyAccounts();                      // delete credential-less placeholders (except active); returns count
std::vector<SpotifyAccount> getStoredAccounts();
bool setActiveAccount(String id);
bool setActiveWifiNetwork(String ssid);
String getActiveAccountId();                     // "" if none set
String getActiveWifiSSID();                      // "" if none set

// System checks
bool isConfigured();
bool hasWiFiConfig();
bool hasSpotifyCredentials();
bool hasSpotifyTokens();
bool clearConfig();
void printConfig(const SpotifyConfig& config);

#endif // CONFIG_MANAGER_H