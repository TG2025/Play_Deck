#include "apps.h"
#include "config.h"

#include <LittleFS.h>
#include <Preferences.h>

static String path(const String& id, const char* ext) { return "/apps/" + id + ext; }

static String readAll(const String& p) {
  File f = LittleFS.open(p, "r");
  if (!f || f.isDirectory()) return "";
  return f.readString();
}
static bool writeAll(const String& p, const uint8_t* data, size_t len) {
  // Write beside the old file, then swap, so pulling the plug never leaves half an app.
  String tmp = p + "~";
  File f = LittleFS.open(tmp, "w", true);
  if (!f) return false;
  bool ok = f.write(data, len) == len;
  f.close();
  if (!ok) { LittleFS.remove(tmp); return false; }
  return LittleFS.rename(tmp, p);
}

bool appsBegin() {
  if (!LittleFS.begin(true)) return false;  // formats the file system the first time
  if (!LittleFS.exists("/apps")) LittleFS.mkdir("/apps");
  return true;
}

bool appsValidId(const String& id) {
  if (!id.length() || id.length() > 24) return false;
  for (char c : id) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  return true;
}

// <id>.app holds the permission and the name: "1Focus timer"
bool appsFind(const String& id, AppInfo& out) {
  if (!appsValidId(id) || !LittleFS.exists(path(id, ".js"))) return false;
  String meta = readAll(path(id, ".app"));
  out = {id, meta.length() > 1 ? meta.substring(1) : id, meta.startsWith("1")};
  return true;
}

std::vector<AppInfo> appsList() {
  std::vector<AppInfo> list;
  File dir = LittleFS.open("/apps");
  while (File f = dir.openNextFile()) {
    String n = f.name();
    n = n.substring(n.lastIndexOf('/') + 1);
    AppInfo a;
    if (n.endsWith(".js") && appsFind(n.substring(0, n.length() - 3), a)) list.push_back(a);
  }
  return list;
}

bool appsWrite(const AppInfo& app, const uint8_t* code, size_t len) {
  String meta = String(app.keys ? "1" : "0") + app.name;
  return writeAll(path(app.id, ".app"), (const uint8_t*)meta.c_str(), meta.length()) && writeAll(path(app.id, ".js"), code, len);
}

bool appsRemove(const String& id) {
  if (!appsValidId(id)) return false;
  bool ok = LittleFS.remove(path(id, ".js"));
  if (LittleFS.exists(path(id, ".app"))) LittleFS.remove(path(id, ".app"));
  if (LittleFS.exists(path(id, ".mem"))) LittleFS.remove(path(id, ".mem"));
  return ok;
}

String appsCode(const String& id) { return readAll(path(id, ".js")); }
String appsMemory(const String& id) { return LittleFS.exists(path(id, ".mem")) ? readAll(path(id, ".mem")) : String(); }
void appsSaveMemory(const String& id, const String& json) { writeAll(path(id, ".mem"), (const uint8_t*)json.c_str(), json.length()); }

String appsLast() {
  Preferences p;
  p.begin("studio", true);
  String id = p.getString("last", "");
  p.end();
  return id;
}
void appsSetLast(const String& id) {
  if (appsLast() == id) return;  // spare the flash
  Preferences p;
  p.begin("studio", false);
  p.putString("last", id);
  p.end();
}
