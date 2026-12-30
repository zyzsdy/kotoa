// SPDX-License-Identifier: AGPL-3.0-only
// Run against an isolated copy. --smoke-test hides both windows, disables
// automatic device connections and restricts the servers to loopback.
import { spawn } from 'node:child_process'
import { createServer } from 'node:net'
import { createSocket } from 'node:dgram'
import { once } from 'node:events'
import { createRequire } from 'node:module'
import { setTimeout as wait } from 'node:timers/promises'
import { cpSync, mkdirSync, mkdtempSync, writeFileSync, readFileSync, realpathSync } from 'node:fs'
import { rm } from 'node:fs/promises'
import { resolve, join, dirname } from 'node:path'
import assert from 'node:assert/strict'
import { template, checkScene } from '../web/src/model.ts'

const build = realpathSync(resolve(process.argv[2] || 'build/desktop'))
const pluginPath = process.argv[3]
const localhost = '127.0.0.1'
const tcp = createServer().listen(0, localhost)
await once(tcp, 'listening')
const ws = tcp.address().port
tcp.close()
const reservation = createSocket('udp4')
reservation.bind(0, localhost)
await once(reservation, 'listening')
const osc = reservation.address().port
reservation.close()
const scene = template()
scene.backend = 'none'
for (const node of scene.nodes) if (node.device === 'mic:1') node.device = 'obs:2'
const action = (id, mode, node, key, value, inputs = []) => ({
  id,
  name: id,
  enabled: true,
  remote: true,
  mode,
  inputs,
  steps: [
    [{ node, key, value, end: 12, op: mode === 'toggle' ? 'toggle' : mode === 'relative' ? 'add' : 'set' }],
  ],
})
scene.shortcuts = [
  action('Mic', 'ptt', 'usb', 'mute', 0),
  action('Music', 'toggle', 'music', 'mute', 1),
  action('Fader', 'absolute', 'music', 'db', -48, ['osc:/mix']),
  action('Dial', 'relative', 'music', 'db', 0.2),
]
checkScene(scene)
const token = crypto.randomUUID()
const temp = mkdtempSync(join(build, 'shortcut-smoke-'))
cpSync(join(build, 'Kotoa.exe'), join(temp, 'Kotoa.exe'))
cpSync(join(build, 'ui'), join(temp, 'ui'), { recursive: true })
const profile = join(temp, 'validation')
mkdirSync(profile)
writeFileSync(
  join(profile, 'import.json'),
  JSON.stringify({
    'kotoa.scenes.v1': JSON.stringify([scene]),
    'kotoa.shortcuts.v1': JSON.stringify({
      global: [],
      network: { ws, osc, wsLan: false, oscPeer: localhost, token },
    }),
  }),
)
const app = spawn(join(temp, 'Kotoa.exe'), ['--smoke-test'], { windowsHide: true, cwd: temp })
const exited = once(app, 'exit')
const timer = setTimeout(() => app.kill(), 42000)
const udp = createSocket('udp4')
async function connect() {
  for (let i = 0; i < 150 && app.exitCode === null; i++) {
    const socket = new WebSocket('ws://' + localhost + ':' + ws)
    const ok = await new Promise((resolve) => {
      socket.onopen = () => resolve(true)
      socket.onerror = () => resolve(false)
    })
    if (!ok) {
      await wait(75)
      continue
    }
    let snapshot
    const send = (type, id, value) => socket.send(JSON.stringify({ type, id, value }))
    socket.onmessage = (e) => {
      const msg = JSON.parse(e.data)
      if (msg.type === 'state') snapshot = msg
    }
    socket.send(JSON.stringify({ type: 'auth', token }))
    async function expectValue(id, value) {
      for (let i = 0; i < 100; i++) {
        if (snapshot?.actions.find((b) => b.id === id)?.value === value) return
        await wait(15)
      }
      assert.fail(id + ' expected ' + value + ' got ' + JSON.stringify(snapshot))
    }
    return { socket, send, expectValue }
  }
  assert.fail('No response from desktop host: ' + readFileSync(join(profile, 'status.txt'), 'utf8'))
}
// Supply the unpacked .sdPlugin folder to exercise the actual plugin process.
// Only Stream Deck itself is simulated. A second client observes host changes.
async function deckTest(observer) {
  const { WebSocketServer } = createRequire(new URL('../streamdeck/package.json', import.meta.url))('ws')
  const deck = new WebSocketServer({ host: localhost, port: 0 })
  await once(deck, 'listening')
  const ready = once(deck, 'connection', { signal: AbortSignal.timeout(3500) })
  const plugin = spawn(
    process.execPath,
    [
      join(pluginPath, 'plugin.js'),
      '-port',
      deck.address().port,
      '-pluginUUID',
      'smoke',
      '-registerEvent',
      'registerPlugin',
      '-info',
      '{}',
    ],
    { windowsHide: true },
  )
  plugin.stderr.pipe(process.stderr)
  try {
    const [client] = await ready
    const manifest = JSON.parse(readFileSync(join(pluginPath, 'manifest.json'), 'utf8'))
    const send = (event, index, payload) =>
      client.send(
        JSON.stringify({
          event,
          action: manifest.Actions[index].UUID,
          context: 'context' + index,
          payload,
        }),
      )
    const seen = []
    client.on('message', (message) => {
      const msg = JSON.parse(message)
      seen.push(msg)
      if (msg.event === 'getGlobalSettings')
        send('didReceiveGlobalSettings', 0, { settings: { token, port: ws } })
    })
    send('willAppear', 0, { settings: { button: 'Mic' } })
    send('willAppear', 1, { settings: { dial: 'Dial' } })
    const feedback = async (event, field, value) => {
      for (let i = 0; i < 120; i++) {
        if (seen.some((m) => m.event === event && m.payload[field] === value)) return
        await wait(15)
      }
      assert.fail('Missing Stream Deck feedback: ' + value)
    }
    await feedback('setFeedback', 'value', '-19 dB')
    send('keyDown', 0, {})
    await observer.expectValue('Mic', 0)
    await feedback('setState', 'state', 1)
    send('dialRotate', 1, { ticks: 5 })
    await observer.expectValue('Fader', -18)
    await feedback('setFeedback', 'value', '-18 dB')
    send('keyUp', 0, {})
    await observer.expectValue('Mic', 1)
    console.log('OK: Stream Deck plugin connected to desktop, push to talk, dial and two-way feedback')
  } finally {
    plugin.kill()
    for (const c of deck.clients) c.terminate()
    deck.close()
  }
}
try {
  const app1 = await connect()
  await app1.expectValue('Mic', 1)
  app1.send('down', 'Mic')
  await app1.expectValue('Mic', 0)
  app1.send('fire', 'Music')
  await app1.expectValue('Music', 1)
  const packet = Buffer.alloc(16)
  packet.write('/mix')
  packet.write(',f', 8)
  packet.writeFloatBE(0.5, 12)
  udp.send(packet, osc, localhost)
  await app1.expectValue('Fader', -18)
  app1.send('delta', 'Dial', -5)
  await app1.expectValue('Fader', -19)
  await app1.expectValue('Mic', 0)
  app1.socket.close()
  const app2 = await connect()
  await app2.expectValue('Mic', 1)
  await app2.expectValue('Music', 1)
  if (pluginPath) await deckTest(app2)
  app2.socket.close()
  assert.equal((await exited)[0], 0)
  assert.match(readFileSync(join(profile, 'status.txt'), 'utf8'), /^OK/)
  const preview = join(build, 'validation', 'shortcut-bindings.png')
  mkdirSync(dirname(preview), { recursive: true })
  cpSync(join(profile, 'shortcuts.png'), preview)
  const created = realpathSync(temp)
  assert.equal(dirname(created), build)
  assert.equal(created, temp)
  // WebView2 may keep this temporary profile locked after the host exits.
  await wait(500)
  await rm(created, { recursive: true, maxRetries: 10, retryDelay: 120 })
  console.log('OK: hidden WebView2, WebSocket, OSC, toggles, held mic, disconnect, dial')
} finally {
  udp.close()
  clearTimeout(timer)
  if (app.exitCode === null) app.kill()
}
