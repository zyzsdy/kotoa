// SPDX-License-Identifier: AGPL-3.0-only
import { tr } from './i18n.ts'
import type { Shortcut } from './shortcuts'
import { channelModes, defaultParams, validParams, type BuiltinParams, type ChannelMode } from './builtins.ts'
export type Kind = 'source' | 'mixer' | 'destination'
export type Backend = 'none' | 'cable' | 'banana' | 'native'
export const backendNames: Record<Backend, string> = {
  get none() {
    return tr('虚拟音频已关闭')
  },
  cable: 'VB-CABLE',
  banana: 'Voicemeeter Banana',
  get native() {
    return tr('Kotoa 测试驱动')
  },
}
export type Rate = 44100 | 48000
export const wasapiPeriods = [0, 5, 10, 20] as const
export type WasapiPeriod = (typeof wasapiPeriods)[number]
export type Channels = 1 | 2
export type Tap = 'raw' | 'pre' | 'post' | `after:${string}`
export type Point = { x: number; y: number }
export type Aux = { index: number; name: string; channels: Channels }
export type PluginFormat = 'VST2' | 'VST3'
export type Effect = {
  type: string
  name: string
  vendor: string
  category: string
  format?: PluginFormat
  layouts?: Channels[]
  buses: Aux[]
}
export type Slot = Effect & { id: string; bypass: boolean; params?: BuiltinParams }
export const mixerDefaults = { pan: 0, width: 0, swap: false, invert: false, bypass: false }
export type Track = Point & {
  id: string
  kind: Kind
  preset?: boolean
  name: string
  color: string
  device: string
  deviceName?: string
  rate: Rate
  channels: Channels
  db: number
  mute: boolean
  solo?: boolean
  channelMode: ChannelMode
  pinned: boolean
  liveOrder?: number
  compact: boolean
  detailedMeter?: boolean
  collapsed: boolean
  slots: Slot[]
  // The return feed to check for this destination. Empty disables echo warnings.
  returnDevice?: string
} & typeof mixerDefaults
export type Wire = {
  id: string
  from: string
  to: string
  tap: Tap
  plugin?: string
  bus?: number
  sendLevel?: number // Linear amplitude. Earlier scenes send the full signal.
}
export type Scene = {
  shortcuts?: Shortcut[]
  loudnessSource?: string // Empty explicitly stops monitoring.
  miniMixers?: string[] // Absent follows pins. An empty list hides all mixers.
  id: string
  backend: Backend
  asioEnabled?: boolean // Older scenes allowed ASIO without an explicit switch.
  asioBuffer?: number // 0 or absent selects the driver's preferred size.
  asioRate?: number // 0 or absent leaves the device clock alone.
  // A device can have multiple canvas references but only one WASAPI stream.
  wasapiExclusive?: { device: string; periodMs: WasapiPeriod }[]
  layoutVersion?: number
  preset?: boolean
  name: string
  nodes: Track[]
  wires: Wire[]
}
export type Device = {
  id: string
  kind: Exclude<Kind, 'mixer'>
  name: string
  state: 'online' | 'offline' | 'guarded' | 'unbound'
  active?: boolean
  detail?: string
  drops?: number
  latency?: number
  fill?: number
  drift?: number
  pid?: number
  playing?: boolean
  systemDefault?: boolean
  sampleRate?: number
  channels?: number
  streamRate?: number
  streamChannels?: Channels
  exclusiveAvailable?: boolean
  exclusiveMs?: WasapiPeriod
  periodFrames?: number
  streamBits?: number
  floatingPoint?: boolean
  streamLatencyMs?: number
  listening?: boolean
  underruns?: number
  overruns?: number
  gaps?: number
  initialGaps?: number
}
export type Faults = Record<string, string>
export const colors = ['#38BDF8', '#A78BFA', '#34D399', '#FB7185', '#FBBF24']
export const uid = () => crypto.randomUUID()
export const stock: Effect[] = [
  { type: 'gate', name: '噪声门限', category: '降噪 · 噪声门', vendor: 'Kotoa', buses: [] },
  { type: 'eq', name: 'EQ', category: '均衡器 · 高通与三段均衡', vendor: 'Kotoa', buses: [] },
  {
    type: 'duck',
    name: '侧链压缩器',
    category: '压缩 · 自动闪避',
    vendor: 'Kotoa',
    buses: [{ index: 1, name: 'Aux In 1', channels: 2 }],
  },
  { type: 'limit', name: '母带限幅器', category: '动态 · 峰值限幅', vendor: 'Kotoa', buses: [] },
  {
    type: 'mono',
    name: '单声道合并',
    category: 'Mono Sum · 合并或提取左右声道',
    vendor: 'Kotoa',
    buses: [],
    layouts: [2],
  },
]
export function virtualDevices(backend: Backend): Device[] {
  const make = (id: string, name: string): Device => ({
    id,
    name,
    kind: id.startsWith('play:') ? 'source' : 'destination',
    state: 'offline',
  })
  const obs = [1, 2, 3, 4].map((i) => make('obs:' + i, 'OBS ' + i))
  if (backend === 'none') return obs
  if (backend === 'cable') return [make('mic:1', 'VB-CABLE · CABLE Output'), ...obs]
  if (backend === 'banana')
    return [
      make('play:1', 'Voicemeeter Input'),
      make('play:2', 'Voicemeeter AUX Input'),
      make('mic:1', 'Voicemeeter Out B1'),
      make('mic:2', 'Voicemeeter Out B2'),
      ...obs,
    ]
  return [
    ...[1, 2, 3, 4].map((i) => make('play:' + i, 'Kotoa Play ' + i)),
    ...[1, 2, 3, 4].map((i) => make('mic:' + i, 'Kotoa Mic ' + i)),
    ...obs,
  ]
}
export const isVirtual = (device: string) => /^(play|mic):[1-4]$/.test(device)
export const isProcess = (id: string) => id.startsWith('process:') || id.startsWith('unbound:process:')
export const isObs = (id: string) => /^obs:[1-4]$/.test(id)
export const isAsio = (id: string) => id.startsWith('asio:')
export const isWasapi = (id: string) => /^(capture|render):.+$/.test(id)
export const exclusivePeriod = (scene: Scene, id: string) =>
  scene.wasapiExclusive?.find((item) => item.device === id)?.periodMs
