// SPDX-License-Identifier: AGPL-3.0-only
import { useEffect, useState } from 'react'
import { Gamepad2, Keyboard, Radio, X, Plus, Check, Copy, RefreshCw, Eye, EyeOff } from 'lucide-react'
import { tr } from './i18n'
import { native } from './bridge'
import { uid } from './model'
import { notify } from './studio'
import { axes, continuous, inputName, padButtons, validInput, validNetwork, type Shortcut } from './shortcuts'
import { learnShortcut, savePreferences, useShortcutPanel } from './shortcutHost'

export function Inputs({
  binding: b,
  update,
}: {
  binding: Shortcut
  update: (changes: Partial<Shortcut>) => void
}) {
  const { learning, learned, prefs, status } = useShortcutPanel()
  const [tab, select] = useState(b.mode === 'relative' ? 'osc' : b.mode === 'absolute' ? 'pad' : 'key')
  const [slot, setSlot] = useState('*')
  const [buttons, setButtons] = useState<string[]>([])
  const [path, setPath] = useState('/')
  const [pulse, setPulse] = useState(false)
  const [axis, setAxis] = useState('LT')
  const add = (value: string) => {
    learnShortcut()
    if (value && !b.inputs.includes(value)) update({ inputs: [...b.inputs, value] })
  }
  useEffect(() => () => learnShortcut(), [])
  useEffect(() => {
    if (!learned) return
    if (learned.startsWith('key:')) add(learned)
    if (learned.startsWith('pad:')) {
      setSlot(learned[4])
      if (b.mode === 'absolute') setAxis(learned.slice(6))
      else setButtons(learned.slice(6).split('&'))
    }
    if (learned.startsWith('osc:')) {
      setPath(learned.slice(4))
      learnShortcut()
    }
  }, [learned])
  const osc = (pulse ? 'pulse:' : 'osc:') + path.trim()
  const pad =
    'pad:' +
    slot +
    ':' +
    (b.mode === 'absolute' ? axis : padButtons.filter((v) => buttons.includes(v)).join('&'))
  const choose = (button: string) =>
    setButtons(buttons.includes(button) ? buttons.filter((v) => v !== button) : [...buttons, button])
  return (
    <section className="hk-inputs">
      <div className="hk-row">
        <strong>{tr('输入')}</strong>
        <div className="seg">
          {(
            [
              ['key', Keyboard, tr('键盘')],
              ['pad', Gamepad2, tr('手柄')],
              ['osc', Radio, 'OSC'],
            ] as const
          )
            .filter(([key]) => key === 'osc' || (key === 'pad' ? b.mode !== 'relative' : !continuous(b.mode)))
            .map(([key, Icon, label]) => (
              <button
                key={key}
                className={tab === key ? 'active' : ''}
                onClick={() => {
                  learnShortcut()
                  select(key)
                }}
              >
                <Icon size={14} />
                {label}
              </button>
            ))}
        </div>
        <label className="hk-check">
          <input type="checkbox" checked={b.remote} onChange={(e) => update({ remote: e.target.checked })} />
          Stream Deck / WebSocket
        </label>
      </div>
      {tab === 'key' && (
        <div className="hk-row">
          <button
            className={learning ? 'hk-learning' : ''}
            onClick={() => learnShortcut(learning ? undefined : 'key')}
          >
            <Keyboard size={16} />
            {learning ? tr('请按组合键 · Esc 取消') : tr('录入按键')}
          </button>
          <p>{tr('支持后台触发，游戏仍能收到按键。')}</p>
        </div>
      )}
      {tab === 'pad' && (
        <>
          <div className="hk-row">
            <select aria-label={tr('手柄')} value={slot} onChange={(e) => setSlot(e.target.value)}>
              <option value="*">{tr('任意手柄')}</option>
              {[1, 2, 3, 4].map((i) => (
                <option key={i} value={i}>
                  {tr('手柄 {0}', i)}
                  {status?.pads.includes(i) ? ' ●' : ''}
                </option>
              ))}
            </select>
            <button
              disabled={!native}
              className={learning ? 'hk-learning' : ''}
              onClick={() => learnShortcut(learning ? undefined : b.mode === 'absolute' ? 'axis' : 'pad')}
            >
              <Gamepad2 size={16} />
              {learning ? tr('停止录入') : tr('手柄录入')}
            </button>
            {b.mode === 'absolute' ? (
              <select aria-label={tr('模拟轴')} value={axis} onChange={(e) => setAxis(e.target.value)}>
                {axes.map((a) => (
                  <option key={a}>{a}</option>
                ))}
              </select>
            ) : (
              <code>{buttons.join(' + ') || tr('点选组合')}</code>
            )}
            <button className="hk-end" disabled={!validInput(pad, b.mode)} onClick={() => add(pad)}>
              <Plus size={14} />
              {tr('添加输入')}
            </button>
          </div>
          {b.mode !== 'absolute' && (
            <div className="hk-pad">
              {padButtons.map((v) => (
                <button key={v} aria-pressed={buttons.includes(v)} onClick={() => choose(v)}>
                  {v}
                </button>
              ))}
            </div>
          )}
        </>
      )}
      {tab === 'osc' && (
        <div className="hk-row">
          <input
            aria-label={tr('OSC 地址')}
            className="hk-grow"
            maxLength={256}
            value={path}
            onChange={(e) => setPath(e.target.value)}
          />
          {['press', 'cycle', 'toggle'].includes(b.mode) && (
            <select
              aria-label={tr('OSC 触发方式')}
              value={pulse ? 'pulse' : 'osc'}
              onChange={(e) => setPulse(e.target.value === 'pulse')}
            >
              <option value="osc">{tr('按下与松开')}</option>
              <option value="pulse">{tr('每条消息')}</option>
            </select>
          )}
          <button
            disabled={!native || !prefs.network.osc}
            className={learning ? 'hk-learning' : ''}
            onClick={() => learnShortcut(learning ? undefined : 'osc')}
          >
            {learning ? tr('停止录入') : tr('监听地址')}
          </button>
          <button disabled={!validInput(osc, b.mode)} onClick={() => add(osc)}>
            <Plus size={14} />
            {tr('添加输入')}
          </button>
        </div>
      )}
      {((b.remote && !prefs.network.ws) ||
        ((tab === 'osc' || b.inputs.some((i) => i.includes(':/'))) && !prefs.network.osc)) && (
        <p>{tr('请在「外部控制」开启对应服务。')}</p>
      )}
      {b.inputs.length > 0 && (
        <div className="hk-chips">
          {b.inputs.map((input, i) => (
            <button key={input} onClick={() => update({ inputs: b.inputs.filter((_, k) => i !== k) })}>
              {inputName(input)}
              {input.startsWith('pulse:') ? ' · ' + tr('每条消息') : ''}
              <X size={13} />
            </button>
          ))}
        </div>
      )}
    </section>
  )
}

