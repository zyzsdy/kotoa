import { tr, hostText } from './i18n'
import { iconHint } from './Tooltip'
import { useEffect, useRef, useState, type CSSProperties } from 'react'
import {
  AudioLines,
  ChevronDown,
  CircleDot,
  Link2,
  Mic2,
  Music2,
  Radio,
  Headphones,
  AppWindow,
  Monitor,
  PinIcon,
  Volume2,
  VolumeX,
} from 'lucide-react'
import { mini as floatingBar, native, send, subscribeMeters } from './bridge'
import { channelModes, modeDescription, modeName } from './builtins'
import {
  adjust,
  close,
  confirmAction,
  focus,
  locked,
  menu,
  patch,
  promptText,
  read,
  select,
  shortcutMenu,
  toggleTrace,
  updateNode,
  useStudio,
} from './studio'
import {
  nameOf,
  dbText,
  deviceLabel,
  disabledReason,
  exclusivePeriod,
  isVirtual,
  isObs,
  isPhysical,
  isProcess,
  layoutText,
  nodeOf,
  refs,
  type Track,
  type Device,
} from './model'

export const tint = (color: string) =>
  ({ '--accent': 'light-dark(color-mix(in srgb,' + color + ' 64%, #002644),' + color + ')' }) as CSSProperties
export function Logo() {
  return (
    <div className="logo">
      <span>
        <AudioLines size={20} strokeWidth={1.8} />
      </span>
      Kotoa
    </div>
  )
}
export function NodeIcon({ node: n, size = 18 }: { node: Track; size?: number }) {
  const Icon =
    n.kind === 'mixer'
      ? AudioLines
      : isObs(n.device)
        ? Monitor
        : isProcess(n.device)
          ? n.id === 'return'
            ? Radio
            : AppWindow
          : n.device === 'play:2'
            ? Radio
            : n.device.startsWith('play:')
              ? Music2
              : n.kind === 'source'
                ? Mic2
                : n.device.startsWith('mic:')
                  ? Radio
                  : Headphones
  return <Icon size={size} strokeWidth={2.1} />
}
export function Name({ node: n }: { node: Track }) {
  return (
    <strong
      className="node-name"
      data-hint={nameOf(n) + tr(' · 双击重命名')}
      onDoubleClick={(e) => {
        e.stopPropagation()
        rename(n)
      }}
    >
      {nameOf(n)}
    </strong>
  )
}
export function rename(n: Track) {
  if (locked(read())) return
  promptText(tr('重命名'), nameOf(n), (name) => updateNode(n.id, { name, preset: false }))
}
export function Pin({ node: n, full = false }: { node: Track; full?: boolean }) {
  const active = n.pinned
  return (
    <button
      className={'pin ' + (active ? 'on' : '')}
      aria-label={active ? tr('取消固定') : tr('固定至直播控台')}
      data-hint={active ? tr('从直播控台取消固定') : tr('固定至直播控台')}
      aria-pressed={active}
      disabled={locked(read())}
      onClick={() => updateNode(n.id, { pinned: !active })}
    >
      <PinIcon size={13} fill={active ? 'currentColor' : 'none'} />
      {full && (active ? tr('已固定') : tr('未固定'))}
    </button>
  )
}

const pct = (v: number) => Math.min(100, Math.max(0, ((v + 60) * 100) / 60))
const meterTicks = [-6, -12, -24, -48]

