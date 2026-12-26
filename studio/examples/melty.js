// A slice of toast to look after. Feed it with the keys, and it gets sleepy when nothing happens.
var colors = { b: '#945520', c: '#f6c67b', y: '#ffe252', d: '#6a3810', k: '#101010' };
var body = [
  '..bbbbbbbb..', '.bccyyyyccb.', 'bcccyyyycccb', 'bcccyyyycccb', '.bcccyycccd.', '.bccccccccd.',
  '.bccccccccd.', '.bccccccccd.', '.bccccccccd.', '.dddddddddd.'];
var idle = 0, happy = 0, t = 0, hearts = store.get('hearts', 0);

app({
  name: 'Melty',
  key: function () { happy = 1400; idle = 0; hearts++; store.set('hearts', hearts); },
  turn: function () { idle = 0; },
  press: function () { happy = 1400; idle = 0; },
  tick: function (ms) { t += ms; idle += ms; happy = Math.max(0, happy - ms); },
  draw: function () {
    var asleep = idle > 15000, hop = happy ? Math.abs(Math.sin(t / 120)) * 18 : Math.sin(t / 500) * 3;
    var x = 88, y = 58 - hop, s = 12;
    screen.clear('black');
    screen.box(0, 192, 320, 48, '#402000');
    screen.pixels(x, y, s, body, colors);
    if (asleep || happy) {
      screen.box(x + 36, y + 66, 24, 5, 'black'); screen.box(x + 84, y + 66, 24, 5, 'black');
    } else {
      screen.box(x + 40, y + 58, 14, 20, 'black'); screen.box(x + 90, y + 58, 14, 20, 'black');
    }
    screen.box(x + 60, y + 88, 24, happy ? 12 : 6, 'black', 3);
    if (asleep) screen.text('z z Z', 250, 40, 24, 'white', 'center');
    if (happy) screen.pixels(256, 40 - hop, 5, ['.r.r.', 'rrrrr', 'rrrrr', '.rrr.', '..r..'], { r: 'red' });
    screen.text('Hearts: ' + hearts, 160, 208, 18, 'white', 'center');
  }
});
