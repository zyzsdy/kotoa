import { useSyncExternalStore } from 'react'
import {
  dispatch,
  listen,
  mini,
  native,
  send,
  type AsioState,
  type HostMessage,
  type LoudnessFrame,
  type SkippedModule,
} from './bridge'
import { exportStorage, storageError } from './preferences'
import { hostText, tr } from './i18n'
import { arrange, freePlace, orderedMixers, size, snap } from './geometry'
import { restore, sceneKey } from './sceneStore'
import { overlay, protect, type Target, type Shortcut } from './shortcuts'
import { shortcutMessage, refreshShortcuts, startShortcuts } from './shortcutHost'
import {
  checkScene,
  colors,
  feedbackPath,
  limitDb,
  newNode,
  newScene,
  nodeOf,
  pruneExclusive,
  removePlugin,
  rebind,
  nameOf,
  sendLevel,
  slotFor,
  template,
  virtualDevices,
  type Device,
  type Effect,
  type Faults,
  type Point,
  type Scene,
  type Track,
  type Wire,
} from './model'

type Popup =
  | { kind: 'add' | 'scenes' | 'health' | 'connections' }
  | { kind: 'context'; node: string; slot?: string }
  | { kind: 'plugins'; node: string; replace?: string }
  | { kind: 'channels'; node: string; trigger: HTMLButtonElement }
  | { kind: 'miniMixers'; trigger: HTMLButtonElement }
  | { kind: 'wire'; id: string }
  | { kind: 'aux'; wire: Wire }
  | { kind: 'settings'; node: string; slot: string }
export type Menu = Popup & Point
type Dialog =
  | { kind: 'confirm'; title: string; body: string; button: string; run: () => void; danger?: boolean }
  | { kind: 'prompt'; title: string; value: string; run: (text: string) => void }
type History = { scene: Scene; structural: boolean; key?: string; time: number }
type State = {
  scene: Scene
  scenes: Scene[]
  selected: string[]
  wire: string
  pinLock: boolean
  liveView: boolean
  trace: string
  impact: string
  hovered: string
  panic: boolean
  menu?: Menu
  dialog?: Dialog
  toast?: { text: string; error?: boolean; undo?: boolean }
  bad: string[]
  devices: Device[]
  asio: AsioState
  driver: boolean
  cable: boolean
  banana: boolean
  bananaConnected: boolean
  processCapture: boolean
  global?: 'general' | 'plugins' | 'about' | 'shortcuts'
  shortcutTarget?: Target
  held: string[]
  maximized: boolean
  profile: string
  defaultProfile: string
  profileFallback: boolean
  folders: string[]
  update?: {
    status: 'checking' | 'available' | 'current' | 'invalid' | 'unpublished' | 'failed'
    tag: string
  }
  safe: boolean
  catalog: Effect[]
  vst2Enabled: boolean
  scanned: boolean
  scanning: string
  failures: number
  skipped: SkippedModule[]
  faults: Faults
  latency: Record<string, number>
  samples: Record<string, number>
  alignMain: Record<string, number>
  wireDelay: Record<string, number>
  latencyChanged: boolean
  editors: string[]
  horizontal: boolean
  fit: number
  focus: string
  revision: number
}
export const locked = (s: State) => s.pinLock || s.liveView
const { scenes, warning, writable, fresh } = mini
  ? { scenes: [template()], fresh: false, warning: '', writable: false }
  : restore()
let state: State = {
  held: [],
  scenes,
  scene: scenes[0],
  selected: scenes[0].nodes.some((n) => n.id === 'music') ? ['music'] : [],
  wire: '',
  pinLock: false,
  liveView: false,
  trace: '',
  hovered: '',
  impact: '',
  panic: false,
  bad: [],
  devices: virtualDevices(scenes[0].backend),
  asio: { drivers: [] },
  driver: false,
  cable: false,
  banana: false,
  bananaConnected: false,
  processCapture: true,
  maximized: false,
  profile: '',
  defaultProfile: '',
  profileFallback: false,
  folders: [],
  safe: false,
  catalog: [],
  vst2Enabled: false,
  scanned: false,
  scanning: '',
  failures: 0,
  skipped: [],
  faults: {},
  latency: {},
  samples: {},
  alignMain: {},
  wireDelay: {},
  latencyChanged: false,
  editors: [],
  horizontal: false,
  fit: 0,
  focus: '',
  revision: 0,
}
const past: History[] = [],
  future: History[] = []
