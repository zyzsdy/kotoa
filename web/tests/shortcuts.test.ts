// SPDX-License-Identifier: AGPL-3.0-only
import { expect, test } from 'vitest'
import { stock, checkScene, template, nodeOf, removePlugin } from '../src/model'
import { readScenes } from '../src/sceneStore'
import {
  catalog,
  bindingError,
  applyStep,
  overlay,
  protect,
  readTarget,
  targetId,
  validNetwork,
  validInput,
  operation,
  nextStep,
  type Shortcut,
  type Target,
  type Mode,
} from '../src/shortcuts'

function example() {
  const scene = template()
  const specs = catalog(scene, [scene])
  const action = (target: Target, mode: Mode = 'press') => operation(specs.get(targetId(target))!, mode)
  const binding = (mode: Mode, target: Target): Shortcut => ({
    id: 'b',
    name: 'name',
    mode,
    enabled: true,
    remote: true,
    inputs: [],
    steps: [[action(target, mode)]],
  })
  return { scene, specs, action, binding }
}

test('scope, unplugged targets, plugin replacement and self conflicts', () => {
  const { scene, specs, binding } = example()
  const b = binding('toggle', { key: 'slot', node: 'voice', slot: 'gate', plugin: 'gate' })
  expect(bindingError(b, specs, [b])).toBe('')
  expect(bindingError(b, catalog(scene, [scene], true), [])).toContain('失效')
  removePlugin(scene, 'gate', stock[1])
  expect(bindingError(b, catalog(scene, [scene]), [])).toContain('失效')
  const a = binding('toggle', { key: 'mute', node: 'music' })
  a.inputs = ['pad:*:LB&A']
  expect(bindingError(a, specs, [{ ...b, id: 'other', inputs: ['pad:1:LB&A'] }])).toContain('绑定')
  a.inputs = ['pulse:/go', 'osc:/go']
  expect(bindingError(a, specs, [])).toContain('重复')
  expect(validInput('pad:2:LT', 'absolute')).toBe(true)
  expect(validInput('pad:2:LT', 'relative')).toBe(false)
  expect(validInput('key:Ctrl+70', 'absolute')).toBe(false)
})

test('absolute and relative controls scale, clamp and quantize built-in parameters and faders', () => {
  const { scene, specs, action } = example()
  const t = action(
    { node: 'voice', key: 'param', slot: 'gate', plugin: 'gate', arg: 'threshold' },
    'absolute',
  )
  applyStep(scene, [t], specs, 'absolute', 0.333)
  expect(readTarget(scene, t)).toBe(-53.5)
  const d = action({ node: 'music', key: 'db' }, 'relative')
  d.value = -0.2
  applyStep(scene, [d], specs, 'relative', 3)
  expect(readTarget(scene, d)).toBe(-9.1)
  applyStep(scene, [d], specs, 'relative', 1000)
  expect(readTarget(scene, d)).toBe(-60)
  const reverse = { ...d, op: 'set' as const, value: 6, end: -50 }
  applyStep(scene, [reverse], specs, 'absolute', 0.5)
  expect(readTarget(scene, d)).toBe(-22)
  checkScene(scene)
})

test('cycle follows actual state, toggle inverts manual changes and both edges are independent', () => {
  const { scene, specs, binding } = example()
  const b = binding('cycle', { key: 'db', node: 'music' })
  b.steps = [-12, -4, -23].map((value) => [{ ...b.steps[0][0], value }])
  expect(bindingError(b, specs, [])).toBe('')
  const run = () => applyStep(scene, nextStep(b, scene, 'down'), specs, b.mode)
  run()
  expect(nodeOf(scene, 'music').db).toBe(-12)
  nodeOf(scene, 'music').db = -4
  run()
  expect(nodeOf(scene, 'music').db).toBe(-23)
  run()
  expect(nodeOf(scene, 'music').db).toBe(-12)
  const toggle = binding('toggle', { key: 'mute', node: 'voice' })
  nodeOf(scene, 'voice').mute = true
  applyStep(scene, toggle.steps[0], specs, 'toggle')
  expect(nodeOf(scene, 'voice').mute).toBe(false)
  b.mode = 'both'
  b.steps.pop()
  expect(nextStep(b, scene, 'up')[0].value).toBe(-4)
})

test('overlapping holds follow the most recent still-held action and never alter persistence', () => {
  const { scene, binding } = example()
  const a = binding('hold', { node: 'music', key: 'db' })
  a.steps[0][0].value = -11
  const b = structuredClone(a)
  b.id = 'another'
  b.steps[0][0].value = -31
  const ptt = binding('ptt', { node: 'usb', key: 'mute' })
  ptt.id = 'talk'
  scene.shortcuts = [a, b, ptt]
  protect(scene)
  expect(nodeOf(scene, 'usb').mute).toBe(true)
  const active = overlay(scene, ['talk', 'b', 'another'])
  expect(nodeOf(active, 'usb').mute).toBe(false)
  expect(nodeOf(active, 'music').db).toBe(-31)
  nodeOf(scene, 'music').db = -2
  expect(nodeOf(overlay(scene, ['b']), 'music').db).toBe(-11)
  expect(nodeOf(overlay(scene, []), 'music').db).toBe(-2)
  const loaded = readScenes({ getItem: () => JSON.stringify([scene]), setItem: () => {} })
  expect(loaded.scenes[0].shortcuts).toEqual(scene.shortcuts)
  expect(nodeOf(loaded.scenes[0], 'usb').mute).toBe(true)
})

test('malformed bindings preserve scene with a recovery copy and invalid networks never start', () => {
  const { scene } = example()
  const raw = JSON.stringify([{ ...scene, shortcuts: [{ mode: 'bogus' }] }])
  let copy = ''
  const loaded = readScenes({
    getItem: () => raw,
    setItem: (_, v) => {
      copy = v
    },
  })
  expect(copy).toBe(raw)
  expect(loaded.scenes[0].id).toBe(scene.id)
  expect(loaded.scenes[0].shortcuts).toBeUndefined()
  expect(loaded.warning).toBeTruthy()
  const n = { ws: 12345, wsLan: false, token: crypto.randomUUID(), osc: 9000, oscPeer: '127.0.0.1' }
  expect(validNetwork(n)).toBe(true)
  for (const oscPeer of ['0.0.0.0', '::', '*', '300.2.3.4', '234.1.2.3'])
    expect(validNetwork({ ...n, oscPeer })).toBe(false)
  expect(validNetwork({ ...n, ws: 99999 })).toBe(false)
})
