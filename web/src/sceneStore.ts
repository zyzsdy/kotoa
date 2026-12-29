// SPDX-License-Identifier: AGPL-3.0-only
import { checkScene, template, type Scene, isVirtual } from './model'

export const sceneKey = 'kotoa.scenes.v1'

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
function upgradeLayout(scene: Scene) {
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
      try {
        const list: unknown = JSON.parse(raw)
        if (!Array.isArray(list)) throw Error()
        const seen = new Set<string>()
        for (const scene of list) {
          try {
            if (upgrade(scene)) upgraded = true
            checkScene(scene)
            upgradeLayout(scene)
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
      } else if (upgraded) {
        storage.setItem(sceneKey + '.v01.' + Date.now(), raw)
        warning = '已备份旧场景。请在设备绑定中核对应用进程和输出。'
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
