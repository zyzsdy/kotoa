// SPDX-License-Identifier: AGPL-3.0-only
function connectElgatoStreamDeckSocket(port, uuid, registerEvent, info, actionInfo) {
  const byId = (id) => document.getElementById(id)
  const { action, payload } = JSON.parse(actionInfo)
  const config = payload.settings
  const lang = JSON.parse(info).application.language
  const text = lang.startsWith('zh')
    ? [
        '旋转',
        '按下',
        '主机',
        '端口',
        '访问令牌',
        '连接',
        '未连接',
        '未绑定',
        '在 Kotoa → 全局设置 → 快捷键 → 外部控制中打开 WebSocket，复制令牌。勾选允许使用 Stream Deck 的动作。旋转需选择「旋钮增减」。连接设置由所有按键共用。',
      ]
    : lang.startsWith('ja')
      ? [
          '回転',
          '押下',
          'ホスト',
          'ポート',
          'トークン',
          '接続',
          '未接続',
          '未割当',
          'Kotoa の全体設定 → ショートカット → 外部コントロールで WebSocket を有効にしてトークンをコピーします。各操作で Stream Deck を許可し、回転には相対値を選びます。接続設定は全キー共通です。',
        ]
      : [
          'Rotate',
          'Press',
          'Host',
          'Port',
          'Token',
          'Connect',
          'Offline',
          'Unassigned',
          'In Kotoa, enable WebSocket under Settings → Shortcuts → External control. Copy the token and enable Stream Deck on the shortcuts you need. Use Relative steps for rotation. Connection settings apply to all keys.',
        ]
  document.querySelectorAll('label span').forEach((label, i) => (label.textContent = text[i]))
  byId('connect').textContent = text[5]
  byId('state').textContent = text[6]
  byId('help').textContent = text[8]
  byId('rotation').hidden = !action.endsWith('.dial')
  const socket = new WebSocket('ws://127.0.0.1:' + port)
  const send = (event, payload) => socket.send(JSON.stringify({ event, action, context: uuid, payload }))
  socket.onopen = () => {
    socket.send(JSON.stringify({ event: registerEvent, uuid }))
    send('getGlobalSettings')
    send('sendToPlugin', { list: true })
  }
  socket.onmessage = (e) => {
    const { event, payload } = JSON.parse(e.data)
    if (event === 'didReceiveGlobalSettings') {
      for (const key of ['host', 'port', 'token'])
        if (payload.settings[key]) byId(key).value = payload.settings[key]
    }
    if (event === 'sendToPropertyInspector') {
      byId('state').textContent = payload.online ? payload.scene : text[6]
      for (const key of ['dial', 'button']) {
        const select = byId(key)
        select.replaceChildren(new Option(text[7], ''))
        for (const item of payload.actions || []) {
          if (key === 'dial' ? item.mode !== 'relative' : ['absolute', 'relative'].includes(item.mode))
            continue
          select.add(new Option(item.name, item.id))
        }
        if (config[key] && ![...select.options].some((opt) => opt.value === config[key]))
          select.add(new Option('— ' + config[key].slice(0, 8), config[key]))
        select.value = config[key] || ''
      }
    }
  }
  for (const key of ['button', 'dial'])
    byId(key).onchange = (e) => {
      config[key] = e.target.value
      send('setSettings', config)
    }
  byId('connect').onclick = () => {
    if (!byId('port').reportValidity()) return
    send('setGlobalSettings', {
      host: byId('host').value.trim(),
      port: Number(byId('port').value),
      token: byId('token').value.trim(),
    })
  }
}
