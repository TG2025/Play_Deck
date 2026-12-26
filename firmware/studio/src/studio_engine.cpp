#include "studio_engine.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <duktape.h>
#include "studio_fonts.h"

static const int W = STUDIO_W, H = STUDIO_H;

// Lets the plain C callbacks below reach the engine's private parts.
struct StudioEngine::Internals {
  static StudioEngine* of(duk_context* ctx) {
    duk_memory_functions f;
    duk_get_memory_functions(ctx, &f);
    return (StudioEngine*)f.udata;
  }
  static uint8_t* buf(StudioEngine* e) { return e->buf_; }
  static StudioHost& host(StudioEngine* e) { return e->host_; }
  static uint32_t now(StudioEngine* e) { return e->now_; }
  static bool input(StudioEngine* e) { return e->input_; }
  static bool keysAllowed(StudioEngine* e) { return e->keysAllowed_; }
  static bool late(StudioEngine* e) { return e->timing_ && (int32_t)(e->host_.millis() - e->deadline_) > 0; }

  // The engine's memory is capped, so a hungry app fails alone instead of taking the device down.
  static void* alloc(void* u, duk_size_t n) {
    StudioEngine* e = (StudioEngine*)u;
    if (!n || e->heap_ + n > e->limit_) return nullptr;
    size_t* p = (size_t*)malloc(n + 8);
    if (!p) return nullptr;
    p[0] = n;
    e->heap_ += n;
    if (e->heap_ > e->peak_) e->peak_ = e->heap_;
    return (char*)p + 8;
  }
  static void release(void* u, void* q) {
    if (!q) return;
    size_t* p = (size_t*)((char*)q - 8);
    ((StudioEngine*)u)->heap_ -= p[0];
    free(p);
  }
  static void* resize(void* u, void* q, duk_size_t n) {
    if (!q) return alloc(u, n);
    if (!n) { release(u, q); return nullptr; }
    StudioEngine* e = (StudioEngine*)u;
    size_t* p = (size_t*)((char*)q - 8);
    size_t old = p[0];
    if (e->heap_ - old + n > e->limit_) return nullptr;
    p = (size_t*)realloc(p, n + 8);
    if (!p) return nullptr;
    p[0] = n;
    e->heap_ = e->heap_ - old + n;
    if (e->heap_ > e->peak_) e->peak_ = e->heap_;
    return (char*)p + 8;
  }
};
typedef StudioEngine::Internals In;

extern "C" int studioTimeoutCheck(void* udata) { return In::late((StudioEngine*)udata) ? 1 : 0; }

// ---------------------------------------------------------------------------
// Drawing. Keep every shape the same as in studio/runtime/runtime.js.
// ---------------------------------------------------------------------------
static uint8_t* px;  // the screen of the app that is being called

