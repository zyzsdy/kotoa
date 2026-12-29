// SPDX-License-Identifier: AGPL-3.0-only
import { readFileSync, readdirSync } from 'node:fs'
import { expect, test } from 'vitest'
import { setLocale, tr } from '../src/i18n'
import { messages } from '../src/messages'
import { nameOf, stock, template } from '../src/model'

test('English and Japanese contain every literal UI key and preserve substitutions', () => {
  const keys = new Set<string>()
  for (const file of readdirSync('src').filter((name) => /\.tsx?$/.test(name))) {
    const source = readFileSync('src/' + file, 'utf8')
    for (const [, key] of source.matchAll(/\btr\(\s*'((?:[^'\\]|\\.)+)'/g))
      keys.add(key.replaceAll('\\\\', '\\').replaceAll('\\n', '\n'))
  }
  for (const call of [true, false]) {
    const scene = template(call)
    keys.add(scene.name)
    for (const { name } of scene.nodes) keys.add(name)
  }
  for (const { name, category } of stock) {
    keys.add(name)
    keys.add(category)
  }
  expect([...keys].filter((key) => !Object.hasOwn(messages, key))).toEqual([])
  const slots = (s: string) => s.match(/\{\d+\}/g)?.sort() ?? []
  for (const [key, pair] of Object.entries(messages)) {
    for (const translation of pair) {
      expect(translation.trim(), key).not.toBe('')
      expect(slots(translation), key).toEqual(slots(key))
    }
  }
})

test('language changes translate presets but leave user names, plugin names and values alone', () => {
  const scene = template()
  const custom = { ...scene, preset: false }
  const plugin = { ...stock[0], type: 'vst:123' }
  for (const locale of ['en', 'ja'] as const) {
    setLocale(locale)
    expect(nameOf(scene)).not.toBe(scene.name)
    expect(nameOf(custom)).toBe(scene.name)
    expect(nameOf(plugin)).toBe(plugin.name)
    expect(tr('删除场景「{0}」', '{0} $1 中文')).toContain('{0} $1 中文')
  }
  setLocale('zh')
})
