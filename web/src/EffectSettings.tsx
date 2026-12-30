// SPDX-License-Identifier: AGPL-3.0-only
import { useState } from 'react'
import { Check, Power, RotateCcw, X } from 'lucide-react'
import {
  channelModes,
  defaultParams,
  eqResponse,
  modeName,
  paramSpecs,
  type BuiltinParams,
  type ParamSpec,
} from './builtins'
import { tr, hostText } from './i18n'
import { iconHint } from './Tooltip'
import { formatOf, localFault, nameOf, type Slot, type Track } from './model'
import { bypass, close, setEffectParams, shortcutMenu, useStudio } from './studio'
import { tint } from './Controls'

function EqualizerCurve({ params, rate }: { params: BuiltinParams; rate: number }) {
  const x = (f: number) => 8 + 100 * Math.log10(f / 20)
  const line = Array.from({ length: 151 }, (_, i) => {
    const db = eqResponse(params, rate, 20 * 10 ** (i / 50))
    return i * 2 + 8 + ',' + Math.max(2, Math.min(82, 42 - db * 2)).toFixed(2)
  }).join(' ')
  return (
    <svg className="eq-response" viewBox="0 0 316 102" aria-label={tr('均衡器频率响应')} role="img">
      {[100, 1000, 10000].map((f) => (
        <g key={f}>
          <line x1={x(f)} x2={x(f)} y1="4" y2="83" />
          <text x={x(f)} y="96" textAnchor="middle">
            {f < 1000 ? f : f / 1000 + 'k'} Hz
          </text>
        </g>
      ))}
      {[12, 0, -12].map((v) => (
        <g key={v}>
          <line x1="8" x2="308" y1={42 - v * 2} y2={42 - v * 2} strokeDasharray={v ? '3 4' : undefined} />
          <text x="10" y={38 - v * 2}>
            {v > 0 ? '+' : ''}
            {v}
          </text>
        </g>
      ))}
      <polyline points={line} stroke="var(--accent)" strokeWidth="2" strokeLinejoin="round" fill="none" />
    </svg>
  )
}

function Parameter({
  spec,
  value,
  change,
}: {
  spec: ParamSpec
  value: number
  change: (value: number) => void
}) {
  const { min, max, step, unit, key } = spec
  const label = spec.label()
  const [draft, setDraft] = useState<string>()
  const set = (v: number) => {
    const next = Math.min(max, Math.max(min, Number((Math.round(v / step) * step).toFixed(2))))
    if (next !== value) change(next)
  }
  return (
    <div className="effect-param" data-param={key}>
      <label>
        <span>{label}</span>
        <input
          type="range"
          aria-label={label}
          min={min}
          max={max}
          step={step}
          value={value}
          aria-valuetext={value + ' ' + unit}
          onChange={(e) => set(e.currentTarget.valueAsNumber)}
          onDoubleClick={() => set(spec.initial)}
          data-hint={label}
          data-hint-value={value + ' ' + unit}
          data-hint-detail={tr('双击复位')}
        />
      </label>
      <div className="param-number">
        <input
          type="number"
          min={min}
          max={max}
          step={step}
          aria-label={label + ' (' + unit + ')'}
          value={draft ?? value}
          onFocus={(e) => e.currentTarget.select()}
          onChange={(e) => setDraft(e.currentTarget.value)}
          onBlur={(e) => {
            const next = e.currentTarget.valueAsNumber
            if (Number.isFinite(next)) set(next)
            setDraft(undefined)
          }}
          onKeyDown={(e) => {
            if (e.key === 'Enter') e.currentTarget.blur()
            if (e.key === 'Escape') {
              e.stopPropagation()
              setDraft(undefined)
            }
          }}
        />
        <span>{unit}</span>
      </div>
    </div>
  )
}

function ChannelOptions({ slot, change }: { slot: Slot; change: (value: number) => void }) {
  return (
    <div className="mono-options" data-param="mode" role="group" aria-label={tr('声道模式')}>
      {channelModes.slice(1).map((mode, i) => {
        const selected = slot.params!.mode === i
        return (
          <button
            key={mode}
            aria-pressed={selected}
            onClick={() => {
              if (!selected) change(i)
            }}
          >
            <code>{['Mono Sum', 'L → L+R', 'R → L+R'][i]}</code>
            {modeName(mode)}
            {selected && <Check size={15} />}
          </button>
        )
      })}
    </div>
  )
}

export function EffectSettings({ node: n, slot: p }: { node: Track; slot: Slot }) {
  const s = useStudio()
  const params = p.params
  const specs = paramSpecs(p.type)
  const fault = s.faults[p.id] || localFault(p, n)
  const connected = s.scene.wires.some((w) => w.plugin === p.id)
  const help = (
    {
      gate: tr('信号低于阈值且超过保持时间后，噪声门逐渐关闭。'),
      eq: tr('高通设为 0 Hz 时关闭。拖动滑块或输入数值调整增益。'),
      duck: connected
        ? tr('侧链已连接。辅助输入超过阈值时，降低主路音量。')
        : tr('当前检测主路。将人声接入左侧辅助输入，可在讲话时压低音乐。'),
      limit: tr('左右声道联动，限制采样峰值。输入增益在限幅之前生效。'),
      mono: tr('立体声输入和输出。合并取左右平均值，提取单侧时保持原电平。'),
    } as Record<string, string>
  )[p.type]
  return (
    <div
      className="effect-settings"
      style={tint(n.color)}
      onContextMenu={(e) => {
        const arg = (e.target as Element).closest<HTMLElement>('[data-param]')?.dataset.param
        if (arg) shortcutMenu({ node: n.id, slot: p.id, plugin: p.type, key: 'param', arg })(e)
      }}
    >
      <div className="effect-title">
        <div>
          <h3>{nameOf(p)}</h3>
          <small>
            {nameOf(n)} · {p.vendor} · {formatOf(p)}
          </small>
        </div>
        <button className="icon" {...iconHint(tr('关闭'))} onClick={close}>
          <X size={15} />
        </button>
      </div>
      {fault ? (
        <p className="aux-note">
          {hostText(fault)} · {tr('已旁通')}
        </p>
      ) : (
        n.bypass && <p className="aux-note">{tr('混音器直通中。插件、声相和推子增益暂停，静音仍然有效。')}</p>
      )}
      {params && specs && (
        <>
          {p.type === 'eq' && <EqualizerCurve params={params} rate={n.rate} />}
          {specs.map((spec) => {
            const change = (value: number) =>
              setEffectParams(n.id, p.id, { [spec.key]: value }, spec.key === 'mode' ? undefined : spec.key)
            return spec.key === 'mode' ? (
              <ChannelOptions key={spec.key} slot={p} change={change} />
            ) : (
              <Parameter key={spec.key} spec={spec} value={params[spec.key]} change={change} />
            )
          })}
        </>
      )}
      <p>{params ? help : tr('请在 Windows 客户端中打开此插件。')}</p>
      <div className="effect-actions">
        <button aria-pressed={p.bypass} onClick={() => bypass(n.id, p.id)}>
          <Power size={14} />
          {p.bypass ? tr('启用') : tr('旁通')}
        </button>
        {specs && (
          <button
            disabled={specs.every((spec) => params?.[spec.key] === spec.initial)}
            onClick={() => setEffectParams(n.id, p.id, defaultParams(p.type)!)}
          >
            <RotateCcw size={13} />
            {tr('恢复默认参数')}
          </button>
        )}
      </div>
    </div>
  )
}