static void hline(int x, int y, int w, uint8_t c) {
  if (y < 0 || y >= H || w <= 0) return;
  int a = x < 0 ? 0 : x, b = x + w > W ? W : x + w;
  if (a < b) memset(px + y * W + a, c, b - a);
}
static void fill(int x, int y, int w, int h, uint8_t c) {
  int e = y + h > H ? H : y + h;
  for (int j = y < 0 ? 0 : y; j < e; j++) hline(x, j, w, c);
}
static inline void dot(int x, int y, uint8_t c) {
  if (x >= 0 && y >= 0 && x < W && y < H) px[y * W + x] = c;
}
static void disc(int cx, int cy, int r, uint8_t c) {
  for (int y = -r; y <= r; y++) {
    int x = (int)floorf(sqrtf((float)(r * r + r - y * y)));
    hline(cx - x, cy + y, 2 * x + 1, c);
  }
}
static int cornerRadius(int r, int w, int h) {
  int m = (w < h ? w : h) / 2;
  if (r > m) r = m;
  return r < 0 ? 0 : r;
}
static void rounded(int x, int y, int w, int h, int r, uint8_t c) {
  r = cornerRadius(r, w, h);
  for (int j = 0; j < h; j++) {
    int d = j < r ? r - 1 - j : j >= h - r ? j - (h - r) : -1, inset = 0;
    if (d >= 0) {
      float v = r * r - (d + 0.5f) * (d + 0.5f);
      inset = r - (int)floorf(sqrtf(v > 0 ? v : 0) + 0.5f);
    }
    hline(x + inset, y + j, w - 2 * inset, c);
  }
}
static void sector(int cx, int cy, int r0, int r1, float from, float to, uint8_t c) {
  float span = to - from;
  if (span <= 0) return;
  bool all = span >= 360;
  float a = fmodf(fmodf(from, 360) + 360, 360);
  int lo = r0 * r0 - r0, hi = r1 * r1 + r1;
  int y0 = cy - r1 < 0 ? -cy : -r1, y1 = cy + r1 >= H ? H - 1 - cy : r1;
  int x0 = cx - r1 < 0 ? -cx : -r1, x1 = cx + r1 >= W ? W - 1 - cx : r1;
  for (int y = y0; y <= y1; y++) {
    for (int x = x0; x <= x1; x++) {
      int d = x * x + y * y;
      if (d > hi || d < lo) continue;
      if (!all) {
        float t = atan2f((float)x, (float)-y) * (180.0f / (float)M_PI);
        if (t < 0) t += 360;
        t -= a;
        if (t < 0) t += 360;
        if (t > span) continue;
      }
      px[(cy + y) * W + cx + x] = c;
    }
  }
}

// ---------------------------------------------------------------------------
// Reading arguments
// ---------------------------------------------------------------------------
static int num(duk_context* ctx, int i, int d = 0) {
  double v = duk_is_undefined(ctx, i) ? NAN : duk_to_number(ctx, i);
  if (!isfinite(v)) return d;
  v = floor(v + 0.5);
  return v > 20000 ? 20000 : v < -20000 ? -20000 : (int)v;
}
static float real(duk_context* ctx, int i) {
  double v = duk_to_number(ctx, i);
  return isfinite(v) ? (float)v : 0;
}
static uint8_t color(duk_context* ctx, int i) {
  static const struct { const char* name; uint32_t rgb; } NAMES[] = {
    {"black", 0x000000}, {"white", 0xffffff}, {"gray", 0x808080}, {"grey", 0x808080}, {"red", 0xff3b30},
    {"orange", 0xfe5d03}, {"yellow", 0xffd23f}, {"green", 0x34c759}, {"blue", 0x3b82f6}, {"purple", 0xa855f7},
    {"pink", 0xff5fa2}, {"brown", 0x945520}};
  if (duk_is_null_or_undefined(ctx, i)) return 255;
  const char* s = duk_to_string(ctx, i);
  uint32_t v = 0;
  bool ok = false;
  size_t n = strlen(s);
  if (s[0] == '#' && (n == 4 || n == 7)) {
    char* end;
    v = strtoul(s + 1, &end, 16);
    ok = !*end && isxdigit((unsigned char)s[1]);
    if (n == 4) v = ((v & 0xf00) * 0x1100) | ((v & 0xf0) * 0x110) | ((v & 0xf) * 0x11);
  } else {
    for (auto& c : NAMES) if (!strcasecmp(c.name, s)) { v = c.rgb; ok = true; break; }
  }
  if (!ok) duk_error(ctx, DUK_ERR_TYPE_ERROR, "unknown color %s", s);
  return ((v >> 16) & 0xe0) | ((v >> 11) & 0x1c) | ((v >> 6) & 3);
}
static void begin(duk_context* ctx) { px = In::buf(In::of(ctx)); }

