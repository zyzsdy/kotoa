// SPDX-License-Identifier: AGPL-3.0-only
import { defaultParams } from './builtins'
import { protect, validList } from './shortcuts'
import {
  checkScene,
  isPhysical,
  isVirtual,
  mixerDefaults,
  nodeOf,
  outgoing,
  sameWire,
  stock,
  template,
  type Scene,
  type Tap,
} from './model'

export const sceneKey = 'kotoa.scenes.v1'

function upgradeControls(scene: Scene) {
  // Original scenes have none of these fields. Partial data in a modern
  // scene must go through normal validation and recovery, not a reset.
  const fields = [...Object.keys(mixerDefaults), 'channelMode']
  if (scene.nodes.some((n) => fields.some((key) => Object.hasOwn(n, key)))) return
  for (const n of scene.nodes) {
    Object.assign(n, mixerDefaults)
    n.channelMode = 'auto'
    if (isPhysical(n.device) && n.channels === 1) {
      // The old mic preset folded before the mono voice strip. Preserve
      // explicit folds on other paths but keep both sides available to L/R.
      const wasMono = outgoing(scene, n.id).every((w) => !w.plugin && nodeOf(scene, w.to)?.channels === 1)
      if (n.kind !== 'source' || !wasMono) n.channelMode = 'sum'
      n.channels = 2
    }
    for (const slot of n.slots) {
      const spec = stock.find((entry) => entry.type === slot.type)
      if (!spec || spec.type === 'mono' || Object.hasOwn(slot, 'params')) continue
      slot.name = spec.name
      slot.category = spec.category
      slot.params = defaultParams(slot.type)
    }
  }
}

// The retired insert multiplied the side signal by 1.2. Map its sends
// to the corresponding surviving boundary, keeping wire and effect IDs.
function upgradeWidth(scene: Scene) {
  let changed = false
  for (const n of scene.nodes) {
    const slots = n.slots.filter((p) => p.type !== 'width')
    if (slots.length === n.slots.length) continue
    changed = true
    let previous: Tap = 'raw'
    const moved = new Map<string, Tap>()
    let count = 0
    for (const p of n.slots) {
      if (p.type !== 'width') {
        previous = `after:${p.id}`
        continue
      }
      if (!p.bypass && n.channels === 2) ++count
      const last = !slots.length || previous === 'after:' + slots.at(-1)!.id
      moved.set('after:' + p.id, last && count ? 'pre' : previous)
    }
    n.slots = slots
    if (count) n.width = Math.max(-100, Math.round(100 - (100 - n.width) * 1.2 ** count))
    const retained = scene.wires.filter((w) => !moved.has(w.tap))
    for (const wire of outgoing(scene, n.id)) {
      const next = moved.get(wire.tap)
      if (!next) continue
      wire.tap = next
      if (!retained.some((w) => sameWire(w, wire))) retained.push(wire)
    }
    scene.wires = scene.wires.filter((w) => retained.includes(w))
  }
  return changed
}

// A 0.1 custom graph may deliberately target the test driver. Only map the
// known preset bindings; never silently collapse unrelated output buses.
function upgrade(scene: Scene) {
  if ('backend' in (scene as object)) return false
  scene.backend = 'native'
  checkScene(scene)
  const byRole = new Map(scene.nodes.map((t) => [t.id, t.device]))
  const call = byRole.has('meeting')
  const ids = call ? ['player', 'return', 'obs', 'meeting'] : ['player', 'obs']
  if (
    byRole.get('obs') === 'mic:1' &&
    byRole.get('player') === 'play:1' &&
    (!call || (byRole.get('return') === 'play:2' && byRole.get('meeting') === 'mic:2')) &&
    scene.nodes.every((t) => !isVirtual(t.device) || ids.includes(t.id))
  ) {
    const mapping: Record<string, string> = {
      'mic:1': 'obs:1',
      'mic:2': 'mic:1',
      'play:1': 'unbound:process:1',
      'play:2': 'unbound:process:2',
    }
    for (const t of scene.nodes) {
      if (isVirtual(t.device)) {
        t.device = mapping[t.device]
        delete t.deviceName
      }
      if (t.returnDevice && isVirtual(t.returnDevice))
        t.returnDevice = mapping[t.returnDevice] ?? t.returnDevice
    }
    scene.backend = 'cable'
  }
  return true
}