const listeners = new Set<() => void>()
const subscribe = (fn: () => void) => {
  listeners.add(fn)
  return () => {
    listeners.delete(fn)
  }
}
let visible = state
export const read = () => visible
export const baseScene = () => state.scene
export function useStudio() {
  return useSyncExternalStore(subscribe, read)
}
export function patch(p: Partial<State>) {
  if (p.scene && (p.scene.id !== state.scene.id || p.scene.loudnessSource !== state.scene.loudnessSource))
    loudness = undefined
  state = { ...state, ...p }
  visible = !state.held.length
    ? state
    : { ...state, scene: p.scene || p.held ? overlay(state.scene, state.held) : visible.scene }
  listeners.forEach((f) => f())
}
let loudness: LoudnessFrame | undefined
const loudnessListeners = new Set<() => void>()
const subscribeLoudness = (fn: () => void) => {
  loudnessListeners.add(fn)
  return () => {
    loudnessListeners.delete(fn)
  }
}
export const useLoudness = () => useSyncExternalStore(subscribeLoudness, () => loudness)
let health = { cpu: 0, drops: 0, late: 0, timerFrames: 0, clip: false }
const healthListeners = new Set<() => void>()
export const useHealth = () =>
  useSyncExternalStore(
    (fn) => {
      healthListeners.add(fn)
      return () => {
        healthListeners.delete(fn)
      }
    },
    () => health,
  )
let toastTimer = 0
export function notify(text: string, error = false, undo = false, bad: string[] = []) {
  clearTimeout(toastTimer)
  patch({ toast: { text, error, undo }, bad })
  toastTimer = window.setTimeout(() => patch({ toast: undefined, bad: [] }), error ? 6000 : 3500)
}
export function menu(popup: Popup, anchor: HTMLElement | Point) {
  const pt = 'getBoundingClientRect' in anchor ? anchor.getBoundingClientRect() : undefined
  patch({
    menu: { ...popup, x: pt?.left ?? (anchor as Point).x, y: pt ? pt.bottom + 7 : (anchor as Point).y },
  })
}
export const close = () => patch({ menu: undefined, dialog: undefined })
export function shortcutMenu(target: Target) {
  return (e: React.MouseEvent) => {
    e.preventDefault()
    e.stopPropagation()
    if (!mini) patch({ menu: undefined, global: 'shortcuts', shortcutTarget: target })
  }
}
export const confirmAction = (title: string, body: string, button: string, run: () => void, danger = false) =>
  patch({ menu: undefined, dialog: { kind: 'confirm', title, body, button, run, danger } })
export const promptText = (title: string, value: string, run: (s: string) => void) =>
  patch({ menu: undefined, dialog: { kind: 'prompt', title, value, run } })
export function select(selected: string[], wire = '') {
  patch({ selected, wire, menu: undefined })
}
export function focus(id: string) {
  patch({ selected: [id], wire: '', focus: id, fit: state.fit + 1, menu: undefined })
}
export function fit() {
  patch({ fit: state.fit + 1, focus: '' })
}
let beforeTrace: { selected: string[]; wire: string } | undefined
export function exitHighlight() {
  const previous = beforeTrace
  beforeTrace = undefined
  const restore = previous && state.trace && state.selected.length === 1 && state.selected[0] === state.trace
  patch({
    trace: '',
    impact: '',
    hovered: '',
    menu: undefined,
    ...(restore
      ? {
          selected: previous.selected.filter((id) => nodeOf(state.scene, id)),
          wire: state.scene.wires.some((w) => w.id === previous.wire) ? previous.wire : '',
        }
      : {}),
  })
}
export function toggleTrace(id: string) {
  if (state.trace === id) {
    exitHighlight()
    return
  }
  if (!state.trace) beforeTrace = { selected: state.selected, wire: state.wire }
  patch({ trace: id, selected: [id], wire: '', liveView: false, impact: '', menu: undefined, hovered: '' })
}
export function togglePanic() {
  const set = (value: boolean) => {
    patch({ panic: value, menu: undefined })
    send('panic', { value })
  }
  if (!state.panic) set(true)
  else
    confirmAction(
      tr('恢复所有目的地？'),
      tr('恢复当前路由与推子音量。安全静音中的设备仍需单独确认。'),
      tr('确认恢复'),
      () => set(false),
    )
}

