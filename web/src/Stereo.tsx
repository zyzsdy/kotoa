// SPDX-License-Identifier: AGPL-3.0-only
import { useEffect, useRef } from 'react'
import { ArrowLeftRight, CircleSlash2 } from 'lucide-react'
import { mini, send } from './bridge'
import { wheelDirection } from './Controls'
import { tr } from './i18n'
import { nameOf, nodeOf, type Track } from './model'
import { read, shortcutMenu, updateNode } from './studio'

export function MixerSwitch({ node: n }: { node: Track }) {
  return (
    <button
      type="button"
      className="mixer-switch"
      onContextMenu={shortcutMenu({ node: n.id, key: 'bypass' })}
      aria-label={tr('{0} 混音器处理', nameOf(n))}
      aria-pressed={!n.bypass}
      data-hint={
        n.bypass
          ? tr('直通中 · 点击恢复混音器处理')
          : tr('直通整个混音器 · 跳过插件、声相和推子增益，静音保持有效')
      }
      onClick={() =>
        mini ? send('miniAction', { action: 'bypass', id: n.id }) : updateNode(n.id, { bypass: !n.bypass })
      }
    >
      <i className={n.bypass ? 'led off' : 'led'} />
    </button>
  )
}

type Dial = 'pan' | 'width'

function changeDial(id: string, control: Dial, value: number, key?: string) {
  const next = Math.min(100, Math.max(-100, Math.round(value)))
  if (nodeOf(read().scene, id)?.[control] !== next)
    updateNode(id, { [control]: next }, key ?? control + '-' + id)
}
function Knob({ node: n, control }: { node: Track; control: Dial }) {
  const { id } = n
  const v = n[control]
  const pan = control === 'pan'
  const label = pan ? tr('声相') : tr('立体声宽度')
  const direction = pan ? (v < 0 ? 'L ' : 'R ') : v < 0 ? '−' : '+'
  const value = v ? direction + Math.abs(v) + '%' : (pan ? tr('居中') : tr('原始宽度')) + ' 0%'
  const detail = [
    pan ? tr('向左调节使声音偏左，向右调节使声音偏右') : tr('向左调节加宽声场，向右调节收窄声场'),
    tr('拖动或滚轮 · 按住 Shift 微调 · 双击复位'),
  ].join('\n')
  const el = useRef<HTMLDivElement>(null)
  const drag = useRef<{ id: number; y: number; value: number; key: string } | null>(null)
  useEffect(() => {
    const knob = el.current!
    const wheel = (e: WheelEvent) => {
      e.preventDefault()
      e.stopPropagation()
      const node = nodeOf(read().scene, id)
      const direction = wheelDirection(e)
      if (node && direction) changeDial(id, control, node[control] + direction * (e.shiftKey ? 1 : 5))
    }
    knob.addEventListener('wheel', wheel, { passive: false })
    return () => knob.removeEventListener('wheel', wheel)
  }, [control, id])
  return (
    <div
      className="knob"
      ref={el}
      data-dial={control}
      onContextMenu={shortcutMenu({ node: id, key: control })}
      role="slider"
      aria-label={nameOf(n) + ' ' + label}
      aria-valuemin={-100}
      aria-valuemax={100}
      aria-valuenow={v}
      aria-valuetext={value}
      aria-orientation="vertical"
      tabIndex={0}
      data-hint={label}
      data-hint-value={value}
      data-hint-detail={detail}
      onPointerDown={(e) => {
        if (e.button !== 0 || drag.current) return
        drag.current = { id: e.pointerId, y: e.clientY, value: v, key: crypto.randomUUID() }
        e.currentTarget.setPointerCapture(e.pointerId)
      }}
      onPointerMove={(e) => {
        const d = drag.current
        if (!d || d.id !== e.pointerId) return
        d.value = Math.max(-100, Math.min(100, d.value + (d.y - e.clientY) * (e.shiftKey ? 0.2 : 1)))
        d.y = e.clientY
        changeDial(id, control, d.value, d.key)
      }}
      onLostPointerCapture={() => {
        drag.current = null
      }}
      onDoubleClick={() => changeDial(id, control, 0, crypto.randomUUID())}
      onKeyDown={(e) => {
        const step = e.shiftKey ? 1 : 5
        const values: Record<string, number> = {
          ArrowUp: v + step,
          ArrowRight: v + step,
          ArrowLeft: v - step,
          ArrowDown: v - step,
          Home: -100,
          End: 100,
          '0': 0,
        }
        if (Object.hasOwn(values, e.key)) {
          e.preventDefault()
          changeDial(id, control, values[e.key])
        }
      }}
    >
      <span className="dial-face" aria-hidden="true">
        <svg viewBox="0 0 48 48" fill="none" strokeLinecap="round">
          <path d="M9.15 38.85 A21 21 0 1 1 38.85 38.85" stroke="var(--border)" strokeWidth="3" />
          {v !== 0 && (
            <path
              d="M24 3 A21 21 0 0 1 38.85 38.85"
              pathLength="100"
              stroke="var(--accent)"
              strokeWidth="3"
              strokeDasharray={Math.abs(v) + ' 100'}
              transform={v < 0 ? 'translate(48 0) scale(-1 1)' : undefined}
            />
          )}
          <path d="M24 1.5 V4.5" stroke="var(--sub)" strokeWidth="1.5" />
          <path
            d="M24 9 V18"
            stroke="var(--accent)"
            strokeWidth="3.5"
            transform={'rotate(' + v * 1.35 + ' 24 24)'}
          />
        </svg>
      </span>
    </div>
  )
}

export function StereoControls({ node: n }: { node: Track }) {
  return (
    <div className="stereo-controls">
      <Knob node={n} control="pan" />
      <Knob node={n} control="width" />
      <button
        className="swap"
        onContextMenu={shortcutMenu({ node: n.id, key: 'swap' })}
        aria-pressed={n.swap}
        data-hint={tr('左右声道互换')}
        data-hint-value={n.swap ? tr('已开启') : tr('已关闭')}
        aria-label={nameOf(n) + ' ' + tr('左右声道互换')}
        onClick={() => updateNode(n.id, { swap: !n.swap })}
      >
        <ArrowLeftRight size={16} aria-hidden="true" />
      </button>
      <button
        className="invert"
        onContextMenu={shortcutMenu({ node: n.id, key: 'invert' })}
        aria-pressed={n.invert}
        data-hint={tr('极性反转（相位反转）')}
        data-hint-value={n.invert ? tr('已开启') : tr('已关闭')}
        aria-label={nameOf(n) + ' ' + tr('极性反转')}
        onClick={() => updateNode(n.id, { invert: !n.invert })}
      >
        <CircleSlash2 size={15} aria-hidden="true" />
      </button>
    </div>
  )
}