// 0.2 used shorter vertical faders. Move only the two original lower
// preset rows, leaving manually positioned nodes and user labels alone.
function upgradePresetRows(scene: Scene) {
  if (scene.layoutVersion !== undefined) return
  scene.layoutVersion = 2
  const preset = template(scene.nodes.some((n) => n.id === 'meeting' || n.id === 'return' || n.id === 'call'))
  if (scene.name === preset.name) scene.preset = true
  for (const n of scene.nodes) {
    const original = preset.nodes.find((t) => t.id === n.id && t.kind === n.kind)
    if (!original) continue
    // Earlier presets assumed the OS defaults were a USB mic and headphones.
    if ((n.id === 'usb' && n.name === 'USB 麦克风') || (n.id === 'phones' && n.name === '物理耳机'))
      n.name = original.name
    if (original.name === n.name) n.preset = true
    if (original.y >= 528 && n.y === original.y - 56) n.y = original.y
  }
}

function upgradeLayout(scene: Scene) {
  upgradePresetRows(scene)
  if (scene.layoutVersion !== 2) return
  // v2 stored the left edge of a full-width mixer. Keep its center and main jacks fixed.
  for (const n of scene.nodes) {
    if (n.kind === 'mixer' && !n.detailedMeter) n.x += 16
  }
  scene.layoutVersion = 3
}

// A damaged entry must not discard other scenes. Preserve the original bytes
// before allowing autosave to replace anything, even on a full disk.
export function readScenes(storage: Pick<Storage, 'getItem' | 'setItem'>) {
  const scenes: Scene[] = []
  let warning = ''
  let writable = true,
    fresh = false
  try {
    const raw = storage.getItem(sceneKey)
    fresh = raw === null
    if (raw !== null) {
      let damaged = 0
      let upgraded = false
      let movedWidth = false
      let combinedSends = false
      try {
        const list: unknown = JSON.parse(raw)
        if (!Array.isArray(list)) throw Error()
        const seen = new Set<string>()
        for (const scene of list) {
          try {
            upgradeControls(scene)
            if (upgrade(scene)) upgraded = true
            checkScene(scene)
            if (scene.shortcuts !== undefined) {
              if (!validList(scene.shortcuts)) {
                delete scene.shortcuts
                ++damaged
              } else protect(scene)
            }
            const sends = scene.wires.length
            if (upgradeWidth(scene)) {
              movedWidth = true
              if (scene.wires.length < sends) combinedSends = true
              checkScene(scene)
            }
            upgradeLayout(scene)
            if (scene.loudnessSource === undefined && nodeOf(scene, 'master')?.kind === 'mixer')
              scene.loudnessSource = 'master'
            if (seen.has(scene.id)) throw Error()
            scenes.push(scene)
            seen.add(scene.id)
          } catch {
            ++damaged
          }
        }
      } catch {
        ++damaged
      }
      if (damaged) {
        storage.setItem(sceneKey + '.recovery.' + Date.now(), raw)
        warning = '部分场景无法读取，已保留原始备份并载入可用场景'
      } else if (upgraded || movedWidth) {
        storage.setItem(sceneKey + (upgraded ? '.v01.' : '.width.') + Date.now(), raw)
        warning = combinedSends
          ? '已备份旧场景。迁移宽度后合并了重复连线，请核对取点和音量。'
          : movedWidth
            ? '已备份旧场景。立体声扩展已移至混音器，请核对宽度和连线取点。'
            : '已备份旧场景。请在设备绑定中核对应用进程和输出。'
      }
    }
  } catch {
    warning = '无法安全读取或备份场景，已暂停自动保存'
    writable = false
  }
  if (!scenes.length) scenes.push(template())
  return { scenes, warning, writable, fresh }
}

export function restore() {
  // Accessing the localStorage property itself can throw in restricted profiles.
  try {
    return readScenes(localStorage)
  } catch {
    return { scenes: [template()], fresh: false, warning: '本地存储不可用，已暂停自动保存', writable: false }
  }
}