let revision = 0,
  lastAccepted = 0,
  accepted = state.scene
const inFlight = new Map<number, Scene>()
const deletions = new Map<number, string>()
function save(scene: Scene, remove?: string) {
  const scenes = [scene, ...state.scenes.filter((s) => s.id !== scene.id && s.id !== remove)]
  try {
    if (writable && !storageError) localStorage.setItem(sceneKey, JSON.stringify(scenes))
    else if (remove) throw Error()
  } catch {
    notify(tr('无法写入本地场景，请检查剩余存储空间'), true)
    if (remove) return
  }
  const deleted = remove && state.scenes.find((item) => item.id === remove)
  patch({ scenes })
  if (deleted) send('deleteStates', { scene: deleted })
}
function publish(scene: Scene, remove?: string, copyFrom?: string) {
  const tx = ++revision
  if (!native) {
    accepted = scene
    save(scene, remove)
    refreshShortcuts()
    return
  }
  if (remove) deletions.set(tx, remove)
  inFlight.set(tx, scene)
  send('sync', { tx, scene, ...(copyFrom && { copyFrom }) })
}
function apply(scene: Scene, remove?: string, copyFrom?: string) {
  protect(scene)
  const validNode = (id: string) => scene.nodes.some((n) => n.id === id)
  patch({
    scene,
    ...(scene.id !== state.scene.id && { held: [] }),
    ...(!native && scene.backend !== state.scene.backend ? { devices: virtualDevices(scene.backend) } : {}),
    selected: state.selected.filter(validNode),
    wire: scene.wires.some((w) => w.id === state.wire) ? state.wire : '',
    trace: validNode(state.trace) ? state.trace : '',
    revision: revision + 1,
    impact: scene.nodes.some((n) => n.slots.some((p) => p.id === state.impact)) ? state.impact : '',
  })
  publish(scene, remove, copyFrom)
}
// A compatibility action restores only the format. The user may already
// have changed a fader or a mute after seeing the warning.
export function previousFormat(node: Track, slot: Track['slots'][number]) {
  if (slot.type === 'mono' && node.channels === 1) return { channels: 2 as const, rate: node.rate }
  for (let i = past.length - 1; i >= 0; --i) {
    const previous = nodeOf(past[i].scene, node.id)
    if (!previous?.slots.some((p) => p.id === slot.id && p.type === slot.type)) break
    if (previous.channels !== node.channels || previous.rate !== node.rate)
      return { channels: previous.channels, rate: previous.rate }
  }
}
export const canUndo = (forward = false) => {
  const entry = (forward ? future : past).at(-1)
  return !!entry && (!locked(state) || !entry.structural)
}
export function historyStep(forward = false) {
  if (!canUndo(forward)) return
  const entry = (forward ? future : past).pop()!
  ;(forward ? past : future).push({ scene: state.scene, structural: entry.structural, time: 0 })
  close()
  patch({ toast: undefined, bad: [] })
  // Undo audio edits without undoing the operator's shortcut or PTT settings.
  const restored = structuredClone(entry.scene)
  restored.shortcuts = state.scene.shortcuts
  apply(restored)
}
export function configureSceneShortcuts(bindings: Shortcut[]) {
  if (!writable || storageError) {
    notify(tr('无法保存快捷键设置'), true)
    return false
  }
  const scene = structuredClone(state.scene)
  scene.shortcuts = bindings
  apply(scene)
  return true
}
const remoteEdits = new Map<number, string>()
export function remoteEdit(source: string, change: (scene: Scene) => void, key?: string) {
  if (!edit(change, false, key)) return false
  if (native && source.startsWith('ws:')) remoteEdits.set(revision, source)
  return true
}
export function edit(change: (scene: Scene) => void, structural = true, key?: string) {
  if (structural && locked(state)) {
    notify(tr('路由已锁定，请先解锁'))
    return false
  }
  const scene = structuredClone(state.scene)
  try {
    change(scene)
    checkScene(scene)
  } catch (e) {
    notify(e instanceof Error ? e.message : tr('操作失败'), true)
    return false
  }
  const now = performance.now(),
    previous = past.at(-1)
  if (key && previous?.key === key && now - previous.time < 550) previous.time = now
  else past.push({ scene: state.scene, structural, key, time: now })
  if (past.length > 100) past.shift()
  future.length = 0
  apply(scene)
  return true
}
const liveControls = new Set([
  'db',
  'mute',
  'solo',
  'pan',
  'width',
  'swap',
  'invert',
  'bypass',
  'channelMode',
])
export function updateNode(id: string, changes: Partial<Track>, key?: string) {
  if (
    'mute' in changes &&
    state.scene.shortcuts?.some((b) => b.enabled && b.mode === 'ptt' && b.steps[0].some((t) => t.node === id))
  ) {
    notify(tr('按住说话正在管理此静音开关'))
    return false
  }
  const structural = Object.keys(changes).some((k) => !liveControls.has(k))
  return edit((s) => Object.assign(nodeOf(s, id), changes), structural, key)
}
export function clearSolo() {
  if (state.scene.nodes.some((n) => n.solo))
    edit((scene) => {
      for (const n of scene.nodes) if (n.solo) n.solo = false
    }, false)
  if (read().scene.nodes.some((n) => n.solo)) notify(tr('松开快捷键即可结束临时独奏'))
}
export function setSendLevel(id: string, percent: number) {
  const wire = state.scene.wires.find((w) => w.id === id)
  if (!wire || sendLevel(wire) === percent / 100) return
  edit(
    (scene) => {
      scene.wires.find((w) => w.id === id)!.sendLevel = percent / 100
    },
    false,
    'send-' + id,
  )
}
export function setEffectParams(id: string, slot: string, changes: Record<string, number>, key?: string) {
  return edit(
    (scene) => {
      const p = nodeOf(scene, id).slots.find((s) => s.id === slot)
      if (!p?.params) throw Error(tr('内置插件参数无效'))
      Object.assign(p.params, changes)
    },
    false,
    key && 'fx-' + slot + '-' + key,
  )
}
export function adjust(id: string, db: number, key = id) {
  const value = limitDb(db)
  if (nodeOf(state.scene, id)?.db !== value) updateNode(id, { db: value }, 'db-' + key)
}
export function moveLiveMixer(id: string, target: string) {
  if (id === target) return
  edit((scene) => {
    const mixers = orderedMixers(scene)
    const pinned = mixers.filter((n) => n.pinned)
    const from = pinned.findIndex((n) => n.id === id)
    const to = pinned.findIndex((n) => n.id === target)
    if (from < 0 || to < 0) throw Error(tr('节点配置无效'))
    const [moved] = pinned.splice(from, 1)
    pinned.splice(to, 0, moved)
    // Keep hidden mixers in their slots if they are pinned again.
    let next = 0
    mixers.forEach((n, i) => {
      const track = n.pinned ? pinned[next++] : n
      track.liveOrder = i
    })
  }, false)
}
export function bypass(id: string, slot?: string) {
  edit((s) => {
    const rack = nodeOf(s, id).slots
    const value = rack.some((f) => !f.bypass)
    for (const p of rack) if (!slot || p.id === slot) p.bypass = slot ? !p.bypass : value
  }, false)
}
export function connect(wire: Wire, point: Point) {
  if (locked(state)) return
  const loop = feedbackPath(state.scene, wire.from, wire.to)
  if (loop) {
    notify(
      tr('无法连接，反馈环路  ') + loop.map((id) => nameOf(nodeOf(state.scene, id))).join(' → '),
      true,
      false,
      loop,
    )
    return
  }
  if (wire.plugin && !wire.bus) {
    const buses = nodeOf(state.scene, wire.to).slots.find((f) => f.id === wire.plugin)?.buses
    if (!buses?.length) return
    if (buses.length > 1) {
      menu({ kind: 'aux', wire }, point)
      return
    }
    wire.bus = buses[0].index
  }
  if (edit((s) => s.wires.push(wire))) select([], wire.id)
}
export function disconnect(id: string) {
  close()
  if (
    edit((s) => {
      s.wires = s.wires.filter((w) => w.id !== id)
    })
  )
    notify(tr('已断开连线'), false, true)
}
export function removeSelected() {
  if (locked(state) || state.dialog) return
  const { selected, wire } = state
  if (wire) {
    disconnect(wire)
    return
  }
  if (!selected.length) return
  close()
  if (
    edit((s) => {
      s.nodes = s.nodes.filter((n) => !selected.includes(n.id))
      if (s.loudnessSource && selected.includes(s.loudnessSource)) s.loudnessSource = ''
      if (s.miniMixers) s.miniMixers = s.miniMixers.filter((id) => !selected.includes(id))
      pruneExclusive(s)
      s.wires = s.wires.filter((w) => !selected.includes(w.from) && !selected.includes(w.to))
    })
  )
    notify(tr('已移除 {0} 个节点', selected.length), false, true)
}
export function manageSlot(id: string, replacement?: Effect) {
  close()
  let count = 0
  if (
    edit((s) => {
      count = removePlugin(s, id, replacement)
    })
  ) {
    notify(
      count ? tr('已断开关联侧链或取点（{0} 条）', count) : replacement ? tr('已替换插件') : tr('已移除插件'),
      false,
      true,
    )
  }
}
export function addEffect(id: string, e: Effect, replace?: string) {
  if (replace) {
    const retry = nodeOf(state.scene, id).slots.some(
      (slot) => slot.id === replace && slot.type === e.type && state.faults[slot.id],
    )
    manageSlot(replace, e)
    if (retry && !locked(state)) send('rebuild')
    return
  }
  if (edit((s) => nodeOf(s, id).slots.push(slotFor(e)))) close()
}
export function addNode(d?: Device, original?: Track) {
  const kind = d?.kind ?? original?.kind ?? 'mixer'
  const group = state.scene.nodes.filter((n) => n.kind === kind)
  const name = (original && nameOf(original)) || d?.name || tr('混音器 ') + (group.length + 1)
  const firstX = kind === 'mixer' ? 112 : 96
  const nextX = group.length
    ? Math.max(...group.map((n) => n.x + (kind === 'mixer' ? size(n).w + 32 : 304)))
    : firstX
  const n = newNode(kind, name, {
    device: original?.device || d?.id || '',
    deviceName: original?.deviceName || d?.name,
    color: original?.color || colors[group.length % 5],
    channels: original?.channels ?? 2,
    returnDevice: original?.returnDevice,
    x: snap(original ? original.x + 256 : nextX),
    y: original?.y ?? (kind === 'source' ? 48 : kind === 'destination' ? 688 : 176),
  })
  freePlace(n, state.scene.nodes)
  if (
    edit((s) => {
      s.nodes.push(n)
      if (s.loudnessSource === undefined && kind === 'mixer' && !group.length) s.loudnessSource = n.id
    })
  ) {
    select([n.id])
    fit()
  }
}
export function organize() {
  if (edit(arrange)) fit()
}

