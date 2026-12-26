// The time for clock apps. The installer sets it over USB. With Wi-Fi saved, the Playdeck also asks the internet after
// starting and once a day, and switches Wi-Fi off again in between.
#pragma once

#include <Arduino.h>

void timeBegin();
void timeLoop();
void timeSet(time_t utc, int offsetMinutes);
void timeSaveWifi(const String& ssid, const String& password);
bool timeLocal(struct tm& out);  // false: not known yet
String timeWifi();               // the saved network's name, or ""
