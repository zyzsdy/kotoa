import { tr } from './i18n'
import { iconHint } from './Tooltip'
import { useEffect, useRef, useState, type PointerEvent as ReactPointerEvent, type ReactNode } from 'react'
import {
  AppWindow,
  ArrowDownLeft,
  ArrowRight,
  GripHorizontal,
  GripVertical,
  Maximize2,
  Pin,
} from 'lucide-react'
import { mini, send, subscribeMeters } from './bridge'
import { orderedMixers } from './geometry'
import {
  nameOf,
  miniMixerIds,
  nodeOf,
  dbText,
  disabledReason,
  localFault,
  outgoing,
  sendOpen,
  soloRoutes,
  trace,
  type Track,
} from './model'
import { Fader, faderStep, Gain, guardState, Meter, MuteSolo, Resume, tint, wheelDirection } from './Controls'
import { bypass, moveLiveMixer, patch, toggleTrace, useStudio } from './studio'
import { MixerSwitch } from './Stereo'
import { Loudness, MiniLoudness } from './Loudness'

function LiveCard({
  n,
  destinations,
  isolated,
  children,
}: {
  n: Track
  destinations: string[]
  isolated: boolean
  children: ReactNode
}) {
  const s = useStudio()
  const [gr, setGr] = useState(0)
  const last = useRef(0)
  useEffect(
    () =>
      subscribeMeters(n.id, (frame) => {
        if (performance.now() - last.current > 120) {
          setGr(Math.round(frame[4]))
          last.current = performance.now()
        }
      }),
    [n.id],
  )
  const failed = n.slots.filter((p) => s.faults[p.id] || localFault(p, n))
  const enabled = n.slots.filter((p) => !p.bypass && !failed.includes(p))
  const duck =
    !n.bypass &&
    gr <= -1 &&
    s.scene.wires.some(
      (w) => w.plugin && w.to === n.id && enabled.some((p) => p.id === w.plugin) && sendOpen(s.scene, w),
    )
  const label = destinations.join(' · ')
  const status = n.bypass
    ? tr('混音器直通')
    : failed.length
      ? failed.length + tr(' 个异常槽位已旁通')
      : duck
        ? tr('侧链压低中 (') + gr + ' dB)'
        : !n.slots.length
          ? tr('无效果器')
          : !enabled.length
            ? tr('插件已旁通')
            : enabled.length === 1
              ? nameOf(enabled[0])
              : enabled.length + tr(' 个插件生效')
  return (
    <div
      style={tint(n.color)}
      data-solo-excluded={isolated || undefined}
      className={'live-card ' + (n.mute ? 'muted ' : '') + (n.bypass ? 'direct' : '')}
    >
      <span className="stripe" />
      <div className="live-name">
        <MixerSwitch node={n} />
        {children}
      </div>
      <div className="goes" data-hint={label}>
        <ArrowRight size={12} />
        <span>
          {label ||
            (!outgoing(s.scene, n.id).length
              ? tr('未接出')
              : outgoing(s.scene, n.id).every((w) => w.plugin)
                ? tr('仅侧链控制')
                : tr('未到达目的地'))}
        </span>
      </div>
      <button
        className={'chain-status ' + (duck ? 'duck' : '')}
        data-hint={tr('旁通或启用整条插件链')}
        disabled={!n.slots.length || n.bypass}
        onClick={() => bypass(n.id)}
      >
        <i className={'led ' + (!enabled.length || n.bypass ? 'off' : '')} />
        {status}
      </button>
      <div className="live-fader">
        <Fader node={n} large />
        <Meter node={n} scale />
      </div>
      <Gain node={n} />
      <MuteSolo node={n} />
    </div>
  )
}

