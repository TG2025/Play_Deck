// Sends an app to a Playdeck over USB. Chrome and Edge on a computer. The other side is firmware/studio/src/main.cpp.
//   var deck = await PlaydeckUsb.connect();          // from a click; the browser shows its list of devices
//   if (!deck.version) ...                           // no Studio on it yet: install the firmware first
//   await deck.install({ id, name, code, usesKeys }, function (part) {});
//   await deck.close();
(function (root) {
  function crc32(b) {
    var c = ~0;
    for (var i = 0; i < b.length; i++) { c ^= b[i]; for (var k = 0; k < 8; k++) c = (c >>> 1) ^ (0xedb88320 & -(c & 1)); }
    return (~c >>> 0).toString(16);
  }
  function b64(bytes) { var s = ''; for (var i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]); return btoa(s); }
  function text(s) { return b64(new TextEncoder().encode(s)); }
  function appId(name) { return String(name).toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 24).replace(/-$/, '') || 'app'; }

  function Deck(port) { this.port = port; this.lines = []; this.wake = null; this.version = ''; this.onLine = null; }
  Deck.prototype = {
    open: async function () {
      await this.port.open({ baudRate: 115200, bufferSize: 4096 });
      this.writer = this.port.writable.getWriter();
      this.reader = this.port.readable.getReader();
      this.read();
      // Music and Playdeck AI don't know this question, so silence means: no Studio.
      for (var i = 0; i < 3 && !this.version; i++) {
        try { this.version = (await this.ask('hello', 700, /^@studio /)).split(' ')[1]; } catch (e) { if (e.code !== 'silent') throw e; }
      }
      if (this.version) await this.ask('time ' + Math.floor(Date.now() / 1000) + ' ' + -new Date().getTimezoneOffset());
    },
    read: async function () {
      var rest = '', dec = new TextDecoder();
      try {
        for (;;) {
          var r = await this.reader.read();
          if (r.done) break;
          rest += dec.decode(r.value, { stream: true });
          var parts = rest.split('\n'); rest = parts.pop().slice(-2000);
          for (var i = 0; i < parts.length; i++) this.line(parts[i].trim());
        }
      } catch (e) { /* unplugged */ }
      this.gone = true;
      if (this.wake) this.wake();
    },
    line: function (s) {
      if (s[0] !== '@') return;
      if (/^@(ok|error|studio)/.test(s)) { this.lines.push(s); if (this.wake) this.wake(); } else if (this.onLine) this.onLine(s);
    },
    ask: async function (command, wait, want) {
      if (this.gone) throw new Error('The Playdeck was unplugged.');
      this.lines = [];
      await this.writer.write(new TextEncoder().encode(command + '\n'));
      var end = Date.now() + (wait || 4000), me = this;
      while (Date.now() < end) {
        var got = this.lines.shift();
        if (got && want && want.test(got)) return got;
        if (got && !want) { if (/^@error/.test(got)) throw new Error(got.slice(7)); return got; }
        if (this.gone) throw new Error('The Playdeck was unplugged.');
        if (!got) await new Promise(function (done) { me.wake = done; setTimeout(done, 100); });
      }
      var e = new Error('The Playdeck didn\u2019t answer.'); e.code = 'silent'; throw e;
    },
    install: async function (app, progress) {
      var code = new TextEncoder().encode(app.code), id = app.id || appId(app.name);
      await this.ask(['put', id, code.length, crc32(code), app.usesKeys ? 1 : 0, text(app.name)].join(' '));
      for (var i = 0; i < code.length; i += 384) {
        await this.ask('d ' + b64(code.subarray(i, i + 384)));
        if (progress) progress(Math.min(1, (i + 384) / code.length));
      }
      await this.ask('end', 10000);
      return id;
    },
    wifi: function (name, password) { return this.ask('wifi ' + text(name) + (password ? ' ' + text(password) : '')); },
    close: async function () {
      try { await this.reader.cancel(); this.reader.releaseLock(); this.writer.releaseLock(); await this.port.close(); } catch (e) { /* already gone */ }
    }
  };
  root.PlaydeckUsb = {
    supported: function () { return !!(root.navigator && navigator.serial); },
    connect: async function (port) {
      var d = new Deck(port || await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x303a }] }));
      await d.open();
      return d;
    },
    appId: appId, crc32: crc32, Deck: Deck
  };
})(typeof self !== 'undefined' ? self : globalThis);