// Keep the pre-routing inputs visible even when a channel is being copied.
// The card meter continues to show the resulting signal sent downstream.
export function InputPeaks({ node }: { node: Track }) {
  const rows = useRef<HTMLDivElement>(null)
  useEffect(() => {
    const bars = rows.current!.querySelectorAll<HTMLElement>('.meter-bar')
    const labels = Array.from(rows.current!.querySelectorAll('.input-side code'))
    const peak = [-120, -120],
      hold = [0, 0]
    return subscribeMeters(node.id, (frame) => {
      const now = performance.now()
      for (const c of [0, 1]) {
        const db = c === 0 ? frame[7] : frame[8]
        if (db === undefined) continue
        if (db >= peak[c] || now >= hold[c]) {
          peak[c] = db
          hold[c] = now + 750
          labels[c].textContent = db <= -120 ? '−∞' : db.toFixed(1)
        }
        bars[c].style.setProperty('--v', pct(db) + '%')
        bars[c].style.setProperty('--peak', pct(peak[c]) + '%')
      }
    })
  }, [node.id])
  return (
    <div className="input-peaks" ref={rows}>
      <div className="setting">
        {tr('声道处理前的输入')}
        <code>dBFS</code>
      </div>
      {['L', 'R'].map((side) => (
        <div className="input-side" key={side}>
          <b>{side}</b>
          <div className="meter horizontal">
            <span className="meter-bar">
              <i />
              <b />
            </span>
          </div>
          <code>—</code>
        </div>
      ))}
    </div>
  )
}

export function Meter({
  node,
  horizontal = false,
  scale = false,
  split = false,
}: {
  node: Track
  horizontal?: boolean
  scale?: boolean
  split?: boolean
}) {
  const el = useRef<HTMLButtonElement>(null)
  const [clipped, setClipped] = useState(false)
  const miniMeter = node.kind === 'mixer' && !scale && !floatingBar
  const count = horizontal ? (split ? 2 : 1) : node.bypass || node.pan ? 2 : node.channels
  useEffect(() => {
    const bars = el.current!.querySelectorAll<HTMLElement>('.meter-bar')
    const peak = [-120, -120],
      hold = [0, 0],
      current = [-120, -120]
    let last = performance.now()
    let clip: boolean | undefined
    return subscribeMeters(node.id, (frame) => {
      const now = performance.now(),
        delta = Math.min(200, now - last) / 1000
      last = now
      // The engine latches even single-sample clips until it receives clearClip.
      if (clip !== frame[3]) {
        clip = frame[3]
        setClipped(clip)
      }
      for (let i = 0; i < bars.length; i++) {
        const level = count === 1 ? Math.max(frame[1], frame[2]) : i === 0 ? frame[1] : frame[2]
        current[i] = Math.max(level, current[i] - delta * 62)
        if (level >= peak[i]) {
          peak[i] = level
          hold[i] = now + 1200
        }
        if (now > hold[i]) peak[i] = Math.max(level, peak[i] - delta * 30)
        bars[i].style.setProperty('--v', pct(current[i]) + '%')
        bars[i].style.setProperty('--peak', pct(peak[i]) + '%')
      }
    })
  }, [node.id, count, horizontal])
  return (
    <button
      className={[
        'meter',
        horizontal && 'horizontal',
        split && 'split',
        scale && 'scaled',
        clipped && 'clipped',
      ]
        .filter(Boolean)
        .join(' ')}
      ref={el}
      aria-label={nameOf(node) + (clipped ? tr(' 已削波，点击重置指示灯') : tr(' 电平，点击清除削波'))}
      data-hint={
        node.kind === 'mixer' || clipped
          ? tr('点击清除')
          : (split ? tr('上方为左声道，下方为右声道') + '\n' : '') + tr('峰值保持 1.2 秒 · 点击清除削波')
      }
      onClick={() => send('clearClip', { id: node.id })}
    >
      {Array.from({ length: count }, (_, i) => (
        <span className="meter-bar" key={i}>
          {miniMeter &&
            meterTicks.map((db) => (
              <span
                className="meter-tick"
                aria-hidden="true"
                key={db}
                style={{ [horizontal ? 'left' : 'bottom']: pct(db) + '%' }}
              />
            ))}
          <i />
          <b />
        </span>
      ))}
      {scale && (
        <span className="meter-scale" aria-hidden="true">
          {meterTicks.map((db) => (
            <small key={db} style={{ [horizontal ? 'left' : 'bottom']: pct(db) + '%' }}>
              {db}
            </small>
          ))}
        </span>
      )}
      {(scale || floatingBar) && (
        <span className="clip-light" aria-hidden="true">
          {!horizontal && 'CLIP'}
        </span>
      )}
    </button>
  )
}

