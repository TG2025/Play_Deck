// The workflow behind "type an idea, get an app". Works in the browser and in the Toaster API (a Cloudflare Worker).
//
//   1. ask      the idea, or a change to the app so far, goes to Claude with the guide in app-api.md
//   2. check    check.js plays the app with every key and the knob
//   3. repair   if that fails, Claude gets the message and fixes its own app, at most twice
//   4. preview  player.js shows it on a virtual Playdeck
//   5. install  install.js sends it over USB
//
// makeApp({ ask, check, messages, onStep }) does steps 1 to 3 and returns { name, about, code, usesKeys, messages }.
//   ask(messages, repair)  resolves to { name, about, code }
//   check(code)            resolves to { ok, message, usesKeys }
(function (root) {
  var REPAIRS = 2;

  function clean(r) {
    var code = String((r && r.code) || '').replace(/^\s*```[a-z]*\n/, '').replace(/\n```\s*$/, '');
    return { name: String((r && r.name) || 'My app').replace(/[^\x20-\x7e]/g, '').trim().slice(0, 24) || 'My app', about: String((r && r.about) || '').slice(0, 400), code: code };
  }
  function asAnswer(r) { return { role: 'assistant', content: JSON.stringify({ name: r.name, about: r.about, code: r.code }) }; }

  async function makeApp(o) {
    var messages = o.messages.slice(), step = o.onStep || function () {};
    step('writing');
    for (var i = 0; ; i++) {
      var r = clean(await o.ask(messages, i > 0));
      if (!r.code) return { refused: true, name: r.name, about: r.about, messages: messages.concat([asAnswer(r)]) };
      step('checking');
      var c = await o.check(r.code);
      if (c.ok) return { name: r.name, about: r.about, code: r.code, usesKeys: !!c.usesKeys, messages: o.messages.concat([asAnswer(r)]) };
      if (i >= REPAIRS) { var e = new Error(c.message); e.code = 'build'; throw e; }
      step('fixing');
      messages = messages.concat([asAnswer(r), { role: 'user', content: 'The app fails its test on the Playdeck: ' + c.message + '\nFix that and return the complete app.' }]);
    }
  }

  // For the Toaster API: the request to Claude for one step 1 or 3. `guide` is the text of app-api.md.
  function claudeRequest(guide, messages, model) {
    return {
      model: model || 'claude-sonnet-5-6',
      max_tokens: 12000,
      system: [{ type: 'text', text: guide, cache_control: { type: 'ephemeral' } }],
      tools: [{
        name: 'playdeck_app', description: 'Hand over the finished Playdeck app.',
        input_schema: { type: 'object', additionalProperties: false, required: ['name', 'about', 'code'], properties: { name: { type: 'string' }, about: { type: 'string' }, code: { type: 'string' } } }
      }],
      tool_choice: { type: 'tool', name: 'playdeck_app' },
      messages: messages
    };
  }
  function claudeAnswer(response) {
    if (response.stop_reason === 'max_tokens') throw new Error('too long');
    var part = (response.content || []).filter(function (p) { return p.type === 'tool_use'; })[0];
    if (!part) throw new Error('no app in the answer');
    return clean(part.input);
  }

  root.PlaydeckWorkflow = { makeApp: makeApp, claudeRequest: claudeRequest, claudeAnswer: claudeAnswer };
  if (typeof module !== 'undefined' && module.exports) module.exports = root.PlaydeckWorkflow;
})(typeof self !== 'undefined' ? self : globalThis);
