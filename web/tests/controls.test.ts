// SPDX-License-Identifier: AGPL-3.0-only
import { expect, it } from 'vitest'
import { defaultParams, paramSpecs, validParams } from '../src/builtins'
import {
  checkScene,
  dbText,
  limitDb,
  mixerDefaults,
  nodeOf,
  rebind,
  sendLevel,
  slotFor,
  stock,
  supportsChannels,
  template,
  trace,
} from '../src/model'
import { readScenes } from '../src/sceneStore'

function legacy() {
  const scene = template()
  for (const n of scene.nodes) {
    for (const key of [...Object.keys(mixerDefaults), 'channelMode']) Reflect.deleteProperty(n, key)
    for (const slot of n.slots) delete slot.params
  }
  nodeOf(scene, 'usb').channels = 1
  nodeOf(scene, 'voice').slots[0].name = '噪声门'
  return scene
}

function restore(scene: ReturnType<typeof template>) {
  const raw = JSON.stringify([scene])
  const writes = new Map<string, string>()
  const result = readScenes({
    getItem: () => raw,
    setItem: (key, value) => {
      writes.set(key, value)
    },
  })
  return { ...result, writes, raw, saved: result.scenes[0] }
}

it('rounds fader edits to tenths without changing saved gains when loading a scene', () => {
  const scene = template()
  nodeOf(scene, 'music').db = -8.45
  const gain = nodeOf(restore(scene).saved, 'music').db
  expect(gain).toBe(-8.45)
  expect(dbText(gain)).toBe('-8.45 dB')
  expect(limitDb(-8.46)).toBe(-8.5)
  expect(limitDb(3.44)).toBe(3.4)
  expect(limitDb(-60.1)).toBe(-60)
  expect(limitDb(12.1)).toBe(12)
})

it('restores solo and send levels without altering older scenes or accepting corrupt controls', () => {
  const scene = template()
  for (const n of scene.nodes) delete n.solo
  const old = restore(scene)
  expect(old.warning).toBe('')
  expect(old.saved.nodes.some((n) => n.solo)).toBe(false)
  expect(old.saved.wires.every((w) => sendLevel(w) === 1)).toBe(true)
  nodeOf(scene, 'voice').solo = true
  scene.wires[0].sendLevel = 0
  scene.wires[1].sendLevel = 0.75
  expect(restore(scene).saved).toEqual(scene)
  for (const value of [-0.01, 1.01, null, false, '0.5', Infinity, NaN]) {
    Object.assign(scene.wires[0], { sendLevel: value })
    expect(() => checkScene(scene)).toThrow('发送量')
    const { writes, raw, warning } = restore(scene)
    expect(warning).toContain('无法读取')
    expect([...writes.values()]).toEqual([raw])
  }
  delete scene.wires[0].sendLevel
  nodeOf(scene, 'usb').solo = true
  expect(() => checkScene(scene)).toThrow('独奏')
})

it('upgrades legacy microphones without folding a one-sided signal before the user can select L or R', () => {
  const old = legacy()
  const { saved, warning } = restore(old)
  expect(warning).toBe('')
  expect(nodeOf(saved, 'usb')).toMatchObject({ channels: 2, channelMode: 'auto' })
  expect(nodeOf(saved, 'voice')).toMatchObject({ ...mixerDefaults, channels: 1 })
  expect(nodeOf(saved, 'voice').slots[0]).toMatchObject({ name: '噪声门限', params: defaultParams('gate') })
  expect(restore(saved).saved).toEqual(saved)
  old.wires.push({ id: 'direct', from: 'usb', to: 'phones', tap: 'post' })
  expect(nodeOf(restore(old).saved, 'usb')).toMatchObject({ channels: 2, channelMode: 'sum' })
})

it('backs up and moves legacy width to the strip, retaining tap identities and other slots', () => {
  const old = legacy()
  const widen = {
    name: '立体声扩展',
    type: 'width',
    vendor: 'Kotoa',
    buses: [],
    category: 'stereo',
    layouts: [2] as 2[],
  }
  const music = nodeOf(old, 'music')
  music.slots.unshift({ ...slotFor(widen, 'off'), bypass: true })
  music.slots.push(slotFor(widen, 'wide'), slotFor(widen, 'wider'))
  old.wires.push(
    { id: 'before', from: 'music', to: 'obs', tap: 'after:off' },
    { id: 'after', from: 'music', to: 'phones', tap: 'after:wider' },
    { id: 'overlap', from: 'music', to: 'phones', tap: 'pre' },
    { id: 'monitor-wide', from: 'music', to: 'monitor', tap: 'after:wide' },
  )
  const { saved, writes, raw, warning } = restore(old)
  expect([...writes.values()]).toEqual([raw])
  expect(warning).toContain('宽度')
  expect(warning).toContain('合并了重复连线')
  expect(nodeOf(saved, 'music').width).toBe(-44)
  expect(nodeOf(saved, 'music').slots.map((p) => p.id)).toEqual(['compress'])
  expect(saved.wires.find((w) => w.id === 'before')?.tap).toBe('raw')
  expect(saved.wires.find((w) => w.id === 'monitor-wide')?.tap).toBe('pre')
  expect(saved.wires.filter((w) => w.from === 'music' && w.to === 'phones').map((w) => w.id)).toEqual([
    'overlap',
  ])
  expect(restore(saved).saved).toEqual(saved)
  expect(restore(saved).writes.size).toBe(0)
})