export function switchTo(scene: Scene, copyStates = false, remove?: string) {
  // The dropdown contains the last acknowledged scenes. A fast round trip
  // must include a fader/parameter edit still queued on the host.
  for (const pending of inFlight.values()) if (pending.id === scene.id) scene = pending
  past.length = future.length = 0
  patch({
    selected: [],
    wire: '',
    trace: '',
    hovered: '',
    impact: '',
    menu: undefined,
    dialog: undefined,
    faults: {},
    latency: {},
    samples: {},
    alignMain: {},
    wireDelay: {},
    latencyChanged: false,
    editors: [],
  })
  apply(scene, remove, copyStates ? state.scene.id : undefined)
  fit()
}
export function deleteScene(scene: Scene) {
  if (!writable || storageError || inFlight.size) return notify(tr('场景尚未安全保存，无法删除'), true)
  const active = scene.id === state.scene.id
  const next = state.scenes.find((item) => item.id !== scene.id) ?? newScene(tr('空白场景'))
  const body = active
    ? tr('删除「{0}」后将切换到「{1}」。此操作无法撤销。', nameOf(scene), nameOf(next))
    : tr('确定要删除「{0}」吗？此操作无法撤销。', nameOf(scene))
  confirmAction(
    tr('删除场景'),
    body,
    tr('删除'),
    () => {
      if (inFlight.size || !state.scenes.some((item) => item.id === scene.id))
        return notify(tr('场景尚未安全保存，无法删除'), true)
      if (active) switchTo(next, false, scene.id)
      else {
        save(state.scene, scene.id)
        refreshShortcuts()
      }
    },
    true,
  )
}
export function createScene(copy: boolean) {
  const original = state.scene
  promptText(
    copy ? tr('另存场景') : tr('新建场景'),
    copy ? nameOf(original) + tr(' 副本') : tr('空白场景'),
    (name) => {
      const scene = newScene(name)
      if (copy) {
        scene.backend = original.backend
        scene.asioEnabled = original.asioEnabled
        scene.asioRate = original.asioRate
        scene.asioBuffer = original.asioBuffer
        scene.loudnessSource = original.loudnessSource
        if (original.miniMixers) scene.miniMixers = [...original.miniMixers]
        if (original.wasapiExclusive) scene.wasapiExclusive = structuredClone(original.wasapiExclusive)
        scene.nodes = structuredClone(original.nodes)
        scene.wires = structuredClone(original.wires)
        if (original.shortcuts) scene.shortcuts = structuredClone(original.shortcuts)
      }
      switchTo(scene, copy)
    },
  )
}
export function useTemplate(call: boolean) {
  if (
    edit((s) => {
      Object.assign(s, template(call), { id: s.id, name: s.name, preset: s.preset })
      delete s.wasapiExclusive
      delete s.miniMixers
    })
  )
    fit()
}

