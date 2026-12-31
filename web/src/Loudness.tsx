// SPDX-License-Identifier: AGPL-3.0-only
import { Activity, AppWindow, ChevronDown, RotateCcw } from 'lucide-react'
import { useState } from 'react'
import { native, send } from './bridge'
import { orderedMixers } from './geometry'
import { tr } from './i18n'
import { deviceLabel, miniMixerIds, nameOf, nodeOf, type Track } from './model'
import { close, edit, menu, useLoudness, useStudio } from './studio'
import { iconHint } from './Tooltip'

function reading(value?: number) {
  if (value === undefined) return '—'
  if (value <= -120) return '−∞'
  return (value > 0 ? '+' : '') + value.toFixed(1)
}

function peakClass(value?: number) {
  return value === undefined ? '' : value >= 0 ? 'over' : value >= -1 ? 'near' : ''
}

function History({ points, compact, status }: { points?: number[]; compact?: boolean; status?: string }) {
  // Right-align the samples on a fixed 60 s axis, including during warm-up.
  const [cursor, setCursor] = useState<number>()
  const value = cursor && points ? points[points.length + cursor - 301] : undefined
  const line = points
    ?.map((v, i) => `${300 - points.length + i + 1},${Math.min(480, Math.max(0, -v))}`)
    .join(' ')
  return (
    <div
      className="loud-history"
      role="img"
      aria-label={tr('短时响度 · 最近 60 秒')}
      data-hint={compact ? undefined : tr('短时响度 · 最近 60 秒')}
      data-hint-value={
        value !== undefined && cursor
          ? `${((cursor - 300) / 5).toFixed(1)} s · ${reading(value / 10)} LUFS`
          : undefined
      }
    >
      {!compact && (
        <div className="history-scale">
          <span>−12</span>
          <span>−24</span>
          <span>−36</span>
        </div>
      )}
      <svg
        viewBox="0 0 300 480"
        preserveAspectRatio="none"
        aria-hidden="true"
        onPointerMove={
          compact
            ? undefined
            : (e) => {
                const { left, width } = e.currentTarget.getBoundingClientRect()
                setCursor(Math.max(1, Math.round(((e.clientX - left) * 300) / width)))
              }
        }
        onPointerLeave={() => setCursor(undefined)}
      >
        <path className="history-grid" d="M0 120H300M0 240H300M0 360H300M75 0V480M150 0V480M225 0V480" />
        {line && points && (
          <>
            <polygon points={`${301 - points.length},480 ${line} 300,480`} />
            <polyline points={line} />
            {value !== undefined && (
              <line
                x1={cursor}
                x2={cursor}
                y1="0"
                y2="480"
                stroke="currentColor"
                vectorEffect="non-scaling-stroke"
              />
            )}
          </>
        )}
      </svg>
      {!compact && (
        <div className="history-time">
          <span>−60 s</span>
          <span>−30 s</span>
          <span>0 s</span>
        </div>
      )}
      {status && <span className="history-status">{status}</span>}
    </div>
  )
}

function Readings({ compact = false }: { compact?: boolean }) {
  const frame = useLoudness()
  const data = frame?.available ? frame : undefined
  const short = data && data.intervals >= 30 ? data.shortTerm : undefined
  const momentary = data && data.intervals >= 4 ? data.momentary : undefined
  const peak = data?.intervals ? data.truePeak : undefined
  const max = data?.intervals ? data.maximum : undefined
  const status =
    frame && !frame.available
      ? tr('不可用')
      : !compact && data && data.intervals < 30
        ? tr('采集中 · {0} / 3 s', (data.intervals / 10).toFixed(1))
        : undefined
  return (
    <>
      <div className="loud-stat short" data-hint={tr('短时响度 · 3 秒')}>
        <span>{compact ? 'S' : 'Short Term'}</span>
        <strong>{reading(short)}</strong>
        <small>LUFS</small>
      </div>
      {!compact && (
        <div className="loud-stat momentary" data-hint={tr('瞬时响度 · 400 毫秒')}>
          <span>Momentary</span>
          <strong>{reading(momentary)}</strong>
          <small>LUFS</small>
        </div>
      )}
      <div className="loud-stat peak" data-hint={tr('真峰值 · 最近 1 秒')}>
        <span>{compact ? 'TP' : 'True Peak'}</span>
        <strong className={peakClass(peak)}>{reading(peak)}</strong>
        <small>dBTP</small>
      </div>
      {!compact && (
        <div className="loud-stat peak-max" data-hint={tr('重置以来的最高真峰值')}>
          <span>TP Max</span>
          <strong className={peakClass(max)}>{reading(max)}</strong>
          <small>dBTP</small>
        </div>
      )}
      <History points={data?.history} compact={compact} status={status} />
    </>
  )
}

export function MiniLoudness({ source }: { source: Track }) {
  return (
    <div className="mini-loudness" data-hint={nameOf(source)} data-hint-detail={tr('短时响度 · 最近 60 秒')}>
      <b>{nameOf(source)}</b>
      <Readings compact />
    </div>
  )
}

export function Loudness() {
  const { scene, menu: popup, devices } = useStudio()
  const source = nodeOf(scene, scene.loudnessSource || '')
  const mixers = orderedMixers(scene)
  const outputs = scene.nodes.filter((n) => n.kind === 'destination')
  const open = popup?.kind === 'miniMixers'
  const label = (n: Track) =>
    n.kind === 'mixer'
      ? tr('推子后')
      : deviceLabel(
          n,
          devices.find((d) => d.id === n.device),
        )
  const option = (n: Track) => (
    <option key={n.id} value={n.id}>
      {nameOf(n)}
      {n.kind === 'destination' && ' · ' + label(n)}
    </option>
  )
  return (
    <section className="live-monitor" aria-label={tr('响度监视器')}>
      <div className="loud-source">
        <h4>
          <Activity size={15} />
          {tr('响度监视器')}
          <button
            className="icon"
            {...iconHint(tr('重置响度历史与最高真峰值'))}
            disabled={!native || !source}
            onClick={() => send('resetLoudness', { sceneId: scene.id, id: source.id })}
          >
            <RotateCcw size={13} />
          </button>
        </h4>
        <select
          aria-label={tr('响度监视来源')}
          data-hint={source && nameOf(source)}
          data-hint-detail={source && label(source)}
          value={source?.id ?? ''}
          onChange={(e) =>
            edit((s) => {
              s.loudnessSource = e.target.value
            }, false)
          }
        >
          <option value="">{tr('已关闭')}</option>
          <optgroup label={tr('混音器') + ' · ' + tr('推子后')}>{mixers.map(option)}</optgroup>
          <optgroup label={tr('目的地')}>{outputs.map(option)}</optgroup>
        </select>
      </div>
      {source ? <Readings /> : <p>{tr('选择混音器或输出，在控台和悬浮条监视响度。')}</p>}
      <button
        className="mini-choose"
        aria-haspopup="dialog"
        aria-expanded={open}
        disabled={!mixers.length}
        onClick={(e) =>
          open ? close() : menu({ kind: 'miniMixers', trigger: e.currentTarget }, e.currentTarget)
        }
      >
        <AppWindow size={15} />
        {tr('悬浮条通道')}
        <small>
          {miniMixerIds(scene).size}/{mixers.length}
        </small>
        <ChevronDown size={13} />
      </button>
    </section>
  )
}
