import { tr, hostText } from './i18n'
import type { PointerEvent, RefObject } from 'react'
import { createPortal } from 'react-dom'
import { iconHint } from './Tooltip'
import { ChevronDown, ChevronRight, GripVertical, Plus, TriangleAlert } from 'lucide-react'
import { Format, Gain, Meter, MuteSolo, Name, Pin, Fader, openEffect, tint } from './Controls'
import { bypass, locked, menu, updateNode, useStudio } from './studio'
import {
  nameOf,
  formatOf,
  incoming,
  localFault,
  nodeOf,
  outgoing,
  sendOpen,
  type Point,
  type Slot,
  type Tap,
  type Track,
} from './model'
import { mainInputs, rowY, size, slotPitch, spacing, tapY } from './geometry'
import { MixerSwitch, StereoControls } from './Stereo'

export type StartCable = (e: PointerEvent, n: Track, tap: Tap) => void
export function Jacks({ node: n, start }: { node: Track; start: StartCable }) {
  const s = useStudio()
  const lines = mainInputs(s.scene, n)
  const outputs = outgoing(s.scene, n.id)
  const disabled = locked(s)
  const taps: [Tap, string][] = [
    ['raw', tr('输入直通')],
    ...n.slots.map((p) => ['after:' + p.id, nameOf(p) + tr(' 之后')] as [Tap, string]),
    ['pre', tr('推子前')],
  ]
  const port = (tap: Tap, label: string) => {
    const active = outputs.some((w) => w.tap === tap)
    const main = tap === 'post'
    if (!main && n.collapsed && !active) return null
    return (
      <button
        key={tap}
        className={'jack ' + (main ? 'out' : 'tap') + (active ? ' active' : '')}
        data-hint={label + tr(' · 拖出连线')}
        disabled={disabled}
        aria-label={nameOf(n) + ' ' + label + tr('端口')}
        data-tap={tap}
        style={{ top: tapY(n, tap) }}
        onPointerDown={(e) => start(e, n, tap)}
      />
    )
  }
  return (
    <>
      {n.kind !== 'source' && (
        <span
          className="jack input"
          data-input={n.id}
          data-hint={tr('主输入 · 多路信号求和')}
          style={{ width: lines.length < 2 ? 14 : 24 + (lines.length - 1) * spacing(lines.length) }}
        >
          {lines.length > 1 &&
            lines.map((w) => <i key={w.id} style={{ background: nodeOf(s.scene, w.from).color }} />)}
        </span>
      )}
      {n.kind !== 'destination' && port('post', n.kind === 'mixer' ? tr('推子后') : tr('输出'))}
      {n.kind === 'mixer' && taps.map(([tap, label]) => port(tap, label))}
      {n.slots.map((p, i) => {
        if (!p.buses.length) return null
        const active = incoming(s.scene, n.id).some((w) => w.plugin === p.id)
        return (
          <span
            key={p.id}
            className={
              'jack aux ' +
              (active ? 'active ' : '') +
              (n.bypass || p.bypass || s.faults[p.id] ? 'bypassed' : '')
            }
            data-aux={p.id}
            data-hint={nameOf(p) + tr(' · 侧链输入')}
            style={{ top: rowY(n, i) }}
          />
        )
      })}
    </>
  )
}
function EffectRow({
  node: n,
  slot: p,
  index,
  ghost,
}: {
  node: Track
  slot: Slot
  index: number
  ghost?: SlotPreview
}) {
  const s = useStudio()
  const sidechains = s.scene.wires.filter((w) => w.plugin === p.id)
  const fault = s.faults[p.id] || localFault(p, n)
  const missing = fault?.includes('缺失')
  const active = !n.bypass && !p.bypass && !fault && sidechains.some((w) => sendOpen(s.scene, w))
  return (
    <div
      className={
        'slot ' +
        (p.bypass ? 'bypassed ' : '') +
        (active ? 'sc ' : '') +
        (fault ? (missing ? 'missing ' : 'incompatible ') : '') +
        (s.editors.includes(p.id) || (s.menu?.kind === 'settings' && s.menu.slot === p.id) ? 'opened ' : '') +
        (ghost ? 'slot-ghost' : '')
      }
      ref={ghost?.element}
      data-slot={ghost ? undefined : p.id}
      inert={!!ghost}
      style={
        ghost
          ? {
              transform: ghostOffset(ghost.pointer),
              ...tint(n.color),
            }
          : { translate: `0 ${index * slotPitch}px` }
      }
      onContextMenu={(e) => {
        e.preventDefault()
        e.stopPropagation()
        menu({ kind: 'context', node: n.id, slot: p.id }, { x: e.clientX, y: e.clientY })
      }}
    >
      <button
        className="drag-grip"
        disabled={locked(s)}
        data-hint={tr('拖动以调整插件顺序')}
        aria-label={tr('移动 ') + nameOf(p)}
      >
        <GripVertical size={12} />
      </button>
      <button
        className="power"
        data-hint={p.bypass ? tr('启用') : tr('旁通')}
        aria-label={nameOf(p) + tr(' 旁通')}
        aria-pressed={p.bypass}
        onClick={() => bypass(n.id, p.id)}
      >
        <i />
      </button>
      <button
        className="slot-label"
        data-hint={hostText(fault) || [nameOf(p), p.vendor, formatOf(p)].filter(Boolean).join(' · ')}
        onClick={(e) => openEffect(n, p.id, e.currentTarget)}
      >
        {fault && <TriangleAlert size={12} />}
        {missing ? tr('缺失 · ') : ''}
        {nameOf(p)}
      </button>
      <button
        className="slot-tag"
        onClick={(e) => menu({ kind: 'context', node: n.id, slot: p.id }, e.currentTarget)}
        {...iconHint(tr('插件菜单'))}
      >
        {fault
          ? tr('旁通')
          : active
            ? tr('SC 活跃')
            : sidechains.length
              ? tr('SC 暂停')
              : p.type === 'limit' && p.params
                ? p.params.ceiling.toString().replace('-', '−') + ' dBFS'
                : p.type === 'mono' && p.params
                  ? ['L+R', 'L→LR', 'R→LR'][p.params.mode]
                  : formatOf(p)}
      </button>
    </div>
  )
}

