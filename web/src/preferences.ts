// SPDX-License-Identifier: AGPL-3.0-only
import { useSyncExternalStore } from 'react'
import { mini, native, send } from './bridge'
import { setLocale, type Locale } from './i18n'

export type Theme = 'system' | 'light' | 'dark'
export type Language = 'system' | Locale
const themeKey = 'kotoa.theme'
const languageKey = 'kotoa.language'
const system = matchMedia('(prefers-color-scheme: dark)')
const listeners = new Set<() => void>()
export let storageError = ''
export function exportStorage() {
  const data: Record<string, string> = {}
  for (const key of Object.keys(localStorage)) {
    if (key.startsWith('kotoa.')) data[key] = localStorage.getItem(key)!
  }
  return data
}

function importStorage() {
  if (!window.kotoaHost?.storage || mini) return
  try {
    for (const [key, value] of Object.entries(window.kotoaHost.storage)) {
      if (key.startsWith('kotoa.') && typeof value === 'string') localStorage.setItem(key, value)
    }
    send('imported')
  } catch {
    storageError = '无法导入用户数据，请检查剩余存储空间'
  }
}
importStorage()
function read<T extends string>(key: string, choices: T[]): T | 'system' {
  try {
    const value = localStorage.getItem(key) as T
    return choices.includes(value) ? value : 'system'
  } catch {
    storageError = '无法读取显示设置'
    return 'system'
  }
}
function getPreferences() {
  const theme: Theme = read(themeKey, ['dark', 'light'] as const)
  const language: Language = read(languageKey, ['zh', 'en', 'ja'] as const)
  const tag = (window.kotoaHost?.language || navigator.language).toLowerCase().split('-')[0]
  const locale: Locale = language === 'system' ? (tag === 'zh' || tag === 'ja' ? tag : 'en') : language
  return { theme, language, locale, dark: theme === 'system' ? system.matches : theme === 'dark' }
}
let prefs = getPreferences()
function refresh() {
  const next = getPreferences()
  const darkChanged = next.dark !== prefs.dark
  prefs = next
  setLocale(prefs.locale)
  document.documentElement.dataset.theme = prefs.dark ? 'dark' : 'light'
  document.documentElement.lang = prefs.locale === 'zh' ? 'zh-CN' : prefs.locale
  if (native && !mini && (darkChanged || window.kotoaHost))
    send('appearance', { dark: prefs.dark, locale: prefs.locale })
  listeners.forEach((fn) => fn())
}
refresh()
system.addEventListener('change', refresh)
window.addEventListener('languagechange', refresh)
window.addEventListener('storage', (e) => {
  if (e.key === themeKey || e.key === languageKey || !e.key) refresh()
})
export function setPreference(key: 'theme' | 'language', value: Theme | Language) {
  localStorage.setItem(key === 'theme' ? themeKey : languageKey, value)
  refresh()
}
export function usePreferences() {
  return useSyncExternalStore(
    (fn) => {
      listeners.add(fn)
      return () => {
        listeners.delete(fn)
      }
    },
    () => prefs,
  )
}
