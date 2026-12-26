#include "net_time.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <sys/time.h>

static const time_t KNOWN = 1750000000;  // earlier than this: the clock was never set
static const uint32_t TRY_MS = 30000, AGAIN_MS = 24UL * 60 * 60 * 1000, RETRY_MS = 10UL * 60 * 1000;

static String ssid, password;
static int offset = 0;
static bool asking = false;
static uint32_t since = 0, wait = 0;

void timeBegin() {
  Preferences p;
  p.begin("studio", true);
  ssid = p.getString("ssid", "");
  password = p.getString("pass", "");
  offset = p.getInt("offset", 0);
  p.end();
  since = millis();
  wait = 1500;  // let the app start first
}

static void done(uint32_t next) {
  if (esp_sntp_enabled()) esp_sntp_stop();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  asking = false;
  since = millis();
  wait = next;
}

void timeLoop() {
  if (!ssid.length()) return;
  uint32_t t = millis() - since;
  if (!asking) {
    if (t < wait) return;
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), password.c_str());
    sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
    asking = true;
    since = millis();
  } else if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
    done(AGAIN_MS);
  } else if (t > TRY_MS) {
    done(RETRY_MS);
  }
}

void timeSet(time_t utc, int offsetMinutes) {
  struct timeval tv = {utc, 0};
  settimeofday(&tv, nullptr);
  if (offsetMinutes == offset) return;
  offset = offsetMinutes;
  Preferences p;
  p.begin("studio", false);
  p.putInt("offset", offset);
  p.end();
}

void timeSaveWifi(const String& s, const String& pw) {
  if (asking) done(0);
  ssid = s;
  password = pw;
  Preferences p;
  p.begin("studio", false);
  p.putString("ssid", ssid);
  p.putString("pass", password);
  p.end();
  since = millis();
  wait = 0;
}

bool timeLocal(struct tm& out) {
  time_t now = time(nullptr);
  if (now < KNOWN) return false;
  now += offset * 60;
  gmtime_r(&now, &out);
  return true;
}

String timeWifi() { return ssid; }