static const StudioFont& font(duk_context* ctx, int i) {
  int size = num(ctx, i, 18), best = 0;
  for (int k = 0; k < STUDIO_FONT_COUNT; k++) if (STUDIO_FONTS[k].size <= size) best = k;
  return STUDIO_FONTS[best];
}
// The fonts hold plain ASCII. Typographic quotes and dashes become their plain twins, anything else a question mark.
static char nextChar(const unsigned char*& s) {
  unsigned char c = *s++;
  if (c < 0x80) return c >= 0x20 && c < 0x7f ? c : '?';
  unsigned cp = c >= 0xf0 ? c & 7 : c >= 0xe0 ? c & 15 : c & 31;
  while ((*s & 0xc0) == 0x80) cp = cp << 6 | (*s++ & 63);
  if (cp == 0x2018 || cp == 0x2019) return '\'';
  if (cp == 0x201c || cp == 0x201d) return '"';
  if (cp == 0x2013 || cp == 0x2014) return '-';
  return '?';
}
static int widthOf(const char* s, const StudioFont& f) {
  int w = 0;
  for (const unsigned char* p = (const unsigned char*)s; *p;) w += f.glyphs[nextChar(p) - 32].advance;
  return w;
}

// ---------------------------------------------------------------------------
// screen.*
// ---------------------------------------------------------------------------
static duk_ret_t sClear(duk_context* ctx) {
  begin(ctx);
  memset(px, duk_is_undefined(ctx, 0) ? 0 : color(ctx, 0), W * H);
  return 0;
}
static duk_ret_t sBox(duk_context* ctx) {
  begin(ctx);
  int x = num(ctx, 0), y = num(ctx, 1), w = num(ctx, 2), h = num(ctx, 3), r = num(ctx, 5);
  uint8_t c = color(ctx, 4);
  if (w <= 0 || h <= 0) return 0;
  if (r) rounded(x, y, w, h, r, c); else fill(x, y, w, h, c);
  return 0;
}
static duk_ret_t sFrame(duk_context* ctx) {
  begin(ctx);
  int x = num(ctx, 0), y = num(ctx, 1), w = num(ctx, 2), h = num(ctx, 3), r = cornerRadius(num(ctx, 5), w, h);
  uint8_t c = color(ctx, 4);
  if (w <= 0 || h <= 0) return 0;
  hline(x + r, y, w - 2 * r, c);
  hline(x + r, y + h - 1, w - 2 * r, c);
  fill(x, y + r, 1, h - 2 * r, c);
  fill(x + w - 1, y + r, 1, h - 2 * r, c);
  if (r) {
    sector(x + r, y + r, r, r, 270, 360, c);
    sector(x + w - 1 - r, y + r, r, r, 0, 90, c);
    sector(x + w - 1 - r, y + h - 1 - r, r, r, 90, 180, c);
    sector(x + r, y + h - 1 - r, r, r, 180, 270, c);
  }
  return 0;
}
static duk_ret_t sCircle(duk_context* ctx) {
  begin(ctx);
  int r = num(ctx, 2);
  uint8_t c = color(ctx, 3);
  if (r > 0 && r < 2000) disc(num(ctx, 0), num(ctx, 1), r, c);
  return 0;
}
static duk_ret_t ringOrArc(duk_context* ctx, int thick, float from, float to, uint8_t c) {
  int r = num(ctx, 2);
  if (thick < 1) thick = 1;
  int in = r - thick + 1;
  if (r > 0 && r < 2000) sector(num(ctx, 0), num(ctx, 1), in < 0 ? 0 : in, r, from, to, c);
  return 0;
}
static duk_ret_t sRing(duk_context* ctx) { begin(ctx); return ringOrArc(ctx, num(ctx, 4, 1), 0, 360, color(ctx, 3)); }
static duk_ret_t sArc(duk_context* ctx) { begin(ctx); return ringOrArc(ctx, num(ctx, 3, 1), real(ctx, 4), real(ctx, 5), color(ctx, 6)); }
static duk_ret_t sLine(duk_context* ctx) {
  begin(ctx);
  int x0 = num(ctx, 0), y0 = num(ctx, 1), x1 = num(ctx, 2), y1 = num(ctx, 3), t = num(ctx, 5, 1);
  uint8_t c = color(ctx, 4);
  t = t < 1 ? 1 : t > 40 ? 40 : t;
  int n = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
  if (!n) n = 1;
  if (n > 2000) return 0;
  for (int i = 0; i <= n; i++) {
    int x = (int)floorf(x0 + (float)((x1 - x0) * i) / n + 0.5f), y = (int)floorf(y0 + (float)((y1 - y0) * i) / n + 0.5f);
    if (t == 1) dot(x, y, c); else disc(x, y, t / 2, c);
  }
  return 0;
}
static float edge(const int* a, const int* b, int y) {
  return b[1] == a[1] ? a[0] : a[0] + (float)(b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]);
}
static duk_ret_t sTri(duk_context* ctx) {
  begin(ctx);
  int p[3][2];
  for (int i = 0; i < 3; i++) { p[i][0] = num(ctx, i * 2); p[i][1] = num(ctx, i * 2 + 1); }
  uint8_t c = color(ctx, 6);
  for (int pass = 0; pass < 2; pass++) for (int i = 0; i < 2; i++) if (p[i][1] > p[i + 1][1]) {
    for (int k = 0; k < 2; k++) { int v = p[i][k]; p[i][k] = p[i + 1][k]; p[i + 1][k] = v; }
  }
  for (int y = p[0][1] < 0 ? 0 : p[0][1]; y <= p[2][1] && y < H; y++) {
    int a = (int)floorf(edge(p[0], p[2], y) + 0.5f);
    int b = (int)floorf((y < p[1][1] ? edge(p[0], p[1], y) : edge(p[1], p[2], y)) + 0.5f);
    if (y == p[1][1]) b = p[1][0];
    hline(a < b ? a : b, y, abs(a - b) + 1, c);
  }
  return 0;
}
static duk_ret_t sText(duk_context* ctx) {
  begin(ctx);
  const char* s = duk_safe_to_string(ctx, 0);
  int x = num(ctx, 1), y = num(ctx, 2);
  const StudioFont& f = font(ctx, 3);
  uint8_t c = color(ctx, 4);
  const char* align = duk_is_string(ctx, 5) ? duk_get_string(ctx, 5) : "";
  if (!strcmp(align, "center")) x -= widthOf(s, f) / 2;
  else if (!strcmp(align, "right")) x -= widthOf(s, f);
  for (const unsigned char* p = (const unsigned char*)s; *p;) {
    const StudioGlyph& g = f.glyphs[nextChar(p) - 32];
    const uint8_t* bits = f.bits + g.at;
    int bit = 0, gx = x + g.x, gy = y + f.ascent + g.y;
    if (gx < W && gx + g.w > 0) {
      for (int j = 0; j < g.h; j++) for (int k = 0; k < g.w; k++, bit++) if (bits[bit >> 3] & (0x80 >> (bit & 7))) dot(gx + k, gy + j, c);
    }
    x += g.advance;
  }
  return 0;
}
static duk_ret_t sWidth(duk_context* ctx) {
  duk_push_int(ctx, widthOf(duk_safe_to_string(ctx, 0), font(ctx, 1)));
  return 1;
}
static duk_ret_t sPixels(duk_context* ctx) {
  begin(ctx);
  int x = num(ctx, 0), y = num(ctx, 1), scale = num(ctx, 2, 1);
  scale = scale < 1 ? 1 : scale > 40 ? 40 : scale;
  int16_t map[128];
  for (auto& m : map) m = -1;
  if (duk_is_object(ctx, 4)) {
    duk_enum(ctx, 4, DUK_ENUM_OWN_PROPERTIES_ONLY);
    while (duk_next(ctx, -1, 1)) {
      unsigned char k = duk_to_string(ctx, -2)[0];
      if (k < 128) map[k] = color(ctx, duk_get_top_index(ctx));
      duk_pop_2(ctx);
    }
    duk_pop(ctx);
  }
  int n = (int)duk_get_length(ctx, 3);
  for (int j = 0; j < n && j < H; j++) {
    duk_get_prop_index(ctx, 3, j);
    const unsigned char* row = (const unsigned char*)duk_safe_to_string(ctx, -1);
    for (int i = 0; row[i] && i < W; i++) if (row[i] < 128 && map[row[i]] >= 0) fill(x + i * scale, y + j * scale, scale, scale, (uint8_t)map[row[i]]);
    duk_pop(ctx);
  }
  return 0;
}

