#include "wifi_setup.h"
#include "deck_state.h"

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include "wifi_store.h"   // firmware/common
#include "setup_page.h"

static const byte DNS_PORT = 53;

static WebServer* portal = nullptr;
static DNSServer* dns = nullptr;
static char apSSID[20];
static char apPassword[10];
static String scanOptions;  // pre-rendered <option> list of nearby networks

// Spotify firmware's settings, if it was on this deck before: /config.json on LittleFS,
// {"wifi_networks":[{"ssid","password"}], "active_wifi":"..."}. Read only, never formatted.
static bool loadFromSpotifyFirmware(String& ssid, String& password) {
  if (!LittleFS.begin(false)) return false;
  bool found = false;
  File f = LittleFS.open("/config.json", "r");
  if (f) {
    JsonDocument doc;
    if (!deserializeJson(doc, f)) {
      const char* active = doc["active_wifi"] | "";
      for (JsonObject net : doc["wifi_networks"].as<JsonArray>()) {
        const char* s = net["ssid"] | "";
        if (!*s) continue;
        if (!found || !strcmp(s, active)) {  // the active one, else the first
          ssid = s;
          password = net["password"] | "";
          found = true;
        }
      }
    }
    f.close();
  }
  LittleFS.end();
  return found;
}

// The network shared with the Spotify firmware (firmware/common/wifi_store.h, which also
// covers where older Claude Deck versions kept it). Failing that, the Spotify firmware's
// own settings. Whatever is found is copied to the shared place.
bool wifiLoadSaved(String& ssid, String& password) {
  if (!sharedWifiLoad(ssid, password) && !loadFromSpotifyFirmware(ssid, password)) return false;
  sharedWifiSave(ssid, password);
  return true;
}

static void saveCredentials(const String& ssid, const String& password) { sharedWifiSave(ssid, password); }

static String htmlEscape(const String& s) { return setupHtmlEscape(s); }

static void scanNetworks() {
  scanOptions = "";
  int n = WiFi.scanNetworks();
  int listed = 0;
  for (int i = 0; i < n && listed < 20; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0 || scanOptions.indexOf(">" + htmlEscape(s) + "<") >= 0) continue;  // hidden / duplicate
    scanOptions += "<option value=\"" + htmlEscape(s) + "\">" + htmlEscape(s) + "</option>";
    listed++;
  }
  WiFi.scanDelete();
}

static void handleRoot() {
  String html = FPSTR(SETUP_PAGE_HEAD);
  html += F("<h1>Connect your PlayDeck</h1><p>Pick the WiFi network your computer uses.</p>"
            "<form method='POST' action='/save'>"
            "<label>Network</label><select onchange=\"document.getElementById('s').value=this.value\">"
            "<option value=''>Choose a network...</option>");
  html += scanOptions;
  html += F("</select><label>Network name</label><input id='s' name='ssid' required maxlength='32'>"
            "<label>Password</label><input name='pass' type='password' maxlength='64'>"
            "<button type='submit'>Save and connect</button></form></div></body></html>");
  portal->send(200, "text/html", html);
}

static void handleSave() {
  String ssid = portal->arg("ssid");
  String pass = portal->arg("pass");
  ssid.trim();
  if (ssid.length() == 0 || ssid.length() > 32 || pass.length() > 64) {
    portal->send(400, "text/plain", "Network name missing or too long");
    return;
  }
  saveCredentials(ssid, pass);
  String html = FPSTR(SETUP_PAGE_HEAD);
  html += "<h1>Saved</h1><p>The PlayDeck is connecting to <b>" + htmlEscape(ssid) +
          "</b>. You can close this page and rejoin your usual network.</p></div></body></html>";
  portal->send(200, "text/html", html);
  delay(1500);  // let the page reach the phone
  ESP.restart();
}

static void handleRedirect() {
  // Captive-portal probes (Apple, Android, Windows) land here and get sent to the form.
  portal->sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/", true);
  portal->send(302, "text/plain", "");
}

void wifiSetupBegin() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  setupMakeHotspot(apSSID, sizeof(apSSID), apPassword, mac);

  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP_STA);  // STA side only for scanning
  scanNetworks();
  WiFi.softAP(apSSID, apPassword);
  delay(100);
  Serial.printf("[setup] hotspot %s / %s at %s\n", apSSID, apPassword, WiFi.softAPIP().toString().c_str());

  dns = new DNSServer();
  dns->start(DNS_PORT, "*", WiFi.softAPIP());
  portal = new WebServer(80);
  portal->on("/", HTTP_GET, handleRoot);
  portal->on("/save", HTTP_POST, handleSave);
  portal->onNotFound(handleRedirect);
  portal->begin();
  uiDirty = true;
}

void wifiSetupLoop() {
  if (dns) dns->processNextRequest();
  if (portal) portal->handleClient();
}

const char* wifiSetupSSID() { return apSSID; }
const char* wifiSetupPassword() { return apPassword; }
String wifiSetupQR() { return String("WIFI:T:WPA;S:") + apSSID + ";P:" + apPassword + ";;"; }
