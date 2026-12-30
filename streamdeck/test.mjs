// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test'
import { WebSocketServer } from 'ws'
import { once } from 'node:events'
import { spawn } from 'node:child_process'
import assert from 'node:assert/strict'
import { setTimeout as wait } from 'node:timers/promises'
import { readFileSync } from 'node:fs'
const dir = 'com.zyzsdy.kotoa.sdPlugin/'
const manifest = JSON.parse(readFileSync(dir + 'manifest.json', 'utf8'))

test(
  'Stream Deck registration, selection, hold, feedback, dial, cancellation and reconnect',
  { timeout: 15000 },
  async (t) => {
    const bind = async () => {
      const server = new WebSocketServer({ host: '127.0.0.1', port: 0 })
      t.after(() => {
        for (const c of server.clients) c.terminate()
        server.close()
      })
      await once(server, 'listening')
      return server
    }
    const deck = await bind(),
      kotoa = await bind()
    const receive = async (server) => {
      const [socket] = await once(server, 'connection')
      const queue = []
      socket.on('message', (buf) => queue.push(JSON.parse(buf)))
      return {
        socket,
        send: (data) => socket.send(JSON.stringify(data)),
        async read(key) {
          for (let i = 0; i < 250; i++) {
            const index = queue.findIndex((m) => (m.event ?? m.type) === key)
            if (index >= 0) return queue.splice(index, 1)[0]
            await wait(15)
          }
          assert.fail('Not received: ' + key)
        },
      }
    }
    const connected = receive(deck)
    const plugin = spawn(
      process.execPath,
      [
        dir + 'plugin.js',
        '-port',
        deck.address().port,
        '-pluginUUID',
        'test',
        '-registerEvent',
        'registerPlugin',
        '-info',
        '{}',
      ],
      { windowsHide: true },
    )
    t.after(() => plugin.kill())
    plugin.stderr.pipe(process.stderr)
    const host = await connected
    assert.equal((await host.read('registerPlugin')).uuid, 'test')
    await host.read('getGlobalSettings')
    const pending = receive(kotoa)
    host.send({
      event: 'didReceiveGlobalSettings',
      payload: { settings: { token: 'testToken', port: kotoa.address().port } },
    })
    const api = await pending
    assert.equal((await api.read('auth')).token, 'testToken')
    const action = (event, index = 0, more = {}) =>
      host.send({
        event,
        action: manifest.Actions[index].UUID,
        context: 'key' + index,
        payload: { settings: { button: 'talk', dial: 'music' }, ...more },
      })
    const state = {
      type: 'state',
      scene: { name: 'Test', id: '1' },
      actions: [
        { id: 'talk', name: 'Talk', mode: 'ptt', active: true },
        { id: 'music', name: 'Music', value: -20, unit: 'dB', min: -60, max: 12, mode: 'relative' },
      ],
    }
    api.send(state)
    await wait(50)
    action('willAppear')
    action('willAppear', 1)
    assert.equal((await host.read('setState')).payload.state, 1)
    assert.equal((await host.read('setFeedback')).payload.value, '-20 dB')
    action('propertyInspectorDidAppear')
    assert.equal((await host.read('sendToPropertyInspector')).payload.actions.length, 2)
    action('keyDown')
    assert.equal((await api.read('down')).id, 'talk')
    await api.read('down')
    action('keyUp')
    await api.read('up')
    action('dialRotate', 1, { ticks: -3 })
    assert.equal((await api.read('delta')).value, -3)
    action('dialDown', 1)
    await api.read('down')
    action('willDisappear', 1)
    await api.read('cancel')
    action('keyDown')
    await api.read('down')
    const reconnect = receive(kotoa)
    api.socket.close()
    assert.equal((await host.read('setState')).payload.state, 0)
    const next = await reconnect
    assert.equal((await next.read('auth')).token, 'testToken')
    next.send(state)
    assert.equal((await host.read('setState')).payload.state, 1)
    action('keyUp')
    action('keyDown')
    await next.read('down')
    action('keyUp')
    await next.read('up')
  },
)
