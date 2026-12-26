// Four counters that remember their number.
var names = ['Coffee', 'Water', 'Walks', 'Wins'], colors = ['#945520', '#3b82f6', '#34c759', '#fe5d03'];
var counts = store.get('counts', [0, 0, 0, 0]), picked = 0;

app({
  name: 'Day counter',
  key: function (n) { picked = n - 1; counts[picked]++; store.set('counts', counts); },
  turn: function (d) { counts[picked] = Math.max(0, counts[picked] + d); store.set('counts', counts); },
  press: function () { counts = [0, 0, 0, 0]; store.set('counts', counts); },
  draw: function () {
    screen.clear();
    for (var i = 0; i < 4; i++) {
      var x = 8 + (i % 2) * 154, y = 8 + Math.floor(i / 2) * 104;
      screen.box(x, y, 150, 100, colors[i], 16);
      if (i === picked) screen.frame(x + 3, y + 3, 144, 94, 'white', 13);
      screen.text(names[i], x + 14, y + 12, 18, 'white');
      screen.text(counts[i], x + 75, y + 42, 40, 'white', 'center');
    }
    screen.text('Press a key to count, the knob to reset', 160, 220, 12, 'white', 'center');
  }
});
