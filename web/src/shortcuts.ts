// SPDX-License-Identifier: AGPL-3.0-only
import { tr } from './i18n'
import { nameOf, nodeOf, type Scene } from './model'
import { paramSpecs } from './builtins'

export const modes = {
  press: () => tr('按下一次'),
  release: () => tr('松开一次'),
  toggle: () => tr('开关切换'),
  hold: () => tr('按住临时调整'),
  ptt: () => tr('按住说话'),
  both: () => tr('按下与松开'),
  cycle: () => tr('循环切换'),
  absolute: () => tr('连续数值'),
  relative: () => tr('旋钮增减'),
}
export type Mode = keyof typeof modes
type Key =
  | 'mute'
  | 'solo'
  | 'db'
  | 'bypass'
  | 'pan'
  | 'width'
  | 'invert'
  | 'swap'
  | 'slot'
  | 'param'
  | 'panic'
  | 'scene'
  | 'mini'
  | 'restore'
  | 'minimize'
  | 'live'
  | 'canvas'
  | 'clip'
  | 'focus'
  | 'trace'
  | 'editor'
export type Target = { key: Key; node?: string; slot?: string; plugin?: string; arg?: string }
export type Operation = Target & { op: 'set' | 'add' | 'toggle'; value: number; end: number }
export type Shortcut = {
  id: string
  name: string
  enabled: boolean
  inputs: string[]
  remote: boolean
  mode: Mode
  steps: Operation[][]
}
export type Network = { ws: number; osc: number; wsLan: boolean; oscPeer: string; token: string }
export type Preferences = { global: Shortcut[]; network: Network }
export const momentary = (mode: Mode) => mode === 'hold' || mode === 'ptt'
export const continuous = (mode: Mode) => mode === 'absolute' || mode === 'relative'
export const targetId = (t: Target) => JSON.stringify([t.key, t.node, t.slot, t.plugin, t.arg])
export type Spec = {
  target: Target
  group: string
  title: string
  kind: 'number' | 'bool' | 'command'
  min: number
  max: number
  unit: string
  step: number
}
export function catalog(scene: Scene, scenes: Scene[], global = false) {
  const all = new Map<string, Spec>()
  let group = tr('全局')
  const add = (
    target: Target,
    title: string,
    kind: Spec['kind'] = 'command',
    min = 0,
    max = 1,
    step = 1,
    unit = '',
  ) => all.set(targetId(target), { target, group, title, kind, min, max, step, unit })
  add({ key: 'panic' }, tr('紧急总静音'))
  add({ key: 'clip' }, tr('重置全部削波指示'))
  add({ key: 'mini' }, tr('切换悬浮条'))
  add({ key: 'restore' }, tr('显示主窗口'))
  add({ key: 'minimize' }, tr('最小化'))
  add({ key: 'live' }, tr('直播控台'))
  add({ key: 'canvas' }, tr('路由画布'))
  group = tr('切换场景')
  for (const s of scenes) add({ key: 'scene', arg: s.id }, nameOf(s))
  if (!global)
    for (const n of scene.nodes) {
      const node = n.id
      group = nameOf(n)
      add({ key: 'mute', node }, tr('静音'), 'bool')
      add({ key: 'db', node }, tr('音量'), 'number', -60, 12, 0.1, 'dB')
      if (n.kind === 'mixer') {
        add({ key: 'solo', node }, tr('独奏'), 'bool')
        add({ key: 'bypass', node }, tr('混音器直通'), 'bool')
        add({ key: 'pan', node }, tr('声相'), 'number', -100, 100, 1, '%')
        add({ key: 'width', node }, tr('立体声宽度'), 'number', -100, 100, 1, '%')
        add({ key: 'swap', node }, tr('左右互换'), 'bool')
        add({ key: 'invert', node }, tr('极性反转'), 'bool')
      }
      add({ key: 'clip', node }, tr('重置削波指示'))
      add({ key: 'focus', node }, tr('定位节点'))
      if (n.kind === 'destination') add({ key: 'trace', node }, tr('逆向溯源'))
      n.slots.forEach((p, index) => {
        group = nameOf(n) + ' / ' + (index + 1) + ' · ' + nameOf(p)
        const slot = { node, slot: p.id, plugin: p.type }
        add({ ...slot, key: 'slot' }, tr('插件旁通'), 'bool')
        if (p.type.startsWith('vst:')) add({ ...slot, key: 'editor' }, tr('打开插件窗口'))
        for (const spec of paramSpecs(p.type) ?? [])
          add(
            { ...slot, key: 'param', arg: spec.key },
            spec.label(),
            'number',
            spec.min,
            spec.max,
            spec.step,
            spec.unit,
          )
      })
    }
  return all
}

