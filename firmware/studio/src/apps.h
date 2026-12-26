// The apps on the device: code, name, permission and what each one remembers, in the flash file system.
#pragma once

#include <Arduino.h>
#include <vector>

struct AppInfo {
  String id;    // a-z 0-9 -, chosen by the installer
  String name;
  bool keys;    // may press keys on the computer
};

bool appsBegin();
std::vector<AppInfo> appsList();
bool appsFind(const String& id, AppInfo& out);
bool appsWrite(const AppInfo& app, const uint8_t* code, size_t len);  // replaces an app with the same id, keeps its memory
bool appsRemove(const String& id);
String appsCode(const String& id);
String appsMemory(const String& id);
void appsSaveMemory(const String& id, const String& json);
String appsLast();                    // the app to start with
void appsSetLast(const String& id);
bool appsValidId(const String& id);