export type SlotPreview = {
  slot: string
  over: number
  pointer: Point
  element: RefObject<HTMLDivElement | null>
}
export function ghostOffset(pointer: Point) {
  const x = pointer.x + 220 < innerWidth ? pointer.x + 14 : pointer.x - 214
  const y = pointer.y + 46 < innerHeight ? pointer.y + 15 : pointer.y - 40
  return `translate3d(${Math.round(x)}px, ${Math.round(y)}px, 0)`
}
export function Mixer({ node: n, preview }: { node: Track; preview?: SlotPreview }) {
  const s = useStudio()
  const picked = preview && n.slots.find((p) => p.id === preview.slot)
  const add = (el: HTMLElement) => menu({ kind: 'plugins', node: n.id }, el)
  return (
    <>
      <span className="stripe" />
      <div className="mixer-head">
        <MixerSwitch node={n} />
        <Name node={n} />
        <i className="spacer" />
        <Format node={n} />
        <Pin node={n} />
        <button
          className="collapse icon"
          disabled={locked(s)}
          {...iconHint(n.collapsed ? tr('展开插件链') : tr('折叠插件链'))}
          onClick={() => updateNode(n.id, { collapsed: !n.collapsed })}
        >
          {n.collapsed ? <ChevronRight size={12} /> : <ChevronDown size={12} />}
        </button>
      </div>
      {!n.collapsed && (
        <div
          className={'rack ' + (!n.slots.length ? 'empty' : preview ? 'reordering' : '')}
          style={{ height: size(n).h - (n.compact ? 114 : 218) }}
        >
          {!!n.slots.length && (
            <div className="slot-list" style={{ height: slotPitch * n.slots.length - 3 }}>
              {n.slots.map((p, i) =>
                p === picked ? null : <EffectRow key={p.id} node={n} slot={p} index={i} />,
              )}
              {preview && preview.over >= 0 && (
                <div className="slot-drop" style={{ top: slotPitch * preview.over }} />
              )}
            </div>
          )}
          {preview &&
            picked &&
            createPortal(<EffectRow node={n} slot={picked} index={0} ghost={preview} />, document.body)}
          {!n.slots.length && !n.compact && <span>{tr('无效果器')}</span>}
          <button
            className={'add-effect ' + (n.compact && n.slots.length ? 'tiny' : '')}
            disabled={locked(s)}
            aria-label={nameOf(n) + tr(' 添加插件')}
            data-hint={n.compact && n.slots.length ? tr('添加插件') : undefined}
            onClick={(e) => add(e.currentTarget)}
          >
            <Plus size={12} />
            {(!n.compact || !n.slots.length) && tr('添加插件')}
          </button>
        </div>
      )}
      <div className="controls" style={tint(n.color)}>
        {n.compact ? (
          <>
            <div className="bus-strip">
              <div>
                <span>{n.bypass ? tr('混音器直通') : tr('输出增益')}</span>
                <Gain node={n} />
              </div>
              <Meter node={n} horizontal scale={n.detailedMeter} />
              <Fader node={n} horizontal />
            </div>
            <MuteSolo node={n} />
          </>
        ) : (
          <>
            <Fader node={n} />
            <Meter node={n} scale={n.detailedMeter} />
            <div className="primary-gain">
              <StereoControls node={n} />
              <Gain node={n} />
              <MuteSolo node={n} />
            </div>
          </>
        )}
      </div>
    </>
  )
}
