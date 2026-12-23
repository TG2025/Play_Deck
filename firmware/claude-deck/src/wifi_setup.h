// First-time WiFi setup: a WPA2 hotspot plus a captive-portal page to pick a network.
// Credentials are stored in this firmware's own NVS namespace.
#pragma once

#include <Arduino.h>

bool wifiLoadSaved(String& ssid, String& password);  // false if nothing saved
void wifiSetupBegin();       // start the hotspot + portal (stops station mode)
void wifiSetupLoop();        // call every loop() while in setup
const char* wifiSetupSSID(); // hotspot name, e.g. PlayDeck-3F2A
const char* wifiSetupPassword();
String wifiSetupQR();        // "WIFI:T:WPA;S:...;P:...;;" for the on-screen QR code
