// SPDX-License-Identifier: AGPL-3.0-only
import { expect, test } from 'vitest'
import { annotate, effectChoices, groupEffects, readLibrary } from '../src/effects'
import { formatOf, isNative, nodeOf, slotFor, template, type Effect } from '../src/model'
import { readScenes } from '../src/sceneStore'

const legacy: Effect = {
  name: 'Sonic Maximizer',
  vendor: 'BBE Sound',
  type: 'vst:legacy',
  category: 'Effect',
  format: 'VST2',
  buses: [],
  layouts: [1, 2],
}
const modern: Effect = { ...legacy, type: 'vst:modern', category: 'Fx|EQ', format: 'VST3' }
const choices = (catalog: Effect[]) => effectChoices(catalog, 2, 'auto', '', false).filter(isNative)

test('restore both formats and old VST3 slots, recovering invalid format or layout metadata', () => {
  const scene = template()
  const old = slotFor(modern, 'before')
  delete old.format
  delete old.layouts
  nodeOf(scene, 'music').slots.push(old, slotFor(legacy, 'two'), slotFor(modern, 'three'))
  const backups: string[] = []
  const load = (raw: string) => readScenes({ getItem: () => raw, setItem: (_, value) => backups.push(value) })
  const saved = load(JSON.stringify([scene]))
  expect(saved.scenes).toEqual([scene])
  expect(nodeOf(saved.scenes[0], 'music').slots.slice(-3).map(formatOf)).toEqual(['VST3', 'VST2', 'VST3'])
  expect(backups).toEqual([])
  for (const invalid of [{ format: {} }, { layouts: '2' }, { layouts: [6] }]) {
    const damaged = template(false)
    const slot = slotFor(legacy, 'damaged')
    nodeOf(damaged, 'music').slots.push(slot)
    Object.assign(slot, invalid)
    const raw = JSON.stringify([damaged, scene])
    const result = load(raw)
    expect(result.scenes).toEqual([scene])
    expect(result.warning).toContain('备份')
    expect(backups.at(-1)).toBe(raw)
  }
})

test('the default choice is independent of scan order and does not change an existing VST2 slot', () => {
  const saved = slotFor(legacy, 'existing')
  const catalog = [legacy, modern]
  expect(choices(catalog)).toEqual([modern])
  expect(choices([modern, legacy])).toEqual([modern])
  expect(choices([{ ...legacy, vendor: ' bbe  SOUND ', name: 'SONIC maximizer' }, modern])).toEqual([modern])
  expect(choices([legacy])).toEqual([legacy])
  expect(catalog).toEqual([legacy, modern])
  expect(saved.type).toBe(legacy.type)
  expect(formatOf(saved)).toBe('VST2')
  expect(formatOf({ ...modern, format: undefined })).toBe('VST3')
})

test('keep distinct manufacturers, unidentified products and different shell entries separate', () => {
  for (const other of [{ vendor: 'Other' }, { vendor: '' }, { name: 'Sonic Maximizer Mono' }])
    expect(choices([{ ...legacy, ...other }, modern])).toHaveLength(2)
  expect(
    choices([
      { ...legacy, vendor: '' },
      { ...modern, vendor: '' },
    ]),
  ).toHaveLength(2)
  expect(choices([modern, { ...modern, type: 'vst:other' }])).toHaveLength(2)
})

test('honor manual format, text, bus and channel constraints before choosing a version', () => {
  const key = { ...legacy, buses: [{ index: 1, channels: 2 as const, name: 'Key' }] }
  const stereo: Effect = { ...modern, layouts: [2] }
  const list = [key, stereo]
  expect(effectChoices(list, 2, 'VST2', '', false)).toEqual([key])
  expect(effectChoices(list, 2, 'VST3', '', false)).toEqual([stereo])
  expect(effectChoices(list, 2, 'auto', 'vst2  BBE sonic', false)).toEqual([key])
  expect(effectChoices(list, 2, 'auto', 'sonic', true)).toEqual([key])
  expect(effectChoices(list, 1, 'auto', 'sonic', false)).toEqual([key])
  expect(effectChoices(list, 2, 'auto', 'sonic', false)).toEqual([stereo])
})

