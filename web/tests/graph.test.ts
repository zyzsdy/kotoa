import { describe, expect, it } from 'vitest'
import {
  checkScene,
  exclusivePeriod,
  feedbackPath,
  impact,
  newNode,
  newScene,
  nodeOf,
  removePlugin,
  setExclusive,
  slotFor,
  stock,
  template,
  rebind,
  sendLevel,
  soloRoutes,
  virtualDevices,
  trace,
  type Wire,
} from '../src/model'
import { align, arrange, bounds, cable, input, magnet, orderedMixers, output, size } from '../src/geometry'

describe('routing', () => {
  it('solos the main signal through downstream buses without leaking other inputs or sidechains', () => {
    const scene = template()
    const voice = nodeOf(scene, 'voice')
    const music = nodeOf(scene, 'music')
    const heard = (id: string) =>
      trace(scene, id)
        .heard.map((n) => n.id)
        .sort()
    scene.wires.push({ id: 'parallel', from: 'usb', to: 'obs', tap: 'post' })
    voice.solo = true
    expect(heard('obs')).toEqual(['usb'])
    expect(heard('phones')).toEqual([])
    expect(heard('meeting')).toEqual(['usb'])
    expect(soloRoutes(scene).excluded.has('parallel')).toBe(true)
    expect(soloRoutes(scene).isolated).toEqual(new Set(['music', 'call', 'monitor']))
    music.solo = true
    expect(heard('obs')).toEqual(['player', 'usb'])
    expect(heard('phones')).toEqual(['player'])
    voice.solo = false
    expect(heard('obs')).toEqual(['player'])
    expect(heard('meeting')).toEqual([])
    expect(trace(scene, 'obs').wires.has('voice-music')).toBe(true)
    music.mute = true
    expect(heard('obs')).toEqual([])
    expect(heard('phones')).toEqual(['player'])
    music.mute = music.solo = false
    nodeOf(scene, 'master').solo = true
    expect(heard('obs')).toEqual(['player', 'return', 'usb'])
    expect(heard('meeting')).toEqual([])
    expect(heard('phones')).toEqual([])
    nodeOf(scene, 'master').solo = false
    expect(soloRoutes(scene).excluded.size).toBe(0)
    expect(heard('phones')).toEqual(['player', 'return'])
  })

  it('keeps silent sends connected, tracing main and sidechain levels independently', () => {
    const scene = template()
    const wire = (id: string) => scene.wires.find((w) => w.id === id)!
    expect(scene.wires.every((w) => sendLevel(w) === 1)).toBe(true)
    wire('voice-master').sendLevel = 0
    wire('voice-meeting').sendLevel = 0.01
    checkScene(scene)
    expect(trace(scene, 'obs').heard.map((n) => n.id)).not.toContain('usb')
    expect(trace(scene, 'obs').wires.has('voice-music')).toBe(true)
    expect(trace(scene, 'meeting').heard.map((n) => n.id)).toEqual(['usb'])
    wire('voice-music').sendLevel = 0
    expect(trace(scene, 'obs').wires.has('voice-music')).toBe(false)
    expect(feedbackPath(scene, 'music', 'voice')).toBeTruthy()
    wire('voice-master').sendLevel = 1
    expect(trace(scene, 'obs').heard.map((n) => n.id)).toContain('usb')
    scene.wires.push({ ...wire('voice-master'), id: 'duplicate', sendLevel: 0.25 })
    expect(() => checkScene(scene)).toThrow('相同连线')
  })

  it('scopes exclusive periods to a single WASAPI endpoint, including repeated references', () => {
    const scene = template()
    expect(scene.wasapiExclusive).toBeUndefined()
    const headphones = { id: 'render:studio', kind: 'destination', name: 'Studio', state: 'guarded' } as const
    rebind(scene, 'phones', headphones)
    rebind(scene, 'meeting', headphones)
    setExclusive(scene, headphones.id, 0)
    checkScene(scene)
    expect(exclusivePeriod(scene, nodeOf(scene, 'meeting').device)).toBe(0)
    setExclusive(scene, headphones.id, 5)
    expect(scene.wasapiExclusive).toEqual([{ device: headphones.id, periodMs: 5 }])
    for (const invalid of [
      null,
      {},
      [null],
      [...scene.wasapiExclusive!, ...scene.wasapiExclusive!],
      ...['unbound:input', 'mic:1', 'obs:1', 'process:fake', 'render:unbound', 'asio:out:x'].map((device) => [
        { device, periodMs: 0 },
      ]),
      ...[undefined, -1, 1, true, '10', 10.5].map((periodMs) => [{ device: headphones.id, periodMs }]),
    ])
      expect(() => checkScene(Object.assign({}, scene, { wasapiExclusive: invalid }))).toThrow('WASAPI')
    const replacement = { ...headphones, id: 'render:new' }
    rebind(scene, 'phones', replacement)
    expect(exclusivePeriod(scene, replacement.id)).toBeUndefined()
    expect(exclusivePeriod(scene, headphones.id)).toBe(5)
    rebind(scene, 'meeting', replacement)
    expect(scene.wasapiExclusive).toBeUndefined()
    checkScene(scene)
  })
  it('supports OBS without a virtual backend and validates the ASIO switch', () => {
    for (const scene of [newScene('Empty'), template(false)]) {
      expect(scene).toMatchObject({ backend: 'none', asioEnabled: false })
      expect(virtualDevices(scene.backend).map((d) => d.id)).toEqual(['obs:1', 'obs:2', 'obs:3', 'obs:4'])
      checkScene(scene)
      expect(() => checkScene(Object.assign({}, scene, { asioEnabled: 'false' }))).toThrow('ASIO')
      delete scene.asioEnabled
      checkScene(scene)
    }
  })
  it('templates are valid, fixed IDs are stable per scene', () => {
    for (const call of [false, true]) {
      const scene = template(call)
      checkScene(scene)
      for (const w of scene.wires) expect(cable(scene, w).d).not.toMatch(/NaN|undefined/)
    }
  })
  it('distinguishes an audible source and a sidechain control', () => {
    const g = template()
    const meeting = trace(g, 'meeting')
    expect(meeting.echo).toBe(false)
    expect(meeting.heard.map((s) => s.id)).toEqual(['usb'])
    const mix = trace(g, 'music')
    expect(mix.heard.map((s) => s.id)).toEqual(['player'])
    expect(mix.nodes.has('voice')).toBe(true)
    expect(mix.mainNodes.has('voice')).toBe(false)
    expect(mix.mainNodes.has('music')).toBe(true)
    const phones = trace(g, 'phones')
    expect(phones.nodes.has('voice')).toBe(false)
    expect(phones.wires.has('voice-music')).toBe(false)
    expect(phones.heard.map((s) => s.id).sort()).toEqual(['player', 'return'])
    expect(trace(g, 'obs').heard).toHaveLength(3)
    expect(trace(g, 'meeting', {}, new Set(['mic:1'])).heard).toHaveLength(0)
    nodeOf(g, 'voice').mute = true
    expect(trace(g, 'meeting').heard).toHaveLength(0)
    expect(trace(g, 'music').nodes.has('voice')).toBe(true)
    g.wires.find((w) => w.plugin)!.tap = 'post'
    expect(trace(g, 'music').nodes.has('voice')).toBe(false)
  })
  it('includes all references of one output in echo detection', () => {
    const g = template()
    g.nodes.push({ ...nodeOf(g, 'meeting'), id: 'second' })
    g.wires.push({ id: 'echo', from: 'call', to: 'second', tap: 'post' })
    checkScene(g)
    expect(trace(g, 'meeting').echo).toBe(true)
    expect(trace(g, 'second').echo).toBe(true)
    g.nodes.push({ ...nodeOf(g, 'return'), id: 'copy' })
    g.wires.push({ id: 'duplicate', from: 'copy', to: 'meeting', tap: 'post' })
    expect(trace(g, 'meeting').sources).toHaveLength(2)
  })
  it('keeps the single cable independent of OBS and follows a rebound conference app', () => {
    const g = template()
    expect(g.backend).toBe('cable')
    expect(nodeOf(g, 'obs').device).toBe('obs:1')
    expect(nodeOf(g, 'meeting').device).toBe('mic:1')
    const id = 'process:c:/apps/meeting.exe'
    rebind(g, 'return', { id, name: 'meeting.exe', kind: 'source', state: 'online' })
    g.wires.push({ id: 'call-echo', from: 'call', to: 'meeting', tap: 'post' })
    checkScene(g)
    expect(nodeOf(g, 'meeting').returnDevice).toBe(id)
    expect(trace(g, 'meeting').echo).toBe(true)
    expect(virtualDevices('cable').length).toBe(5)
    expect(virtualDevices('banana').length).toBe(8)
    expect(virtualDevices('native').length).toBe(12)
    for (const invalid of ['obs:1', 'process:', 'mic:2']) {
      nodeOf(g, 'player').device = invalid
      expect(() => checkScene(g)).toThrow()
    }
  })
  it('traces through active auxiliary inputs only as far as a mid-chain tap', () => {
    const g = template()
    const music = nodeOf(g, 'music')
    music.slots.unshift(slotFor(stock[1], 'before'))
    const w = g.wires.find((w) => w.id === 'music-monitor')!
    w.tap = 'after:before'
    expect(trace(g, 'phones').nodes.has('voice')).toBe(false)
    music.slots.reverse()
    expect(trace(g, 'phones').nodes.has('voice')).toBe(true)
    expect(trace(g, 'phones', { compress: '缺失插件' }).nodes.has('voice')).toBe(false)
    music.slots[0].bypass = true
    expect(trace(g, 'phones').nodes.has('voice')).toBe(false)
    expect(removePlugin(g, 'compress', stock[2])).toBe(0)
    expect(removePlugin(g, 'compress')).toBe(1)
    expect(removePlugin(g, 'before')).toBe(1)
    checkScene(g)
  })
  it('rejects indirect feedback through a bypassed plugin', () => {
    const g = template()
    nodeOf(g, 'music').slots[0].bypass = true
    expect(feedbackPath(g, 'music', 'voice')).toEqual(['music', 'voice', 'music'])
    expect(feedbackPath(g, 'music', 'music')).toEqual(['music', 'music'])
    expect(feedbackPath(g, 'music', 'meeting')).toBeNull()
    g.wires.push({ id: 'cycle', from: 'music', to: 'voice', tap: 'post' })
    expect(() => checkScene(g)).toThrow('反馈')
  })
  it('rejects arbitrary source taps, dangling buses, duplicate wires and bad levels', () => {
    for (const w of [
      { id: 'bad', from: 'usb', to: 'music', tap: 'pre' },
      { id: 'bad', from: 'usb', to: 'music', tap: 'post', bus: 4, plugin: 'compress' },
      { id: 'bad', from: 'voice', to: 'music', tap: 'after:missing' },
      { id: 'bad', from: 'meeting', to: 'music', tap: 'post' },
      { ...template().wires[0], id: 'bad' },
    ] as Wire[]) {
      const g = template()
      g.wires.push(w)
      expect(() => checkScene(g)).toThrow()
    }
    const bad = template()
    bad.nodes[0].db = NaN
    expect(() => checkScene(bad)).toThrow()
  })
  it('reports plugin impact without including a dry monitor', () => {
    const routes = impact(template(), 'compress')
    expect(routes.nodes.has('obs')).toBe(true)
    expect(routes.nodes.has('phones')).toBe(false)
    expect(routes.nodes.has('meeting')).toBe(false)
  })
  it('revisits a mixer when a second route reaches it before the sidechain', () => {
    const g = template()
    expect(impact(g, 'gate').nodes.has('phones')).toBe(false)
    g.wires.push({ id: 'also-main', from: 'voice', to: 'music', tap: 'post' })
    checkScene(g)
    expect(impact(g, 'gate').nodes.has('phones')).toBe(true)
    const t = trace(g, 'phones')
    expect(t.mainNodes.has('voice')).toBe(true)
  })
})