export function setExclusive(scene: Scene, device: string, periodMs?: WasapiPeriod) {
  const list = (scene.wasapiExclusive ?? []).filter((item) => item.device !== device)
  if (periodMs !== undefined) list.push({ device, periodMs })
  if (list.length) scene.wasapiExclusive = list
  else delete scene.wasapiExclusive
}
export function pruneExclusive(scene: Scene) {
  if (!scene.wasapiExclusive) return
  const devices = new Set(scene.nodes.map((n) => n.device))
  scene.wasapiExclusive = scene.wasapiExclusive.filter((item) => devices.has(item.device))
  if (!scene.wasapiExclusive.length) delete scene.wasapiExclusive
}
export const periodText = (frames: number, rate: number) =>
  tr('{0} 帧 · {1} ms', frames, ((frames * 1000) / rate).toFixed(2))
export const devicePeriodText = (d: Device) =>
  d.active && d.periodFrames && d.streamRate ? periodText(d.periodFrames, d.streamRate) : ''
export function disabledReason(scene: Scene, id: string) {
  if (scene.backend === 'none' && isVirtual(id)) return tr('当前场景已关闭虚拟音频')
  if (scene.asioEnabled === false && isAsio(id)) return tr('当前场景已关闭 ASIO')
  return ''
}
export const asioDriver = (id: string) => (isAsio(id) ? id.split(':')[2] : undefined)
export const isPhysical = (id: string) => /^(asio:|capture:|render:|unbound:(input|output)$)/.test(id)
function validAsio(id: string, kind: Kind) {
  const [, direction, driver, first, ...names] = id.split(':')
  return (
    direction === (kind === 'source' ? 'in' : 'out') &&
    /^\{[\dA-F]{8}-(?:[\dA-F]{4}-){3}[\dA-F]{12}\}$/.test(driver) &&
    /^(0|[1-9]\d{0,2})$/.test(first) &&
    Number(first) + names.length <= 256 &&
    (names.length === 1 || names.length === 2) &&
    names.every((n) => /^(?:-|(?:[\da-f]{2}){1,32})$/.test(n))
  )
}
export function rebind(scene: Scene, nodeId: string, d: Device) {
  const node = nodeOf(scene, nodeId)
  if (node.kind !== d.kind) throw Error(tr('设备方向不匹配'))
  if (node.kind === 'source' && refs(scene, node).length === 1)
    for (const t of scene.nodes) if (t.returnDevice === node.device) t.returnDevice = d.id
  if (node.device !== d.id) node.channelMode = 'auto'
  node.device = d.id
  node.deviceName = d.name
  pruneExclusive(scene)
}
export function slotFor(effect: Effect, id: string = uid()): Slot {
  const params = defaultParams(effect.type)
  return {
    ...effect,
    buses: effect.buses.map((b) => ({ ...b })),
    id,
    bypass: false,
    ...(params && { params }),
  }
}
export const rateText = (r: Rate) => r / 1000 + 'k'
export const layoutText = (c: Channels) => (c === 1 ? tr('单声道') : tr('立体声'))
export const dbText = (db: number) =>
  db <= -60 ? '−∞ dB' : (db > 0 ? '+' : '') + db.toFixed(Number.isInteger(db * 10) ? 1 : 2) + ' dB'
