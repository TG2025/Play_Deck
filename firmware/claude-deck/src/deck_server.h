// WiFi, mDNS and the signed HTTP API the Claude Code helper talks to.
#pragma once

#include <Arduino.h>

enum NetState : uint8_t { NET_SETUP, NET_CONNECTING, NET_ONLINE };

void netBegin();                 // load WiFi creds + pairing token; connect, or open WiFi setup
void netLoop();                  // call every loop(): reconnect + serve HTTP
NetState netState();
const char* netSSID();
String netIP();
bool netHasSavedWifi();
void netStartSetup();            // open the WiFi setup hotspot
void netRetry();                 // leave setup and try the saved network again (restarts)

const char* pairingCode();       // formatted "ABCD-EFGH-JKLM"
bool isPaired();                 // a correctly signed request has been seen
void regeneratePairingCode();    // invalidates every paired computer
long deckTzOffset();             // local UTC offset in seconds, as last sent by the helper