// Only move the card elements during the preview. A drop publishes one scene edit.
function useMixerDrag(pinned: Track[], sceneId: string) {
  const cancel = useRef<(() => void) | null>(null)
  useEffect(() => () => cancel.current?.(), [sceneId])
  return (e: ReactPointerEvent<HTMLButtonElement>, from: number) => {
    if (e.button !== 0 || !e.isPrimary || cancel.current || pinned.length < 2) return
    const grip: HTMLButtonElement = e.currentTarget
    const row = grip.closest<HTMLElement>('.live-row')!
    const cards = Array.from(row.querySelectorAll<HTMLElement>('.live-card'))
    const pitch = cards[1].getBoundingClientRect().left - cards[0].getBoundingClientRect().left
    const { left, right } = row.getBoundingClientRect()
    const origin = e.clientX + row.scrollLeft
    const { pointerId } = e
    let x = e.clientX
    let to = from
    let frame = 0
    let lastScroll = 0
    let dragging = false
    const preview = () => {
      const dx = Math.max(
        -from * pitch,
        Math.min((cards.length - 1 - from) * pitch, x + row.scrollLeft - origin),
      )
      cards[from].style.translate = dx + 'px'
      const next = from + Math.round(dx / pitch)
      if (next === to) return
      to = next
      cards.forEach((card, i) => {
        if (i === from) return
        const shift = i >= Math.min(from, to) && i <= Math.max(from, to)
        card.style.translate = shift ? Math.sign(from - to) * pitch + 'px' : ''
      })
    }
    const scroll = (now: number) => {
      frame = 0
      const edge = Math.min(0, x - left - 40) + Math.max(0, x - right + 40)
      if (!edge) return
      const before = row.scrollLeft
      const elapsed = lastScroll ? Math.min(40, now - lastScroll) : 16
      lastScroll = now
      row.scrollLeft += Math.max(-1, Math.min(1, edge / 40)) * elapsed
      if (row.scrollLeft !== before) {
        preview()
        frame = requestAnimationFrame(scroll)
      }
    }
    const controller = new AbortController()
    const options = { signal: controller.signal }
    const finish = () => {
      controller.abort()
      cancelAnimationFrame(frame)
      cancel.current = null
      row.classList.remove('reordering')
      cards[from].classList.remove('dragging')
      cards.forEach((card) => (card.style.translate = ''))
      if (grip.hasPointerCapture(pointerId)) grip.releasePointerCapture(pointerId)
    }
    cancel.current = finish
    grip.setPointerCapture(pointerId)
    grip.addEventListener(
      'pointermove',
      (event) => {
        if (event.pointerId !== pointerId) return
        if (!dragging) {
          if (Math.abs(event.clientX - x) < 4) return
          dragging = true
          row.classList.add('reordering')
          cards[from].classList.add('dragging')
        }
        x = event.clientX
        preview()
        if (!frame) {
          lastScroll = 0
          frame = requestAnimationFrame(scroll)
        }
      },
      options,
    )
    grip.addEventListener(
      'pointerup',
      (event) => {
        if (event.pointerId !== pointerId) return
        finish()
        moveLiveMixer(pinned[from].id, pinned[to].id)
      },
      options,
    )
    grip.addEventListener('pointercancel', finish, options)
    grip.addEventListener('lostpointercapture', finish, options)
    window.addEventListener('blur', finish, options)
    window.addEventListener('resize', finish, options)
    window.addEventListener(
      'keydown',
      (event) => {
        if (
          event.key === 'Escape' ||
          event.key.startsWith('Arrow') ||
          (event.ctrlKey && ['z', 'y'].includes(event.key.toLowerCase()))
        ) {
          event.preventDefault()
          event.stopPropagation()
          if (event.key === 'Escape') finish()
        }
      },
      { ...options, capture: true },
    )
  }
}

export default function LiveView() {
  return mini ? <MiniBar /> : <Live />
}

function Live() {
  const s = useStudio()
  const pinned = orderedMixers(s.scene).filter((n) => n.pinned)
  const startDrag = useMixerDrag(pinned, s.scene.id)
  const solo = soloRoutes(s.scene)
  const unavailable = new Set(
    s.scene.nodes.filter((n) => n.device && guardState(s, n) !== 'online').map((n) => n.device),
  )
  const outputs = s.scene.nodes
    .filter((n) => n.kind === 'destination')
    .map((n) => ({ n, info: trace(s.scene, n.id, s.faults, unavailable, solo) }))
  return (
    <div className="live-view">
      <Loudness />
      <div className="live-row">
        {pinned.map((n, i) => (
          <LiveCard
            key={n.id}
            n={n}
            isolated={solo.isolated.has(n.id)}
            destinations={outputs.filter((d) => d.info.mainNodes.has(n.id)).map((d) => nameOf(d.n))}
          >
            <button
              className="live-grip"
              disabled={pinned.length === 1}
              aria-label={tr('移动 ') + nameOf(n)}
              data-hint={nameOf(n)}
              data-hint-detail={pinned.length > 1 ? tr('左右拖动或按方向键调整顺序') : undefined}
              onPointerDown={(e) => startDrag(e, i)}
              onKeyDown={(e) => {
                if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return
                e.preventDefault()
                const target = pinned[i + (e.key === 'ArrowLeft' ? -1 : 1)]
                if (!target) return
                const grip = e.currentTarget
                moveLiveMixer(n.id, target.id)
                requestAnimationFrame(() => {
                  grip.focus({ preventScroll: true })
                  grip.scrollIntoView({ block: 'nearest', inline: 'nearest' })
                })
              }}
            >
              <strong className="node-name">{nameOf(n)}</strong>
              {pinned.length > 1 && <GripVertical size={16} />}
            </button>
          </LiveCard>
        ))}
        {!pinned.length && (
          <div className="empty-live">
            <Pin size={24} />
            {tr('点击混音器标题旁的图钉，将通道固定到直播控台。')}
            <button onClick={() => patch({ liveView: false })}>{tr('返回路由画布')}</button>
          </div>
        )}
      </div>
      <div className="destinations">
        <h4>
          {tr('实时目的地监视')} <small>{tr('点击返回画布溯源')}</small>
        </h4>
        <div>
          {outputs.map(({ n, info }) => {
            const d = s.devices.find((d) => d.id === n.device)
            const status = guardState(s, n)
            const label = info.heard.map((v) => nameOf(v)).join(' + ')
            const sources = info.echo
              ? info.echoAudible
                ? tr('⚠ 可能混入连麦回传')
                : tr('⚠ 连麦回传已接入，当前无声')
              : label || tr('当前无可听来源')
            return (
              <div key={n.id} className={'dest-monitor ' + status} style={tint(n.color)}>
                <button onClick={() => toggleTrace(n.id)}>
                  <i className={'led ' + (status === 'online' ? '' : 'off')} />
                  <b>{nameOf(n)}</b>
                  <small>
                    {status === 'disabled' ? n.deviceName || n.device : d?.name || tr('物理输出')}
                  </small>
                </button>
                <Meter node={n} horizontal />
                {status === 'guarded' && d ? (
                  <Resume device={d} />
                ) : (
                  <button className="dest-sources" data-hint={label} onClick={() => toggleTrace(n.id)}>
                    {status === 'disabled'
                      ? disabledReason(s.scene, n.device)
                      : status === 'offline'
                        ? tr('设备已断开')
                        : status === 'unbound'
                          ? tr('未选择设备')
                          : s.panic
                            ? tr('总静音中')
                            : sources}
                  </button>
                )}
              </div>
            )
          })}
          {!outputs.length && <p>{tr('还没有目的地')}</p>}
        </div>
      </div>
    </div>
  )
}