export const limitDb = (db: number) => Math.max(-60, Math.min(12, Math.round(db * 10) / 10))
export const nodeOf = (scene: Scene, id: string) => scene.nodes.find((n) => n.id === id)!
export const miniMixerIds = (scene: Scene) =>
  new Set(scene.miniMixers ?? scene.nodes.filter((n) => n.kind === 'mixer' && n.pinned).map((n) => n.id))
export const outgoing = (scene: Scene, id: string) => scene.wires.filter((w) => w.from === id)
export const incoming = (scene: Scene, id: string) => scene.wires.filter((w) => w.to === id)
export const sendLevel = (w: Wire) => w.sendLevel ?? 1
export const sendPercent = (w: Wire) => Math.round(sendLevel(w) * 100)
export const wireColor = (w: Wire, source: Track) =>
  w.plugin ? '#F59E0B' : w.tap !== 'post' ? '#2DD4BF' : source.color
const tapOpen = (n: Track, tap: Tap) => tap !== 'post' || (!n.mute && (n.bypass || n.db > -60))
export const sendOpen = (scene: Scene, w: Wire) => sendLevel(w) > 0 && tapOpen(nodeOf(scene, w.from), w.tap)
export const refs = (scene: Scene, n: Track) => scene.nodes.filter((t) => t.device && t.device === n.device)
export const isNative = (p: Effect) => p.type.startsWith('vst:')
// Older scenes and catalogs only contained VST3 and had no format field.
export const formatOf = (p: Effect) => (isNative(p) ? (p.format ?? 'VST3') : tr('内置'))
export const supportsChannels = (p: Effect, channels: Channels) => p.layouts?.includes(channels) ?? true
export function nameOf(item: Track | Scene | Effect) {
  const translate = 'type' in item ? !isNative(item) : item.preset
  return translate ? tr(item.name) : item.name
}
export const getTaps = (node: Track): { tap: Tap; label: string; hint: string }[] => [
  { tap: 'raw', label: tr('输入直通'), hint: tr('绕过全部插件、主推子与静音') },
  ...node.slots.map((p, i) => ({
    tap: `after:${p.id}` as const,
    label: i + 1 + '. ' + tr('{0} 之后', nameOf(p)),
    hint: tr('跟随此插件实例，不受主推子与静音影响'),
  })),
  { tap: 'pre', label: tr('推子前'), hint: tr('经过插件和声相控制，不受主推子与静音影响') },
  { tap: 'post', label: tr('推子后'), hint: tr('跟随主推子音量与静音状态') },
]
export function tapName(node: Track, tap: Tap) {
  if (tap === 'raw' && !node.bypass && node.slots[0]?.type === 'duck') return tr('压缩前')
  if (tap.startsWith('after:'))
    return tr('插件 {0} 后', node.slots.findIndex((p) => 'after:' + p.id === tap) + 1)
  return getTaps(node).find((t) => t.tap === tap)?.label ?? ''
}
export const hasSrc = (a: Track, b: Track) => a.rate !== b.rate
export const conversion = (a: Track, b: Track) => a.rate / 1000 + '→' + rateText(b.rate)
export const srcDelay = (r: Rate) => (34000 / r).toFixed(2)
export const canSend = (a: Track, b: Track) => a.kind !== 'destination' && b.kind !== 'source'
export const localFault = (p: Slot, n: Track) =>
  p.type === 'mono' && n.channels === 1 ? tr('仅支持立体声') : ''
