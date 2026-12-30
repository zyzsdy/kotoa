// SPDX-License-Identifier: AGPL-3.0-only
// Stream Deck launches this file with its own Node.js 24 runtime.
'use strict'
const arg = (key) => process.argv[process.argv.indexOf('-' + key) + 1]
const uuid = arg('pluginUUID')
const deck = new WebSocket('ws://127.0.0.1:' + Number(arg('port')))
const send = (event, context, payload, action) => {
  if (deck.readyState === WebSocket.OPEN) deck.send(JSON.stringify({ event, context, payload, action }))
}
const instances = new Map()
const held = new Map()
let settings = {},
  connection,
  retry,
  state
let currentInspector, lastOptions
const lang = JSON.parse(arg('info') || '{}').application?.language || 'en'
const words = lang.startsWith('zh')
  ? ['离线', '未绑定', '总静音', '开麦', '静音', '开', '关']
  : lang.startsWith('ja')
    ? ['オフライン', '未割当', '全ミュート', '通話中', 'ミュート', 'オン', 'オフ']
    : ['Offline', 'Unbound', 'Muted all', 'Open', 'Muted', 'On', 'Off']
const find = (id) => state?.actions.find((action) => action.id === id)
const sendAction = (id, type, value) => {
  if (!state || connection?.readyState !== WebSocket.OPEN) return
  connection.send(JSON.stringify({ type, id, value }))
}
function inspect() {
  const key = instances.get(currentInspector)
  if (!key) return
  const options = {
    online: !!state,
    scene: state?.scene?.name,
    actions: state?.actions.map(({ id, name, mode }) => ({ id, name, mode })),
  }
  const encoded = JSON.stringify(options)
  if (encoded === lastOptions) return
  lastOptions = encoded
  send('sendToPropertyInspector', currentInspector, options, key.action)
}
function render(context) {
  const key = instances.get(context)
  if (!key) return
  const { button, dial } = key.settings
  const press = find(button),
    rotate = find(dial)
  const missing = state ? words[1] : words[0]
  let payload
  if (key.action.endsWith('.dial')) {
    const percent = rotate ? Math.round((100 * (rotate.value - rotate.min)) / (rotate.max - rotate.min)) : 0
    payload = {
      title: rotate?.name || missing,
      value: state?.panic ? words[2] : rotate ? rotate.value + ' ' + rotate.unit : '—',
      indicator: Math.max(0, Math.min(100, percent)),
    }
  } else {
    const label = press?.name || missing
    const line =
      press?.mode === 'ptt'
        ? words[press.active ? 3 : 4]
        : press?.mode === 'toggle'
          ? words[press.active ? 5 : 6]
          : press?.count
            ? (press.step || '–') + '/' + press.count
            : press?.unit
              ? press.value + ' ' + press.unit
              : ''
    payload = {
      state: press?.active ? 1 : 0,
      title: [Array.from(label).slice(0, 10).join(''), state?.panic ? words[2] : line]
        .filter(Boolean)
        .join('\n'),
    }
  }
  const encoded = JSON.stringify(payload)
  if (key.last === encoded) return
  key.last = encoded
  if ('indicator' in payload) send('setFeedback', context, payload)
  else {
    send('setState', context, { state: payload.state })
    send('setTitle', context, { title: payload.title, target: 0 })
  }
}
function refresh() {
  for (const context of instances.keys()) render(context)
  inspect()
}
function connect() {
  clearTimeout(retry)
  const old = connection
  connection = undefined
  old?.close()
  held.clear()
  state = undefined
  refresh()
  if (!settings.token) return
  let socket
  try {
    const host = settings.host || '127.0.0.1'
    if (!/^[a-z0-9.-]+$/i.test(host)) throw Error('invalid host')
    socket = connection = new WebSocket('ws://' + host + ':' + Number(settings.port || 17839))
  } catch {
    return
  }
  socket.onopen = () => {
    if (connection === socket) socket.send(JSON.stringify({ type: 'auth', token: settings.token }))
  }
  socket.onmessage = (e) => {
    if (connection !== socket) return
    let msg
    try {
      msg = JSON.parse(e.data)
    } catch {
      socket.close()
      return
    }
    if (msg.type === 'state' && Array.isArray(msg.actions)) {
      if (msg.panic || (state && state.scene.id !== msg.scene.id)) held.clear()
      state = msg
      for (const [context, id] of held) if (!find(id)) held.delete(context)
      refresh()
    }
    if (msg.type === 'error') for (const ctx of instances.keys()) send('showAlert', ctx)
  }
  socket.onclose = () => {
    if (connection !== socket) return
    state = undefined
    held.clear()
    refresh()
    retry = setTimeout(connect, 2500)
  }
  socket.onerror = () => socket.close()
}
function release(context, kind) {
  const id = held.get(context)
  if (!id) return
  held.delete(context)
  if (![...held.values()].includes(id)) sendAction(id, kind)
}
setInterval(() => {
  for (const id of new Set(held.values())) sendAction(id, 'down')
}, 650)
deck.onopen = () => {
  deck.send(JSON.stringify({ event: arg('registerEvent'), uuid }))
  send('getGlobalSettings', uuid)
}
deck.onmessage = (e) => {
  const { event, context, payload, action } = JSON.parse(e.data)
  if (event === 'didReceiveGlobalSettings') {
    settings = payload.settings
    connect()
  } else if (event === 'willAppear' || event === 'didReceiveSettings') {
    release(context, 'cancel')
    instances.set(context, { action, settings: payload.settings })
    render(context)
    inspect()
  } else if (event === 'willDisappear') {
    release(context, 'cancel')
    instances.delete(context)
  } else if (event === 'propertyInspectorDidAppear' || event === 'sendToPlugin') {
    lastOptions = undefined
    currentInspector = context
    inspect()
  } else if (event === 'propertyInspectorDidDisappear') {
    if (currentInspector === context) currentInspector = undefined
  } else if (event === 'keyUp' || event === 'dialUp') release(context, 'up')
  else if (event === 'keyDown' || event === 'dialDown' || event === 'dialRotate') {
    const rotate = event === 'dialRotate'
    const selected = instances.get(context)?.settings
    const binding = find(rotate ? selected?.dial : selected?.button)
    if (!binding) return send('showAlert', context)
    if (rotate) sendAction(binding.id, 'delta', payload.ticks)
    else if (['press', 'toggle', 'cycle'].includes(binding.mode)) sendAction(binding.id, 'fire')
    else if (!held.has(context)) {
      held.set(context, binding.id)
      sendAction(binding.id, 'down')
    }
  }
}
deck.onclose = () => process.exit(0)
deck.onerror = () => process.exit(1)
