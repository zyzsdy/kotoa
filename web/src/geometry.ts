import { incoming, nodeOf, outgoing, type Point, type Scene, type Tap, type Track, type Wire } from './model'

export const GRID = 16
export const slotPitch = 28
export const snap = (x: number) => Math.round(x / GRID) * GRID
export const size = (n: Track) => {
  if (n.kind === 'source') return { w: 224, h: 84 }
  if (n.kind === 'destination') return { w: 260, h: 100 }
  const w = (n.compact ? 276 : 224) - (n.detailedMeter ? 0 : 2 * GRID)
  if (n.compact) return { w, h: n.collapsed ? 116 : 146 + slotPitch * Math.max(0, n.slots.length - 1) }
  return { w, h: n.collapsed ? 218 : 302 + slotPitch * Math.max(0, n.slots.length - 2) }
}
export const midX = (n: Track) => n.x + size(n).w / 2
export const midY = (n: Track) => n.y + size(n).h / 2

const bottomY = (n: Track) => n.y + size(n).h
const alignedEdges = (a: Track, b: Track) =>
  Math.abs(a.y - b.y) <= GRID || Math.abs(bottomY(a) - bottomY(b)) <= GRID

// Use a separate list so a display change never reorders the audio graph.
export function orderedMixers(scene: Scene) {
  const manual: Track[] = []
  const automatic: Track[] = []
  for (const n of scene.nodes) {
    if (n.kind !== 'mixer') continue
    if (n.liveOrder === undefined) automatic.push(n)
    else manual.push(n)
  }
  manual.sort((a, b) => a.liveOrder! - b.liveOrder!)
  automatic.sort((a, b) => midY(a) - midY(b) || a.y - b.y || a.x - b.x)

  // Group centers first. Measure from the first center, not the previous one,
  // so a series of small offsets cannot join separate rows.
  const lines: Track[][] = []
  for (const n of automatic) {
    const line = lines.at(-1)
    if (line && midY(n) - midY(line[0]) <= 2 * GRID) line.push(n)
    else lines.push([n])
  }

  // Compact and regular cards can also snap together by their top or bottom.
  // Merge whole lines to avoid splitting a center-aligned group.
  const rows: Track[][] = []
  for (const line of lines) {
    const row = rows.at(-1)
    if (row && line.some((n) => alignedEdges(row[0], n))) row.push(...line)
    else rows.push(line)
  }
  return manual.concat(rows.flatMap((row) => row.sort((a, b) => a.x - b.x)))
}

export function bounds(nodes: Track[]) {
  if (!nodes.length) return { left: 0, top: 0, w: 1088, h: 808 }
  const left = Math.min(...nodes.map((n) => n.x)),
    top = Math.min(...nodes.map((n) => n.y))
  const right = Math.max(...nodes.map((n) => n.x + size(n).w))
  const bottom = Math.max(...nodes.map(bottomY))
  return { left: left - 65, top: top - 38, w: right - left + 130, h: bottom - top + 68 }
}
export function freePlace(n: Track, all: Track[]) {
  const { w, h } = size(n)
  const original = n.x
  while (
    all.some(
      (m) =>
        m.x < n.x + w + 16 && m.x + size(m).w + 16 > n.x && m.y < n.y + h + 16 && m.y + size(m).h + 16 > n.y,
    )
  ) {
    n.x += 32
    if (n.x - original >= 640) {
      n.x = original
      n.y += 32
    }
  }
}
export function arrange(scene: Scene) {
  const layers = new Map<string, number>()
  const depth = (n: Track): number => {
    if (n.kind === 'source') return 0
    if (!layers.has(n.id)) {
      const up = incoming(scene, n.id)
        .filter((w) => !w.plugin)
        .map((w) => depth(nodeOf(scene, w.from)))
      layers.set(n.id, 1 + Math.max(0, ...up))
    }
    return layers.get(n.id)!
  }
  const mixers = scene.nodes.filter((n) => n.kind === 'mixer')
  const max = Math.max(1, ...mixers.map(depth))
  const rows = Array.from({ length: max + 2 }, () => [] as Track[])
  for (const n of scene.nodes) rows[n.kind === 'destination' ? max + 1 : depth(n)].push(n)
  const gap = 32
  const width = (row: Track[]) => row.reduce((sum, n) => sum + size(n).w + gap, -gap)
  const widest = Math.max(0, ...rows.map(width))
  const center = (n: Track, upstream: boolean) => {
    const edges = (upstream ? incoming : outgoing)(scene, n.id).filter((w) => !w.plugin)
    if (!edges.length) return midX(n)
    return edges.reduce((sum, w) => sum + midX(nodeOf(scene, upstream ? w.from : w.to)), 0) / edges.length
  }
  const position = (row: Track[], upstream: boolean) => {
    row.sort((a, b) => center(a, upstream) - center(b, upstream))
    let x = 80 + (widest - width(row)) / 2
    row.forEach((n) => {
      n.x = snap(x)
      x += size(n).w + gap
    })
  }
  let y = 48
  rows.forEach((row, i) => {
    if (!row.length) return
    position(row, true)
    row.forEach((n) => {
      n.y = y
    })
    y += snap(Math.max(...row.map((n) => size(n).h)) + (i === 0 ? 64 : 80))
  })
  position(rows[0], false)
}