export function deviceLabel(n: Track, d?: Device) {
  if (isProcess(n.device)) return tr('进程捕获 · ') + (d?.name || n.deviceName || tr('待选择应用'))
  if (isObs(n.device)) return tr('OBS 音频源 · OBS ') + n.device.slice(-1)
  if (isVirtual(n.device)) return d?.name || n.deviceName || tr('当前后端不提供此端点')
  if (isAsio(n.device)) return 'ASIO · ' + (d?.name || n.deviceName || tr('待选择设备'))
  if (d?.exclusiveMs !== undefined) return tr('WASAPI 独占') + ' · ' + (d.name || n.deviceName)
  if (d?.name || n.deviceName) return 'WASAPI · ' + (d?.name || n.deviceName)
  return (n.kind === 'source' ? tr('物理输入') : tr('物理输出')) + ' · ' + tr('待选择设备')
}

export function newNode(kind: Kind, name: string, props: Partial<Track> = {}): Track {
  return {
    id: uid(),
    kind,
    name,
    rate: 48000,
    channels: 2,
    slots: [],
    x: 0,
    y: 0,
    db: 0,
    device: '',
    mute: false,
    solo: false,
    ...mixerDefaults,
    channelMode: 'auto',
    pinned: kind === 'mixer',
    compact: false,
    collapsed: false,
    color: colors[0],
    ...props,
  }
}
export function newScene(name: string): Scene {
  return { id: uid(), name, backend: 'none', asioEnabled: false, layoutVersion: 3, nodes: [], wires: [] }
}
export function template(call = true): Scene {
  const scene = newScene(call ? '日常连麦直播' : '单人游戏直播')
  scene.loudnessSource = 'master'
  if (call) scene.backend = 'cable'
  scene.preset = true
  const add = (
    id: string,
    kind: Kind,
    name: string,
    color: number,
    x: number,
    y: number,
    settings: Partial<Track> = {},
  ) => scene.nodes.push(newNode(kind, name, { id, preset: true, color: colors[color], x, y, ...settings }))
  add('usb', 'source', '麦克风', 0, 96, 38, { device: 'unbound:input' })
  add('player', 'source', call ? '音乐播放器' : '游戏声音', 1, 416, 38, { device: 'unbound:process:1' })
  if (call) add('return', 'source', '腾讯会议声音', 2, 736, 38, { device: 'unbound:process:2' })
  add('voice', 'mixer', '人声', 0, 112, 176, {
    channels: 1,
    slots: [slotFor(stock[0], 'gate'), slotFor(stock[1], 'voice-eq')],
  })
  add('music', 'mixer', call ? '音乐' : '游戏', 1, 432, 176, {
    rate: 44100,
    db: -8.5,
    slots: [slotFor(stock[2], 'compress')],
  })
  if (call) add('call', 'mixer', '连麦人声', 2, 752, 176, { db: -2 })
  add('master', 'mixer', '直播母带', 3, 236, 528, { compact: true, slots: [slotFor(stock[3], 'limit')] })
  add('monitor', 'mixer', '耳机监听', 4, 640, 528, { compact: true, db: -4.5 })
  add('obs', 'destination', 'OBS 直播间', 3, 108, 734, { device: 'obs:1' })
  if (call)
    add('meeting', 'destination', '腾讯会议麦克风', 0, 438, 734, {
      device: 'mic:1',
      returnDevice: 'unbound:process:2',
    })
  add('phones', 'destination', '监听输出', 4, 768, 734, { device: 'unbound:output' })
  const wire = (from: string, to: string, tap: Tap = 'post', plugin?: string) => {
    scene.wires.push({ id: from + '-' + to, from, to, tap, ...(plugin ? { plugin, bus: 1 } : {}) })
  }
  wire('usb', 'voice')
  wire('player', 'music')
  if (call) wire('return', 'call')
  wire('voice', 'music', 'pre', 'compress')
  wire('voice', 'master')
  wire('music', 'master')
  if (call) wire('call', 'master')
  wire('music', 'monitor', 'raw')
  if (call) wire('call', 'monitor')
  wire('master', 'obs')
  if (call) wire('voice', 'meeting')
  wire('monitor', 'phones')
  return scene
}

