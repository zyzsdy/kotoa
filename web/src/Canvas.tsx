import { tr } from './i18n'
import { iconHint } from './Tooltip'
import { useCallback, useEffect, useLayoutEffect, useRef, useState, type PointerEvent } from 'react'
import { Focus, Maximize2, Minus, Plus, Radio, ScanLine, X } from 'lucide-react'
import { bounds, align, cable, curve, magnet, midX, midY, output, size, slotPitch } from './geometry'
import {
  nameOf,
  conversion,
  isPhysical,
  feedbackPath,
  hasSrc,
  impact,
  nodeOf,
  sendLevel,
  sendOpen,
  sendPercent,
  soloRoutes,
  tapName,
  trace,
  uid,
  wireColor,
  type Point,
  type Scene,
  type Tap,
  type Track,
  type Wire,
} from './model'
import {
  close,
  connect,
  edit,
  exitHighlight,
  fit,
  locked,
  menu,
  read,
  select,
  useStudio,
  useTemplate,
} from './studio'
import { EndpointCard, guardState, tint } from './Controls'
import { ghostOffset, Jacks, Mixer, type SlotPreview, type StartCable } from './Rack'

type View = Point & { z: number }
type Reorder = { type: 'reorder'; node: Track; index: number; rect: DOMRect; preview?: SlotPreview }
type Drag = { origin: Point; id: number } & (
  | { type: 'pan'; view: View; clearOnClick?: boolean }
  | Reorder
  | { type: 'move'; base: Track; nodes: Track[]; dx: number; dy: number; gx?: number; gy?: number }
  | {
      type: 'link'
      node: Track
      tap: Tap
      end: Point
      near: ReturnType<typeof magnet>
      loop: string[] | null
    }
)
const point = (e: { clientX: number; clientY: number }) => ({ x: e.clientX, y: e.clientY })

// Hit-test the original list, independent of the rows sliding around the gap.
function insertion(d: Reorder, p: Point, zoom: number) {
  const { left, right, top, bottom } = d.rect
  if (p.x < left - 14 || p.x > right + 14 || p.y < top - 12 || p.y > bottom + 12) return -1
  const index = Math.floor(((p.y - top) / zoom + 1.5) / slotPitch)
  return Math.min(d.node.slots.length - 1, Math.max(0, index))
}