// ---------------------------------------------------------------------------
// time.*, store.*, keys.*, log, app
// ---------------------------------------------------------------------------
static duk_ret_t tMs(duk_context* ctx) { duk_push_uint(ctx, In::now(In::of(ctx))); return 1; }
static duk_ret_t tClock(duk_context* ctx) {
  StudioClock c;
  if (!In::host(In::of(ctx)).clock(c)) { duk_push_null(ctx); return 1; }
  duk_push_object(ctx);
  const struct { const char* k; int v; } f[] = {{"hour", c.hour}, {"minute", c.minute}, {"second", c.second}, {"day", c.day}, {"month", c.month}, {"year", c.year}, {"weekday", c.weekday}};
  for (auto& e : f) { duk_push_int(ctx, e.v); duk_put_prop_string(ctx, -2, e.k); }
  return 1;
}
static duk_ret_t stGet(duk_context* ctx) {
  duk_push_heap_stash(ctx);
  duk_get_prop_string(ctx, -1, "store");
  duk_dup(ctx, 0);
  if (duk_get_prop(ctx, -2)) {
    duk_json_encode(ctx, -1);  // a copy, so changing it doesn't change what's stored
    duk_json_decode(ctx, -1);
    return 1;
  }
  duk_dup(ctx, 1);
  return 1;
}
static duk_ret_t stSet(duk_context* ctx) {
  if (duk_is_undefined(ctx, 1)) { duk_push_null(ctx); duk_replace(ctx, 1); }
  duk_push_heap_stash(ctx);                       // 2
  duk_get_prop_string(ctx, 2, "store");           // 3
  duk_dup(ctx, 3);
  duk_json_encode(ctx, -1);
  duk_json_decode(ctx, -1);                       // 4: copy
  duk_dup(ctx, 0);
  duk_dup(ctx, 1);
  duk_json_encode(ctx, -1);
  duk_json_decode(ctx, -1);
  duk_put_prop(ctx, 4);
  duk_dup(ctx, 4);
  const char* text = duk_json_encode(ctx, -1);    // 5
  if (strlen(text) > STUDIO_MAX_STORE) return duk_error(ctx, DUK_ERR_RANGE_ERROR, "store is full (2 KB)");
  In::host(In::of(ctx)).save(text);
  duk_dup(ctx, 4);
  duk_put_prop_string(ctx, 2, "store");
  return 0;
}
static duk_ret_t pressKeys(duk_context* ctx, const char* kind) {
  StudioEngine* e = In::of(ctx);
  char what[40];
  int n = 0;
  for (const char* s = duk_safe_to_string(ctx, 0); *s && n < 39; s++) if (*s != ' ') what[n++] = tolower((unsigned char)*s);
  what[n] = 0;
  if (!In::keysAllowed(e)) return duk_error(ctx, DUK_ERR_ERROR, "this app may not press keys on your computer");
  if (!In::input(e)) return duk_error(ctx, DUK_ERR_ERROR, "keys only work inside key(), keyUp(), turn() or press()");
  if (!In::host(e).keys(kind, what)) return duk_error(ctx, DUK_ERR_TYPE_ERROR, "unknown %s %s", *kind == 'm' ? "media key" : "shortcut", what);
  duk_push_true(ctx);
  return 1;
}
static duk_ret_t kSend(duk_context* ctx) { return pressKeys(ctx, "shortcut"); }
static duk_ret_t kMedia(duk_context* ctx) { return pressKeys(ctx, "media"); }
static duk_ret_t gLog(duk_context* ctx) {
  char s[121];
  snprintf(s, sizeof(s), "%s", duk_safe_to_string(ctx, 0));
  In::host(In::of(ctx)).log(s);
  return 0;
}
static duk_ret_t gApp(duk_context* ctx) {
  duk_push_heap_stash(ctx);
  duk_dup(ctx, 0);
  duk_put_prop_string(ctx, -2, "app");
  return 0;
}

