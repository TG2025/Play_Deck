// PlayDeck plugin for OpenCode 2. ~/.config/opencode/plugins/playdeck.js loads this file.
//
// It only passes things on: what happens in OpenCode goes to `playdeck.py bridge` as one JSON
// line each, and what comes back is an answer to a permission request or a prompt picked on
// the deck. Pairing, signing and all decisions are in Python.
import { spawn } from "node:child_process"
import { dirname, join } from "node:path"
import { fileURLToPath } from "node:url"

const here = dirname(fileURLToPath(import.meta.url))
const pick = (o, ...keys) => Object.fromEntries(keys.filter((k) => o?.[k] != null).map((k) => [k, o[k]]))

// Only what the deck needs leaves OpenCode
const WANTED = {
  "session.created": (d) => pick(d, "parentID", "model"),
  "session.deleted": () => ({}),
  "session.inbox.enqueued": (d) => d.item?.type === "user" ? { text: d.item.payload?.text } : null,
  "session.execution.succeeded": () => ({}),
  "session.execution.failed": (d) => ({ message: d.error?.message ?? d.error?.type }),
  "session.execution.interrupted": () => ({}),
  "session.tool.input.started": (d) => pick(d, "id", "name"),
  "session.tool.called": (d) => pick(d, "id", "input"),
  "session.tool.success": (d) => pick(d, "id"),
  "session.tool.failed": (d) => pick(d, "id"),
  "session.step.started": (d) => pick(d, "model"),
  "session.step.ended": (d) => pick(d, "tokens"),
  "session.usage.updated": (d) => pick(d, "cost"),
  "session.text.ended": (d) => ({ text: String(d.text ?? "").slice(0, 400) }),
  "permission.asked": (d) => pick(d, "id", "action", "resources", "source"),
  "permission.replied": (d) => pick(d, "requestID"),
  "form.created": () => ({}),
}

// OpenCode sets a plugin up once per project folder; they all share one bridge
const shared = (globalThis.__playdeck ??= { contexts: new Set(), bridge: null, retryAt: 0, sessions: new Map(), models: new Set() })

function bridge() {
  if (shared.bridge || Date.now() < shared.retryAt) return shared.bridge
  shared.retryAt = Date.now() + 30_000 // it ended or can't start: not again right away
  const win = process.platform === "win32"
  const run = join(here, "..", win ? "run.ps1" : "run.sh")
  const args = ["bridge", "--agent", "opencode"]
  const child = win
    ? spawn("powershell", ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", run, ...args], { stdio: ["pipe", "pipe", "ignore"], windowsHide: true })
    : spawn("sh", [run, ...args], { stdio: ["pipe", "pipe", "ignore"] })
  const gone = () => { if (shared.bridge === child) shared.bridge = null }
  child.on("error", gone)
  child.on("exit", gone)
  child.stdin.on("error", gone)
  let rest = ""
  child.stdout.setEncoding("utf8")
  child.stdout.on("data", (chunk) => {
    const lines = (rest + chunk).split("\n")
    rest = lines.pop()
    for (const line of lines) act(line)
  })
  shared.models.clear()
  return (shared.bridge = child)
}

function send(message) {
  try { bridge()?.stdin.write(JSON.stringify(message) + "\n") } catch {}
}

async function act(line) {
  let m
  try { m = JSON.parse(line) } catch { return }
  // Only the plugin of a session's own folder can answer for it
  const own = shared.sessions.get(m.sessionID)
  let error = "unknown session"
  for (const ctx of new Set([own, ...shared.contexts])) {
    if (!ctx) continue
    try {
      if (m.do === "reply") {
        await ctx.permission.reply({ sessionID: m.sessionID, requestID: m.requestID, decision: m.decision, message: m.message })
      } else if (m.do === "prompt") {
        await ctx.session.prompt({ sessionID: m.sessionID, text: m.text })
      }
      return
    } catch (e) {
      error = String(e).slice(0, 200)
      if (m.do === "prompt") break // it may have arrived: never send it twice
    }
  }
  send({ type: "failed", sessionID: m.sessionID, what: m.do, error })
}

// The name and context size of a model, once per model
async function tellModel(ctx, model) {
  const key = `${model?.providerID}/${model?.id}`
  if (!model?.id || shared.models.has(key)) return
  shared.models.add(key)
  try {
    const list = await ctx.model.list()
    const m = (list.data ?? list).find((x) => x.id === model.id && x.providerID === model.providerID)
    if (m) send({ type: "model", key, name: m.name, context: m.limit?.context })
  } catch {}
}

export default {
  id: "playdeck",
  setup(ctx) {
    const stop = new AbortController()
    shared.contexts.add(ctx)
    ;(async () => {
      try {
        for await (const e of ctx.event.subscribe({ signal: stop.signal })) {
          const d = e.data ?? {}
          const fields = d.sessionID && WANTED[e.type]?.(d)
          if (!fields) continue
          const here = e.location?.directory && e.location.directory === ctx.location?.directory
          if (here || !shared.sessions.has(d.sessionID)) shared.sessions.set(d.sessionID, ctx)
          send({ type: e.type, event: e.id, sessionID: d.sessionID, directory: e.location?.directory ?? ctx.location?.directory, ...fields })
          if (fields.model) tellModel(ctx, fields.model)
          if (e.type === "session.deleted") shared.sessions.delete(d.sessionID)
        }
      } catch {}
    })()
    return () => {
      stop.abort()
      shared.contexts.delete(ctx)
      if (!shared.contexts.size) shared.bridge?.stdin.end()
    }
  },
}