function reordered(n: Track, from: number, over: number) {
  const slots = [...n.slots]
  const [moving] = slots.splice(from, 1)
  slots.splice(over < 0 ? slots.length : over, 0, moving)
  return slots
}
// Plain cables are painted first, so a crossing line cannot obscure the
// interactive takeoff, sample-rate or sidechain badge of another send.
function paintOrder(scene: Scene) {
  const plain: Wire[] = []
  const labelled: Wire[] = []
  for (const w of scene.wires) {
    const source = nodeOf(scene, w.from)
    const src = source.kind === 'mixer' && hasSrc(source, nodeOf(scene, w.to))
    if (w.plugin || w.tap !== 'post' || src) labelled.push(w)
    else plain.push(w)
  }
  return plain.concat(labelled)
}
function WirePath({
  scene,
  w,
  dim,
  on,
  excluded,
}: {
  scene: Scene
  w: Wire
  dim: boolean
  on: boolean
  excluded: boolean
}) {
  const s = useStudio()
  const a = nodeOf(scene, w.from),
    b = nodeOf(scene, w.to)
  const route = cable(scene, w)
  const src = hasSrc(a, b)
  const plugin = b.slots.find((p) => p.id === w.plugin)
  const inactive = w.plugin && (b.bypass || plugin?.bypass || s.faults[w.plugin] || !sendOpen(scene, w))
  const color = inactive ? '#687387' : wireColor(w, a)
  const tag = w.plugin
    ? inactive
      ? tr('侧链暂停')
      : plugin && plugin.buses.length > 1
        ? tr('侧链 · Aux ') + w.bus
        : tr('侧链输入')
    : w.tap !== 'post'
      ? tapName(a, w.tap) + (src ? ' · SRC' : '')
      : src && a.kind === 'mixer'
        ? conversion(a, b)
        : ''
  const description =
    nameOf(a) +
    ' → ' +
    nameOf(b) +
    ' · ' +
    tapName(a, w.tap) +
    (w.plugin ? tr(' · 侧链') : '') +
    (src ? ' · ' + conversion(a, b) : '') +
    ' · ' +
    tr('发送量') +
    ' ' +
    sendPercent(w) +
    '%'
  const open = (e: React.MouseEvent) => {
    e.stopPropagation()
    select([], w.id)
    menu({ kind: 'wire', id: w.id }, point(e))
  }
  const width = Array.from(tag).reduce((w, c) => w + (c.charCodeAt(0) > 255 ? 10.5 : 5.9), 16)
  return (
    <g
      className={'cable ' + (dim ? 'dim ' : '') + (on ? 'glow ' : '') + (s.wire === w.id ? 'selected' : '')}
      data-wire={w.id}
      {...iconHint(description)}
      data-hint-detail={excluded ? tr('独奏中，此路暂停发送') : undefined}
      style={tint(color)}
      onClick={open}
      onContextMenu={(e) => {
        e.preventDefault()
        open(e)
      }}
    >
      <path className="wire-hit" d={route.d} />
      <path
        className="wire"
        d={route.d}
        opacity={0.35 + (dim ? 0.1 : 0.65) * sendLevel(w)}
        strokeDasharray={w.plugin ? '6 4' : undefined}
      />
      {tag && (
        <g className="wire-badge" transform={`translate(${route.x},${route.y})`}>
          <rect x={-width / 2} y={-10} width={width} height="20" rx="10" />
          <text textAnchor="middle" y="3.5">
            {tag}
          </text>
        </g>
      )}
    </g>
  )
}
function Empty() {
  return (
    <div className="empty-canvas">
      <Radio size={28} />
      <h2>{tr('搭建第一条音频路由')}</h2>
      <p>{tr('从常用模板开始，或从空白画布添加来源。')}</p>
      <div>
        <button onClick={() => useTemplate(true)}>{tr('带连麦直播')}</button>
        <button onClick={() => useTemplate(false)}>{tr('单人游戏直播')}</button>
      </div>
      <button className="primary" onClick={(e) => menu({ kind: 'add' }, e.currentTarget)}>
        <Plus size={15} />
        {tr('添加第一个来源')}
      </button>
    </div>
  )
}

function TraceBar({
  scene,
  target,
  highlight,
}: {
  scene: Scene
  target: string
  highlight: ReturnType<typeof trace> | ReturnType<typeof impact>
}) {
  const s = useStudio()
  const dest = nodeOf(scene, target)
  const info = 'heard' in highlight ? highlight : null
  const label = s.panic
    ? tr('总静音中')
    : info?.heard.length
      ? tr('{0} 个来源（{1}）', info.heard.length, info.heard.map(nameOf).join(tr('、')))
      : tr('当前无可听来源')
  const echo = !info?.echo
    ? tr('　✓ 未混入连麦回传')
    : info.echoAudible && !s.panic
      ? tr('　⚠ 连麦声音正流向会议麦克风')
      : '　' + tr('⚠ 连麦回传已接入，当前无声')
  return (
    <div className={'trace-bar ' + (info?.echo ? 'echo' : '')}>
      <ScanLine size={17} />
      {!info ? (
        <span>
          {tr('受影响的目的地')}　
          {scene.nodes
            .filter((n) => highlight.nodes.has(n.id) && n.kind === 'destination')
            .map((n) => nameOf(n))
            .join(tr('、')) || tr('无')}
        </span>
      ) : (
        <span data-hint={tr('主路来源　') + info.sources.map(nameOf).join(tr('、'))}>
          <b>{tr('正在溯源「{0}」', dest ? nameOf(dest) : '')}</b> · {label}
          {dest?.returnDevice && echo}
        </span>
      )}
      <button onClick={exitHighlight}>
        {info ? tr('退出溯源') : tr('退出高亮')}
        <X size={12} />
      </button>
    </div>
  )
}

