// Buttons for video calls. Presses keys on the computer, so it asks for permission.
var system = store.get('system', 'mac'), lit = 0, last = 0;
var labels = ['Mute', 'Camera', 'Quieter', 'Louder'];
var zoom = { mac: ['cmd+shift+a', 'cmd+shift+v'], win: ['alt+a', 'alt+v'] };

app({
  name: 'Zoom buttons',
  key: function (n) {
    last = n; lit = 300;
    if (n <= 2) keys.send(zoom[system][n - 1]);
    else keys.media(n === 3 ? 'volumedown' : 'volumeup');
  },
  turn: function (d) { keys.media(d > 0 ? 'volumeup' : 'volumedown'); },
  press: function () { system = system === 'mac' ? 'win' : 'mac'; store.set('system', system); },
  tick: function (ms) { lit = Math.max(0, lit - ms); },
  draw: function () {
    screen.clear();
    screen.text('Zoom', 12, 8, 24, 'white');
    screen.text(system === 'mac' ? 'Mac' : 'Windows', 308, 13, 18, 'orange', 'right');
    for (var i = 0; i < 4; i++) {
      var x = 12 + (i % 2) * 152, y = 48 + Math.floor(i / 2) * 78, on = lit > 0 && last === i + 1;
      screen.box(x, y, 144, 70, on ? 'orange' : '#404040', 14);
      screen.text(labels[i], x + 72, y + 25, 18, 'white', 'center');
    }
    screen.text('Press the knob for Mac or Windows', 160, 214, 12, 'gray', 'center');
  }
});