static const duk_function_list_entry SCREEN[] = {
  {"clear", sClear, 1}, {"box", sBox, 6}, {"frame", sFrame, 6}, {"circle", sCircle, 4}, {"ring", sRing, 5}, {"arc", sArc, 7},
  {"line", sLine, 6}, {"tri", sTri, 7}, {"text", sText, 6}, {"width", sWidth, 2}, {"pixels", sPixels, 5}, {nullptr, nullptr, 0}};
static const duk_function_list_entry TIME[] = {{"ms", tMs, 0}, {"clock", tClock, 0}, {nullptr, nullptr, 0}};
static const duk_function_list_entry STORE[] = {{"get", stGet, 2}, {"set", stSet, 2}, {nullptr, nullptr, 0}};
static const duk_function_list_entry KEYS[] = {{"send", kSend, 1}, {"media", kMedia, 1}, {nullptr, nullptr, 0}};

struct LoadArgs { const char* code; size_t len; const char* saved; };

static duk_ret_t decode(duk_context* ctx, void*) { duk_json_decode(ctx, -1); return 1; }

static duk_ret_t loadApp(duk_context* ctx, void* u) {
  LoadArgs* a = (LoadArgs*)u;
  const struct { const char* name; const duk_function_list_entry* list; } groups[] = {{"screen", SCREEN}, {"time", TIME}, {"store", STORE}, {"keys", KEYS}};
  for (auto& g : groups) {
    duk_push_object(ctx);
    duk_put_function_list(ctx, -1, g.list);
    if (g.list == SCREEN) {
      duk_push_int(ctx, W); duk_put_prop_string(ctx, -2, "W");
      duk_push_int(ctx, H); duk_put_prop_string(ctx, -2, "H");
    }
    duk_put_global_string(ctx, g.name);
  }
  duk_push_c_function(ctx, gLog, 1); duk_put_global_string(ctx, "log");
  duk_push_c_function(ctx, gApp, 1); duk_put_global_string(ctx, "app");

  duk_push_heap_stash(ctx);
  duk_push_string(ctx, a->saved && *a->saved ? a->saved : "{}");
  if (duk_safe_call(ctx, decode, nullptr, 1, 1) != DUK_EXEC_SUCCESS || !duk_is_object(ctx, -1) || duk_is_array(ctx, -1)) {
    duk_pop(ctx);
    duk_push_object(ctx);  // damaged: start empty
  }
  duk_put_prop_string(ctx, -2, "store");
  duk_pop(ctx);

  duk_push_lstring(ctx, a->code, a->len);
  duk_push_string(ctx, "app.js");
  duk_compile(ctx, DUK_COMPILE_STRICT);
  duk_call(ctx, 0);
  duk_pop(ctx);

  duk_push_heap_stash(ctx);
  if (!duk_get_prop_string(ctx, -1, "app") || !duk_is_object(ctx, -1)) return duk_error(ctx, DUK_ERR_ERROR, "the code never calls app({...})");
  duk_get_prop_string(ctx, -1, "draw");
  if (!duk_is_function(ctx, -1)) return duk_error(ctx, DUK_ERR_ERROR, "app({...}) needs a draw function");
  return 0;
}