export function Canvas() {
  const s = useStudio()
  const container = useRef<HTMLDivElement>(null)
  const [view, setView] = useState<View>({ x: 0, y: 0, z: 1 })
  const [drag, setDrag] = useState<Drag>()
  const interacting = useRef(false)
  const manualView = useRef(false)
  const ghost = useRef<HTMLDivElement>(null)
  useLayoutEffect(() => {
    interacting.current = !!drag
  }, [drag])
  const [space, setSpace] = useState(false)
  const [alt, setAlt] = useState(false)
  const [hover, setHover] = useState('')
  const sort = drag?.type === 'reorder' && drag.node === nodeOf(s.scene, drag.node.id) ? drag : undefined
  // Preview jacks and cables in the same order as the rack. Only pointerup
  // may publish a new processing order to the audio engine or undo history.
  const scene: Scene =
    drag?.type === 'move'
      ? {
          ...s.scene,
          nodes: s.scene.nodes.map((n) =>
            drag.nodes.some((a) => a.id === n.id) ? { ...n, x: n.x + drag.dx, y: n.y + drag.dy } : n,
          ),
        }
      : sort?.preview
        ? {
            ...s.scene,
            nodes: s.scene.nodes.map((n) =>
              n === sort.node ? { ...n, slots: reordered(n, sort.index, sort.preview!.over) } : n,
            ),
          }
        : s.scene
  const target = (alt && hover) || s.trace
  const solo = soloRoutes(scene)
  const highlight = target
    ? trace(
        scene,
        target,
        s.faults,
        new Set(scene.nodes.filter((n) => n.device && guardState(s, n) !== 'online').map((n) => n.device)),
        solo,
      )
    : s.impact
      ? impact(scene, s.impact)
      : null
  const red = (drag?.type === 'link' && drag.loop) || s.bad
  const disabled = locked(s)
  const project = (p: Point): Point => {
    const r = container.current!.getBoundingClientRect()
    return { x: (p.x - r.x - view.x) / view.z, y: (p.y - r.y - view.y) / view.z }
  }
  const center = (zoom?: number, focus?: string) => {
    manualView.current = zoom !== undefined
    const el = container.current!
    const nodes = read().scene.nodes
    const b = bounds(nodes)
    const z = zoom ?? Math.min(1.2, Math.max(0.5, Math.min(el.clientWidth / b.w, el.clientHeight / b.h)))
    const n = focus && nodes.find((n) => n.id === focus)
    setView({
      z,
      x: Math.round(el.clientWidth / 2 - (n ? midX(n) : b.left + b.w / 2) * z),
      y: Math.round(el.clientHeight / 2 - (n ? midY(n) : b.top + b.h / 2) * z),
    })
  }
  useLayoutEffect(() => {
    const el = container.current!
    const observer = new ResizeObserver(() => {
      // Selecting a second node closes the inspector. That width change
      // must not undo a pan or move the target out from under the cursor.
      if (!interacting.current && !manualView.current) center()
    })
    observer.observe(el)
    return () => observer.disconnect()
  }, [])
  useLayoutEffect(() => {
    center(s.focus ? Math.max(0.9, view.z) : undefined, s.focus)
  }, [s.fit])
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (
        e.type === 'keydown' &&
        interacting.current &&
        (e.key === 'Escape' ||
          e.key === 'Delete' ||
          e.key === 'Backspace' ||
          (e.ctrlKey && ['z', 'y'].includes(e.key.toLowerCase())))
      ) {
        e.preventDefault()
        e.stopImmediatePropagation()
        if (e.key === 'Escape') setDrag(undefined)
        return
      }
      if ((e.target as Element)?.matches('input,select,textarea,[contenteditable]')) return
      if (e.code === 'Space' && !(e.target as Element)?.matches('button')) {
        e.preventDefault()
        setSpace(e.type === 'keydown')
      }
      if (e.key === 'Alt') setAlt(e.type === 'keydown')
    }
    const clear = () => {
      setSpace(false)
      setAlt(false)
      setDrag(undefined)
    }
    window.addEventListener('keydown', key, true)
    window.addEventListener('keyup', key)
    window.addEventListener('blur', clear)
    return () => {
      window.removeEventListener('keydown', key, true)
      window.removeEventListener('keyup', key)
      window.removeEventListener('blur', clear)
    }
  }, [])
  useEffect(() => {
    if (disabled) setDrag(undefined)
  }, [disabled])
  const zoomAt = useCallback((ratio: number, client?: Point) => {
    manualView.current = true
    const r = container.current!.getBoundingClientRect()
    const x = client ? client.x - r.x : r.width / 2,
      y = client ? client.y - r.y : r.height / 2
    setView((v) => {
      const z = Math.max(0.5, Math.min(1.5, v.z * ratio))
      return { z, x: x - ((x - v.x) * z) / v.z, y: y - ((y - v.y) * z) / v.z }
    })
  }, [])
  useEffect(() => {
    const canvas = container.current!
    // Sliders consume their own wheel events first. Cancel the browser's
    // Ctrl+wheel zoom only when the gesture reaches the canvas.
    const wheel = (e: WheelEvent) => {
      if (!e.ctrlKey) return
      e.preventDefault()
      if (!interacting.current && e.deltaY) zoomAt(Math.pow(1.0013, -e.deltaY), point(e))
    }
    canvas.addEventListener('wheel', wheel, { passive: false })
    return () => canvas.removeEventListener('wheel', wheel)
  }, [zoomAt])
  const capture = (e: PointerEvent) => {
    container.current!.setPointerCapture(e.pointerId)
    e.preventDefault()
  }
  const start: StartCable = (e, n, tap) => {
    if (disabled || e.button !== 0) return
    e.stopPropagation()
    capture(e)
    const origin = output(n, tap)
    setDrag({ type: 'link', origin, id: e.pointerId, node: n, tap, end: origin, near: null, loop: null })
  }
  const down = (e: PointerEvent) => {
    if (e.button !== 0 && e.button !== 1) return
    const el = e.target as Element
    if (e.button === 1 || space) {
      capture(e)
      setDrag({ type: 'pan', origin: point(e), id: e.pointerId, view })
      return
    }
    const id = el.closest<HTMLElement>('[data-node]')?.dataset.node
    const grip = el.closest('.drag-grip')
    if (grip && id && !disabled) {
      const node = nodeOf(scene, id)
      const slot = grip.closest<HTMLElement>('[data-slot]')!.dataset.slot
      const index = node.slots.findIndex((p) => p.id === slot)
      const rect = grip.closest('.slot-list')!.getBoundingClientRect()
      capture(e)
      setDrag({ type: 'reorder', origin: point(e), id: e.pointerId, node, index, rect })
      return
    }
    if (el.closest('button,input,select,[role=slider],.cable,.empty-canvas,.trace-bar,.zoom')) return
    close()
    if (id) {
      const append = e.ctrlKey || e.shiftKey
      const selected = append
        ? s.selected.includes(id)
          ? s.selected.filter((k) => k !== id)
          : [...s.selected, id]
        : s.selected.includes(id)
          ? s.selected
          : [id]
      select(selected)
      if (disabled || !selected.includes(id)) return
      el.setPointerCapture(e.pointerId)
      setDrag({
        type: 'move',
        origin: project(point(e)),
        id: e.pointerId,
        base: nodeOf(scene, id),
        nodes: scene.nodes.filter((n) => selected.includes(n.id)),
        dx: 0,
        dy: 0,
      })
    } else {
      capture(e)
      setDrag({
        type: 'pan',
        origin: point(e),
        id: e.pointerId,
        view,
        clearOnClick: !e.ctrlKey && !e.shiftKey,
      })
    }
  }
  const move = (e: PointerEvent) => {
    if (!drag || drag.id !== e.pointerId) return
    const { origin } = drag
    if (drag.type === 'reorder') {
      if (!sort) return setDrag(undefined)
      const pointer = point(e)
      if (!sort.preview && Math.hypot(pointer.x - origin.x, pointer.y - origin.y) < 3) return
      const over = insertion(sort, pointer, view.z)
      // Only recompute the rack and cable paths when the gap changes.
      if (sort.preview?.over === over && ghost.current) {
        ghost.current.style.transform = ghostOffset(pointer)
        return
      }
      setDrag({ ...sort, preview: { pointer, over, slot: sort.node.slots[sort.index].id, element: ghost } })
      return
    }
    if (drag.type === 'pan') {
      const dx = e.clientX - origin.x,
        dy = e.clientY - origin.y
      if (drag.clearOnClick) {
        if (Math.hypot(dx, dy) < 3) return
        setDrag({ ...drag, clearOnClick: false })
      }
      manualView.current = true
      setView({ ...drag.view, x: drag.view.x + dx, y: drag.view.y + dy })
      return
    }
    const p = project(point(e))
    if (drag.type === 'move') {
      const n = drag.base
      if (Math.hypot(p.x - origin.x, p.y - origin.y) < 3 && !drag.dx && !drag.dy) return
      const pos = align(
        n,
        scene.nodes.filter((m) => !s.selected.includes(m.id)),
        n.x + p.x - origin.x,
        n.y + p.y - origin.y,
        view.z,
      )
      setDrag({ ...drag, dx: pos.x - n.x, dy: pos.y - n.y, gx: pos.gx, gy: pos.gy })
    }
    if (drag.type === 'link') {
      const near = magnet(scene, p, view.z)
      const loop = near ? feedbackPath(scene, drag.node.id, near.node.id) : null
      setDrag({ ...drag, near, loop, end: near?.point ?? p })
    }
  }
  const up = (e: PointerEvent) => {
    if (!drag || drag.id !== e.pointerId) return
    if (drag.type === 'pan' && drag.clearOnClick) select([])
    if (sort?.preview) {
      const over = insertion(sort, point(e), view.z)
      if (over >= 0 && over !== sort.index)
        edit((next) => {
          const n = nodeOf(next, sort.node.id)
          n.slots = reordered(n, sort.index, over)
        })
    }
    if (drag.type === 'move' && (drag.dx || drag.dy)) {
      edit((next) =>
        drag.nodes.forEach((n) => Object.assign(nodeOf(next, n.id), { x: n.x + drag.dx, y: n.y + drag.dy })),
      )
    }
    if (drag.type === 'link') {
      const near = magnet(scene, project(point(e)), view.z)
      if (near)
        connect(
          { id: uid(), from: drag.node.id, to: near.node.id, tap: drag.tap, plugin: near.plugin },
          point(e),
        )
    }
    setDrag(undefined)
  }
  const background = {
    backgroundSize: `${24 * view.z}px ${24 * view.z}px`,
    backgroundPosition: `${view.x}px ${view.y}px`,
  }
  const bands = [
    ['source', tr('来源'), 'SOURCES'],
    ['mixer', tr('混音台'), 'MIXERS'],
    ['destination', tr('目的地'), 'DESTINATIONS'],
  ]
  return (
    <div
      className={
        'canvas ' +
        (space || drag?.type === 'pan' ? 'panning ' : '') +
        (drag?.type === 'link' ? 'wiring' : sort?.preview ? 'sorting' : '')
      }
      style={background}
      ref={container}
      onPointerDown={down}
      onPointerMove={move}
      onPointerUp={up}
      onPointerCancel={() => setDrag(undefined)}
      onLostPointerCapture={(e) => {
        if (e.pointerId === drag?.id) setDrag(undefined)
      }}
      onContextMenu={(e) => {
        e.preventDefault()
        if ((e.target as Element).closest('.cable')) return
        const id = (e.target as Element).closest<HTMLElement>('[data-node]')?.dataset.node
        if (id) {
          select([id])
          menu({ kind: 'context', node: id }, point(e))
        } else if (!disabled) menu({ kind: 'add' }, point(e))
      }}
    >
      {bands.map(([kind, label, en]) => {
        const y = Math.min(...scene.nodes.filter((n) => n.kind === kind).map((n) => n.y))
        return (
          Number.isFinite(y) && (
            <div key={kind} className="band" style={{ top: view.y + y * view.z - (view.z < 0.9 ? 19 : 24) }}>
              {label} {view.z >= 0.9 && document.documentElement.lang !== 'en' && <b>{en}</b>}
              <i />
            </div>
          )
        )
      })}
      <div className="world" style={{ transform: `translate(${view.x}px,${view.y}px) scale(${view.z})` }}>
        <svg className="wires" width="1" height="1">
          {paintOrder(scene).map((w) => (
            <WirePath
              key={w.id}
              scene={scene}
              w={w}
              excluded={solo.excluded.has(w.id)}
              dim={!!highlight && !highlight.wires.has(w.id)}
              on={!!highlight?.wires.has(w.id)}
            />
          ))}
          {drag?.type === 'link' && (
            <path
              className={'draft ' + (drag.loop ? 'loop' : drag.near?.plugin ? 'side' : '')}
              d={curve(drag.origin, drag.end, drag.tap !== 'post', !!drag.near?.plugin).d}
            />
          )}
        </svg>
        {scene.nodes.map((n) => {
          const { w, h } = size(n)
          const dim = highlight && !highlight.nodes.has(n.id)
          const near = drag?.type === 'link' && drag.near?.node.id === n.id
          const status = n.kind === 'mixer' ? '' : guardState(s, n)
          return (
            <div
              key={n.id}
              data-node={n.id}
              data-solo-excluded={solo.isolated.has(n.id) || undefined}
              className={[
                'node',
                n.kind,
                status,
                isPhysical(n.device) ? 'physical' : '',
                n.bypass ? 'direct' : '',
                n.compact ? 'compact' : '',
                n.kind === 'mixer' && !n.detailedMeter ? 'mini-meter' : '',
                s.selected.includes(n.id) ? 'selected' : '',
                near ? 'near' : '',
                dim ? 'dim' : highlight ? 'glow' : '',
                red.includes(n.id) ? 'invalid' : '',
              ].join(' ')}
              onPointerEnter={() => {
                if (n.kind === 'destination') setHover(n.id)
              }}
              onPointerLeave={() => setHover('')}
              style={{ ...tint(n.color), left: n.x, top: n.y, width: w, height: h }}
            >
              {n.kind === 'mixer' ? (
                <Mixer node={n} preview={sort?.node.id === n.id ? sort.preview : undefined} />
              ) : (
                <EndpointCard node={n} />
              )}
              <Jacks node={n} start={start} />
            </div>
          )
        })}
        {drag?.type === 'move' && (
          <>
            {drag.gx !== undefined && <div className="guide x" style={{ left: drag.gx }} />}
            {drag.gy !== undefined && <div className="guide y" style={{ top: drag.gy }} />}
          </>
        )}
        {drag?.type === 'link' && drag.loop && (
          <div className="cross" style={{ left: drag.end.x, top: drag.end.y }}>
            ×
          </div>
        )}
      </div>
      {!scene.nodes.length && <Empty />}
      {highlight && <TraceBar scene={scene} target={target} highlight={highlight} />}
      <div className="zoom">
        <button {...iconHint(tr('缩小'))} onClick={() => zoomAt(1 / 1.15)}>
          <Minus size={13} />
        </button>
        <button data-hint={tr('重置为 100%')} onClick={() => center(1)}>
          {Math.round(view.z * 100)}%
        </button>
        <button {...iconHint(tr('放大'))} onClick={() => zoomAt(1.15)}>
          <Plus size={13} />
        </button>
        <button {...iconHint(tr('适应画布'))} onClick={() => fit()}>
          {view.z === 1 ? <Focus size={14} /> : <Maximize2 size={13} />}
        </button>
      </div>
    </div>
  )
}
