// SPDX-License-Identifier: AGPL-3.0-only
import { tr } from './i18n'
import {
  formatOf,
  isNative,
  nameOf,
  stock,
  supportsChannels,
  type Channels,
  type Effect,
  type PluginFormat,
} from './model'

export type FormatFilter = 'auto' | PluginFormat
export type Grouping = 'list' | 'vendor' | 'category'
export type Annotation = { starred: boolean; note: string }
export type Library = { group: Grouping; marks: Record<string, Annotation> }
export const libraryKey = 'kotoa.effects.v1'

export function readLibrary(value: string | null): Library {
  if (value === null) return { group: 'list', marks: {} }
  const data = JSON.parse(value)
  if (
    !data ||
    !['list', 'vendor', 'category'].includes(data.group) ||
    !data.marks ||
    typeof data.marks !== 'object' ||
    Array.isArray(data.marks) ||
    !Object.values<Annotation>(data.marks).every(
      (item) => item && typeof item.starred === 'boolean' && typeof item.note === 'string',
    )
  )
    throw new Error('Invalid effect library')
  return { group: data.group, marks: data.marks }
}

export function annotate(library: Library, type: string, changes: Partial<Annotation>): Library {
  const marks = { ...library.marks }
  const item = { ...(marks[type] ?? { starred: false, note: '' }), ...changes }
  item.note = item.note.trim()
  if (!item.starred && !item.note) delete marks[type]
  else marks[type] = item
  return { ...library, marks }
}

function categoryPath(effect: Effect) {
  return effect.category
    .split(/[|/\\]/)
    .map((part) => part.trim())
    .filter(Boolean)
}
export function categoryOf(effect: Effect) {
  return isNative(effect) ? categoryPath(effect).join(' / ') : tr(effect.category)
}
const normalize = (text: string) => text.trim().replace(/\s+/g, ' ').toLowerCase()

export function effectChoices(
  catalog: Effect[],
  channels: Channels,
  filter: FormatFilter,
  query: string,
  onlySide: boolean,
  marks: Library['marks'] = {},
  onlyStars = false,
) {
  const words = normalize(query).split(' ').filter(Boolean)
  const matches = [...stock, ...catalog].filter((e) => {
    if (onlySide && !e.buses.length) return false
    if (onlyStars && !marks[e.type]?.starred) return false
    if (filter !== 'auto' && formatOf(e) !== filter) return false
    if (!words.length) return true
    const text = normalize(
      [
        nameOf(e),
        e.vendor,
        isNative(e) ? e.category : tr(e.category),
        isNative(e) ? categoryPath(e).join('/') : '',
        formatOf(e),
        marks[e.type]?.note,
      ].join(' '),
    )
    // A common search is a product family in the plural ("WLM Meters")
    // while the shell lists individual variants ("WLM Meter Stereo").
    return words.every(
      (word) =>
        text.includes(word) ||
        (word.length >= 5 && word.endsWith('s') && text.split(' ').includes(word.slice(0, -1))),
    )
  })
  if (filter !== 'auto') return matches

  // Only group identified products in this picker. Keep both catalog IDs and
  // let the search and sidechain filters expose a VST2-only match.
  const best = new Map<string, number>()
  const rank = (e: Effect) => (supportsChannels(e, channels) ? 2 : 0) + (formatOf(e) === 'VST3' ? 1 : 0)
  const keys = matches.map((e) => {
    if (!isNative(e) || !e.vendor.trim() || !e.name.trim()) return
    const key = normalize(e.vendor) + '\0' + normalize(e.name)
    best.set(key, Math.max(best.get(key) ?? 0, rank(e)))
    return key
  })
  return matches.filter((e, i) => !keys[i] || best.get(keys[i]) === rank(e))
}

export type EffectFolder = {
  key: string
  name: string
  count: number
  folders: EffectFolder[]
  effects: Effect[]
}

export function groupEffects(effects: Effect[], group: Grouping): EffectFolder {
  const root: EffectFolder = { key: '', name: '', count: effects.length, folders: [], effects: [] }
  if (group === 'list') return { ...root, effects }
  const folders = new Map<string, EffectFolder>()
  for (const effect of effects) {
    const path =
      group === 'vendor'
        ? [effect.vendor.trim() || tr('未知厂商')]
        : !isNative(effect)
          ? [tr('内置')]
          : categoryPath(effect)
    if (!path.length) path.push(tr('未分类'))
    let parent = root
    for (const name of path) {
      const key = parent.key + '\0' + normalize(name)
      let folder = folders.get(key)
      if (!folder) {
        folder = { key, name, count: 0, folders: [], effects: [] }
        folders.set(key, folder)
        parent.folders.push(folder)
      }
      folder.count++
      parent = folder
    }
    parent.effects.push(effect)
  }
  const collator = new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' })
  for (const folder of [root, ...folders.values()]) {
    folder.folders.sort((a, b) => collator.compare(a.name, b.name))
    folder.effects.sort((a, b) => collator.compare(nameOf(a), nameOf(b)))
  }
  return root
}
