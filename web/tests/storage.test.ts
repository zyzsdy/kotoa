import { expect, it } from 'vitest'
import { checkScene, miniMixerIds, nodeOf, template } from '../src/model'
import { readScenes, sceneKey } from '../src/sceneStore'

function fixture(raw: string, full = false) {
  const writes = new Map<string, string>()
  const result = readScenes({
    getItem: () => raw,
    setItem: (key, value) => {
      if (full) throw Error('quota')
      writes.set(key, value)
    },
  })
  return { ...result, writes }
}

it('accepts a valid library without writing anything', () => {
  const scenes = [template(), template(false)]
  const result = fixture(JSON.stringify(scenes))
  expect(result.scenes).toEqual(scenes)
  expect(result.writable).toBe(true)
  expect(result.writes.size).toBe(0)
})
it('keeps legacy pins until the bar is customised and preserves an explicit monitor stop', () => {
  const legacy = template()
  delete legacy.loudnessSource
  nodeOf(legacy, 'music').pinned = false
  const scene = fixture(JSON.stringify([legacy])).scenes[0]
  expect(scene.loudnessSource).toBe('master')
  expect(miniMixerIds(scene).has('music')).toBe(false)
  scene.miniMixers = ['music']
  expect([...miniMixerIds(scene)]).toEqual(['music'])
  scene.miniMixers = []
  scene.loudnessSource = ''
  expect(fixture(JSON.stringify([scene])).scenes[0]).toEqual(scene)
  expect(miniMixerIds(scene).size).toBe(0)
  for (const miniMixers of [['music', 'music'], ['usb'], ['obs'], ['removed'], null]) {
    expect(() => checkScene(Object.assign(template(), { miniMixers }))).toThrow('悬浮条')
  }
  for (const loudnessSource of ['usb', 'removed', false, null]) {
    expect(() => checkScene(Object.assign(template(), { loudnessSource }))).toThrow('响度')
  }
})
it('keeps correct entries and backs up the exact bytes of a partially damaged library', () => {
  const good = template()
  const bad = template()
  bad.nodes[0].device = 'mic:3'
  const badBus = template()
  badBus.nodes.find((n) => n.id === 'music')!.slots[0].buses[0].index = 14
  const raw = JSON.stringify([bad, good, badBus, good, null])
  const result = fixture(raw)
  expect(result.scenes).toEqual([good])
  expect(result.writes.size).toBe(1)
  expect([...result.writes.keys()][0].startsWith(sceneKey + '.recovery.')).toBe(true)
  expect([...result.writes.values()]).toEqual([raw])
  expect(result.warning).toContain('备份')
})
it('will not auto-overwrite corrupt data if there is no room for backup', () => {
  const result = fixture('{truncated', true)
  expect(result.scenes).toHaveLength(1)
  expect(result.writable).toBe(false)
  expect(result.warning).toContain('暂停')
})

it('backs up 0.1 presets, preserves edits and keeps custom driver assignments intact', () => {
  const old = template()
  Reflect.deleteProperty(old, 'backend')
  const port = (id: string) => old.nodes.find((t) => t.id === id)!
  port('player').device = 'play:1'
  port('return').device = 'play:2'
  port('obs').device = 'mic:1'
  port('meeting').device = 'mic:2'
  port('meeting').returnDevice = 'play:2'
  port('voice').db = -11
  port('usb').device = 'capture:user-mic'
  const raw = JSON.stringify([old])
  const result = fixture(raw)
  expect([...result.writes.values()]).toEqual([raw])
  const updated = result.scenes[0]
  expect(updated.backend).toBe('cable')
  expect(updated.wires).toEqual(old.wires)
  expect(updated.nodes.find((t) => t.id === 'obs')?.device).toBe('obs:1')
  expect(updated.nodes.find((t) => t.id === 'voice')?.db).toBe(-11)
  expect(updated.nodes.find((t) => t.id === 'usb')?.device).toBe('capture:user-mic')
  expect(updated.nodes.find((t) => t.id === 'meeting')?.returnDevice).toBe('unbound:process:2')
  expect(fixture(raw, true).writable).toBe(false)
  port('meeting').device = 'mic:4'
  const custom = fixture(JSON.stringify([old])).scenes[0]
  expect(custom.backend).toBe('native')
  expect(custom.nodes).toEqual(old.nodes)
})

it('upgrades old preset spacing once, retaining edited names, faders and custom positions', () => {
  const legacy = template()
  delete legacy.layoutVersion
  delete legacy.preset
  for (const n of legacy.nodes) {
    delete n.preset
    if (n.y >= 528) n.y -= 56
  }
  legacy.nodes.find((n) => n.id === 'usb')!.name = 'USB 麦克风'
  legacy.nodes.find((n) => n.id === 'phones')!.name = 'Studio 2'
  const music = legacy.nodes.find((n) => n.id === 'music')!
  music.name = 'Custom'
  music.db = -11.05
  legacy.nodes.find((n) => n.id === 'monitor')!.y = 814
  const saved = fixture(JSON.stringify([legacy])).scenes[0]
  expect(saved.nodes.find((n) => n.id === 'master')?.y).toBe(528)
  expect(saved.nodes.find((n) => n.id === 'monitor')?.y).toBe(814)
  expect(saved.nodes.find((n) => n.id === 'music')).toEqual({ ...music, x: music.x + 16 })
  expect(saved.nodes.find((n) => n.id === 'usb')?.name).toBe('麦克风')
  expect(saved.nodes.find((n) => n.id === 'phones')?.name).toBe('Studio 2')
  expect(fixture(JSON.stringify([saved])).scenes[0]).toEqual(saved)
})

it('keeps mixer centers fixed when opening saved wide cards and never shifts them twice', () => {
  const scene = template()
  scene.layoutVersion = 2
  const music = scene.nodes.find((n) => n.id === 'music')!
  music.detailedMeter = true
  const master = scene.nodes.find((n) => n.id === 'master')!
  master.x = -91
  master.detailedMeter = false
  const saved = fixture(JSON.stringify([scene])).scenes[0]
  expect(saved.layoutVersion).toBe(3)
  for (const n of scene.nodes) {
    const x = n.kind === 'mixer' && !n.detailedMeter ? n.x + 16 : n.x
    expect(saved.nodes.find((item) => item.id === n.id)).toEqual({ ...n, x })
  }
  expect(fixture(JSON.stringify([saved])).scenes[0]).toEqual(saved)
})
