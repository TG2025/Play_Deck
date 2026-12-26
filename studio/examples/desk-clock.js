// A big clock. The knob changes the colour.
var colors = ['#ffffff', '#fe5d03', '#ffd23f', '#34c759', '#3b82f6', '#ff5fa2'];
var pick = store.get('color', 0);
var days = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
var months = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];

function two(n) { return n < 10 ? '0' + n : '' + n; }

app({
  name: 'Desk clock',
  turn: function (d) {
    pick = (pick + d + colors.length) % colors.length;
    store.set('color', pick);
  },
  draw: function () {
    var t = time.clock(), c = colors[pick];
    screen.clear();
    if (!t) {
      screen.text('No time yet', 160, 90, 24, 'white', 'center');
      screen.text('Connect to Wi-Fi in the menu', 160, 130, 18, 'gray', 'center');
      return;
    }
    screen.text(two(t.hour) + ':' + two(t.minute), 160, 52, 72, c, 'center');
    screen.text(days[t.weekday] + ' ' + t.day + ' ' + months[t.month - 1], 160, 150, 18, 'white', 'center');
    screen.box(40, 200, 240, 6, '#404040', 3);
    screen.box(40, 200, Math.max(6, 240 * t.second / 59), 6, c, 3);
  }
});
