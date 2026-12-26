// Playdeck Studio runtime for the browser: runs a Studio app and draws its screen.
//
// It is the twin of firmware/studio/src/studio_engine.cpp. Both offer an app the same functions, documented in
// studio/workflow/app-api.md. Change one, change the other, and run `node studio/test/run.js`.
// Works in a Web Worker (see player.js) and in Node (see studio/test).
(function (root) {
  var W = 320, H = 240;
  var NAMES = { black: '#000000', white: '#ffffff', gray: '#808080', grey: '#808080', red: '#ff3b30', orange: '#fe5d03', yellow: '#ffd23f', green: '#34c759', blue: '#3b82f6', purple: '#a855f7', pink: '#ff5fa2', brown: '#945520' };
  var LIMITS = { code: 24 * 1024, store: 2048, name: 24 };

  function toInt(v, d) { v = Number(v); return isFinite(v) ? Math.round(v) : d || 0; }

  function create(host) {
    host = host || {};
    var fonts = {}, sizes = [];
    Object.keys(root.PLAYDECK_FONTS).forEach(function (k) {
      var f = root.PLAYDECK_FONTS[k], raw = root.atob(f.bits), b = new Uint8Array(raw.length);
      for (var i = 0; i < raw.length; i++) b[i] = raw.charCodeAt(i);
      fonts[k] = { ascent: f.ascent, glyphs: f.glyphs, bits: b };
      sizes.push(Number(k));
    });
    sizes.sort(function (a, b) { return a - b; });

    var buf = new Uint8Array(W * H);  // one byte a pixel, RGB332, like the sprite on the device
    var widest = { w: 0, text: '' };
    var app = null, storeData = {}, now = 0, input = false, keysAllowed = host.keysAllowed !== false;

    function color(c) {
      if (c === undefined || c === null) return 255;
      c = String(c).toLowerCase();
      c = NAMES[c] || c;
      if (/^#[0-9a-f]{3}$/.test(c)) c = '#' + c[1] + c[1] + c[2] + c[2] + c[3] + c[3];
      if (!/^#[0-9a-f]{6}$/.test(c)) throw new TypeError('unknown color ' + c);
      var n = parseInt(c.slice(1), 16);
      return ((n >> 16) & 0xe0) | ((n >> 11) & 0x1c) | ((n >> 6) & 3);
    }
    function hline(x, y, w, c) {
      if (y < 0 || y >= H || w <= 0) return;
      var a = Math.max(0, x), b = Math.min(W, x + w);
      if (a < b) buf.fill(c, y * W + a, y * W + b);
    }
    function fill(x, y, w, h, c) { for (var j = Math.max(0, y), e = Math.min(H, y + h); j < e; j++) hline(x, j, w, c); }
    function dot(x, y, c) { if (x >= 0 && y >= 0 && x < W && y < H) buf[y * W + x] = c; }
    function disc(cx, cy, r, c) { for (var y = -r; y <= r; y++) { var x = Math.floor(Math.sqrt(r * r + r - y * y)); hline(cx - x, cy + y, 2 * x + 1, c); } }
    function rounded(x, y, w, h, r, c) {
      r = Math.max(0, Math.min(r, Math.floor(Math.min(w, h) / 2)));
      for (var j = 0; j < h; j++) {
        var d = j < r ? r - 1 - j : j >= h - r ? j - (h - r) : -1, inset = 0;
        if (d >= 0) inset = r - Math.floor(Math.sqrt(Math.max(0, r * r - (d + 0.5) * (d + 0.5))) + 0.5);
        hline(x + inset, y + j, w - 2 * inset, c);
      }
    }
    // Everything between two radii, over an angle in degrees: 0 is at the top, clockwise.
    function sector(cx, cy, r0, r1, from, to, c) {
      var all = to - from >= 360, a = ((from % 360) + 360) % 360, span = to - from;
      if (span <= 0) return;
      for (var y = -r1; y <= r1; y++) for (var x = -r1; x <= r1; x++) {
        var d = x * x + y * y;
        if (d > r1 * r1 + r1 || d < r0 * r0 - r0) continue;
        if (!all) { var t = (Math.atan2(x, -y) * 180 / Math.PI + 360) % 360; if ((t - a + 360) % 360 > span) continue; }
        dot(cx + x, cy + y, c);
      }
    }
    function font(size) {
      var best = sizes[0];
      size = toInt(size, 18);
      for (var i = 0; i < sizes.length; i++) if (sizes[i] <= size) best = sizes[i];
      return fonts[best];
    }
    function clean(s) { return String(s).replace(/[\u2018\u2019]/g, "'").replace(/[\u201c\u201d]/g, '"').replace(/[\u2013\u2014]/g, '-').replace(/\u2026/g, '...').replace(/[^\x20-\x7e]/g, '?'); }
    function widthOf(s, f) { var w = 0; for (var i = 0; i < s.length; i++) w += f.glyphs[(s.charCodeAt(i) - 32) * 6 + 2]; return w; }

    var screen = {
      W: W, H: H,
      clear: function (c) { buf.fill(c === undefined ? 0 : color(c)); },
      box: function (x, y, w, h, c, r) { x = toInt(x); y = toInt(y); w = toInt(w); h = toInt(h); if (w <= 0 || h <= 0) return; if (toInt(r)) rounded(x, y, w, h, toInt(r), color(c)); else fill(x, y, w, h, color(c)); },
      frame: function (x, y, w, h, c, r) {
        x = toInt(x); y = toInt(y); w = toInt(w); h = toInt(h); r = Math.max(0, Math.min(toInt(r), Math.floor(Math.min(w, h) / 2))); c = color(c);
        if (w <= 0 || h <= 0) return;
        hline(x + r, y, w - 2 * r, c); hline(x + r, y + h - 1, w - 2 * r, c); fill(x, y + r, 1, h - 2 * r, c); fill(x + w - 1, y + r, 1, h - 2 * r, c);
        if (r) { [[x + r, y + r, 270], [x + w - 1 - r, y + r, 0], [x + w - 1 - r, y + h - 1 - r, 90], [x + r, y + h - 1 - r, 180]].forEach(function (q) { sector(q[0], q[1], r, r, q[2], q[2] + 90, c); }); }
      },
      circle: function (x, y, r, c) { r = toInt(r); if (r > 0) disc(toInt(x), toInt(y), r, color(c)); },
      ring: function (x, y, r, c, t) { r = toInt(r); t = Math.max(1, toInt(t, 1)); if (r > 0) sector(toInt(x), toInt(y), Math.max(0, r - t + 1), r, 0, 360, color(c)); },
      arc: function (x, y, r, t, from, to, c) { r = toInt(r); t = Math.max(1, toInt(t, 1)); if (r > 0) sector(toInt(x), toInt(y), Math.max(0, r - t + 1), r, Number(from) || 0, Number(to) || 0, color(c)); },
      line: function (x0, y0, x1, y1, c, t) {
        x0 = toInt(x0); y0 = toInt(y0); x1 = toInt(x1); y1 = toInt(y1); t = Math.max(1, Math.min(40, toInt(t, 1))); c = color(c);
        var n = Math.max(Math.abs(x1 - x0), Math.abs(y1 - y0)) || 1;
        if (n > 2000) return;
        for (var i = 0; i <= n; i++) { var x = Math.round(x0 + (x1 - x0) * i / n), y = Math.round(y0 + (y1 - y0) * i / n); if (t === 1) dot(x, y, c); else disc(x, y, t >> 1, c); }
      },
      tri: function (x0, y0, x1, y1, x2, y2, c) {
        var p = [[toInt(x0), toInt(y0)], [toInt(x1), toInt(y1)], [toInt(x2), toInt(y2)]].sort(function (a, b) { return a[1] - b[1]; }); c = color(c);
        function at(a, b, y) { return b[1] === a[1] ? a[0] : a[0] + (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]); }
        for (var y = Math.max(0, p[0][1]); y <= Math.min(H - 1, p[2][1]); y++) {
          var a = Math.round(at(p[0], p[2], y)), b = Math.round(y < p[1][1] ? at(p[0], p[1], y) : at(p[1], p[2], y));
          if (y === p[1][1]) b = p[1][0];
          hline(Math.min(a, b), y, Math.abs(a - b) + 1, c);
        }
      },
      text: function (s, x, y, size, c, align) {
        s = clean(s); x = toInt(x); y = toInt(y); c = color(c);
        var f = font(size), all = widthOf(s, f);
        if (all > widest.w) widest = { w: all, text: s };
        if (align === 'center') x -= all >> 1; else if (align === 'right') x -= all;
        for (var i = 0; i < s.length; i++) {
          var g = (s.charCodeAt(i) - 32) * 6, w = f.glyphs[g], h = f.glyphs[g + 1], bit = f.glyphs[g + 5] * 8, gx = x + f.glyphs[g + 3], gy = y + f.ascent + f.glyphs[g + 4];
          for (var j = 0; j < h; j++) for (var k = 0; k < w; k++, bit++) if (f.bits[bit >> 3] & (0x80 >> (bit & 7))) dot(gx + k, gy + j, c);
          x += f.glyphs[g + 2];
        }
      },
      width: function (s, size) { return widthOf(clean(s), font(size)); },
      pixels: function (x, y, scale, rows, colors) {
        x = toInt(x); y = toInt(y); scale = Math.max(1, Math.min(40, toInt(scale, 1)));
        var map = {}; Object.keys(colors || {}).forEach(function (k) { map[k] = color(colors[k]); });
        for (var j = 0; j < rows.length; j++) for (var i = 0; i < rows[j].length; i++) { var c = map[rows[j][i]]; if (c !== undefined) fill(x + i * scale, y + j * scale, scale, scale, c); }
      }
    };
    var time = {
      ms: function () { return now; },
      clock: function () {
        var d = host.clock ? host.clock() : new Date();
        return d ? { hour: d.getHours(), minute: d.getMinutes(), second: d.getSeconds(), day: d.getDate(), month: d.getMonth() + 1, year: d.getFullYear(), weekday: d.getDay() } : null;
      }
    };
    var store = {
      get: function (k, d) { return Object.prototype.hasOwnProperty.call(storeData, k) ? JSON.parse(JSON.stringify(storeData[k])) : d; },
      set: function (k, v) {
        var next = JSON.parse(JSON.stringify(storeData)); next[String(k)] = v === undefined ? null : JSON.parse(JSON.stringify(v));
        var text = JSON.stringify(next);
        if (text.length > LIMITS.store) throw new RangeError('store is full (2 KB)');
        storeData = next; if (host.save) host.save(text);
      }
    };
    var KEY = /^((ctrl|shift|alt|cmd)\+)*([a-z0-9]|space|enter|esc|tab|backspace|delete|up|down|left|right|home|end|pageup|pagedown|f([1-9]|1[0-9]|2[0-4])|minus|equal|comma|period|slash)$/;
    var MEDIA = ['playpause', 'next', 'previous', 'stop', 'volumeup', 'volumedown', 'mute'];
    function pressed(kind, what) {
      if (!keysAllowed) throw new Error('this app may not press keys on your computer');
      if (!input) throw new Error('keys only work inside key(), keyUp(), turn() or press()');
      if (host.keys) host.keys(kind, what);
      return true;
    }
    var keys = {
      send: function (s) { s = String(s).toLowerCase().replace(/\s/g, ''); if (!KEY.test(s)) throw new TypeError('unknown shortcut ' + s); return pressed('shortcut', s); },
      media: function (s) { s = String(s).toLowerCase(); if (MEDIA.indexOf(s) < 0) throw new TypeError('unknown media key ' + s); return pressed('media', s); }
    };

    function call(name, args, isInput) {
      if (!app || typeof app[name] !== 'function') return;
      input = !!isInput;
      try { app[name].apply(app, args || []); } finally { input = false; }
    }
    return {
      buffer: buf,
      widest: function () { return widest; },
      load: function (code, saved) {
        if (code.length > LIMITS.code) throw new RangeError('the app is too long (24 KB)');
        app = null; now = 0; buf.fill(0);
        try { storeData = saved ? JSON.parse(saved) || {} : {}; } catch (e) { storeData = {}; }
        var hidden = ['self', 'window', 'globalThis', 'document', 'postMessage', 'fetch', 'importScripts', 'XMLHttpRequest', 'WebSocket', 'setTimeout', 'setInterval', 'requestAnimationFrame', 'alert', 'console', 'localStorage', 'navigator', 'process', 'require', 'module'];
        // eslint-disable-next-line no-new-func
        var run = root.PLAYDECK_FUNCTION || Function;
        var fn = run.apply(null, ['app', 'screen', 'time', 'store', 'keys', 'log'].concat(hidden, ['"use strict";\n' + code + '\n//# sourceURL=app.js']));
        fn.call(undefined, function (a) { app = a; }, screen, time, store, keys, function (s) { if (host.log) host.log(String(s)); });
        if (!app || typeof app !== 'object') throw new Error('the code never calls app({...})');
        if (typeof app.draw !== 'function') throw new Error('app({...}) needs a draw function');
        call('start');
        return { name: String(app.name || 'My app').slice(0, LIMITS.name) };
      },
      key: function (n, down) { call(down ? 'key' : 'keyUp', [n], true); },
      turn: function (d) { call('turn', [d], true); },
      press: function () { call('press', [], true); },
      frame: function (ms) { now += ms; call('tick', [ms]); call('draw'); return buf; }
    };
  }
  root.PlaydeckRuntime = { create: create, W: W, H: H, LIMITS: LIMITS };
})(typeof self !== 'undefined' ? self : globalThis);
