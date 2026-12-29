// SPDX-License-Identifier: AGPL-3.0-only
import { messages } from './messages.ts'
export type Locale = 'zh' | 'en' | 'ja'
let locale: Locale = 'zh'
export function setLocale(value: Locale) {
  locale = value
}
export function tr(key: string, ...args: (string | number)[]) {
  const pair = Object.hasOwn(messages, key) ? messages[key] : undefined
  const translated = pair && locale !== 'zh' ? pair[locale === 'en' ? 0 : 1] : key
  return args.length
    ? translated.replace(/\{(\d+)\}/g, (_, index) => String(args[Number(index)]))
    : translated
}
export function hostText(text: string) {
  if (text.startsWith('打开失败 · ')) return tr('打开失败') + text.slice(4)
  return tr(text)
}
