import type { Device, Effect, Faults, Scene } from './model'

export type MeterFrame = [
  id: string,
  peakL: number,
  peakR: number,
  clip: boolean,
  reduction: number,
  rmsL: number,
  rmsR: number,
  inputL?: number,
  inputR?: number,
]
export type SkippedModule = { path: string; reason: string }
export type LoudnessFrame = { scene: string; id: string } & (
  | { available: false }
  | {
      available: true
      intervals: number
      momentary: number
      shortTerm: number
      truePeak: number
      maximum: number
      history: number[] // Tenths of a LUFS, oldest first, five per second.
    }
)
export type AsioState = {
  drivers: {
    id: string
    name: string
    rate?: number
    rates?: number[]
    preferred?: number
    buffers?: number[]
  }[]
  driver?: string
  busy?: boolean
  frames?: number
  rate?: number
  inputSrcMs?: number
  outputSrcMs?: number
  inputLatency?: number
  outputLatency?: number
  xruns?: number
  error?: string
}
export type HostMessage =
  | {
      type: 'shortcut'
      id: string
      phase: 'down' | 'up' | 'fire' | 'cancel' | 'value' | 'delta'
      epoch: number
      value: number
      source: string
    }
  | { type: 'shortcutLearned'; input: string }
  | {
      type: 'shortcutStatus'
      ws: number
      osc: number
      clients: number
      dropped: number
      keyboard: boolean
      pads: number[]
    }
  | {
      type: 'meters'
      levels: MeterFrame[]
      loudness?: LoudnessFrame
      cpu: number
      drops: number
      late?: number
      timerFrames?: number
    }
  | { type: 'pluginProgress'; scanning: string }
  | {
      type: 'catalog'
      vst2Enabled?: boolean
      scanned?: boolean
      list: Effect[]
      scanning: string
      failures: number
      skipped?: SkippedModule[]
      safe?: boolean
      folders?: string[]
    }
  | {
      type: 'devices'
      devices: Device[]
      asio?: AsioState
      driver: boolean
      cable?: boolean
      banana?: boolean
      bananaConnected?: boolean
      processCapture?: boolean
    }
  | {
      type: 'ack'
      tx: number
      faults: Faults
      latency: Record<string, number>
      samples: Record<string, number>
      alignMain?: Record<string, number>
      wireDelay?: Record<string, number>
      latencyChanged?: boolean
    }
  | { type: 'reject'; tx: number; error: string; path?: string[] }
  | { type: 'error'; error: string }
  | { type: 'notice'; message: string }
  | { type: 'safety'; panic: boolean; reason?: string }
  | { type: 'editor'; id: string; open: boolean }
  | { type: 'miniState'; scene: Scene; panic: boolean; horizontal: boolean }
  | { type: 'miniAction'; action: string; id?: string; delta?: number }
  | { type: 'capture'; view: string }
  | {
      type: 'windowState'
      maximized: boolean
      dragRegions: boolean
      profile: string
      defaultProfile: string
      profileFallback?: boolean
    }
  | { type: 'profileChoice'; path: string; existing: boolean }
  | { type: 'update'; status: 'available' | 'failed' | 'invalid' | 'unpublished' | 'current'; tag: string }
type WebView = {
  postMessage: (value: object) => void
  addEventListener: (name: 'message', cb: (e: MessageEvent<HostMessage>) => void) => void
}
declare global {
  interface Window {
    kotoaHost?: { language: string; dragRegions: boolean; storage?: Record<string, string> }
    chrome?: { webview?: WebView }
  }
}
const host = window.chrome?.webview
export const native = !!host
export const mini = location.pathname.endsWith('/mini') || location.search.includes('mini')
export function send(type: string, payload: object = {}) {
  host?.postMessage({ ...payload, type })
}
export function listen(fn: (data: HostMessage) => void) {
  host?.addEventListener('message', (e) => fn(e.data))
}

// One meter dispatcher for all three views. React never re-renders the graph at 30 Hz.
const sinks = new Map<string, Set<(frame: MeterFrame) => void>>()
export function subscribeMeters(id: string, sink: (frame: MeterFrame) => void) {
  if (!sinks.has(id)) sinks.set(id, new Set())
  const set = sinks.get(id)!
  set.add(sink)
  return () => {
    set.delete(sink)
    if (!set.size) sinks.delete(id)
  }
}
export function dispatch(levels: MeterFrame[]) {
  for (const f of levels) sinks.get(f[0])?.forEach((fn) => fn(f))
}
