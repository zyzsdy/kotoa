// SPDX-License-Identifier: AGPL-3.0-only
import { tr } from './i18n.ts'

export type BuiltinParams = Record<string, number>

// Frequency response of the same one-pole shelves, high-pass and Q=1
// state-variable mid filter as the audio engine, at this strip's sample rate.
export function eqResponse(p: BuiltinParams, rate: number, hz: number) {
  const scale = Math.PI / rate
  const f = Math.tan(scale * hz)
  const relative = (center: number) => (f / Math.tan(scale * center)) ** 2
  const a = Math.exp(-2 * scale * p.highPass)
  const b = 4 * Math.sin(scale * hz) ** 2
  const hp = p.highPass === 0 ? 1 : (a * a * b) / ((1 - a) ** 2 + a * b)
  const x = relative(120),
    y = relative(p.midHz),
    z = relative(6000)
  const low = (10 ** (p.low / 10) + x) / (1 + x)
  const mid = ((1 - y) ** 2 + 10 ** (p.mid / 10) * y) / ((1 - y) ** 2 + y)
  const high = (1 + 10 ** (p.high / 10) * z) / (1 + z)
  return 10 * Math.log10(hp * low * mid * high)
}

export type ParamSpec = {
  key: string
  label: () => string
  unit: 'dB' | 'dBFS' | 'ms' | 'Hz' | ':1' | '%' | ''
  min: number
  max: number
  step: number
  initial: number
}

const threshold = (min: number, initial: number): ParamSpec => ({
  key: 'threshold',
  label: () => tr('阈值'),
  unit: 'dBFS',
  min,
  max: 0,
  step: 0.5,
  initial,
})
const attack: ParamSpec = {
  key: 'attack',
  label: () => tr('启动时间'),
  unit: 'ms',
  min: 0.1,
  max: 100,
  step: 0.1,
  initial: 5,
}
const release: ParamSpec = {
  key: 'release',
  label: () => tr('释放时间'),
  unit: 'ms',
  min: 5,
  max: 2000,
  step: 1,
  initial: 160,
}
const band = (key: string, label: () => string): ParamSpec => ({
  key,
  label,
  unit: 'dB',
  min: -15,
  max: 15,
  step: 0.1,
  initial: 0,
})

// Keep units, limits and defaults in sync with BuiltinParams and paramRules.
const specs: Record<string, ParamSpec[]> = {
  gate: [
    threshold(-80, -46),
    attack,
    { key: 'hold', label: () => tr('保持时间'), unit: 'ms', min: 0, max: 500, step: 1, initial: 40 },
    release,
  ],
  eq: [
    { key: 'highPass', label: () => tr('高通'), unit: 'Hz', min: 0, max: 500, step: 1, initial: 80 },
    band('low', () => tr('低频 · 120 Hz')),
    band('mid', () => tr('中频')),
    { key: 'midHz', label: () => tr('中心频率'), unit: 'Hz', min: 200, max: 5000, step: 10, initial: 1000 },
    band('high', () => tr('高频 · 6 kHz')),
  ],
  duck: [
    threshold(-60, -22.5),
    { key: 'ratio', label: () => tr('压缩比'), unit: ':1', min: 1, max: 20, step: 0.1, initial: 20 },
    attack,
    release,
    { key: 'depth', label: () => tr('最大衰减'), unit: 'dB', min: 0, max: 60, step: 0.5, initial: 16 },
  ],
  limit: [
    { key: 'input', label: () => tr('输入增益'), unit: 'dB', min: -12, max: 24, step: 0.1, initial: 0 },
    { key: 'ceiling', label: () => tr('峰值上限'), unit: 'dBFS', min: -24, max: 0, step: 0.1, initial: -1 },
    { ...release, initial: 60 },
  ],
  mono: [{ key: 'mode', label: () => tr('声道模式'), unit: '', min: 0, max: 2, step: 1, initial: 0 }],
}
export function paramSpecs(type: string): ParamSpec[] | undefined {
  return Object.hasOwn(specs, type) ? specs[type] : undefined
}

export function defaultParams(type: string): BuiltinParams | undefined {
  const params = paramSpecs(type)
  return params && Object.fromEntries(params.map(({ key, initial }) => [key, initial]))
}

export function validParams(type: string, values?: BuiltinParams) {
  const params = paramSpecs(type)
  if (!params) return values === undefined
  return (
    !!values &&
    typeof values === 'object' &&
    !Array.isArray(values) &&
    Object.keys(values).length === params.length &&
    params.every(
      ({ key, min, max }) =>
        Number.isFinite(values[key]) &&
        values[key] >= min &&
        values[key] <= max &&
        (key !== 'mode' || Number.isInteger(values[key])),
    )
  )
}

export const channelModes = ['auto', 'sum', 'left', 'right'] as const
export type ChannelMode = (typeof channelModes)[number]
export function modeName(mode: ChannelMode) {
  switch (mode) {
    case 'auto':
      return tr('自动')
    case 'sum':
      return tr('合并')
    case 'left':
      return tr('提取左声道')
    case 'right':
      return tr('提取右声道')
  }
}

export function modeDescription(mode: ChannelMode) {
  switch (mode) {
    case 'auto':
      return tr('自动跟随设备声道')
    case 'sum':
      return tr('合并左右声道并送到两边')
    case 'left':
      return tr('提取左声道并送到两边')
    case 'right':
      return tr('提取右声道并送到两边')
  }
}
