import { tr } from './i18n'
import { iconHint } from './Tooltip'
import { useEffect, useRef, useState } from 'react'
import { AppWindow, ArrowDownLeft, ArrowRight, GripHorizontal, Maximize2, Star } from 'lucide-react'
import { send, subscribeMeters } from './bridge'
import { nameOf, dbText, localFault, outgoing, trace, type Track } from './model'
import { Fader, Gain, guardState, Meter, Mute, Name, Resume, tint } from './Controls'
import { bypass, patch, toggleTrace, useStudio } from './studio'
import { MixerSwitch } from './Stereo'

function LiveCard({ n, destinations }: { n: Track; destinations: string[] }) {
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
  const sidechain = s.scene.wires.some((w) => w.plugin && w.to === n.id)
  const duck = !n.bypass && gr <= -1 && sidechain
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
      className={'live-card ' + (n.mute ? 'muted ' : '') + (n.bypass ? 'direct' : '')}
    >
      <span className="stripe" />
      <div className="live-name">
        <MixerSwitch node={n} />
        <Name node={n} />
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
        <Meter node={n} wide />
      </div>
      <Gain node={n} />
      <Mute node={n} large />
    </div>
  )
}

export function Live() {
  const s = useStudio()
  const pinned = s.scene.nodes.filter((n) => n.kind === 'mixer' && n.pinned)
  const unavailable = new Set(
    s.scene.nodes.filter((n) => n.device && guardState(s, n) !== 'online').map((n) => n.device),
  )
  const outputs = s.scene.nodes
    .filter((n) => n.kind === 'destination')
    .map((n) => ({ n, info: trace(s.scene, n.id, s.faults, unavailable) }))
  return (
    <div className="live-view">
      <div className="live-row">
        {pinned.map((n) => (
          <LiveCard
            key={n.id}
            n={n}
            destinations={outputs.filter((d) => d.info.mainNodes.has(n.id)).map((d) => nameOf(d.n))}
          />
        ))}
        {!pinned.length && (
          <div className="empty-live">
            <Star size={24} />
            {tr('点击混音器标题旁的星标，将通道固定到直播控台。')}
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
            return (
              <div key={n.id} className={'dest-monitor ' + status} style={tint(n.color)}>
                <button onClick={() => toggleTrace(n.id)}>
                  <i className={'led ' + (status === 'online' ? '' : 'off')} />
                  <b>{nameOf(n)}</b>
                  <small>{d?.name || tr('物理输出')}</small>
                </button>
                <Meter node={n} horizontal />
                {status === 'guarded' && d ? (
                  <Resume device={d} />
                ) : (
                  <button className="dest-sources" data-hint={label} onClick={() => toggleTrace(n.id)}>
                    {status === 'offline'
                      ? tr('设备已断开')
                      : status === 'unbound'
                        ? tr('未选择设备')
                        : s.panic
                          ? tr('总静音中')
                          : info.echo
                            ? tr('⚠ 可能混入连麦回传')
                            : label || tr('当前无可听来源')}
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

export function MiniBar() {
  const s = useStudio()
  const pinned = s.scene.nodes.filter((n) => n.pinned && n.kind === 'mixer')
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
      <div className="mini-list">
        {pinned.map((n) => (
          <div
            key={n.id}
            className={'mini-track ' + (n.mute ? 'muted' : '')}
            style={tint(n.color)}
            data-hint={nameOf(n)}
            data-hint-value={n.bypass ? tr('混音器直通') : dbText(n.db)}
            data-hint-detail={tr('滚轮调节 · Shift 0.2 dB · Ctrl 0.05 dB')}
            onWheel={(e) =>
              send('miniAction', {
                action: 'adjust',
                id: n.id,
                delta: -Math.sign(e.deltaY) * (e.ctrlKey ? 0.05 : e.shiftKey ? 0.2 : 1),
              })
            }
          >
            <div className="mini-name">
              <MixerSwitch node={n} />
              <b>{nameOf(n)}</b>
            </div>
            <Meter node={n} horizontal />
            <button
              className={'mute ' + (n.mute ? 'active' : '')}
              onClick={() => send('miniAction', { action: 'mute', id: n.id })}
            >
              {n.mute ? tr('已静音') : tr('静音')}
            </button>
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
