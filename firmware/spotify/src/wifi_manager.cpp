/*
 * WiFi management for Spotify Controller ESP32-S3
 * 
 * This file contains all the WiFi-related functions and definitions
 * for the Spotify Controller project.
 */

#include "wifi_manager.h"
#include "config_manager.h"
#include "ap_server.h"
#include "log.h"

// WiFi connection status
bool wifiConnected = false;

// Status callback
static WiFiStatusCallback statusCallback = nullptr;

// Non-blocking WiFi state machine variables
static WiFiConnectionState wifiState = WIFI_STATE_IDLE;
static unsigned long stateStartTime = 0;
static int currentAttempt = 0;
static const int maxAttempts = 3;
static const int connectionTimeoutMs = 8000;  // 8 seconds per attempt
static SpotifyConfig wifiConfig;

// WiFi event handler (called asynchronously by ESP32 WiFi driver)
void onWiFiEvent(WiFiEvent_t event) {
  switch(event) {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      LOGD("wifi", "association complete");
      break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      LOGI("wifi", "got IP %s", WiFi.localIP().toString().c_str());
      wifiConnected = true;
      wifiState = WIFI_STATE_CONNECTED;
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      LOGD("wifi", "disconnect event");
      wifiConnected = false;
      // Only update state if we were previously connected
      if (wifiState == WIFI_STATE_CONNECTED) {
        wifiState = WIFI_STATE_IDLE;
      }
      break;
    default:
      break;
  }
}

// WiFi setup function (now non-blocking initialization)
void setupWiFi() {
  LOGD("wifi", "initializing connection");
  
  // Load configuration
  if (!loadConfig(wifiConfig)) {
    LOGW("wifi", "config load failed");
    wifiState = WIFI_STATE_FAILED;
    return;
  }
  
  // Check if WiFi credentials are available
  if (wifiConfig.wifiSSID.length() == 0) {
    LOGW("wifi", "no SSID configured");
    wifiState = WIFI_STATE_FAILED;
    return;
  }
  
  // Register WiFi event handler for async notifications
  WiFi.onEvent(onWiFiEvent);
  
  // Initialize state machine
  currentAttempt = 0;
  wifiState = WIFI_STATE_DISCONNECTING;
  stateStartTime = millis();
  
  LOGD("wifi", "state machine initialized");
}

// Non-blocking WiFi connection handler - CALL THIS IN LOOP!
void handleWiFiConnection() {
  unsigned long now = millis();
  unsigned long elapsed = now - stateStartTime;
  
  switch (wifiState) {
    case WIFI_STATE_IDLE:
      // Nothing to do
      break;
      
    case WIFI_STATE_DISCONNECTING:
      // Start disconnect (synchronous operation, ~10-20ms)
      WiFi.disconnect(true);
      wifiConnected = false;
      
      // Move to next state immediately
      wifiState = WIFI_STATE_SETTING_MODE;
      stateStartTime = now;
      break;
      
    case WIFI_STATE_SETTING_MODE:
      // Wait 50ms for radio stabilization after disconnect
      if (elapsed >= 50) {
        WiFi.mode(WIFI_STA);
        LOGD("wifi", "mode: %s", getWiFiModeString().c_str());
        
        // Wait 100ms for mode change to complete
        if (elapsed >= 150) {
          // Start next connection attempt
          currentAttempt++;
          LOGI("wifi", "attempt %d/%d: connecting to %s", currentAttempt, maxAttempts, wifiConfig.wifiSSID.c_str());
          
          // Update status callback
          if (statusCallback) {
            char msg[50];
            sprintf(msg, "Connecting... (%d/%d)", currentAttempt, maxAttempts);
            statusCallback(msg);
          }
          
          WiFi.begin(wifiConfig.wifiSSID.c_str(), wifiConfig.wifiPassword.c_str());
          
          wifiState = WIFI_STATE_CONNECTING;
          stateStartTime = now;
        }
      }
      break;
      
    case WIFI_STATE_CONNECTING:
      // Periodic status while connecting (debug only — no more "." spam)
      if (elapsed % 2000 == 0 && elapsed > 0) {
        LOGD("wifi", "connecting... %s (%lu s)", getWiFiStatusString().c_str(), elapsed / 1000);
      }
      
      // Check if connected (event handler sets WIFI_STATE_CONNECTED)
      if (wifiState == WIFI_STATE_CONNECTED) {
        // Connection successful!
        LOGI("wifi", "connected to %s (%d dBm), ip %s", WiFi.SSID().c_str(), (int)WiFi.RSSI(), WiFi.localIP().toString().c_str());
        
        // Set hostname
        String hostname = "SpotifyController-" + String((uint32_t)ESP.getEfuseMac(), HEX);
        WiFi.setHostname(hostname.c_str());
        LOGD("wifi", "hostname: %s", hostname.c_str());
        break;
      }
      
      // Check for timeout
      if (elapsed >= connectionTimeoutMs) {
        LOGW("wifi", "attempt timeout: %s", getWiFiStatusString().c_str());
        
        if (currentAttempt < maxAttempts) {
          // Retry with fresh disconnect
          LOGD("wifi", "retrying in 500 ms");
          wifiState = WIFI_STATE_DISCONNECTING;
          stateStartTime = now + 500; // Add 500ms delay before next attempt
        } else {
          // All attempts failed
          LOGW("wifi", "failed after %d attempts", maxAttempts);
          wifiState = WIFI_STATE_FAILED;
          wifiConnected = false;
        }
      }
      break;
      
    case WIFI_STATE_CONNECTED:
      // Monitor connection health
      if (!isWiFiConnected()) {
        LOGD("wifi", "connection lost");
        wifiState = WIFI_STATE_IDLE;
      }
      break;
      
    case WIFI_STATE_FAILED:
      // Connection failed - do nothing, let main code handle it
      break;
  }
}

