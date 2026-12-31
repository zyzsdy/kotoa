// SPDX-License-Identifier: AGPL-3.0-only
import { useState } from 'react'
import { tr } from './i18n'
import type { ParamSpec } from './builtins'

export function Parameter({
  spec,
  name,
  detail,
  value,
  change,
}: {
  spec: ParamSpec
  name?: string
  detail?: string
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
    <div className="parameter" data-param={key}>
      <label className="parameter-label">
        <span>{label}</span>
        <input
          type="range"
          aria-label={name ?? label}
          min={min}
          max={max}
          step={step}
          value={value}
          aria-valuetext={value + ' ' + unit}
          onChange={(e) => set(e.currentTarget.valueAsNumber)}
          onDoubleClick={() => set(spec.initial)}
          data-hint={label}
          data-hint-value={detail ?? value + ' ' + unit}
          data-hint-detail={tr('双击复位')}
        />
      </label>
      <div className="param-number">
        <input
          type="number"
          min={min}
          max={max}
          step={step}
          aria-label={(name ?? label) + ' (' + unit + ')'}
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