let waitingForDefaults = native && fresh && !mini
let lastHealth = 0
function receive(msg: HostMessage) {
  switch (msg.type) {
    case 'shortcutLearned':
    case 'shortcutStatus':
    case 'shortcut':
      return shortcutMessage(msg)
    case 'meters': {
      dispatch(msg.levels)
      const frame = msg.loudness
      if (frame && frame.scene === state.scene.id && frame.id === state.scene.loudnessSource) {
        loudness = frame
        loudnessListeners.forEach((fn) => fn())
      }
      const timerFrames = msg.timerFrames ?? 0
      if (timerFrames !== health.timerFrames || performance.now() - lastHealth > 250) {
        lastHealth = performance.now()
        health = {
          cpu: msg.cpu,
          drops: msg.drops,
          late: msg.late || 0,
          timerFrames,
          clip: msg.levels.some((v) => v[3]),
        }
        healthListeners.forEach((fn) => fn())
      }
      return
    }
    case 'windowState':
      patch({
        maximized: msg.maximized,
        profile: msg.profile,
        defaultProfile: msg.defaultProfile,
        profileFallback: !!msg.profileFallback,
      })
      return
    case 'profileChoice': {
      const body = msg.existing
        ? tr('将退出 Kotoa。下次启动时将载入此目录已有的场景和设置。')
        : tr('将复制当前场景、插件状态和设置，然后退出 Kotoa。下次启动时使用新目录。原目录会保留。')
      confirmAction(tr('切换用户目录'), body + '\n' + msg.path, tr('切换并退出'), () => {
        try {
          if (inFlight.size || state.scanning || (!msg.existing && (!writable || storageError))) throw Error()
          send('activateProfile', { path: msg.path, storage: msg.existing ? {} : exportStorage() })
        } catch {
          notify(tr('请先完成场景保存和插件扫描'), true)
        }
      })
      return
    }
    case 'update':
      patch({ update: { status: msg.status, tag: msg.tag } })
      return
    case 'devices':
      patch({
        devices: msg.devices,
        asio: msg.asio ?? { drivers: [] },
        driver: msg.driver,
        cable: !!msg.cable,
        banana: !!msg.banana,
        bananaConnected: !!msg.bananaConnected,
        processCapture: msg.processCapture ?? true,
      })
      if (waitingForDefaults) {
        waitingForDefaults = false
        const scene = structuredClone(state.scene)
        for (const n of scene.nodes) {
          if (n.device !== 'unbound:input' && n.device !== 'unbound:output') continue
          const d = msg.devices.find((d) => d.systemDefault && d.kind === n.kind && d.state === 'online')
          if (d) rebind(scene, n.id, d)
        }
        apply(scene)
      }
      return
    case 'pluginProgress':
      patch({ scanning: msg.scanning })
      return
    case 'catalog':
      patch({
        folders: msg.folders ?? state.folders,
        vst2Enabled: msg.vst2Enabled === true,
        scanned: msg.scanned ?? msg.list.length > 0,
        catalog: msg.vst2Enabled === true ? msg.list : msg.list.filter((effect) => effect.format !== 'VST2'),
        scanning: msg.scanning,
        failures: msg.failures,
        skipped: msg.skipped ?? [],
        safe: !!msg.safe,
      })
      return
    case 'notice':
      notify(hostText(msg.message))
      return
    case 'error':
      notify(hostText(msg.error), true)
      return
    case 'safety':
      patch({ panic: msg.panic })
      if (!inFlight.size) refreshShortcuts()
      if (msg.reason) {
        close()
        notify(hostText(msg.reason), true)
      }
      return
    case 'editor':
      patch({ editors: [...state.editors.filter((id) => id !== msg.id), ...(msg.open ? [msg.id] : [])] })
      return
    case 'ack': {
      remoteEdits.delete(msg.tx)
      const scene = inFlight.get(msg.tx)
      if (msg.tx !== 0 && !scene) return
      if (scene) {
        inFlight.delete(msg.tx)
        if (msg.tx < lastAccepted) return
        lastAccepted = msg.tx
        const remove = deletions.get(msg.tx)
        deletions.delete(msg.tx)
        // Coalesce consecutive edits, but always save the final settings
        // of a scene before acknowledging a switch to a different one.
        if (accepted.id !== scene.id || inFlight.get(msg.tx + 1)?.id !== scene.id || remove)
          save(scene, remove)
        accepted = scene
      }
      if (msg.tx === revision || (!msg.tx && !inFlight.size)) {
        if (Object.keys(msg.faults).some((id) => msg.faults[id] !== state.faults[id]))
          notify(tr('{0} 个插件无法运行，已旁通', Object.keys(msg.faults).length), true)
        if (msg.latencyChanged && !state.latencyChanged)
          notify(tr('插件延迟已变化，请在引擎诊断中重新对齐'), true)
        patch({
          faults: msg.faults,
          latency: msg.latency,
          samples: msg.samples,
          alignMain: msg.alignMain || {},
          wireDelay: msg.wireDelay || {},
          latencyChanged: !!msg.latencyChanged,
        })
        refreshShortcuts()
      }
      return
    }
    case 'reject':
      if (remoteEdits.has(msg.tx)) {
        send('shortcutFailed', { source: remoteEdits.get(msg.tx) })
        remoteEdits.delete(msg.tx)
      }
      deletions.delete(msg.tx)
      inFlight.delete(msg.tx)
      if (msg.tx === revision) {
        past.length = future.length = 0
        const selected = state.selected.filter((id) => nodeOf(accepted, id))
        patch({
          scene: accepted,
          selected: selected.length
            ? selected
            : (msg.path || []).filter((id) => nodeOf(accepted, id)).slice(0, 1),
          wire: accepted.wires.some((w) => w.id === state.wire) ? state.wire : '',
          menu: undefined,
          trace: '',
          impact: '',
        })
        if (lastAccepted) save(accepted)
        refreshShortcuts()
        notify(hostText(msg.error), true, false, msg.path)
      }
      return
    case 'miniState':
      if (mini) patch({ scene: msg.scene, panic: msg.panic, horizontal: msg.horizontal })
      return
    case 'miniAction': {
      if (msg.action === 'panic') {
        if (state.panic) send('restore')
        togglePanic()
      }
      const n = msg.id && nodeOf(state.scene, msg.id)
      if (n && msg.action === 'mute') updateNode(n.id, { mute: !n.mute })
      if (n && n.kind === 'mixer' && msg.action === 'solo') updateNode(n.id, { solo: !n.solo })
      if (n && n.kind === 'mixer' && msg.action === 'bypass') updateNode(n.id, { bypass: !n.bypass })
      if (n && msg.action === 'adjust') adjust(n.id, n.db + (msg.delta || 0))
      return
    }
    case 'capture': {
      if (
        msg.view === 'general' ||
        msg.view === 'plugins' ||
        msg.view === 'about' ||
        msg.view === 'shortcuts'
      )
        patch({ menu: undefined, global: msg.view })
      if (msg.view === 'live') patch({ liveView: true })
      if (msg.view === 'trace') toggleTrace('meeting')
      if (msg.view === 'connections') {
        patch({ liveView: false, trace: '' })
        menu({ kind: 'connections' }, { x: 10, y: window.innerHeight - 16 })
      }
    }
  }
}
export function start() {
  listen(receive)
  if (mini) send('miniReady')
  else {
    startShortcuts()
    send('ready')
    if (!waitingForDefaults) {
      // Decode saved presets on the shared processors before audio starts.
      // Only the active scene can open devices or activate routes.
      if (native)
        for (const scene of state.scenes.slice(1))
          if (scene.nodes.some((n) => n.slots.length)) send('prepareScene', { scene })
      publish(state.scene)
    }
    if (storageError) notify(hostText(storageError), true)
    else if (warning) notify(hostText(warning), !warning.startsWith('已备份旧场景'))
  }
}
