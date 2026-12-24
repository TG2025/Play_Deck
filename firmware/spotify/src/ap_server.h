/*
 * Access Point Server for Spotify Controller ESP32-S3
 * 
 * This file contains functions for creating a WiFi access point
 * and hosting a web server for device configuration.
 */

#ifndef AP_SERVER_H
#define AP_SERVER_H

#include <Arduino.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <ArduinoJson.h>
#include "config_manager.h"

// Access point settings
// The hotspot is "PlayDeck-XXXX" with a random WPA2 password, both made when it starts
// and shown on the screen (same scheme as the Claude Deck firmware).
#define AP_CHANNEL 1
#define AP_HIDDEN false
#define AP_MAX_CONNECTIONS 4

// DNS settings for captive portal
#define DNS_PORT 53

// Web server port
#define WEB_SERVER_PORT 80

// Timeout for AP mode (in milliseconds)
#define AP_TIMEOUT 300000 // 5 minutes

// Function prototypes
bool startAPMode();
void stopAPMode();
bool isAPModeActive();
void handleAPClient();
bool configurationReceived();
void scanNetworks();
String getAPSSID();
String getAPPassword();

// Callback type for when configuration is complete
typedef void (*ConfigCompletedCallback)(const SpotifyConfig& config);

// Set callback for when configuration is complete
void setConfigCompletedCallback(ConfigCompletedCallback callback);

#endif // AP_SERVER_H 