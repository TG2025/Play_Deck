/*
 * WiFi management for Spotify Controller ESP32-S3
 * 
 * This file contains all the WiFi-related functions and definitions
 * for the Spotify Controller project.
 */

#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <Arduino.h>
#include <WiFi.h>

// WiFi connection states for non-blocking operation
enum WiFiConnectionState {
  WIFI_STATE_IDLE,
  WIFI_STATE_DISCONNECTING,
  WIFI_STATE_SETTING_MODE,
  WIFI_STATE_CONNECTING,
  WIFI_STATE_CONNECTED,
  WIFI_STATE_FAILED
};

// WiFi credentials
extern const char* ssid;
extern const char* password;

// Function prototypes
void setupWiFi();                    // Initialize non-blocking WiFi connection
void handleWiFiConnection();         // Non-blocking state machine handler (call in loop)
bool isWiFiConnected();
String getIPAddress();
String getAPIPAddress();
void printAllIPAddresses();
String getWiFiModeString();
String getWiFiStatusString();
void checkNetworkConnectivity();

// State query functions
WiFiConnectionState getWiFiConnectionState();
bool isWiFiConnecting();

// Status callback for real-time updates
typedef void (*WiFiStatusCallback)(const char* message);
void setWiFiStatusCallback(WiFiStatusCallback callback);

#endif // WIFI_MANAGER_H 