it('keeps settings per instance and per device reference, returning to auto when switching devices', () => {
  const s = template()
  const usb = nodeOf(s, 'usb')
  const mic = {
    id: 'capture:one',
    name: 'Mic',
    state: 'online' as const,
    kind: 'source' as const,
    channels: 2,
  }
  rebind(s, usb.id, mic)
  usb.channelMode = 'left'
  const other = { ...usb, id: 'backup', channelMode: 'right' as const }
  s.nodes.push(other)
  rebind(s, usb.id, mic)
  expect(usb.channelMode).toBe('left')
  const music = nodeOf(s, 'music')
  Object.assign(music, { pan: 81, width: -36, invert: true, swap: true, bypass: true })
  const a = slotFor(stock[4]),
    b = slotFor(stock[4])
  a.params!.mode = 2
  expect(b.params!.mode).toBe(0)
  music.slots.push(a, b)
  expect(restore(s).saved).toEqual(s)
  rebind(s, usb.id, { ...mic, id: 'capture:two' })
  expect(usb.channelMode).toBe('auto')
  expect(other.channelMode).toBe('right')
})

it('validates each builtin and rejects invalid controls or damaged parameters', () => {
  expect(stock.map((p) => p.type)).toEqual(['gate', 'eq', 'duck', 'limit', 'mono'])
  expect(supportsChannels(stock[4], 1)).toBe(false)
  expect(supportsChannels(stock[4], 2)).toBe(true)
  for (const { type } of stock) {
    const values = defaultParams(type)!
    expect(validParams(type, values)).toBe(true)
    expect(validParams(type, { ...values, unknown: 0 })).toBe(false)
    for (const { key, min, max } of paramSpecs(type)!) {
      for (const bad of [NaN, Infinity, min - 1, max + 1])
        expect(validParams(type, { ...values, [key]: bad })).toBe(false)
    }
  }
  expect(validParams('mono', { mode: 0.5 })).toBe(false)
  for (const bad of [
    { pan: -101 },
    { width: 101 },
    { swap: 1 },
    { invert: null },
    { bypass: 'false' },
    { solo: 1 },
    { solo: null },
    { liveOrder: -1 },
    { liveOrder: 1.5 },
    { liveOrder: '2' },
    { detailedMeter: 'false' },
    { channelMode: 'left' },
  ]) {
    const scene = template()
    Object.assign(nodeOf(scene, 'music'), bad)
    expect(() => checkScene(scene)).toThrow()
  }
  const broken = template()
  delete nodeOf(broken, 'voice').slots[0].params!.hold
  const { writes, raw, warning } = restore(broken)
  expect([...writes.values()]).toEqual([raw])
  expect(warning).toContain('无法读取')
  delete nodeOf(broken, 'voice').slots[0].params
  expect(restore(broken).warning).toContain('无法读取')
  const partial = template()
  Reflect.deleteProperty(nodeOf(partial, 'usb'), 'channelMode')
  expect(restore(partial).warning).toContain('无法读取')
})

it('traces the dry signal through a bypassed strip, keeping post mute and raw routing independent', () => {
  const s = template()
  const music = nodeOf(s, 'music')
  const audible = (target: string) => trace(s, target).heard.map((t) => t.id)
  music.db = -60
  expect(audible('obs')).not.toContain('player')
  expect(trace(s, 'obs').wires.has('voice-music')).toBe(true)
  music.bypass = true
  expect(audible('obs')).toContain('player')
  expect(trace(s, 'obs').wires.has('voice-music')).toBe(false)
  music.mute = true
  expect(audible('obs')).not.toContain('player')
  expect(audible('phones')).toContain('player')
})

it('preserves ASIO channel identity, direction, channel mode and scene buffer', () => {
  const scene = template()
  const key = '{00000000-1234-1234-1234-123456789ABC}'
  const mic = nodeOf(scene, 'usb')
  mic.device = 'asio:in:' + key + ':2:4c:52'
  mic.channelMode = 'right'
  nodeOf(scene, 'phones').device = 'asio:out:' + key + ':0:41'
  scene.asioBuffer = 64
  scene.asioRate = 96000
  expect(restore(scene).saved).toEqual(scene)
  mic.device = 'asio:in:' + key + ':3:41'
  expect(restore(scene).saved).toEqual(scene)
  scene.asioRate = 96001
  expect(() => checkScene(scene)).toThrow()
  scene.asioRate = 0
  for (const bad of [-1, 0.5, 4096]) {
    scene.asioBuffer = bad
    expect(() => checkScene(scene)).toThrow()
  }
  scene.asioBuffer = 0
  for (const bad of [
    'out:' + key + ':0:41',
    'in:' + key + ':256:41',
    'in:' + key + ':0:xx',
    'in:fake:0:41',
  ]) {
    mic.device = 'asio:' + bad
    expect(() => checkScene(scene)).toThrow()
  }
})