// Both main and auxiliary buses participate even if the plug-in is bypassed.
export function feedbackPath(scene: Scene, from: string, to: string) {
  const seen = new Set<string>()
  const visit = (id: string, path: string[]): string[] | null => {
    if (id === from) return [...path, id]
    if (seen.has(id)) return null
    seen.add(id)
    for (const line of outgoing(scene, id)) {
      const loop = visit(line.to, [...path, id])
      if (loop) return loop
    }
    return null
  }
  return visit(to, [from])
}
export function sameWire(a: Wire, b: Wire) {
  return a.from === b.from && a.to === b.to && a.tap === b.tap && a.plugin === b.plugin && a.bus === b.bus
}
export function removePlugin(scene: Scene, id: string, replacement?: Effect) {
  const node = scene.nodes.find((n) => n.slots.some((p) => p.id === id))!
  const index = node.slots.findIndex((p) => p.id === id)
  const slot = replacement && slotFor(replacement, id)
  if (slot) node.slots[index] = slot
  else node.slots.splice(index, 1)
  const before = scene.wires.length
  scene.wires = scene.wires.filter(
    (w) =>
      (w.plugin !== id || slot?.buses.some((b) => b.index === w.bus)) && (w.tap !== 'after:' + id || !!slot),
  )
  return before - scene.wires.length
}
export function checkScene(scene: Scene) {
  const ids = new Set<string>()
  const add = (id: string) => {
    if (!id || typeof id !== 'string' || id.length > 256 || ids.has(id)) throw Error(tr('重复或无效的标识'))
    ids.add(id)
  }
  if (!scene || !scene.name?.trim() || !Array.isArray(scene.nodes) || !Array.isArray(scene.wires))
    throw Error(tr('场景数据不完整'))
  add(scene.id)
  if (!['none', 'cable', 'banana', 'native'].includes(scene.backend)) throw Error(tr('未知的虚拟音频后端'))
  if (scene.asioEnabled !== undefined && typeof scene.asioEnabled !== 'boolean')
    throw Error(tr('ASIO 开关无效'))
  if (
    scene.asioBuffer !== undefined &&
    (!Number.isInteger(scene.asioBuffer) || scene.asioBuffer < 0 || scene.asioBuffer > 2048)
  )
    throw Error(tr('ASIO 缓冲范围无效'))
  if (
    scene.asioRate !== undefined &&
    ![0, 44100, 48000, 88200, 96000, 176400, 192000].includes(scene.asioRate)
  )
    throw Error(tr('ASIO 采样率无效'))
  if (scene.nodes.length > 256 || scene.wires.length > 2048) throw Error(tr('场景超过容量上限'))
  if (
    scene.loudnessSource !== undefined &&
    scene.loudnessSource !== '' &&
    !scene.nodes.some((n) => n.id === scene.loudnessSource && n.kind !== 'source')
  )
    throw Error(tr('响度监视来源无效'))
  if (scene.miniMixers !== undefined) {
    const mixers = new Set(scene.nodes.filter((n) => n.kind === 'mixer').map((n) => n.id))
    if (!Array.isArray(scene.miniMixers) || !scene.miniMixers.every((id) => mixers.delete(id)))
      throw Error(tr('悬浮条通道设置无效'))
  }
  for (const n of scene.nodes) {
    add(n.id)
    if (n.solo !== undefined && (typeof n.solo !== 'boolean' || (n.solo && n.kind !== 'mixer')))
      throw Error(tr('独奏设置无效'))
    if (
      !['source', 'destination', 'mixer'].includes(n.kind) ||
      !/^#[\da-f]{6}$/i.test(n.color) ||
      !Number.isFinite(n.x) ||
      !Number.isFinite(n.y) ||
      !Number.isFinite(n.db) ||
      n.db < -60 ||
      n.db > 12 ||
      (n.liveOrder !== undefined &&
        (n.kind !== 'mixer' || !Number.isSafeInteger(n.liveOrder) || n.liveOrder < 0)) ||
      (n.detailedMeter !== undefined && (n.kind !== 'mixer' || typeof n.detailedMeter !== 'boolean')) ||
      !Number.isFinite(n.pan) ||
      Math.abs(n.pan) > 100 ||
      !Number.isFinite(n.width) ||
      Math.abs(n.width) > 100 ||
      !channelModes.includes(n.channelMode) ||
      (n.channelMode !== 'auto' && (n.kind === 'mixer' || !isPhysical(n.device))) ||
      (n.kind !== 'mixer' && (n.pan || n.width || n.swap || n.invert || n.bypass)) ||
      ![44100, 48000].includes(n.rate) ||
      ![1, 2].includes(n.channels) ||
      !Array.isArray(n.slots) ||
      n.slots.length > 64 ||
      [n.mute, n.pinned, n.compact, n.collapsed, n.swap, n.invert, n.bypass].some(
        (v) => typeof v !== 'boolean',
      ) ||
      typeof n.device !== 'string' ||
      n.device.length > 2048 ||
      (n.deviceName !== undefined && typeof n.deviceName !== 'string') ||
      (n.returnDevice !== undefined && typeof n.returnDevice !== 'string') ||
      (isAsio(n.device)
        ? n.kind === 'mixer' || !validAsio(n.device, n.kind)
        : (n.kind === 'source' &&
            !/^(?:play:[1-4]|unbound:input|unbound:process:[12]|process:.+|capture:.+)$/.test(n.device)) ||
          (n.kind === 'destination' &&
            !/^(?:mic:[1-4]|obs:[1-4]|unbound:output|render:.+)$/.test(n.device))) ||
      !n.name?.trim() ||
      (n.kind !== 'mixer' && (!n.device || n.rate !== 48000 || n.slots.length))
    ) {
      throw Error(tr('节点配置无效'))
    }
    for (const p of n.slots) {
      add(p.id)
      if (
        !p.type?.trim() ||
        !p.name?.trim() ||
        typeof p.bypass !== 'boolean' ||
        !validParams(p.type, p.params) ||
        (p.format !== undefined && p.format !== 'VST2' && p.format !== 'VST3') ||
        (p.layouts !== undefined &&
          (!Array.isArray(p.layouts) ||
            !p.layouts.length ||
            p.layouts.length > 2 ||
            p.layouts.some((width) => width !== 1 && width !== 2))) ||
        !Array.isArray(p.buses) ||
        p.buses.length > 16 ||
        new Set(p.buses.map((b) => b.index)).size !== p.buses.length ||
        p.buses.some(
          (b) =>
            !Number.isInteger(b.index) ||
            b.index < 1 ||
            b.index > 64 ||
            ![1, 2].includes(b.channels) ||
            typeof b.name !== 'string',
        ) ||
        (p.type === 'duck'
          ? p.buses.length !== 1 || p.buses[0].index !== 1 || p.buses[0].channels !== 2
          : !isNative(p) && p.buses.length > 0)
      )
        throw Error(tr('插件或辅助总线无效'))
    }
  }
  if (scene.wasapiExclusive !== undefined) {
    const devices = new Set<string>()
    if (!Array.isArray(scene.wasapiExclusive) || scene.wasapiExclusive.length > 256)
      throw Error(tr('WASAPI 独占设置无效'))
    for (const item of scene.wasapiExclusive) {
      if (
        !item ||
        typeof item.device !== 'string' ||
        !isWasapi(item.device) ||
        !scene.nodes.some((n) => n.kind !== 'mixer' && n.device === item.device) ||
        devices.has(item.device) ||
        !wasapiPeriods.includes(item.periodMs)
      )
        throw Error(tr('WASAPI 独占设置无效'))
      devices.add(item.device)
    }
  }
  const seen = new Set<string>()
  for (const w of scene.wires) {
    add(w.id)
    if (w.sendLevel !== undefined && (!Number.isFinite(w.sendLevel) || w.sendLevel < 0 || w.sendLevel > 1))
      throw Error(tr('发送量超出范围'))
    const a = nodeOf(scene, w.from),
      b = nodeOf(scene, w.to)
    if (
      !a ||
      !b ||
      !canSend(a, b) ||
      (w.tap !== 'post' && (a.kind !== 'mixer' || !getTaps(a).some((t) => t.tap === w.tap)))
    )
      throw Error(tr('端口方向或取点无效'))
    if (
      (w.plugin || w.bus) &&
      !b.slots.find((p) => p.id === w.plugin)?.buses.some((bus) => bus.index === w.bus)
    )
      throw Error(tr('找不到指定的侧链总线'))
    const key = JSON.stringify([w.from, w.to, w.tap, w.plugin, w.bus])
    if (seen.has(key)) throw Error(tr('已存在相同连线'))
    seen.add(key)
  }
  const done = new Set<string>(),
    visiting = new Set<string>()
  const visit = (id: string) => {
    if (done.has(id)) return
    if (visiting.has(id)) throw Error(tr('禁止反馈环路'))
    visiting.add(id)
    outgoing(scene, id).forEach((w) => visit(w.to))
    visiting.delete(id)
    done.add(id)
  }
  scene.nodes.forEach((n) => visit(n.id))
}