function MiniBar() {
  const s = useStudio()
  const solo = soloRoutes(s.scene)
  const shown = miniMixerIds(s.scene)
  const mixers = orderedMixers(s.scene).filter((n) => shown.has(n.id))
  const source = nodeOf(s.scene, s.scene.loudnessSource || '')
  const list = useRef<HTMLDivElement>(null)
  useEffect(() => {
    const el = list.current!
    const wheel = (e: WheelEvent) => {
      const id = e.target instanceof Element && e.target.closest<HTMLElement>('.mini-track')?.dataset.mixer
      const delta = wheelDirection(e) * faderStep(e.shiftKey)
      if (!id || !delta) return
      e.preventDefault()
      send('miniAction', { action: 'adjust', id, delta })
    }
    el.addEventListener('wheel', wheel, { passive: false })
    return () => el.removeEventListener('wheel', wheel)
  }, [])
  return (
    <div
      className={'minibar ' + (s.horizontal ? 'row' : '')}
      onPointerEnter={() => send('opacity', { active: true })}
      onPointerLeave={() => send('opacity', { active: false })}
    >
      <button className="grip" onPointerDown={() => send('dragMini')} {...iconHint(tr('拖动贴边'))}>
        <GripHorizontal size={19} />
      </button>
      <button className="flip" {...iconHint(tr('切换横竖方向'))} onClick={() => send('flip')}>
        <AppWindow size={14} />
        {!s.horizontal && 'Kotoa'}
      </button>
      {source && <MiniLoudness source={source} />}
      <div className="mini-list" ref={list}>
        {mixers.map((n) => (
          <div
            key={n.id}
            className={'mini-track ' + (n.mute ? 'muted' : '')}
            style={tint(n.color)}
            data-mixer={n.id}
            data-solo-excluded={solo.isolated.has(n.id) || undefined}
            data-hint={nameOf(n)}
            data-hint-value={n.bypass ? tr('混音器直通') : dbText(n.db)}
            data-hint-detail={tr('滚轮调节 · 按住 Shift 微调 0.1 dB')}
          >
            <div className="mini-name">
              <MixerSwitch node={n} />
              <b>{nameOf(n)}</b>
            </div>
            <Meter node={n} horizontal />
            <MuteSolo node={n} />
          </div>
        ))}
      </div>
      <button
        className={'panic ' + (s.panic ? 'engaged' : '')}
        onClick={() => send('miniAction', { action: 'panic' })}
      >
        {s.panic ? tr('恢复') : tr('总静音')}
      </button>
      <button className="restore" {...iconHint(tr('主窗口'))} onClick={() => send('restore')}>
        {s.horizontal ? (
          <Maximize2 size={13} />
        ) : (
          <>
            <ArrowDownLeft size={14} />
            {tr('主窗口')}
          </>
        )}
      </button>
    </div>
  )
}
