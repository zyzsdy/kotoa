// SPDX-License-Identifier: AGPL-3.0-only
import { useSyncExternalStore } from 'react'
import { native, send, type HostMessage } from './bridge'
import { tr } from './i18n'
import { nameOf, uid, type Scene } from './model'
import {
  baseScene,
  configureSceneShortcuts,
  remoteEdit,
  focus,
  notify,
  patch,
  read,
  switchTo,
  togglePanic,
  toggleTrace,
} from './studio'
import {
  applyStep,
  bindingError,
  catalog,
  continuous,
  keyInput,
  matches,
  momentary,
  nextStep,
  readTarget,
  targetId,
  validList,
  validNetwork,
  type Operation,
  type Preferences,
  type Shortcut,
} from './shortcuts'

const storageKey = 'kotoa.shortcuts.v1'
type Status = Extract<HostMessage, { type: 'shortcutStatus' }>
type Event = Extract<HostMessage, { type: 'shortcut' }>
type Panel = {
  prefs: Preferences
  status?: Status
  learned?: string
  learning?: string
  error?: string
  last?: string
}
const listeners = new Set<() => void>()
let panel: Panel = {
  prefs: { global: [], network: { ws: 0, osc: 0, wsLan: false, oscPeer: '127.0.0.1', token: uid() } },
}
function change(data: Partial<Panel>) {
  panel = { ...panel, ...data }
  listeners.forEach((f) => f())
}
export const useShortcutPanel = () =>
  useSyncExternalStore(
    (fn) => {
      listeners.add(fn)
      return () => {
        listeners.delete(fn)
      }
    },
    () => panel,
  )
export function learnShortcut(device?: string) {
  if (!device && !panel.learning) return
  if (!native && localKeys.size) {
    localKeys.clear()
    patch({ held: [] })
  }
  change({ learning: device, learned: undefined })
  send('shortcutLearn', { device: device ?? '' })
}
export function savePreferences(prefs: Preferences) {
  try {
    if (!validList(prefs.global) || !validNetwork(prefs.network)) throw Error()
    localStorage.setItem(storageKey, JSON.stringify(prefs))
    change({ prefs, error: undefined })
    signature = ''
    refreshShortcuts()
    return true
  } catch {
    notify(tr('无法保存快捷键设置'), true)
    return false
  }
}
export function saveBindings(bindings: Shortcut[], global: boolean) {
  if (!validList(bindings)) {
    notify(tr('快捷键参数无效'), true)
    return false
  }
  if (global) return savePreferences({ ...panel.prefs, global: bindings })
  return configureSceneShortcuts(bindings)
}
let current: Shortcut[] = [],
  signature = '',
  epoch = 0,
  activeScene = '',
  lastFeedback = ''