export const rowY = (n: Track, i: number) => (n.collapsed ? 22 : (n.compact ? 55 : 60) + i * slotPitch)
export const tapY = (n: Track, tap: Tap) => {
  if (tap === 'post') return size(n).h
  if (n.collapsed) return 24
  if (tap === 'raw') return 42
  if (tap === 'pre') return size(n).h - (n.compact ? 62 : 178)
  return (
    rowY(
      n,
      n.slots.findIndex((p) => 'after:' + p.id === tap),
    ) + 7
  )
}
export const output = (n: Track, tap: Tap): Point => ({
  x: tap === 'post' ? midX(n) : n.x + size(n).w,
  y: n.y + tapY(n, tap),
})
export const input = (n: Track, plugin?: string): Point =>
  plugin
    ? {
        x: n.x,
        y:
          n.y +
          rowY(
            n,
            n.slots.findIndex((p) => p.id === plugin),
          ),
      }
    : { x: midX(n), y: n.y }
export const mainInputs = (s: Scene, n: Track) =>
  incoming(s, n.id)
    .filter((w) => !w.plugin)
    .sort((a, b) => midX(nodeOf(s, a.from)) - midX(nodeOf(s, b.from)))
export const spacing = (count: number) => Math.min(23, 112 / Math.max(1, count - 1))

export function magnet(scene: Scene, p: Point, zoom: number) {
  let best: { point: Point; node: Track; plugin?: string } | null = null
  let distance = 22 / zoom
  for (const n of scene.nodes) {
    if (n.kind === 'source') continue
    const ports = [undefined, ...n.slots.filter((f) => f.buses.length > 0).map((f) => f.id)]
    for (const id of ports) {
      const point = input(n, id)
      const extra = id ? 0 : Math.min(56, Math.max(0, mainInputs(scene, n).length - 1) * 11.5)
      const d = Math.hypot(Math.max(0, Math.abs(p.x - point.x) - extra), p.y - point.y)
      if (d < distance) {
        distance = d
        best = { point, node: n, plugin: id }
      }
    }
  }
  return best
}
export function curve(a: Point, b: Point, sideOut: boolean, sideIn: boolean) {
  const reach = Math.max(24, Math.min(138, 0.54 * Math.abs(sideIn || sideOut ? b.x - a.x : b.y - a.y)))
  const p = sideOut ? { x: a.x + reach, y: a.y } : { x: a.x, y: a.y + reach }
  const q = sideIn ? { x: b.x - reach, y: b.y } : { x: b.x, y: b.y - reach }
  return {
    d: `M ${a.x} ${a.y} C ${p.x} ${p.y} ${q.x} ${q.y} ${b.x} ${b.y}`,
    x: (a.x + 3 * p.x + 3 * q.x + b.x) / 8,
    y: (a.y + 3 * p.y + 3 * q.y + b.y) / 8,
  }
}
export function cable(scene: Scene, w: Wire) {
  const from = nodeOf(scene, w.from),
    to = nodeOf(scene, w.to)
  const a = output(from, w.tap),
    b = input(to, w.plugin)
  if (!w.plugin) {
    const lanes = mainInputs(scene, to)
    b.x += (lanes.indexOf(w) - (lanes.length - 1) / 2) * spacing(lanes.length)
  }
  const route = curve(a, b, w.tap !== 'post', !!w.plugin)
  // A long direct send can cross the entire bus row. Use a clear side lane.
  if (!w.plugin && w.tap === 'post' && b.y - a.y > 150) {
    const blockers = scene.nodes.filter(
      (n) =>
        n.y > a.y &&
        n.y + size(n).h < b.y &&
        n.x < Math.max(a.x, b.x) + 16 &&
        n.x + size(n).w > Math.min(a.x, b.x) - 16,
    )
    if (blockers.length) {
      const left = Math.min(...blockers.map((n) => n.x)) - 36
      const right = Math.max(...blockers.map((n) => n.x + size(n).w)) + 36
      const lane = Math.abs(left - a.x) < Math.abs(right - a.x) ? left : right
      // Finish the first bend above the row and start the last bend below it.
      // A pair of curves meeting halfway down the row cuts through card corners.
      const top = Math.min(...blockers.map((n) => n.y))
      const bottom = Math.max(...blockers.map((n) => n.y + size(n).h))
      const enter = curve(a, { x: lane, y: top }, false, false)
      const leave = curve({ x: lane, y: bottom }, b, false, false)
      route.d = enter.d + ' V ' + bottom + ' ' + leave.d
      route.x = lane
      route.y = (top + bottom) / 2
    }
  }
  if (!w.plugin && w.tap !== 'post' && b.y - a.y > 100) {
    // Bring the takeoff down the nearest gap instead of behind a neighbouring strip.
    const x = a.x + 50,
      y = b.y - 34
    route.d = `M${a.x},${a.y} C${x},${a.y} ${x},${y - 60} ${b.x},${b.y}`
    route.x = x
    route.y = (a.y + b.y) / 2
  }
  return route
}

export function align(n: Track, other: Track[], x: number, y: number, zoom: number) {
  let dx = Infinity,
    dy = Infinity,
    gx: number | undefined,
    gy: number | undefined
  const { w, h } = size(n)
  for (const m of other) {
    for (const [a, b] of [
      [x, m.x],
      [x + w / 2, midX(m)],
      [x + w, m.x + size(m).w],
    ]) {
      if (Math.abs(a - b) < Math.abs(dx)) {
        dx = b - a
        gx = b
      }
    }
    for (const [a, b] of [
      [y, m.y],
      [y + h / 2, midY(m)],
      [y + h, m.y + size(m).h],
    ]) {
      if (Math.abs(a - b) < Math.abs(dy)) {
        dy = b - a
        gy = b
      }
    }
  }
  const hx = Math.abs(dx) < 5 / zoom,
    hy = Math.abs(dy) < 5 / zoom
  return {
    x: hx ? x + dx : snap(x),
    y: hy ? y + dy : snap(y),
    gx: hx ? gx : undefined,
    gy: hy ? gy : undefined,
  }
}
