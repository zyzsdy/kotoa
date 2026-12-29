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
const normalize = (text: string) => text.trim().replace(/\s+/g, ' ').toLowerCase()

export function effectChoices(
  catalog: Effect[],
  channels: Channels,
  filter: FormatFilter,
  query: string,
  onlySide: boolean,
) {
  const words = normalize(query).split(' ')
  const matches = [...stock, ...catalog].filter((e) => {
    if (onlySide && !e.buses.length) return false
    if (filter !== 'auto' && formatOf(e) !== filter) return false
    const text = normalize(
      [nameOf(e), e.vendor, isNative(e) ? e.category : tr(e.category), formatOf(e)].join(' '),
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