// ---------------------------------------------------------------------------
bool StudioEngine::load(const char* code, size_t len, const char* saved, bool keysAllowed) {
  stop();
  error_[0] = 0;
  line_ = 0;
  heap_ = peak_ = 0;
  limit_ = STUDIO_MAX_HEAP;
  now_ = 0;
  keysAllowed_ = keysAllowed;
  memset(buf_, 0, W * H);
  if (len > STUDIO_MAX_CODE) { snprintf(error_, sizeof(error_), "the app is too long (24 KB)"); return false; }
  timing_ = false;
  duk_context* ctx = duk_create_heap(In::alloc, In::resize, In::release, this, nullptr);
  if (!ctx) { snprintf(error_, sizeof(error_), "not enough memory"); return false; }
  ctx_ = ctx;
  LoadArgs a = {code, len, saved};
  deadline_ = host_.millis() + STUDIO_START_MS;
  timing_ = true;
  int rc = duk_safe_call(ctx, loadApp, &a, 0, 1);
  timing_ = false;
  if (rc != DUK_EXEC_SUCCESS) { fail(); return false; }
  duk_set_top(ctx, 0);
  return call("start", 0, nullptr, false);
}

void StudioEngine::stop() {
  if (ctx_) duk_destroy_heap((duk_context*)ctx_);
  ctx_ = nullptr;
}