// Match Plan::setSends. Only main routes carry solo. Keep sidechains and
// upstream meters running, closing other sends as they enter a mix or output.
export function soloRoutes(scene: Scene) {
  const solos = scene.nodes.filter((n) => n.solo)
  const excluded = new Set<string>()
  const isolated = new Set<string>()
  if (solos.length) {
    const links = new Map<string, { inputs: string[]; outputs: string[] }>()
    for (const n of scene.nodes) links.set(n.id, { inputs: [], outputs: [] })
    const main = scene.wires.filter((w) => !w.plugin)
    for (const w of main) {
      links.get(w.from)!.outputs.push(w.to)
      links.get(w.to)!.inputs.push(w.from)
    }
    // Set iterators also visit newly added IDs. Each mixer is expanded once per direction.
    const fromSolo = new Set(solos.map((n) => n.id))
    const feedsSolo = new Set(fromSolo)
    for (const id of fromSolo) {
      for (const to of links.get(id)!.outputs) fromSolo.add(to)
    }
    for (const id of feedsSolo) {
      for (const from of links.get(id)!.inputs) feedsSolo.add(from)
    }
    const outputs = new Set(scene.nodes.filter((n) => n.kind === 'destination').map((n) => n.id))
    for (const w of main)
      if (!fromSolo.has(w.from) && !feedsSolo.has(w.to) && (fromSolo.has(w.to) || outputs.has(w.to)))
        excluded.add(w.id)
    for (const n of scene.nodes)
      if (n.kind === 'mixer' && !fromSolo.has(n.id) && !feedsSolo.has(n.id)) isolated.add(n.id)
  }
  return { excluded, isolated }
}

