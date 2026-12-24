// Look of the setup web pages, shared by both firmwares: dark page, one card.
// Define SETUP_ACCENT (a CSS colour string) before including to change the accent.
#pragma once
#include <Arduino.h>

#ifndef SETUP_ACCENT
#define SETUP_ACCENT "#d97757"
#endif

// Everything up to and including the opening of the card. Close with SETUP_PAGE_TAIL.
// Classes: .ok / .warn note boxes, .btn link styled as a button, .alt secondary button,
// .mono for values to copy.
static const char SETUP_PAGE_HEAD[] PROGMEM = R"HTML(<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>PlayDeck setup</title>
<style>
body{font-family:-apple-system,system-ui,sans-serif;background:#0e0e10;color:#ececec;margin:0;padding:24px;line-height:1.45}
.card{max-width:420px;margin:0 auto;background:#222226;border-radius:14px;padding:24px}
h1{font-size:20px;margin:0 0 4px}h2{font-size:15px;margin:22px 0 6px}
p,li{color:#9696a0;margin:0 0 18px;font-size:14px}li{margin:0 0 8px}ol,ul{padding-left:20px;margin:0 0 18px}
b,strong{color:#ececec}a{color:)HTML" SETUP_ACCENT R"HTML(}
label{display:block;font-size:13px;color:#9696a0;margin:14px 0 6px}
input,select{width:100%;box-sizing:border-box;padding:12px;border-radius:8px;border:1px solid #46464e;background:#0e0e10;color:#ececec;font-size:16px}
input:focus,select:focus{outline:none;border-color:)HTML" SETUP_ACCENT R"HTML(}
button,.btn{display:block;margin-top:20px;width:100%;box-sizing:border-box;padding:13px;border:0;border-radius:8px;background:)HTML" SETUP_ACCENT R"HTML(;color:#0e0e10;font-size:16px;font-weight:600;text-align:center;text-decoration:none;cursor:pointer}
button.alt,.btn.alt{background:#46464e;color:#ececec}
.note,.ok,.warn{background:#0e0e10;border-left:3px solid #46464e;border-radius:6px;padding:12px 14px;margin:18px 0;font-size:14px;color:#9696a0}
.note p,.ok p,.warn p{margin:0 0 8px}.note :last-child,.ok :last-child,.warn :last-child{margin-bottom:0}
.ok{border-left-color:#5cb870}.warn{border-left-color:#e8ba40}
.mono{font-family:ui-monospace,Menlo,monospace;font-size:13px;color:#ececec;word-break:break-all;background:#0e0e10;border-radius:6px;padding:8px 10px;display:block;margin:6px 0 12px}
</style></head><body><div class="card">)HTML";

static const char SETUP_PAGE_TAIL[] PROGMEM = "</div></body></html>";

static inline String setupHtmlEscape(const String& s) {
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

// Hotspot name and password used during setup: "PlayDeck-XXXX" (end of the MAC address)
// and 8 random characters without look-alikes (no 0/O, 1/I/L).
static inline void setupMakeHotspot(char* ssid, size_t ssidLen, char* password /* 9 bytes */, const uint8_t mac[6]) {
  static const char alphabet[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
  for (int i = 0; i < 8; i++) password[i] = alphabet[esp_random() % 31];
  password[8] = '\0';
  snprintf(ssid, ssidLen, "PlayDeck-%02X%02X", mac[4], mac[5]);
}