export function compatible(spec: Spec, mode: Mode) {
  if (mode === 'ptt') return spec.target.key === 'mute'
  if (mode === 'toggle') return spec.kind === 'bool'
  if (continuous(mode)) return spec.kind === 'number'
  if (mode === 'cycle') return spec.kind !== 'command' || spec.target.key === 'scene'
  if (mode === 'hold') return spec.kind !== 'command'
  if (spec.target.key === 'panic') return mode === 'press'
  return true
}
export function operation(spec: Spec, mode: Mode): Operation {
  const boolean = spec.kind === 'bool'
  const toggle = boolean && ['press', 'release', 'toggle'].includes(mode)
  return {
    ...spec.target,
    op: toggle ? 'toggle' : mode === 'relative' ? 'add' : 'set',
    value:
      mode === 'ptt'
        ? 0
        : mode === 'absolute'
          ? spec.min
          : mode === 'relative' || boolean
            ? 1
            : Math.max(spec.min, 0),
    end: spec.max,
  }
}
export function readTarget(scene: Scene, t: Target): number | undefined {
  if (t.key === 'scene') return Number(scene.id === t.arg)
  const n = t.node && nodeOf(scene, t.node)
  if (!n) return
  if (t.key === 'slot' || t.key === 'param') {
    const p = n.slots.find((p) => p.id === t.slot && p.type === t.plugin)
    if (!p) return
    return t.key === 'param' ? p.params?.[t.arg!] : Number(p.bypass)
  }
  switch (t.key) {
    case 'solo':
      return n.kind === 'mixer' ? Number(!!n.solo) : undefined
    case 'mute':
    case 'db':
    case 'bypass':
    case 'width':
    case 'pan':
    case 'swap':
    case 'invert':
      return Number(n[t.key])
  }
}
function write(scene: Scene, t: Operation, value: number) {
  const n = nodeOf(scene, t.node!)
  switch (t.key) {
    case 'mute':
    case 'solo':
    case 'bypass':
    case 'swap':
    case 'invert':
      n[t.key] = !!value
      break
    case 'db':
    case 'width':
    case 'pan':
      n[t.key] = value
      break
    case 'slot':
    case 'param': {
      const p = n.slots.find((p) => p.id === t.slot && p.type === t.plugin)!
      if (t.key === 'slot') p.bypass = !!value
      else p.params![t.arg!] = value
      break
    }
  }
}
export function matches(scene: Scene, step: Operation[]) {
  return step.every((t) =>
    t.key === 'scene' ? scene.id === t.arg : t.op === 'set' && readTarget(scene, t) === t.value,
  )
}
export function nextStep(b: Shortcut, scene: Scene, phase: string) {
  if (b.mode === 'cycle')
    return b.steps[(b.steps.findIndex((step) => matches(scene, step)) + 1) % b.steps.length]
  if (b.mode === 'both' && phase === 'up') return b.steps[1]
  return b.steps[0]
}
export function applyStep(scene: Scene, step: Operation[], specs: Map<string, Spec>, mode: Mode, input = 1) {
  for (const t of step) {
    const spec = specs.get(targetId(t))
    const before = readTarget(scene, t)
    if (!spec || before === undefined) throw Error(tr('快捷键目标已失效'))
    const raw =
      mode === 'absolute'
        ? t.value + (t.end - t.value) * input
        : t.op === 'toggle'
          ? 1 - before
          : t.op === 'add'
            ? before + t.value * input
            : t.value
    if (!Number.isFinite(raw)) throw Error(tr('快捷键参数无效'))
    const v = mode === 'absolute' || t.op === 'add' ? Math.round(raw / spec.step) * spec.step : raw
    write(scene, t, +Math.min(spec.max, Math.max(spec.min, v)).toFixed(5))
  }
}
export function protect(scene: Scene) {
  for (const b of scene.shortcuts ?? [])
    if (b.enabled && b.mode === 'ptt')
      for (const op of b.steps[0]) {
        const n = nodeOf(scene, op.node!)
        if (n && op.key === 'mute') n.mute = true
      }
}
export function overlay(scene: Scene, held: string[]) {
  if (!held.length) return scene
  const effective = structuredClone(scene)
  for (const id of held) {
    const b = scene.shortcuts?.find((s) => s.id === id && s.enabled && momentary(s.mode))
    if (!b || b.steps[0].some((t) => readTarget(scene, t) === undefined)) continue
    for (const t of b.steps[0]) write(effective, t, t.value)
  }
  return effective
}

