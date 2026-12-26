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
bool isPaired();                 // some computer has used the current code at least once
uint32_t computerHeardMs();      // deckMillis() of the last correctly signed request (0 = none since boot)
bool oldCodeSeen();              // a computer tried another pairing code in the last few minutes
uint32_t oldCodeMs();            // deckMillis() of the last such try (0 = none)
void regeneratePairingCode();    // invalidates every paired computer
long deckTzOffset();             // local UTC offset in seconds, as last sent by the helper