// Get WiFi status as a string
String getWiFiStatusString() {
  switch (WiFi.status()) {
    case WL_CONNECTED:
      return "Connected";
    case WL_NO_SHIELD:
      return "No WiFi shield";
    case WL_IDLE_STATUS:
      return "Idle";
    case WL_NO_SSID_AVAIL:
      return "No SSID available";
    case WL_SCAN_COMPLETED:
      return "Scan completed";
    case WL_CONNECT_FAILED:
      return "Connection failed";
    case WL_CONNECTION_LOST:
      return "Connection lost";
    case WL_DISCONNECTED:
      return "Disconnected";
    default:
      return "Unknown status: " + String(WiFi.status());
  }
}

// Check if WiFi is connected
bool isWiFiConnected() {
  // Update connection status
  wifiConnected = (WiFi.status() == WL_CONNECTED);
  return wifiConnected;
}

// Get the device's IP address
String getIPAddress() {
  if (WiFi.status() == WL_CONNECTED) {
    return WiFi.localIP().toString();
  } else {
    return "Not connected";
  }
}

// Get the device's AP mode IP address
String getAPIPAddress() {
  return WiFi.softAPIP().toString();
}

// Print all IP addresses
void printAllIPAddresses() {
  Serial.println("\n=== IP Address Information ===");
  Serial.print("Station Mode IP (when connected to WiFi): ");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(WiFi.localIP().toString());
  } else {
    Serial.println("Not connected");
  }
  
  Serial.print("AP Mode IP (when in setup mode): ");
  Serial.println(WiFi.softAPIP().toString());
  Serial.println("================================\n");
}

// Get the WiFi mode as a string
String getWiFiModeString() {
  switch (WiFi.getMode()) {
    case WIFI_OFF:
      return "OFF";
    case WIFI_STA:
      return "Station (STA)";
    case WIFI_AP:
      return "Access Point (AP)";
    case WIFI_AP_STA:
      return "AP+STA";
    default:
      return "Unknown";
  }
}

// Check if the ESP32 is accessible on the network
void checkNetworkConnectivity() {
  Serial.println("\n=== Network Connectivity Check ===");
  
  // Print current WiFi mode
  Serial.println("Current WiFi mode: " + getWiFiModeString());
  
  // Check if connected to WiFi
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("Connected to WiFi network: " + WiFi.SSID());
    Serial.println("Signal strength: " + String(WiFi.RSSI()) + " dBm");
    Serial.println("IP address: " + WiFi.localIP().toString());
    Serial.println("Subnet mask: " + WiFi.subnetMask().toString());
    Serial.println("Gateway: " + WiFi.gatewayIP().toString());
    Serial.println("DNS: " + WiFi.dnsIP().toString());
    
    // Try to ping the gateway
    Serial.println("\nTrying to ping gateway...");
    IPAddress gateway = WiFi.gatewayIP();
    if (gateway[0] != 0) {
      Serial.println("Gateway IP: " + gateway.toString());
      // We can't actually ping from ESP32, but we can print the info
      Serial.println("(ESP32 can't ping directly, but gateway is reachable if WiFi is connected)");
    } else {
      Serial.println("No gateway IP available");
    }
  } else {
    Serial.println("Not connected to WiFi");
  }
  
  // Check AP mode
  if (WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA) {
    Serial.println("\nAP mode is active");
    Serial.println("AP SSID: " + getAPSSID());
    Serial.println("AP IP address: " + WiFi.softAPIP().toString());
    Serial.println("AP MAC address: " + WiFi.softAPmacAddress());
    
    // Get number of connected stations
    Serial.println("Connected stations: " + String(WiFi.softAPgetStationNum()));
  }
  
  Serial.println("=================================\n");
}

// Get current WiFi connection state
WiFiConnectionState getWiFiConnectionState() {
  return wifiState;
}

// Check if WiFi is currently in the connecting process
bool isWiFiConnecting() {
  return (wifiState == WIFI_STATE_DISCONNECTING ||
          wifiState == WIFI_STATE_SETTING_MODE ||
          wifiState == WIFI_STATE_CONNECTING);
}

// Set WiFi status callback for real-time updates
void setWiFiStatusCallback(WiFiStatusCallback callback) {
  statusCallback = callback;
} 