describe('layout', () => {
  it('packs mini mixers at their actual width and keeps preset cables centered', () => {
    const preset = template()
    for (const [from, to] of [
      ['usb', 'voice'],
      ['player', 'music'],
      ['return', 'call'],
    ]) {
      expect(output(nodeOf(preset, from), 'post').x).toBe(input(nodeOf(preset, to)).x)
    }
    const scene = newScene('Meters')
    scene.nodes = [newNode('mixer', 'A'), newNode('mixer', 'B', { compact: true, collapsed: true })]
    arrange(scene)
    const mini = bounds(scene.nodes)
    for (const n of scene.nodes) n.detailedMeter = true
    arrange(scene)
    expect(bounds(scene.nodes)).toMatchObject({ w: mini.w + 64, h: mini.h })
  })

  it('reads each canvas row left to right across different mixer heights and alignments', () => {
    const scene = newScene('Live')
    const full = newNode('mixer', 'Full', { x: 368, y: 32 })
    const compact = newNode('mixer', 'Compact', { x: 48, compact: true })
    const lower = newNode('mixer', 'Lower', { x: 0, y: 384 })
    scene.nodes = [lower, full, compact]
    const difference = size(full).h - size(compact).h
    for (const offset of [0, difference / 2, difference]) {
      compact.y = full.y + offset
      expect(orderedMixers(scene)).toEqual([compact, full, lower])
    }
    compact.y = 768
    expect(orderedMixers(scene)).toEqual([full, lower, compact])
    expect(scene.nodes).toEqual([lower, full, compact])
  })

  it('keeps manual ranks before new mixers and does not chain small vertical offsets across rows', () => {
    const scene = newScene('Live')
    const first = newNode('mixer', 'First', { x: 640, y: 800, liveOrder: 0 })
    const second = newNode('mixer', 'Second', { x: 96, y: 16, liveOrder: 1 })
    const right = newNode('mixer', 'Right', { x: 640, y: 0 })
    const left = newNode('mixer', 'Left', { x: 320, y: 24 })
    const next = newNode('mixer', 'Next', { x: 0, y: 48 })
    scene.nodes = [next, second, right, first, left]
    expect(orderedMixers(scene)).toEqual([first, second, left, right, next])
  })

  it('keeps a shared center line together when another strip snaps to the top edge', () => {
    const scene = newScene('Live')
    const full = newNode('mixer', 'Full', { x: 320 })
    const top = newNode('mixer', 'Top', { x: 640, compact: true })
    const centered = newNode('mixer', 'Centered', {
      x: 0,
      y: (size(full).h - size(top).h) / 2,
      compact: true,
    })
    scene.nodes = [top, full, centered]
    expect(orderedMixers(scene)).toEqual([centered, full, top])
  })

  it('places cascades below primary strips and no cards overlap', () => {
    const g = template()
    g.nodes.push(newNode('mixer', '总线', { id: 'extra' }))
    g.wires.push({ id: 'new', from: 'master', to: 'extra', tap: 'post' })
    arrange(g)
    for (const w of g.wires.filter((w) => !w.plugin)) {
      const a = nodeOf(g, w.from),
        b = nodeOf(g, w.to)
      expect(a.y + size(a).h).toBeLessThan(b.y)
    }
    for (const a of g.nodes)
      for (const b of g.nodes)
        if (a !== b && a.y === b.y && a.x <= b.x) expect(a.x + size(a).w).toBeLessThan(b.x)
    expect(bounds(g.nodes).w).toBeGreaterThan(700)
  })
  it('follows a sidechain instance when the slot moves', () => {
    const s = template(),
      music = nodeOf(s, 'music')
    const before = input(music, 'compress')
    music.slots.unshift(slotFor(stock[0], 'extra'))
    const after = input(music, 'compress')
    expect(after.y - before.y).toBe(28)
    expect(magnet(s, after, 1)?.plugin).toBe('compress')
    expect(output(music, 'raw').x).toBe(music.x + size(music).w)
    const snapped = align(music, [nodeOf(s, 'voice')], 355, 178, 1)
    expect(snapped.y).toBe(176)
    expect(snapped.x % 16).toBe(0)
  })
})