test('search a shell by product family and keep separate mono, stereo and Plus entries', () => {
  const waves: Effect[] = ['WLM Meter Mono', 'WLM Meter Stereo', 'WLM Plus Stereo'].flatMap((name) =>
    [legacy, modern].map((e) => ({
      ...e,
      vendor: 'Waves',
      name,
      type: e.type + name,
      layouts: [name.endsWith('Mono') ? 1 : 2],
    })),
  )
  expect(effectChoices(waves, 2, 'auto', 'Waves WLM Meters', false)).toEqual([waves[1], waves[3]])
  expect(effectChoices(waves, 2, 'auto', 'WLM Stereo', false)).toEqual([waves[3], waves[5]])
  expect(effectChoices(waves, 2, 'VST2', 'wlm meter stereo', false)).toEqual([waves[2]])
})

test('stars and notes belong to an exact plugin even when a VST3 equivalent exists', () => {
  const original = readLibrary(null)
  const starred = annotate(original, legacy.type, { starred: true })
  const next = annotate(starred, legacy.type, { note: '   Vocal  直播  ' })
  const saved = readLibrary(JSON.stringify(next))
  expect(original).toEqual({ group: 'list', marks: {} })
  expect(saved.marks[legacy.type]).toEqual({ starred: true, note: 'Vocal  直播' })
  const list = [modern, legacy]
  expect(effectChoices(list, 2, 'auto', '', false, saved.marks, true)).toEqual([legacy])
  expect(effectChoices(list, 2, 'auto', 'vOcal  直播 BBE', false, saved.marks)).toEqual([legacy])
  expect(effectChoices(list, 2, 'VST3', '直播', false, saved.marks)).toEqual([])
  expect(effectChoices(list, 2, 'auto', '直播', true, saved.marks, true)).toEqual([])
  expect(effectChoices(list, 2, 'auto', 'Fx/EQ', false, saved.marks)).toEqual([modern])
  const cleared = annotate(saved, legacy.type, { starred: false })
  expect(cleared.marks[legacy.type].note).toBe('Vocal  直播')
  expect(annotate(cleared, legacy.type, { note: ' ' })).toEqual(original)
  for (const broken of [
    '{}',
    '{',
    '{"group":"list","marks":[]}',
    '{"group":"vendor","marks":{"vst:a":{"starred":1}}}',
  ])
    expect(() => readLibrary(broken)).toThrow()
})

test('nested effect folders retain direct children and separate other vendor or category branches', () => {
  const direct = { ...modern, type: 'vst:direct', category: 'Fx' }
  const reverb = { ...modern, type: 'vst:reverb', category: 'Fx/Reverb', vendor: ' bbe  Sound ' }
  const hall = { ...modern, type: 'vst:hall', category: ' fx | Reverb |Hall|', vendor: 'FabFilter' }
  const room = { ...modern, type: 'vst:room', category: 'Fx\\Reverb\\Room' }
  const unknown = { ...modern, type: 'vst:unclassified', category: '| / ', vendor: '  ' }
  const list = [direct, reverb, hall, room, unknown]
  expect(groupEffects(list, 'list')).toMatchObject({ effects: list, folders: [] })
  expect(
    groupEffects(list, 'vendor')
      .folders.map((f) => f.count)
      .sort(),
  ).toEqual([1, 1, 3])
  const { folders } = groupEffects(list, 'category')
  expect(folders).toHaveLength(2)
  expect(folders.find((f) => f.count === 1)?.effects).toEqual([unknown])
  const fx = folders.find((f) => f.name === 'Fx')!
  expect(fx.count).toBe(4)
  expect(fx.effects).toEqual([direct])
  expect(fx.folders).toMatchObject([
    {
      name: 'Reverb',
      count: 3,
      effects: [reverb],
      folders: [
        { name: 'Hall', effects: [hall] },
        { name: 'Room', effects: [room] },
      ],
    },
  ])
})
