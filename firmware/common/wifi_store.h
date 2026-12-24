// The WiFi network both PlayDeck firmwares share, kept in NVS (which a firmware upload
// leaves alone). Whichever firmware last connected or was set up writes it; the other
// one picks it up, so switching firmware doesn't mean entering the WiFi password again.
#pragma once
#include <Arduino.h>
#include <Preferences.h>

#define SHARED_WIFI_NAMESPACE "playdeck"

#define LEGACY_WIFI_NAMESPACE "claudewifi"  // where Claude Deck kept it before it was shared

static inline bool wifiStoreRead(const char* ns, String& ssid, String& password) {
  Preferences p;
  if (!p.begin(ns, true)) return false;  // namespace not created yet
  String s = p.getString("ssid", "");
  String pw = p.getString("pass", "");
  p.end();
  if (s.length() == 0) return false;
  ssid = s;
  password = pw;
  return true;
}

// The shared network, or the one an older Claude Deck version saved on this deck.
static inline bool sharedWifiLoad(String& ssid, String& password) {
  return wifiStoreRead(SHARED_WIFI_NAMESPACE, ssid, password) ||
         wifiStoreRead(LEGACY_WIFI_NAMESPACE, ssid, password);
}

static inline void sharedWifiSave(const String& ssid, const String& password) {
  if (ssid.length() == 0) return;
  String s, pw;
  if (wifiStoreRead(SHARED_WIFI_NAMESPACE, s, pw) && s == ssid && pw == password) return;  // spare the flash
  Preferences p;
  if (!p.begin(SHARED_WIFI_NAMESPACE, false)) return;
  p.putString("ssid", ssid);
  p.putString("pass", password);
  p.end();
}
