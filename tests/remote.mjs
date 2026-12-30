// SPDX-License-Identifier: AGPL-3.0-only
import { createServer } from 'node:net'
import { createSocket } from 'node:dgram'
import { spawn } from 'node:child_process'
import { once } from 'node:events'
import { createInterface } from 'node:readline'
import assert from 'node:assert/strict'

const address = '127.0.0.1'
const free = createServer().listen(0, address)
const osc = createSocket('udp4')
await once(free, 'listening')
const tcp = free.address().port
free.close()
osc.bind(0, address)
await once(osc, 'listening')
const udp = osc.address().port
osc.close()
const server = spawn(process.argv[2], [tcp, udp], { stdio: ['ignore', 'pipe', 'inherit'], windowsHide: true })
const exited = once(server, 'exit')
const lines = createInterface({ input: server.stdout })[Symbol.asyncIterator]()
const timeout = setTimeout(() => server.kill(), 12000)
const connect = async (token) => {
  const ws = new WebSocket('ws://127.0.0.1:' + tcp)
  const messages = []
  ws.onmessage = (e) => messages.push(JSON.parse(e.data))
  await once(ws, 'open')
  ws.send(JSON.stringify({ type: 'auth', token }))
  return { ws, messages }
}
const client = createSocket('udp4')
try {
  assert.equal((await lines.next()).value, 'listening')
  const wrong = await connect('wrong')
  await once(wrong.ws, 'close')
  assert.equal(wrong.messages.length, 0)
  const token = '0123456789abcdef0123456789abcdef'
  const { ws, messages } = await connect(token)
  const check = async (id, phase, value) => {
    const item = JSON.parse((await lines.next()).value)
    assert.equal(item.id, id)
    assert.equal(item.phase, phase)
    if (value !== undefined) assert.equal(item.value, value)
  }
  ws.send(JSON.stringify({ type: 'down', id: 'Talk' }))
  await check('talk', 'down')
  assert.deepEqual(
    messages.map((x) => x.type),
    ['ready', 'state'],
  )
  ws.send(JSON.stringify({ type: 'delta', id: 'step', value: -3 }))
  await check('step', 'delta', -3)
  ws.send(JSON.stringify({ type: 'fire', id: 'panic' }))
  await once(ws, 'message')
  assert.equal(messages.at(-1).code, 'unknown')
  ws.close()
  await check('talk', 'cancel')
  const send = (path, val) => {
    const packet = Buffer.alloc(16)
    packet.write(path)
    packet.write(',f', 8)
    packet.writeFloatBE(val, 12)
    client.send(packet, udp, address)
  }
  client.send(Buffer.from('garbage'), udp, address)
  send('/vol', NaN)
  send('/vol', 0.75)
  await check('vol', 'value', 0.75)
  // A bundle with a malformed tail must not dispatch its valid prefix.
  const bundle = Buffer.alloc(36)
  bundle.write('#bundle')
  bundle.writeUInt32BE(1, 12)
  bundle.writeUInt32BE(16, 16)
  bundle.write('/xy', 20)
  bundle.write(',if', 24)
  bundle.writeInt32BE(5, 28)
  bundle.writeFloatBE(0.25, 32)
  client.send(Buffer.concat([bundle, Buffer.alloc(4)]), udp, address)
  bundle.writeFloatBE(0.125, 32)
  client.send(bundle, udp, address)
  await check('vol', 'value', 0.125)
  send('/mic', 1)
  await check('talk', 'down')
  send('/mic', 0)
  await check('talk', 'up')
  send('/hit', 1)
  await check('once', 'fire')
  send('/hit', 1)
  await check('once', 'fire')
  const second = await connect(token)
  second.ws.send(JSON.stringify({ type: 'fire', id: 'once' }))
  await check('once', 'fire')
  assert.equal((await exited)[0], 0)
} finally {
  clearTimeout(timeout)
  client.close()
  if (server.exitCode === null) server.kill()
}