// Some hosts turn Shift+wheel into a horizontal wheel event.
export const wheelDirection = (e: Pick<WheelEvent, 'deltaX' | 'deltaY' | 'shiftKey'>) =>
  -Math.sign(e.deltaY || (e.shiftKey ? e.deltaX : 0))
const fineFaderStep = 0.1
export const faderStep = (shift: boolean) => (shift ? fineFaderStep : 1)

// +12 → 0 occupies the top quarter of the travel. Reserve most of the
// remaining space for precise adjustments in the usual broadcast range.
const fromDb = (db: number) => (db < -24 ? ((db + 60) * 0.2) / 36 : 0.2 + ((db + 24) * 0.8) / 36)
const toDb = (t: number) => (t < 0.2 ? (t * 36) / 0.2 - 60 : ((t - 0.2) * 36) / 0.8 - 24)
export function Fader({
  node: n,
  horizontal = false,
  large = false,
}: {
  node: Track
  horizontal?: boolean
  large?: boolean
}) {
  const start = useRef<
    { key: string; rect: DOMRect; origin: number; db: number; fine: boolean; last: number } | undefined
  >(undefined)
  const slider = useRef<HTMLDivElement>(null)
  useEffect(() => {
    const el = slider.current!
    const wheel = (e: WheelEvent) => {
      e.preventDefault()
      e.stopPropagation()
      const node = nodeOf(read().scene, n.id)
      const direction = wheelDirection(e)
      if (node && direction) adjust(n.id, node.db + direction * faderStep(e.shiftKey))
    }
    el.addEventListener('wheel', wheel, { passive: false })
    return () => el.removeEventListener('wheel', wheel)
  }, [n.id])
  const move = (x: number, y: number, fine: boolean) => {
    const drag = start.current
    if (!drag) return
    const { rect, key } = drag
    const at = horizontal ? x : -y
    if (drag.fine !== fine) {
      drag.origin = drag.last
      drag.db = nodeOf(read().scene, n.id)?.db ?? n.db
      drag.fine = fine
    }
    drag.last = at
    // Use pointer travel in CSS pixels for fine mode, regardless of canvas zoom.
    const pixels = at - drag.origin
    const t = fromDb(drag.db) + pixels / (horizontal ? rect.width : rect.height)
    adjust(n.id, fine ? drag.db + Math.trunc(pixels) * fineFaderStep : toDb(Math.min(1, Math.max(0, t))), key)
  }
  return (
    <div
      ref={slider}
      tabIndex={0}
      role="slider"
      aria-orientation={horizontal ? 'horizontal' : 'vertical'}
      aria-label={nameOf(n) + tr(' 输出增益')}
      aria-valuemin={-60}
      aria-valuemax={12}
      aria-valuenow={n.db}
      aria-valuetext={dbText(n.db)}
      onContextMenu={shortcutMenu({ node: n.id, key: 'db' })}
      data-hint={tr('输出增益')}
      data-hint-value={dbText(n.db)}
      data-hint-detail={tr('双击归零 · 滚轮调节 · 按住 Shift 微调 0.1 dB')}
      className={'fader ' + (horizontal ? 'horizontal ' : '') + (large ? 'large' : '')}
      style={{ '--gain': fromDb(n.db) * 100 + '%' } as CSSProperties}
      onPointerDown={(e) => {
        if (e.button !== 0) return
        const rect = e.currentTarget.querySelector('span')!.getBoundingClientRect()
        const grabbed = (e.target as Element).closest('b')
        const last = horizontal ? e.clientX : -e.clientY
        const relative = grabbed || e.shiftKey
        start.current = {
          key: crypto.randomUUID(),
          rect,
          last,
          fine: e.shiftKey,
          origin: relative ? last : horizontal ? rect.left : -rect.bottom,
          db: relative ? n.db : -60,
        }
        e.currentTarget.setPointerCapture(e.pointerId)
        if (!relative) move(e.clientX, e.clientY, false)
      }}
      onPointerMove={(e) => {
        if (start.current) move(e.clientX, e.clientY, e.shiftKey)
      }}
      onLostPointerCapture={() => {
        start.current = undefined
      }}
      onDoubleClick={() => adjust(n.id, 0)}
      onKeyDown={(e) => {
        const delta = faderStep(e.shiftKey)
        if (['ArrowUp', 'ArrowRight', 'ArrowLeft', 'ArrowDown', 'Home', 'End', '0'].includes(e.key)) {
          e.preventDefault()
          adjust(
            n.id,
            e.key === 'Home'
              ? -60
              : e.key === 'End'
                ? 12
                : e.key === '0'
                  ? 0
                  : n.db + (['ArrowUp', 'ArrowRight'].includes(e.key) ? delta : -delta),
          )
        }
      }}
    >
      <span>
        <i />
        <b />
      </span>
    </div>
  )
}
export function MuteSolo({ node: n }: { node: Track }) {
  const toggle = (action: 'mute' | 'solo') =>
    floatingBar ? send('miniAction', { action, id: n.id }) : updateNode(n.id, { [action]: !n[action] })
  return (
    <div className="mute-solo">
      <button
        {...iconHint(nameOf(n) + (n.mute ? tr(' 取消静音') : tr(' 静音')))}
        data-hint-detail={tr('仅影响推子后连线')}
        aria-pressed={n.mute}
        onContextMenu={shortcutMenu({ node: n.id, key: 'mute' })}
        className={'mute' + (n.mute ? ' active' : '')}
        onClick={() => toggle('mute')}
      >
        M
      </button>
      <button
        {...iconHint(nameOf(n) + ' ' + (n.solo ? tr('取消独奏') : tr('独奏')))}
        data-hint-detail={tr('可同时独奏多路，影响所有输出，包括直播和会议。')}
        aria-pressed={!!n.solo}
        onContextMenu={shortcutMenu({ node: n.id, key: 'solo' })}
        className={'solo' + (n.solo ? ' active' : '')}
        onClick={() => toggle('solo')}
      >
        S
      </button>
    </div>
  )
}
export function Gain({ node: n }: { node: Track }) {
  return (
    <button
      className="db"
      data-hint={tr('输出增益')}
      data-hint-value={dbText(n.db)}
      data-hint-detail={tr('双击归零')}
      onDoubleClick={() => adjust(n.id, 0)}
    >
      {n.bypass && !n.compact ? tr('直通') : dbText(n.db)}
    </button>
  )
}
export function Format({ node: n }: { node: Track }) {
  return (
    <button
      className="format"
      {...iconHint(layoutText(n.channels) + ' · ' + tr('在检查器设置音频格式'))}
      onClick={() => select([n.id])}
    >
      {n.channels === 2 ? 'S' : 'M'}
    </button>
  )
}