struct CallArgs { const char* name; int argc; const int* args; };
static duk_ret_t callApp(duk_context* ctx, void* u) {
  CallArgs* a = (CallArgs*)u;
  duk_push_heap_stash(ctx);
  duk_get_prop_string(ctx, -1, "app");
  duk_get_prop_string(ctx, -1, a->name);
  if (!duk_is_function(ctx, -1)) return 0;
  duk_dup(ctx, -2);
  for (int i = 0; i < a->argc; i++) duk_push_int(ctx, a->args[i]);
  duk_call_method(ctx, a->argc);
  return 0;
}

bool StudioEngine::call(const char* name, int argc, const int* args, bool input) {
  if (!ctx_) return false;
  duk_context* ctx = (duk_context*)ctx_;
  CallArgs a = {name, argc, args};
  input_ = input;
  deadline_ = host_.millis() + STUDIO_CALL_MS;
  timing_ = true;
  int rc = duk_safe_call(ctx, callApp, &a, 0, 1);
  timing_ = false;
  input_ = false;
  if (rc != DUK_EXEC_SUCCESS) { fail(); return false; }
  duk_set_top(ctx, 0);
  return true;
}

// Keep the message and the line, then drop the app.
void StudioEngine::fail() {
  duk_context* ctx = (duk_context*)ctx_;
  limit_ += 8 * 1024;  // room to build the message when the app ran out of memory
  bool late = (int32_t)(host_.millis() - deadline_) > 0;
  if (duk_is_error(ctx, -1)) {
    duk_get_prop_string(ctx, -1, "lineNumber");
    line_ = duk_get_int(ctx, -1);
    duk_pop(ctx);
    duk_get_prop_string(ctx, -1, "stack");
    const char* at = duk_is_string(ctx, -1) ? strstr(duk_get_string(ctx, -1), "app.js:") : nullptr;
    if (at) line_ = atoi(at + 7);  // the app's own line, also when a function of ours complained
    duk_pop(ctx);
    duk_get_prop_string(ctx, -1, "message");
  }
  snprintf(error_, sizeof(error_), "%s", late ? "The app got stuck and was stopped." : duk_safe_to_string(ctx, -1));
  stop();
}

bool StudioEngine::key(int n, bool down) { return call(down ? "key" : "keyUp", 1, &n, true); }
bool StudioEngine::turn(int d) { return call("turn", 1, &d, true); }
bool StudioEngine::press() { return call("press", 0, nullptr, true); }
bool StudioEngine::frame(uint32_t ms) {
  int t = (int)ms;
  now_ += ms;
  return call("tick", 1, &t, false) && call("draw", 0, nullptr, false);
}