export function NetworkPanel() {
  const { prefs, status } = useShortcutPanel()
  const [net, set] = useState(prefs.network)
  const [visible, show] = useState(false)
  const [copied, copy] = useState(false)
  const [saved, remember] = useState(false)
  const change = (p: Partial<typeof net>) => {
    set({ ...net, ...p })
    remember(false)
    copy(false)
  }
  const ready = validNetwork(net)
  const lan = (net.ws && net.wsLan) || (net.osc && net.oscPeer !== '127.0.0.1')
  return (
    <>
      <div className="hk-body">
        {(['ws', 'osc'] as const).map((key) => {
          const result = status?.[key] ?? 0
          return (
            <section key={key} className="hk-network">
              <div className="hk-row">
                <label className="hk-check">
                  <input
                    type="checkbox"
                    checked={net[key] !== 0}
                    onChange={(e) => change({ [key]: e.target.checked ? (key === 'ws' ? 17839 : 9000) : 0 })}
                  />
                  <strong>{key === 'ws' ? 'WebSocket · Stream Deck' : 'OSC · UDP'}</strong>
                </label>
                <span className={'hk-end ' + (result < 0 ? 'red' : result > 0 ? 'hk-on' : '')}>
                  {result < 0
                    ? tr('监听失败 · 错误 {0}', -result)
                    : result > 0
                      ? tr('正在监听 {0}', result) +
                        (key === 'ws' ? tr(' · {0} 个连接', status?.clients ?? 0) : '')
                      : tr('未监听')}
                </span>
              </div>
              <p>
                {key === 'ws'
                  ? tr('选择已允许外部调用的动作，按键和旋钮会跟随 Kotoa 的状态。')
                  : tr('使用自定义地址接收按键、推子和旋钮消息。按住时每秒重发一次，超时两秒自动释放。')}
              </p>
              {!!net[key] && (
                <>
                  <div className="hk-row">
                    <label>
                      {tr('端口')}
                      <input
                        type="number"
                        min={1024}
                        max={65535}
                        value={net[key] === -1 ? '' : net[key]}
                        onChange={(e) => change({ [key]: +e.target.value || -1 })}
                      />
                    </label>
                    {key === 'ws' ? (
                      <label className="hk-check">
                        <input
                          type="checkbox"
                          checked={net.wsLan}
                          onChange={(e) => change({ wsLan: e.target.checked })}
                        />
                        {tr('允许局域网访问')}
                      </label>
                    ) : (
                      <label>
                        {tr('允许的发送端 IPv4')}
                        <input value={net.oscPeer} onChange={(e) => change({ oscPeer: e.target.value })} />
                      </label>
                    )}
                  </div>
                  {key === 'ws' && (
                    <div className="hk-row">
                      <label className="hk-grow">
                        {tr('访问令牌')}
                        <input
                          className="hk-grow"
                          readOnly
                          type={visible ? 'text' : 'password'}
                          value={net.token}
                        />
                      </label>
                      <button
                        className="icon"
                        aria-label={tr('显示或隐藏令牌')}
                        onClick={() => show(!visible)}
                      >
                        {visible ? <EyeOff size={16} /> : <Eye size={16} />}
                      </button>
                      <button
                        onClick={async () => {
                          try {
                            await navigator.clipboard.writeText(net.token)
                            copy(true)
                          } catch {
                            notify(tr('复制失败，请手动复制'), true)
                          }
                        }}
                      >
                        {copied ? <Check size={14} /> : <Copy size={14} />}
                        {copied ? tr('已复制') : tr('复制')}
                      </button>
                      <button onClick={() => change({ token: uid() })}>
                        <RefreshCw size={14} />
                        {tr('重新生成')}
                      </button>
                    </div>
                  )}
                </>
              )}
            </section>
          )
        })}
        {!!lan && (
          <p className="hk-warning">
            {tr('仅在可信局域网使用。传输未加密，OSC 只按来源 IP 过滤。请勿转发到公网。')}
          </p>
        )}
        {!!status?.dropped && <p className="red">{tr('已丢弃 {0} 条无效或超限消息', status.dropped)}</p>}
      </div>
      <div className="hk-footer">
        <p>
          {!ready
            ? tr('请输入有效 IPv4 和 1024–65535 的端口')
            : !native
              ? tr('外部控制需要 Windows 客户端')
              : saved
                ? tr('已保存')
                : ''}
        </p>
        <button
          className="primary"
          disabled={!ready}
          onClick={() => remember(savePreferences({ ...prefs, network: net }))}
        >
          {tr('保存设置')}
        </button>
      </div>
    </>
  )
}