export function DeviceActions({ node: n }: { node: Track }) {
  const s = useStudio()
  const delay = s.latency[n.id]
  return (
    <div className="device-actions">
      <button
        className={'trace-button ' + (s.trace === n.id ? 'active' : '')}
        onClick={() => toggleTrace(n.id)}
      >
        <CircleDot size={12} />
        {s.trace === n.id ? tr('退出溯源') : tr('逆向溯源')}
      </button>
      <span data-hint={tr('引擎内路径延迟，不含设备缓冲')}>
        {delay !== undefined ? delay.toFixed(1) + ' ms' : '— ms'}
      </span>
    </div>
  )
}
export function guardState(s: ReturnType<typeof read>, n: Track) {
  if (disabledReason(s.scene, n.device)) return 'disabled'
  const device = s.devices.find((d) => d.id === n.device)
  return native ? (device?.state ?? (n.device.startsWith('unbound:') ? 'unbound' : 'offline')) : 'online'
}
export function Resume({ device: d }: { device: Device }) {
  const s = useStudio()
  const ms = exclusivePeriod(s.scene, d.id)
  const start = () => {
    if (ms !== undefined)
      confirmAction(
        tr('独占使用「{0}」？', d.name),
        d.kind === 'source'
          ? tr('其他应用将无法同时采集此设备。已确认的连接会随场景恢复。')
          : tr('其他应用和系统提示音可能无法从此设备播放。请先调低监听音量。已确认的连接会随场景恢复。'),
        tr('确认独占'),
        () => send('resume', { id: d.id, sceneId: s.scene.id, exclusiveMs: ms }),
      )
    else if (s.scene.backend === 'banana' && isVirtual(d.id) && !s.bananaConnected)
      confirmAction(
        tr('连接 Voicemeeter Banana？'),
        tr(
          '将自动启动或连接 Banana 并接管 B1、B2。未确认的虚拟麦克风保持静音。断开 Banana 后，Banana 将恢复自身路由。',
        ),
        tr('连接 Banana'),
        () => send('resume', { id: d.id }),
      )
    else send('resume', { id: d.id })
  }
  return (
    <button
      className="resume"
      data-hint={hostText(d.detail || '') || tr('只恢复此设备的所有引用')}
      disabled={d.detail === '连接中' || (ms !== undefined && d.exclusiveAvailable === false)}
      onClick={start}
    >
      {d.detail === '连接中'
        ? tr('连接中')
        : ms !== undefined
          ? tr('独占连接')
          : d.detail?.includes('失败')
            ? tr('重试连接')
            : d.kind === 'source'
              ? tr('确认采集')
              : isObs(d.id)
                ? tr('确认发送')
                : tr('确认恢复发声')}
    </button>
  )
}
function clientChannels(d?: Device) {
  if (!d || d.state === 'offline') return
  if (d.active && d.streamChannels) return d.streamChannels
  if (d.channels) return Math.min(d.channels, 2)
}
export function DeviceChannels({ node: n, device: d }: { node: Track; device?: Device }) {
  const labels = channelLabels(d)
  return (
    <div className="device-channels" role="group" aria-label={nameOf(n) + ' ' + tr('声道模式')}>
      {channelModes.map((mode) => (
        <button
          key={mode}
          data-mode={mode}
          {...iconHint(modeDescription(mode))}
          aria-pressed={n.channelMode === mode}
          onClick={() => {
            if (n.channelMode !== mode) updateNode(n.id, { channelMode: mode })
          }}
        >
          {labels[mode]}
        </button>
      ))}
    </div>
  )
}
export function channelLabels(d?: Device) {
  const channels = clientChannels(d)
  return {
    auto: modeName('auto') + (channels ? ' ' + channels + 'ch' : ''),
    sum: modeName('sum'),
    left: 'L→LR',
    right: 'R→LR',
  }
}

