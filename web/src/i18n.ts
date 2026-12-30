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
  if (text.startsWith('ASIO 驱动异常 · ')) return tr('ASIO 驱动异常') + text.slice('ASIO 驱动异常'.length)
  const wasapi = text.match(/^((?:WASAPI )?独占.*)( · 0x[\da-f]+)$/i)
  if (wasapi) return tr(wasapi[1]) + wasapi[2]
  const code = text.match(/^(.*ASIO.*)( · -?\d+)$/)
  if (code) return tr(code[1]) + code[2]
  return tr(text)
}
