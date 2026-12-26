// Turn the knob to set the minutes, press it to start and pause.
var minutes = store.get('minutes', 25);
var left = minutes * 60000, state = 'set', flash = 0;

function two(n) { return n < 10 ? '0' + n : '' + n; }

app({
  name: 'Focus timer',
  turn: function (d) {
    if (state !== 'set') return;
    minutes = Math.max(1, Math.min(90, minutes + d));
    left = minutes * 60000;
    store.set('minutes', minutes);
  },
  press: function () {
    if (state === 'done') { state = 'set'; left = minutes * 60000; }
    else state = state === 'run' ? 'pause' : 'run';
  },
  key: function (n) {
    if (n === 1) this.press();
    if (n === 3) { state = 'set'; left = minutes * 60000; }
  },
  tick: function (ms) {
    flash += ms;
    if (state === 'run') { left -= ms; if (left <= 0) { left = 0; state = 'done'; } }
  },
  draw: function () {
    var s = Math.ceil(left / 1000), on = state === 'done' && Math.floor(flash / 400) % 2 === 0;
    screen.clear(on ? 'orange' : 'black');
    screen.ring(160, 106, 96, on ? 'white' : '#404040', 10);
    if (!on) screen.arc(160, 106, 96, 10, 0, 360 * left / (minutes * 60000), 'orange');
    screen.text(two(Math.floor(s / 60)) + ':' + two(s % 60), 160, 80, 40, 'white', 'center');
    var hint = { set: 'Turn to set, press to start', run: 'Press to pause', pause: 'Paused', done: 'Done. Press to reset' }[state];
    screen.text(hint, 160, 214, 18, 'white', 'center');
  }
});