function ChannelPicker({ node: n, device }: { node: Track; device?: Device }) {
  const m = useStudio().menu
  const open = m?.kind === 'channels' && m.node === n.id
  const value = channelLabels(device)[n.channelMode]
  return (
    <button
      className="channel-picker"
      data-mode={n.channelMode}
      data-hint={modeDescription(n.channelMode)}
      aria-label={nameOf(n) + ' ' + tr('声道模式') + ' · ' + value}
      aria-haspopup="menu"
      aria-expanded={open}
      aria-controls={open ? 'channel-options' : undefined}
      onClick={(e) =>
        open ? close() : menu({ kind: 'channels', node: n.id, trigger: e.currentTarget }, e.currentTarget)
      }
    >
      {value}
      <ChevronDown size={11} />
    </button>
  )
}

export function EndpointCard({ node: n }: { node: Track }) {
  const s = useStudio()
  const d = s.devices.find((it) => it.id === n.device)
  const status = guardState(s, n),
    list = refs(s.scene, n)
  const source = n.kind === 'source'
  const controls = s.scene.shortcuts
    ?.filter((b) => b.enabled)
    .flatMap((b) => b.steps.flat())
    .filter((t) => t.node === n.id)
  const showMute = n.mute || controls?.some((t) => t.key === 'mute')
  const showGain = n.db !== 0 || controls?.some((t) => t.key === 'db')
  const label = deviceLabel(n, d)
  const subtitle =
    native && isObs(n.device) && status === 'online'
      ? (d?.listening ? tr('已连接 · ') : tr('等待 OBS · ')) + d?.name
      : label
  const connectionLabel = !native ? tr('离线预览') : d?.active ? tr('音频流已打开') : tr('已连接')
  return (
    <>
      {source && <span className="stripe" />}
      <div className="device-heading">
        {source && (
          <span className="device-symbol">
            <NodeIcon node={n} />
          </span>
        )}
        <div className="device-text">
          <div className="device-title">
            <Name node={n} />
            {showMute && (
              <button
                className={'mute endpoint-mute' + (n.mute ? ' active' : '')}
                aria-pressed={n.mute}
                onContextMenu={shortcutMenu({ node: n.id, key: 'mute' })}
                {...iconHint(nameOf(n) + (n.mute ? tr(' 取消静音') : tr(' 静音')))}
                onClick={() => updateNode(n.id, { mute: !n.mute })}
              >
                {n.mute ? <VolumeX size={13} /> : <Volume2 size={13} />}
              </button>
            )}
            {list.length > 1 && (
              <button
                className="references"
                onClick={() => focus(list[(list.indexOf(n) + 1) % list.length].id)}
              >
                <Link2 size={11} />
                {isPhysical(n.device) ? '×' : tr('引用 ×')}
                {list.length}
              </button>
            )}
            {isPhysical(n.device) && <ChannelPicker node={n} device={d} />}
          </div>
          <div className="sub" data-hint={label}>
            {showGain && (
              <button
                className="endpoint-gain"
                {...iconHint(tr('双击归零'))}
                onContextMenu={shortcutMenu({ node: n.id, key: 'db' })}
                onDoubleClick={() => adjust(n.id, 0)}
              >
                {dbText(n.db)}
              </button>
            )}
            {subtitle}
          </div>
        </div>
        {!source && status !== 'online' && (
          <button
            className="icon trace-icon"
            {...iconHint(s.trace === n.id ? tr('退出溯源') : tr('逆向溯源'))}
            onClick={() => toggleTrace(n.id)}
          >
            <CircleDot size={16} />
          </button>
        )}
      </div>
      {status === 'online' ? (
        <>
          <div className="device-level">
            {source && (
              <span className="device-state">
                <i className={native ? 'led' : 'led off'} />
                {connectionLabel}
              </span>
            )}
            <Meter node={n} horizontal split={isPhysical(n.device) && clientChannels(d) === 2} />
          </div>
          {!source && <DeviceActions node={n} />}
        </>
      ) : (
        <div className={'device-fault ' + status}>
          <span data-hint={disabledReason(s.scene, n.device) || hostText(d?.detail || '')}>
            {status === 'disabled'
              ? tr('已关闭')
              : status === 'guarded'
                ? d?.detail?.includes('失败')
                  ? tr('打开失败')
                  : hostText(d?.detail || '') || tr('安全静音中')
                : status === 'unbound'
                  ? isProcess(n.device)
                    ? tr('未选择应用')
                    : tr('未选择设备')
                  : isProcess(n.device)
                    ? tr('应用已退出')
                    : isVirtual(n.device)
                      ? tr('端点不可用')
                      : tr('设备已断开')}
          </span>
          {status === 'guarded' && d ? (
            <Resume device={d} />
          ) : status === 'disabled' ? (
            <button onClick={(e) => menu({ kind: 'connections' }, e.currentTarget)}>{tr('音频连接')}</button>
          ) : (
            <button onClick={() => select([n.id])}>
              {isProcess(n.device) ? tr('选择应用') : tr('选择设备')}
            </button>
          )}
        </div>
      )}
    </>
  )
}

export function openEffect(n: Track, id: string, el: HTMLElement) {
  const p = n.slots.find((f) => f.id === id)!
  if (read().faults[p.id] && !p.params) {
    select([n.id])
    return
  }
  if (p.type.startsWith('vst:') && native) {
    send('editor', { id })
    patch({ menu: undefined })
  } else menu({ kind: 'settings', node: n.id, slot: id }, el)
}