const localKeys = new Map<number, { binding: Shortcut; input: string }>()
function snapshot(scene: Scene) {
  const { held, panic, scenes } = read()
  const specs = catalog(scene, scenes)
  return {
    type: 'state',
    scene: { id: scene.id, name: nameOf(scene) },
    panic,
    actions: current
      .filter((b) => b.remote)
      .map((b) => {
        const first = b.steps[0][0],
          spec = specs.get(targetId(first))
        const value = readTarget(scene, first)
        const index = b.mode === 'cycle' ? b.steps.findIndex((step) => matches(scene, step)) : -1
        const active = momentary(b.mode)
          ? held.includes(b.id)
          : first.key === 'panic'
            ? panic
            : b.mode === 'cycle'
              ? index >= 0
              : !!value && (spec?.kind === 'bool' || first.key === 'scene')
        return {
          id: b.id,
          name: b.name,
          mode: b.mode,
          active,
          value,
          unit: spec?.unit,
          ...(spec?.kind === 'number' && { min: spec.min, max: spec.max }),
          ...(b.mode === 'cycle' && { step: index + 1, count: b.steps.length }),
        }
      }),
  }
}
function feedback() {
  if (!panel.prefs.network.ws || activeScene !== read().scene.id) return
  const state = snapshot(read().scene)
  const encoded = JSON.stringify(state)
  if (lastFeedback !== encoded) {
    lastFeedback = encoded
    send('shortcutFeedback', { epoch, snapshot: state })
  }
}
export function refreshShortcuts() {
  const { global, network } = panel.prefs
  const scene = baseScene(),
    local = scene.shortcuts ?? []
  if (!signature && !global.length && !local.length && !network.ws && !network.osc && !epoch) return
  const { scenes } = read()
  const shared = catalog(scene, scenes, true),
    all = catalog(scene, scenes)
  const enabled = global.filter((b) => b.enabled && !bindingError(b, shared, global))
  current = [...enabled, ...local.filter((b) => b.enabled && !bindingError(b, all, [...enabled, ...local]))]
  const key = JSON.stringify([scene.id, current, network])
  if (signature !== key) {
    signature = key
    activeScene = scene.id
    localKeys.clear()
    if (read().held.length) patch({ held: [] })
    lastFeedback = ''
    send('shortcutConfig', {
      epoch: ++epoch,
      scene: scene.id,
      network,
      bindings: current.map(({ id, name, mode, inputs, remote, steps }) => ({
        id,
        name,
        mode,
        inputs,
        remote,
        panic: steps[0][0].key === 'panic',
        edits: momentary(mode) ? steps[0] : [],
      })),
    })
  }
  feedback()
}
function execute(t: Operation) {
  switch (t.key) {
    case 'panic':
      if (!native && !read().panic) togglePanic()
      break
    case 'scene': {
      const scene = read().scenes.find((s) => s.id === t.arg)
      if (scene && scene.id !== baseScene().id) switchTo(scene)
      break
    }
    case 'clip':
      send('clearClip', { id: t.node ?? '' })
      break
    case 'focus':
      patch({ liveView: false })
      focus(t.node!)
      break
    case 'trace':
      toggleTrace(t.node!)
      break
    case 'editor':
      send('editor', { id: t.slot })
      break
    case 'live':
      patch({ liveView: true, trace: '', impact: '' })
      break
    case 'canvas':
      patch({ liveView: false })
      break
    case 'minimize':
      send('window', { action: 'minimize' })
      break
    case 'restore':
      send('restore')
      break
    case 'mini':
      send('mini')
      break
  }
}
function fire(msg: Event) {
  const { id, phase, value } = msg,
    b = current.find((s) => s.id === id)
  if (!b || msg.epoch !== epoch || activeScene !== baseScene().id) return
  if (momentary(b.mode)) {
    const other = read().held.filter((h) => h !== id)
    patch({ held: phase === 'down' ? [...other, id] : other })
    feedback()
    change({ last: id })
    return
  }
  if (
    phase === 'cancel' ||
    (phase === 'up' && b.mode !== 'release' && b.mode !== 'both') ||
    (phase === 'down' && b.mode === 'release')
  )
    return
  const scene = baseScene(),
    specs = catalog(scene, read().scenes)
  const problem = bindingError(b, specs, [])
  if (problem) {
    send('shortcutFailed', { source: msg.source })
    return notify(problem, true)
  }
  const step = nextStep(b, scene, phase)
  if (specs.get(targetId(step[0]))!.kind === 'command') execute(step[0])
  else if (
    !remoteEdit(
      msg.source,
      (s) => applyStep(s, step, specs, b.mode, value),
      continuous(b.mode) ? 'shortcut-' + id : undefined,
    )
  )
    send('shortcutFailed', { source: msg.source })
  if (panel.last !== id) change({ last: id })
}
export function shortcutMessage(msg: Event | Status | Extract<HostMessage, { type: 'shortcutLearned' }>) {
  if (msg.type === 'shortcut') fire(msg)
  else if (msg.type === 'shortcutStatus') {
    const prev = panel.status
    change({ status: msg })
    if ((msg.ws < 0 && prev?.ws !== msg.ws) || (msg.osc < 0 && prev?.osc !== msg.osc))
      notify(tr('快捷键端口无法打开，请检查外部控制设置'), true)
  } else if (panel.learning && msg.input !== 'key:27') change({ learned: msg.input })
}
const editing = (el: EventTarget | null) =>
  el instanceof Element &&
  el.matches('input:not([type=range],[type=checkbox],[type=radio]),select,textarea,[contenteditable]')
export function startShortcuts() {
  try {
    const raw = localStorage.getItem(storageKey)
    if (raw !== null) {
      let prefs
      try {
        prefs = JSON.parse(raw)
      } catch {
        prefs = undefined
      }
      if (!validList(prefs?.global) || !validNetwork(prefs?.network)) {
        localStorage.setItem(storageKey + '.recovery.' + Date.now(), raw)
        throw Error()
      }
      change({ prefs })
    }
  } catch {
    change({ error: tr('无法读取快捷键设置，已暂停外部控制') })
    notify(panel.error!, true)
  }
  document.addEventListener('focusin', (e) => {
    if (editing(e.target)) send('shortcutTyping', { active: true })
  })
  document.addEventListener('focusout', (e) => {
    if (editing(e.target)) send('shortcutTyping', { active: false })
  })
  function preview(id: string, phase: Event['phase']) {
    fire({ type: 'shortcut', id, phase, epoch, value: 1, source: 'preview' })
  }
  window.addEventListener(
    'keydown',
    (e) => {
      if (panel.learning) {
        e.preventDefault()
        e.stopImmediatePropagation()
        if (e.key === 'Escape') learnShortcut()
        else if (!native && panel.learning === 'key' && keyInput(e)) change({ learned: keyInput(e) })
        return
      }
      if (editing(e.target) || e.isComposing) return
      const input = keyInput(e)
      const b = current.find((s) => s.inputs.includes(input))
      if (!b) return
      e.preventDefault()
      e.stopImmediatePropagation()
      if (!native && !e.repeat) {
        const active = momentary(b.mode) && [...localKeys.values()].some((p) => p.binding.id === b.id)
        localKeys.set(e.keyCode, { binding: b, input })
        if (!active) preview(b.id, 'down')
      }
    },
    true,
  )
  window.addEventListener('blur', () => {
    if (panel.learning === 'key') learnShortcut()
  })
  if (!native) {
    window.addEventListener('keyup', (e) => {
      const mod = { Control: 'Ctrl+', Alt: 'Alt+', Shift: 'Shift+', Meta: 'Win+' }[e.key]
      for (const [code, { binding, input }] of localKeys)
        if (e.keyCode === code || (mod && input.includes(mod))) {
          localKeys.delete(code)
          if (!momentary(binding.mode) || ![...localKeys.values()].some((p) => p.binding.id === binding.id))
            preview(binding.id, 'up')
        }
    })
    window.addEventListener('blur', () => {
      localKeys.forEach(({ binding }) => preview(binding.id, 'cancel'))
      localKeys.clear()
    })
  }
}
