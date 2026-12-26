// The classic, played with the knob.
var paddle, foe, ball, score, playing, best = store.get('best', 0);

function serve(dir) { ball = { x: 160, y: 120, vx: 0.13 * dir, vy: 0.07 }; }
function reset() { paddle = 120; foe = 120; score = 0; serve(1); }

app({
  name: 'Knob pong',
  start: function () { reset(); playing = false; },
  turn: function (d) { paddle = Math.max(26, Math.min(214, paddle + d * 14)); },
  press: function () { if (!playing) { reset(); playing = true; } },
  tick: function (ms) {
    if (!playing) return;
    ball.x += ball.vx * ms; ball.y += ball.vy * ms;
    if (ball.y < 6 || ball.y > 234) { ball.vy = -ball.vy; ball.y = Math.max(6, Math.min(234, ball.y)); }
    var step = 0.085 * ms;
    foe += Math.max(-step, Math.min(step, ball.y - foe));
    if (ball.x < 22 && ball.vx < 0) {
      if (Math.abs(ball.y - paddle) < 32) {
        ball.vx = -ball.vx * 1.06; ball.vy = (ball.y - paddle) / 32 * 0.16; score++;
      } else {
        playing = false;
        if (score > best) { best = score; store.set('best', best); }
      }
    }
    if (ball.x > 298 && ball.vx > 0) { if (Math.abs(ball.y - foe) < 34) ball.vx = -ball.vx; else serve(-1); }
  },
  draw: function () {
    screen.clear();
    for (var y = 4; y < 240; y += 20) screen.box(159, y, 2, 10, '#404040');
    screen.text(score, 146, 8, 40, 'white', 'right');
    screen.text('best ' + best, 176, 14, 18, 'gray');
    screen.box(8, paddle - 26, 8, 52, 'orange', 4);
    screen.box(304, foe - 26, 8, 52, 'white', 4);
    screen.circle(ball.x, ball.y, 6, 'yellow');
    if (!playing) screen.text('Press the knob to play', 160, 196, 18, 'white', 'center');
  }
});