export function trace(
  scene: Scene,
  target: string,
  faults: Faults = {},
  unavailable = new Set<string>(),
  solo = soloRoutes(scene),
) {
  const nodes = new Set<string>(),
    mainNodes = new Set<string>(),
    wires = new Set<string>()
  const sources = new Map<string, Track>(),
    heard = new Map<string, Track>()
  const visited = new Set<string>()
  const walk = (n: Track, tap: Tap, control: boolean, audible: boolean) => {
    const pass = audible && !unavailable.has(n.device) && tapOpen(n, tap)
    const key = JSON.stringify([n.id, tap, control, pass])
    if (visited.has(key)) return
    visited.add(key)
    nodes.add(n.id)
    if (!control) mainNodes.add(n.id)
    if (!control && n.kind === 'source') {
      sources.set(n.device, n)
      if (pass) heard.set(n.device, n)
    }
    const upto =
      tap === 'raw' || n.bypass
        ? 0
        : tap.startsWith('after:')
          ? n.slots.findIndex((p) => 'after:' + p.id === tap) + 1
          : n.slots.length
    for (const w of incoming(scene, n.id)) {
      if (
        w.plugin &&
        !n.slots
          .slice(0, upto)
          .some((p) => p.id === w.plugin && !p.bypass && !faults[p.id] && !localFault(p, n))
      )
        continue
      const upstream = nodeOf(scene, w.from)
      const open = sendLevel(w) > 0 && !solo.excluded.has(w.id)
      if (w.plugin && (!open || !tapOpen(upstream, w.tap))) continue
      wires.add(w.id)
      walk(upstream, w.tap, control || !!w.plugin, pass && open)
    }
  }
  const dest = nodeOf(scene, target)
  // Several canvas references mix into the same physical endpoint.
  if (dest)
    for (const d of dest.kind === 'destination' ? refs(scene, dest) : [dest]) walk(d, 'post', false, true)
  return {
    nodes,
    mainNodes,
    wires,
    sources: [...sources.values()],
    heard: [...heard.values()],
    echo: !!dest?.returnDevice && sources.has(dest.returnDevice),
    echoAudible: !!dest?.returnDevice && heard.has(dest.returnDevice),
  }
}

export function impact(scene: Scene, slot: string) {
  const owner = scene.nodes.find((n) => n.slots.some((p) => p.id === slot))
  const nodes = new Set<string>(),
    wires = new Set<string>()
  const earliest = new Map<string, number>()
  const visit = (n: Track, first: number) => {
    if ((earliest.get(n.id) ?? Infinity) <= first) return
    earliest.set(n.id, first)
    nodes.add(n.id)
    for (const w of outgoing(scene, n.id)) {
      if (
        (w.tap === 'raw' && first !== -1) ||
        (w.tap.startsWith('after:') && n.slots.findIndex((p) => 'after:' + p.id === w.tap) < first)
      )
        continue
      wires.add(w.id)
      const target = nodeOf(scene, w.to)
      visit(target, w.plugin ? target.slots.findIndex((p) => p.id === w.plugin) : -1)
    }
  }
  if (owner)
    visit(
      owner,
      owner.slots.findIndex((p) => p.id === slot),
    )
  return { nodes, wires }
}
