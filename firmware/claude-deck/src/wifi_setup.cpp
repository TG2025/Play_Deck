#include "wifi_setup.h"
#include "deck_state.h"

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>

static const char* NVS_NAMESPACE = "claudewifi";
static const byte DNS_PORT = 53;

static WebServer* portal = nullptr;
static DNSServer* dns = nullptr;
static char apSSID[20];
static char apPassword[10];
static String scanOptions;  // pre-rendered <option> list of nearby networks

bool wifiLoadSaved(String& ssid, String& password) {
  Preferences p;
  p.begin(NVS_NAMESPACE, true);
  ssid = p.getString("ssid", "");
  password = p.getString("pass", "");
  p.end();
  return ssid.length() > 0;
}

static void saveCredentials(const String& ssid, const String& password) {
  Preferences p;
  p.begin(NVS_NAMESPACE, false);
  p.putString("ssid", ssid);
  p.putString("pass", password);
  p.end();
}

static String htmlEscape(const String& s) {
  String out;
  out.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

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

static const char PAGE_HEAD[] PROGMEM = R"HTML(<!DOCTYPE html><html><head>
<meta name="viewport" content="width=device-width,initial-scale=1"><title>PlayDeck WiFi</title>
<style>
body{font-family:-apple-system,system-ui,sans-serif;background:#0e0e10;color:#ececec;margin:0;padding:24px}
.card{max-width:420px;margin:0 auto;background:#222226;border-radius:14px;padding:24px}
h1{font-size:20px;margin:0 0 4px}p{color:#9696a0;margin:0 0 18px;font-size:14px}
label{display:block;font-size:13px;color:#9696a0;margin:14px 0 6px}
input,select{width:100%;box-sizing:border-box;padding:12px;border-radius:8px;border:1px solid #46464e;background:#0e0e10;color:#ececec;font-size:16px}
button{margin-top:20px;width:100%;padding:13px;border:0;border-radius:8px;background:#d97757;color:#0e0e10;font-size:16px;font-weight:600}
</style></head><body><div class="card">)HTML";

static void handleRoot() {
  String html = FPSTR(PAGE_HEAD);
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
  String html = FPSTR(PAGE_HEAD);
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
  const char* alphabet = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
  for (int i = 0; i < 8; i++) apPassword[i] = alphabet[esp_random() % 31];
  apPassword[8] = '\0';
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(apSSID, sizeof(apSSID), "PlayDeck-%02X%02X", mac[4], mac[5]);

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
