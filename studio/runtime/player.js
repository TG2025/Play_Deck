// The virtual Playdeck: runs an app in a locked-down Web Worker and paints its screen on a canvas.
//   var deck = new PlaydeckPlayer(canvas, { sources: [fontsJs, runtimeJs], onEvent: function (e) {} });
//   deck.load(code, savedStore); deck.key(1, true); deck.turn(1); deck.press(); deck.stop();
// Events: {type:'ready',name} {type:'error',message,line} {type:'keys',kind,what} {type:'save',text} {type:'log',text}
(function (root) {
  // Runs inside the worker, before anything else: no network, no storage, no way to build new code from text.
  function worker() {
    /* global PlaydeckRuntime, PlaydeckCheck */
    var send = self.postMessage.bind(self), make = Function, deck = null, keysAllowed = true;
    self.PLAYDECK_FUNCTION = make;
    ['fetch', 'XMLHttpRequest', 'WebSocket', 'WebSocketStream', 'WebTransport', 'EventSource', 'importScripts', 'indexedDB', 'caches', 'Worker', 'SharedWorker', 'BroadcastChannel', 'MessageChannel', 'FileReader', 'Request', 'navigator', 'postMessage', 'WebAssembly', 'eval'].forEach(function (k) {
      for (var o = self; o; o = Object.getPrototypeOf(o)) { try { if (Object.prototype.hasOwnProperty.call(o, k)) delete o[k]; } catch (e) { /* fixed */ } }
      try { Object.defineProperty(self, k, { value: undefined, writable: false, configurable: false }); } catch (e) { /* fixed */ }
    });
    [function () {}, make('return async function(){}')(), make('return function*(){}')(), make('return async function*(){}')()].forEach(function (f) {
      Object.defineProperty(Object.getPrototypeOf(f), 'constructor', { value: function () { throw new Error('not available'); }, writable: false, configurable: false });
    });
    function fail(e) {
      deck = null;
      var m = /app\.js:(\d+)/.exec((e && e.stack) || '');
      // Two lines come before the app: the generated function header and "use strict".
      send({ type: 'error', message: String((e && e.message) || e), line: m ? Math.max(1, Number(m[1]) - 3) : 0 });
    }
    self.onmessage = function (ev) {
      var d = ev.data;
      try {
        if (d.type === 'check') send({ type: 'checked', result: PlaydeckCheck.run(d.code) });
        else if (d.type === 'load') {
          keysAllowed = d.keysAllowed !== false;
          var next = PlaydeckRuntime.create({
            keysAllowed: keysAllowed,
            keys: function (kind, what) { send({ type: 'keys', kind: kind, what: what }); },
            save: function (text) { send({ type: 'save', text: text }); },
            log: function (text) { send({ type: 'log', text: text.slice(0, 200) }); }
          });
          var info = next.load(d.code, d.saved); deck = next;
          send({ type: 'ready', name: info.name });
        } else if (deck) {
          if (d.type === 'key') deck.key(d.n, d.down); else if (d.type === 'turn') deck.turn(d.d); else if (d.type === 'press') deck.press();
          else if (d.type === 'frame') { var out = deck.frame(d.ms).slice(); send({ type: 'frame', buf: out }, [out.buffer]); }
        }
      } catch (e) { fail(e); }
    };
  }

  function PlaydeckPlayer(canvas, options) {
    this.canvas = canvas; this.options = options; this.on = options.onEvent || function () {};
    canvas.width = 320; canvas.height = 240;
    this.ctx = canvas.getContext('2d');
    this.image = this.ctx.createImageData(320, 240);
    this.url = URL.createObjectURL(new Blob(options.sources.concat(['(' + worker + ')();']), { type: 'text/javascript' }));
    this.paint(new Uint8Array(320 * 240));
  }
  // Plays an app with every key before anyone sees it. sources: acorn, fonts.js, runtime.js and workflow/check.js.
  PlaydeckPlayer.check = function (sources, code) {
    return new Promise(function (done) {
      var url = URL.createObjectURL(new Blob(sources.concat(['(' + worker + ')();']), { type: 'text/javascript' })), w = new Worker(url);
      var end = function (r) { clearTimeout(timer); w.terminate(); URL.revokeObjectURL(url); done(r); };
      var timer = setTimeout(function () { end({ ok: false, message: 'the app never finishes a step: look for a loop that does not end' }); }, 15000);
      w.onmessage = function (e) { end(e.data.type === 'checked' ? e.data.result : { ok: false, message: e.data.message }); };
      w.onerror = function (e) { e.preventDefault(); end({ ok: false, message: e.message }); };
      w.postMessage({ type: 'check', code: code });
    });
  };
  PlaydeckPlayer.prototype = {
    load: function (code, saved, keysAllowed) {
      var me = this;
      this.stop();
      var w = this.worker = new Worker(this.url);
      this.waiting = Date.now(); this.last = 0;
      w.onmessage = function (e) {
        if (w !== me.worker) return;
        me.waiting = 0;
        if (e.data.type === 'frame') { me.paint(e.data.buf); return; }
        if (e.data.type === 'error') me.stop();
        me.on(e.data);
      };
      w.onerror = function (e) { e.preventDefault(); if (w !== me.worker) return; me.stop(); me.on({ type: 'error', message: e.message, line: 0 }); };
      w.postMessage({ type: 'load', code: code, saved: saved || '', keysAllowed: keysAllowed });
      this.timer = setInterval(function () {
        var t = Date.now();
        if (me.waiting) { if (t - me.waiting > 1500) { me.stop(); me.on({ type: 'error', message: 'The app got stuck and was stopped.', line: 0 }); } return; }
        var ms = me.last ? Math.min(100, t - me.last) : 40; me.last = t; me.waiting = t;
        w.postMessage({ type: 'frame', ms: ms });
      }, 40);
    },
    send: function (m) { if (this.worker) this.worker.postMessage(m); },
    key: function (n, down) { this.send({ type: 'key', n: n, down: down }); },
    turn: function (d) { this.send({ type: 'turn', d: d }); },
    press: function () { this.send({ type: 'press' }); },
    stop: function () { clearInterval(this.timer); if (this.worker) this.worker.terminate(); this.worker = null; },
    paint: function (buf) {
      var p = this.image.data;
      for (var i = 0, j = 0; i < buf.length; i++, j += 4) { var c = buf[i]; p[j] = (c >> 5) * 255 / 7; p[j + 1] = ((c >> 2) & 7) * 255 / 7; p[j + 2] = (c & 3) * 85; p[j + 3] = 255; }
      this.ctx.putImageData(this.image, 0, 0);
    }
  };
  root.PlaydeckPlayer = PlaydeckPlayer;
})(typeof self !== 'undefined' ? self : globalThis);
