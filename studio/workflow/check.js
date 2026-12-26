// Step 3 of the workflow: try an app before anyone sees it.
// Reads the code (old-style JavaScript only, which is what the Playdeck runs), then plays it for a while with every key,
// the knob and a press. Returns { ok, message, warnings, usesKeys }. The message goes back to Claude to repair the app.
// In the browser it runs inside the worker of the player; needs acorn, fonts.js and runtime.js.
(function (root) {
  function run(code) {
    var acorn = root.acorn || (typeof require === 'function' ? require('acorn') : null), usesKeys = /\bkeys\s*\.\s*(send|media)\b/.test(code);
    if (acorn) {
      try { acorn.parse(code, { ecmaVersion: 5 }); } catch (e) {
        return { ok: false, usesKeys: usesKeys, message: 'line ' + (e.loc ? e.loc.line : 0) + ': ' + String(e.message).replace(/ \(\d+:\d+\)$/, '') + '. Use ES5 only: var and function, no const, let, arrows, classes or template strings.' };
      }
    }
    var step = 'loading', warnings = [];
    try {
      var deck = root.PlaydeckRuntime.create({}), lit = 0;
      deck.load(code);
      var W = root.PlaydeckRuntime.W;
      // Text that runs off the screen is the most common mistake.
      var play = function (n) { for (var i = 0; i < n; i++) deck.frame(40); };
      step = 'drawing'; play(25);
      for (var i = 0; i < deck.buffer.length; i++) if (deck.buffer[i] !== deck.buffer[0]) { lit = 1; break; }
      if (!lit) warnings.push('the screen stays empty at the start');
      var actions = [['turning the knob', function () { deck.turn(1); }], ['pressing the knob', function () { deck.press(); }]];
      [1, 2, 3, 4].forEach(function (n) { actions.push(['pressing key ' + n, function () { deck.key(n, true); play(3); deck.key(n, false); }]); });
      for (var round = 0; round < 3; round++) actions.forEach(function (a) { step = a[0]; a[1](); play(8); });
      for (var j = 0; j < 40; j++) { step = 'turning the knob'; deck.turn(j < 20 ? 1 : -1); play(1); }
      step = 'running for a while'; play(250);
      var wide = deck.widest ? deck.widest() : null;
      if (wide && wide.w > W) return { ok: false, usesKeys: usesKeys, message: 'the text "' + wide.text.slice(0, 40) + '" is ' + wide.w + ' pixels wide, too wide for the ' + W + ' pixel screen. Use a smaller size or shorter text.' };
    } catch (e) {
      var m = /app\.js:(\d+)/.exec((e && e.stack) || '');
      return { ok: false, usesKeys: usesKeys, message: (m ? 'line ' + Math.max(1, m[1] - 3) + ': ' : '') + ((e && e.message) || e) + ' (while ' + step + ')' };
    }
    return { ok: true, usesKeys: usesKeys, warnings: warnings, message: warnings.join('; ') };
  }
  root.PlaydeckCheck = { run: run };
  if (typeof module !== 'undefined' && module.exports) module.exports = root.PlaydeckCheck;
})(typeof self !== 'undefined' ? self : globalThis);