export const padButtons = [
  'Up',
  'Down',
  'Left',
  'Right',
  'Start',
  'Back',
  'LS',
  'RS',
  'LB',
  'RB',
  'A',
  'B',
  'X',
  'Y',
  'LT',
  'RT',
  'LX-',
  'LX+',
  'LY-',
  'LY+',
  'RX-',
  'RX+',
  'RY-',
  'RY+',
]
export const axes = ['LT', 'RT', 'LX', 'LY', 'RX', 'RY']
const keyLabels: Record<number, string> = {
  8: 'Backspace',
  9: 'Tab',
  13: 'Enter',
  19: 'Pause',
  20: 'Caps Lock',
  27: 'Esc',
  32: 'Space',
  33: 'Page Up',
  34: 'Page Down',
  35: 'End',
  36: 'Home',
  37: '←',
  38: '↑',
  39: '→',
  40: '↓',
  44: 'Print Screen',
  45: 'Insert',
  46: 'Delete',
  106: 'Num *',
  107: 'Num +',
  109: 'Num −',
  110: 'Num .',
  111: 'Num /',
  144: 'Num Lock',
  145: 'Scroll Lock',
  173: 'Mute',
  174: 'Volume −',
  175: 'Volume +',
  176: 'Next',
  177: 'Previous',
  178: 'Stop',
  179: 'Play',
  186: ';',
  187: '=',
  188: ',',
  189: '-',
  190: '.',
  191: '/',
  192: '`',
  219: '[',
  220: '\\',
  221: ']',
  222: "'",
}
export function keyInput(e: KeyboardEvent) {
  if (e.isComposing || !e.keyCode || [16, 17, 18, 91, 92, 229].includes(e.keyCode)) return ''
  return (
    'key:' +
    (e.ctrlKey ? 'Ctrl+' : '') +
    (e.altKey ? 'Alt+' : '') +
    (e.shiftKey ? 'Shift+' : '') +
    (e.metaKey ? 'Win+' : '') +
    e.keyCode
  )
}
export function inputName(id: string) {
  if (id.startsWith('key:')) {
    const parts = id.slice(4).split('+'),
      code = Number(parts.pop())
    const name =
      keyLabels[code] ??
      (code >= 112 && code <= 135
        ? 'F' + (code - 111)
        : code >= 96 && code <= 105
          ? 'Num ' + (code - 96)
          : (code >= 48 && code <= 57) || (code >= 65 && code <= 90)
            ? String.fromCharCode(code)
            : 'VK ' + code)
    return [...parts, name].join(' + ')
  }
  if (id.startsWith('pad:')) {
    const [, pad, buttons] = id.split(':')
    return (pad === '*' ? tr('任意手柄') : tr('手柄 {0}', pad)) + ' · ' + buttons.replaceAll('&', ' + ')
  }
  return 'OSC ' + id.slice(id.indexOf(':') + 1)
}
export function overlaps(a: string, b: string) {
  if (a === b) return true
  if (a.startsWith('pad:') && b.startsWith('pad:'))
    return a.slice(6) === b.slice(6) && (a[4] === '*' || b[4] === '*')
  return a.replace(/^pulse:/, 'osc:') === b.replace(/^pulse:/, 'osc:')
}
export function validInput(input: string, mode: Mode) {
  if (input.startsWith('key:'))
    return (
      !continuous(mode) &&
      /^key:(Ctrl\+)?(Alt\+)?(Shift\+)?(Win\+)?\d{1,3}$/.test(input) &&
      Number(input.split(/[+:]/).pop()) > 0 &&
      Number(input.split(/[+:]/).pop()) < 255
    )
  if (input.startsWith('pad:')) {
    if (!/^pad:[*1-4]:/.test(input) || mode === 'relative') return false
    const code = input.slice(6)
    if (mode === 'absolute') return axes.includes(code)
    const parts = code.split('&')
    return parts.every(
      (b, i) => padButtons.includes(b) && (!i || padButtons.indexOf(b) > padButtons.indexOf(parts[i - 1])),
    )
  }
  if (input.startsWith('pulse:') && !['press', 'cycle', 'toggle'].includes(mode)) return false
  return /^(osc|pulse):\/[!-~]{1,255}$/.test(input)
}
export function validList(items: unknown): items is Shortcut[] {
  const ids = new Set<string>()
  return (
    Array.isArray(items) &&
    items.length <= 256 &&
    items.every((b: Shortcut) => {
      if (
        !b ||
        typeof b.id !== 'string' ||
        !b.id ||
        ids.has(b.id) ||
        b.id.length > 128 ||
        typeof b.name !== 'string' ||
        b.name.length > 100 ||
        typeof b.remote !== 'boolean' ||
        typeof b.enabled !== 'boolean' ||
        !Object.hasOwn(modes, b.mode) ||
        !Array.isArray(b.inputs) ||
        b.inputs.length > 32 ||
        !b.inputs.every((i) => typeof i === 'string' && validInput(i, b.mode)) ||
        !Array.isArray(b.steps) ||
        b.steps.length < 1 ||
        b.steps.length > 32
      )
        return false
      ids.add(b.id)
      return b.steps.every(
        (step) =>
          Array.isArray(step) &&
          step.length > 0 &&
          step.length <= 32 &&
          step.every(
            (t) =>
              t &&
              typeof t.key === 'string' &&
              ['set', 'toggle', 'add'].includes(t.op) &&
              Number.isFinite(t.value) &&
              Number.isFinite(t.end) &&
              [t.node, t.slot, t.plugin, t.arg].every((v) => v === undefined || typeof v === 'string'),
          ),
      )
    })
  )
}
export function validNetwork(n: Network) {
  return (
    !!n &&
    [n.ws, n.osc].every(
      (port) => Number.isInteger(port) && (port === 0 || (port >= 1024 && port <= 65535)),
    ) &&
    typeof n.wsLan === 'boolean' &&
    typeof n.token === 'string' &&
    /^[a-z0-9-]{32,128}$/i.test(n.token) &&
    typeof n.oscPeer === 'string' &&
    n.oscPeer.split('.').length === 4 &&
    n.oscPeer.split('.').every((s) => /^(0|[1-9]\d{0,2})$/.test(s) && +s < 256) &&
    +n.oscPeer.split('.')[0] > 0 &&
    +n.oscPeer.split('.')[0] < 224
  )
}
export function bindingError(b: Shortcut, specs: Map<string, Spec>, others: Shortcut[]) {
  const invalid = tr('快捷键参数无效')
  if (!b.name.trim()) return tr('请输入名称')
  if (!b.remote && !b.inputs.length) return tr('请添加输入或允许外部调用')
  if (!validList([b])) return invalid
  for (const other of others) {
    if (other === b || !other.enabled || !b.enabled) continue
    if (b.id === other.id || b.inputs.some((i) => other.inputs.some((j) => overlaps(i, j))))
      return tr('输入已绑定到「{0}」', other.name)
    if (b.remote && other.remote && b.name === other.name) return tr('外部动作名称重复')
    if (
      (b.mode === 'ptt' || other.mode === 'ptt') &&
      b.steps
        .flat()
        .some(
          (a) => a.key === 'mute' && other.steps.flat().some((o) => o.key === 'mute' && o.node === a.node),
        )
    )
      return tr('按住说话需要独占该静音开关')
  }
  if (b.inputs.some((i, k) => b.inputs.slice(0, k).some((j) => overlaps(i, j)))) return tr('输入重复')
  if (b.mode === 'cycle' ? b.steps.length < 2 : b.steps.length !== (b.mode === 'both' ? 2 : 1)) return invalid
  for (const [index, step] of b.steps.entries()) {
    const seen = new Set<string>()
    for (const t of step) {
      const id = targetId(t),
        spec = specs.get(id)
      if (!spec) return tr('快捷键目标已失效')
      if (seen.has(id)) return tr('同一步不能重复设置同一目标')
      seen.add(id)
      if (!compatible(spec, b.mode)) return invalid
      if (spec.kind === 'command' && step.length > 1) return tr('窗口、场景和系统操作需单独执行')
      if (
        (t.op === 'toggle' && spec.kind !== 'bool') ||
        (t.op === 'add' && spec.kind !== 'number') ||
        (b.mode === 'toggle' && t.op !== 'toggle') ||
        (b.mode === 'relative' && t.op !== 'add') ||
        (['cycle', 'absolute', 'hold', 'ptt'].includes(b.mode) && t.op !== 'set') ||
        (b.mode === 'ptt' && t.value !== 0)
      )
        return invalid
      if (
        t.op === 'set' &&
        spec.kind !== 'command' &&
        (t.value < spec.min ||
          t.value > spec.max ||
          ((spec.kind === 'bool' || t.arg === 'mode') && !Number.isInteger(t.value)))
      )
        return invalid
      if (b.mode === 'absolute' && (t.end < spec.min || t.end > spec.max || t.value === t.end)) return invalid
      if (t.op === 'add' && (t.value === 0 || Math.abs(t.value) > spec.max - spec.min)) return invalid
    }
    if (b.mode === 'cycle' && index) {
      const first = b.steps[0]
      if (
        first[0].key === 'scene'
          ? step[0].key !== 'scene'
          : first.length !== step.length || first.some((t) => !seen.has(targetId(t)))
      )
        return tr('循环各步需要相同的目标，或全部为场景')
      if (
        b.steps
          .slice(0, index)
          .some((s) => s.every((t) => step.some((v) => targetId(v) === targetId(t) && t.value === v.value)))
      )
        return tr('循环步骤不能相同')
    }
  }
  return ''
}
