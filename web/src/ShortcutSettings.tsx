// SPDX-License-Identifier: AGPL-3.0-only
import { useEffect, useState } from 'react'
import {
  ArrowLeft,
  ArrowRight,
  Copy,
  Plus,
  Trash2,
  X,
  Keyboard,
  Radio,
  Search,
  Mic2,
  Volume2,
  AlertTriangle,
  Power,
  SlidersHorizontal,
} from 'lucide-react'
import { tr } from './i18n'
import { nameOf, nodeOf, refs, uid, trace } from './model'
import { patch, useStudio, confirmAction, notify } from './studio'
import { saveBindings, useShortcutPanel } from './shortcutHost'
import { Inputs, NetworkPanel } from './ShortcutInputs'
import {
  bindingError,
  catalog,
  compatible,
  inputName,
  modes,
  operation,
  readTarget,
  targetId,
  validInput,
  type Mode,
  type Operation,
  type Spec,
  type Shortcut,
  type Target,
} from './shortcuts'

type Draft = { global: boolean; binding: Shortcut }
function autoName(spec: Spec, mode: Mode) {
  return (
    spec.target.node ? spec.group + ' · ' + (mode === 'ptt' ? modes.ptt() : spec.title) : spec.title
  ).slice(0, 100)
}
function initial(spec: Spec, mode: Mode) {
  const first = operation(spec, mode)
  if (mode === 'both' || mode === 'cycle') {
    const second = { ...first, value: spec.kind === 'bool' ? 0 : spec.min }
    return [[first], [second]]
  }
  return [[first]]
}
function ActionRow({
  op,
  mode,
  specs,
  update,
  remove,
}: {
  op: Operation
  mode: Mode
  specs: Map<string, Spec>
  update: (op: Operation) => void
  remove?: () => void
}) {
  const spec = specs.get(targetId(op))
  const options = Array.from(specs.values()).filter((s) => compatible(s, mode))
  const change = (changes: Partial<Operation>) => update({ ...op, ...changes })
  const editable = ['press', 'both', 'release'].includes(mode)
  const numeric = (key: 'value' | 'end') =>
    spec && (
      <label className="hk-value">
        <input
          aria-label={key === 'value' ? tr('数值') : tr('终点')}
          type="number"
          step="any"
          value={Number.isFinite(op[key]) ? op[key] : ''}
          min={op.op === 'add' ? spec.min - spec.max : spec.min}
          max={op.op === 'add' ? spec.max - spec.min : spec.max}
          onChange={(e) => change({ [key]: e.target.valueAsNumber })}
        />
        {spec.unit}
      </label>
    )
  return (
    <div className="hk-row hk-op">
      <select
        aria-label={tr('动作目标')}
        className="hk-grow"
        value={targetId(op)}
        onChange={(e) => update(operation(specs.get(e.target.value)!, mode))}
      >
        {!spec && <option value={targetId(op)}>{tr('快捷键目标已失效')}</option>}
        {options.map((s) => (
          <option key={targetId(s.target)} value={targetId(s.target)}>
            {s.group} · {s.title}
          </option>
        ))}
      </select>
      {spec?.kind === 'bool' && !['toggle', 'ptt'].includes(mode) && (
        <select
          aria-label={tr('状态')}
          value={op.op === 'toggle' ? 'toggle' : String(op.value)}
          onChange={(e) =>
            change(e.target.value === 'toggle' ? { op: 'toggle' } : { op: 'set', value: +e.target.value })
          }
        >
          {editable && <option value="toggle">{tr('切换')}</option>}
          <option value="1">{tr('开启')}</option>
          <option value="0">{tr('关闭')}</option>
        </select>
      )}
      {spec?.kind === 'number' && (
        <>
          {editable && (
            <select
              aria-label={tr('调节方式')}
              value={op.op}
              onChange={(e) =>
                change({
                  op: e.target.value as Operation['op'],
                  value: e.target.value === 'add' ? 1 : Math.max(0, spec.min),
                })
              }
            >
              <option value="set">{tr('设为')}</option>
              <option value="add">{tr('增减')}</option>
            </select>
          )}
          {mode === 'relative' && <small>{tr('每格')}</small>}
          {numeric('value')}
          {mode === 'absolute' && (
            <>
              <ArrowRight size={14} />
              {numeric('end')}
            </>
          )}
        </>
      )}
      {remove && (
        <button aria-label={tr('移除动作')} className="icon" onClick={remove}>
          <X size={15} />
        </button>
      )}
    </div>
  )
}
function Editor({ draft, close }: { draft: Draft; close: () => void }) {
  const s = useStudio(),
    { prefs, learning } = useShortcutPanel()
  const [global, setGlobal] = useState(draft.global)
  const [b, set] = useState(draft.binding)
  const list = global ? prefs.global : (s.scene.shortcuts ?? [])
  const existing = list.some((row) => row.id === b.id)
  const specs = catalog(s.scene, s.scenes, global)
  const choices = Array.from(specs.values())
  const other = [
    ...prefs.global,
    ...(global ? s.scenes.flatMap((scene) => scene.shortcuts ?? []) : (s.scene.shortcuts ?? [])),
  ].filter((row) => row.id !== b.id)
  const issue = bindingError({ ...b, name: b.name.trim() }, specs, other)
  const first = specs.get(targetId(b.steps[0][0]))
  const update = (changes: Partial<Shortcut>) => {
    const next = { ...b, ...changes }
    const spec = specs.get(targetId(next.steps[0][0]))
    if (!existing && !('name' in changes) && spec && first && b.name === autoName(first, b.mode))
      next.name = autoName(spec, next.mode)
    set(next)
  }
  const available = (mode: Mode) => choices.filter((spec) => compatible(spec, mode))
  const changeMode = (mode: Mode) => {
    const target = first && compatible(first, mode) ? first : available(mode)[0]
    update({ mode, steps: initial(target, mode), inputs: b.inputs.filter((i) => validInput(i, mode)) })
  }
  const changeStep = (i: number, step: Operation[]) =>
    update({ steps: b.steps.map((s, k) => (i === k ? step : s)) })
  const save = () => {
    if (issue || learning) return
    const item = { ...b, name: b.name.trim() }
    if (saveBindings(existing ? list.map((row) => (row.id === b.id ? item : row)) : [...list, item], global))
      close()
  }
  const extra = choices.find((spec) => spec.kind !== 'command' && compatible(spec, b.mode))
  const pin = b.steps
    .flat()
    .some((t) => t.key === 'mute' && s.scene.wires.some((w) => w.from === t.node && w.tap !== 'post'))
  const affected = b.steps
    .flat()
    .filter((t) => t.key === 'mute' && t.node)
    .map((t) => nodeOf(s.scene, t.node!))
    .filter(Boolean)
  const repeated = affected.some((n) => n.device && refs(s.scene, n).length > 1)
  const outputs = s.scene.nodes.filter(
    (n) =>
      n.kind === 'destination' &&
      affected.some(
        (a) => a.id === n.id || (a.kind !== 'destination' && trace(s.scene, n.id).nodes.has(a.id)),
      ),
  )
  return (
    <>
      <div className="hk-head">
        <button aria-label={tr('返回')} className="icon" onClick={close}>
          <ArrowLeft size={18} />
        </button>
        <h3>{existing ? tr('编辑快捷键') : tr('新建快捷键')}</h3>
        <span className="hk-end">{global ? tr('全局') : nameOf(s.scene)}</span>
      </div>
      <div className="hk-body">
        <div className="hk-row hk-fields">
          <label className="hk-grow">
            {tr('名称')}
            <input
              autoFocus
              maxLength={100}
              value={b.name}
              placeholder={tr('例如，按住静音')}
              onChange={(e) => update({ name: e.target.value })}
            />
          </label>
          <label>
            {tr('作用范围')}
            <select
              disabled={existing}
              value={global ? 'global' : 'scene'}
              onChange={(e) => {
                const selected = e.target.value === 'global'
                setGlobal(selected)
                if (selected && b.steps.flat().some((t) => !!t.node)) {
                  const clip = catalog(s.scene, s.scenes, true).get(targetId({ key: 'clip' }))!
                  update({
                    mode: 'press',
                    steps: initial(clip, 'press'),
                    inputs: b.inputs.filter((i) => validInput(i, 'press')),
                  })
                }
              }}
            >
              <option value="scene">{tr('当前场景')}</option>
              <option value="global">{tr('全局')}</option>
            </select>
          </label>
          <label>
            {tr('触发方式')}
            <select value={b.mode} onChange={(e) => changeMode(e.target.value as Mode)}>
              {(Object.keys(modes) as Mode[]).map((mode) => (
                <option key={mode} value={mode} disabled={!available(mode).length}>
                  {modes[mode]()}
                </option>
              ))}
            </select>
          </label>
        </div>
        <Inputs key={b.mode} binding={b} update={update} />
        <div className="hk-steps">
          {b.steps.map((step, i) => (
            <section key={i} className="hk-step">
              <div className="hk-row">
                <strong>
                  {b.mode === 'both'
                    ? i
                      ? tr('松开')
                      : tr('按下')
                    : b.mode === 'cycle'
                      ? tr('第 {0} 步', i + 1)
                      : tr('执行动作')}
                </strong>
                {b.mode === 'cycle' && b.steps.length > 2 && (
                  <button
                    className="icon"
                    aria-label={tr('删除步骤')}
                    onClick={() => update({ steps: b.steps.filter((_, j) => j !== i) })}
                  >
                    <Trash2 size={14} />
                  </button>
                )}
                {extra && step.length < 32 && specs.get(targetId(step[0]))?.kind !== 'command' && (
                  <button
                    className="hk-link hk-end"
                    onClick={() => {
                      const next =
                        available(b.mode).find(
                          (x) =>
                            x.kind !== 'command' && !step.some((t) => targetId(t) === targetId(x.target)),
                        ) ?? extra
                      changeStep(i, [...step, operation(next, b.mode)])
                    }}
                  >
                    <Plus size={13} />
                    {tr('同时执行')}
                  </button>
                )}
              </div>
              {step.map((op, j) => (
                <ActionRow
                  key={j}
                  op={op}
                  mode={b.mode}
                  specs={specs}
                  update={(replacement) => {
                    const steps = b.steps.map((row, k) =>
                      row.map((t, h) => {
                        if (k === i && h === j) return replacement
                        if (
                          b.mode === 'cycle' &&
                          i === 0 &&
                          j === h &&
                          replacement.key !== 'scene' &&
                          targetId(t) === targetId(op) &&
                          targetId(op) !== targetId(replacement)
                        )
                          return { ...replacement, value: replacement.value === 1 ? 0 : replacement.value }
                        return t
                      }),
                    )
                    update({ steps })
                  }}
                  remove={
                    step.length > 1
                      ? () =>
                          changeStep(
                            i,
                            step.filter((_, k) => j !== k),
                          )
                      : undefined
                  }
                />
              ))}
            </section>
          ))}
          {b.mode === 'cycle' && b.steps.length < 32 && (
            <button onClick={() => update({ steps: [...b.steps, structuredClone(b.steps.at(-1)!)] })}>
              <Plus size={14} />
              {tr('添加步骤')}
            </button>
          )}
        </div>
        {b.mode === 'ptt' && (
          <p className="hk-warning">{tr('保存后将静音，只有按住时才开放。停用或移除绑定后保持静音。')}</p>
        )}
        {b.mode === 'hold' && <p>{tr('松开后恢复，不会保存按住期间的临时值。')}</p>}
        {b.mode === 'cycle' && <p>{tr('按当前状态匹配步骤。没有匹配时从第一步开始。')}</p>}
        {pin && (
          <p className="hk-warning">{tr('静音不影响推子前或插件分支。要关闭所有去向，请选择输入来源。')}</p>
        )}
        {repeated && <p className="hk-warning">{tr('此设备还有其他引用。静音仅影响所选节点。')}</p>}
        {!!outputs.length && <p>{tr('下游目的地 · {0}', outputs.map(nameOf).join(' / '))}</p>}
        {first?.target.key === 'panic' && <p>{tr('只能触发总静音。恢复需要在主窗口确认。')}</p>}
      </div>
      <div className="hk-footer">
        {b.remote && (
          <button
            className="icon"
            aria-label={tr('复制动作 ID')}
            data-hint={tr('复制动作 ID')}
            onClick={async () => {
              try {
                await navigator.clipboard.writeText(b.id)
                notify(tr('已复制'))
              } catch {
                notify(b.id, true)
              }
            }}
          >
            <Copy size={15} />
          </button>
        )}
        {existing && (
          <button
            className="icon"
            aria-label={tr('删除快捷键')}
            onClick={() =>
              confirmAction(
                tr('删除快捷键'),
                tr('确定删除「{0}」？', draft.binding.name),
                tr('删除'),
                () => {
                  if (
                    saveBindings(
                      list.filter((row) => row.id !== b.id),
                      global,
                    )
                  )
                    close()
                },
                true,
              )
            }
          >
            <Trash2 size={16} />
          </button>
        )}
        <p className={issue && b.name.trim() ? 'hk-warning' : ''}>{issue}</p>
        <button onClick={close}>{tr('取消')}</button>
        <button className="primary" disabled={!!issue || !!learning} onClick={save}>
          {tr('保存')}
        </button>
      </div>
    </>
  )
}

export default function ShortcutSettings() {
  const s = useStudio(),
    { prefs, error, last } = useShortcutPanel()
  const [tab, setTab] = useState<'list' | 'network'>('list')
  const [search, filter] = useState('')
  const [draft, open] = useState<Draft>()
  const local = s.scene.shortcuts ?? []
  const all = catalog(s.scene, s.scenes)
  const create = (target?: Target, mode: Mode = 'toggle', global = false) => {
    const spec =
      (target && all.get(targetId(target))) ||
      Array.from(all.values()).find((t) => t.target.key === 'mute') ||
      all.get(targetId({ key: 'clip' }))!
    const m = compatible(spec, mode) ? mode : 'press'
    const steps = initial(spec, m)
    if (spec.kind === 'number' && m === 'press')
      steps[0][0].value = readTarget(s.scene, spec.target) ?? spec.min
    open({
      global,
      binding: {
        id: uid(),
        mode: m,
        name: autoName(spec, m),
        enabled: true,
        remote: false,
        inputs: [],
        steps,
      },
    })
  }
  useEffect(() => {
    if (s.shortcutTarget) {
      create(s.shortcutTarget)
      patch({ shortcutTarget: undefined })
    }
  }, [s.shortcutTarget])
  if (draft) return <Editor draft={draft} close={() => open(undefined)} />
  const groups = [
    { label: tr('全局'), global: true, list: prefs.global },
    { label: nameOf(s.scene), global: false, list: local },
  ]
  const source = s.scene.nodes.find((n) => n.kind === 'source')
  const mixer = s.scene.nodes.find((n) => n.kind === 'mixer')
  return (
    <>
      <div className="hk-head">
        <div className="seg">
          <button className={tab === 'list' ? 'active' : ''} onClick={() => setTab('list')}>
            <Keyboard size={15} />
            {tr('快捷键')}
          </button>
          <button className={tab === 'network' ? 'active' : ''} onClick={() => setTab('network')}>
            <Radio size={15} />
            {tr('外部控制')}
          </button>
        </div>
        {tab === 'list' && (
          <button className="primary hk-end" onClick={() => create()}>
            <Plus size={15} />
            {tr('新建快捷键')}
          </button>
        )}
      </div>
      {tab === 'network' ? (
        <NetworkPanel />
      ) : (
        <div className="hk-body">
          {error && <p className="red">{error}</p>}
          {!local.length && !prefs.global.length ? (
            <div className="hk-start">
              <h3>{tr('从一个直播操作开始')}</h3>
              <p>{tr('先选择要控制的目标，再录入按键。也可以右键点击节点或插件来绑定。')}</p>
              {source && (
                <button onClick={() => create({ key: 'mute', node: source.id }, 'ptt')}>
                  <Mic2 />
                  <span>
                    {nameOf(source)}
                    <small>{modes.ptt()}</small>
                  </span>
                  <ArrowRight />
                </button>
              )}
              {mixer && (
                <button onClick={() => create({ key: 'mute', node: mixer.id })}>
                  <Volume2 />
                  <span>
                    {nameOf(mixer)}
                    <small>{tr('切换静音')}</small>
                  </span>
                  <ArrowRight />
                </button>
              )}
              <button onClick={() => create({ key: 'panic' }, 'press', true)}>
                <AlertTriangle />
                <span>
                  {tr('紧急总静音')}
                  <small>{tr('所有场景')}</small>
                </span>
                <ArrowRight />
              </button>
              <button className="hk-link" onClick={() => setTab('network')}>
                <SlidersHorizontal />
                {tr('连接 Stream Deck 或 OSC')}
              </button>
            </div>
          ) : (
            <>
              <label className="hk-search">
                <Search size={15} />
                <input
                  value={search}
                  placeholder={tr('搜索名称、输入或目标')}
                  onChange={(e) => filter(e.target.value)}
                />
              </label>
              {groups.map(({ label, global, list }) => {
                const specs = global ? catalog(s.scene, s.scenes, true) : all
                return (
                  <section className="hk-group" key={String(global)}>
                    <div className="hk-row">
                      <strong>{label}</strong>
                      <small>{list.length}</small>
                      <button
                        className="hk-link hk-end"
                        onClick={() => (global ? create({ key: 'clip' }, 'press', true) : create())}
                      >
                        <Plus size={13} />
                        {global ? tr('添加全局动作') : tr('添加场景动作')}
                      </button>
                    </div>
                    {list.map((b) => {
                      const problem = bindingError(b, specs, global ? list : [...prefs.global, ...local])
                      const inputs = [...b.inputs.map(inputName), ...(b.remote ? ['Stream Deck / WS'] : [])]
                      const titles = [
                        ...new Set(
                          b.steps.flat().map((t) => {
                            const spec = specs.get(targetId(t))
                            return spec ? spec.group + ' · ' + spec.title : tr('快捷键目标已失效')
                          }),
                        ),
                      ]
                      if (
                        ![b.name, ...inputs, ...titles, modes[b.mode]()]
                          .join(' ')
                          .toLowerCase()
                          .includes(search.trim().toLowerCase())
                      )
                        return null
                      return (
                        <div
                          className={
                            'hk-binding ' + (b.enabled ? '' : 'off') + (last === b.id ? ' recent' : '')
                          }
                          key={b.id}
                        >
                          <button
                            className="icon"
                            aria-label={tr('启用「{0}」', b.name)}
                            aria-pressed={b.enabled}
                            onClick={() => {
                              if (!b.enabled) {
                                const error = bindingError(
                                  { ...b, enabled: true },
                                  specs,
                                  [
                                    ...prefs.global,
                                    ...(global ? s.scenes.flatMap((scene) => scene.shortcuts ?? []) : local),
                                  ].filter((item) => item !== b),
                                )
                                if (error) return notify(error, true)
                              }
                              saveBindings(
                                list.map((row) => (row === b ? { ...row, enabled: !row.enabled } : row)),
                                global,
                              )
                            }}
                          >
                            <Power size={15} />
                          </button>
                          <button className="hk-summary" onClick={() => open({ global, binding: b })}>
                            <span>
                              <b>{b.name}</b>
                              <small className={problem ? 'red' : ''}>{problem || titles.join(' + ')}</small>
                            </span>
                            <span>{modes[b.mode]()}</span>
                            <span>
                              {inputs.map((name) => (
                                <kbd key={name}>{name}</kbd>
                              ))}
                            </span>
                          </button>
                        </div>
                      )
                    })}
                  </section>
                )
              })}
            </>
          )}
        </div>
      )}
    </>
  )
}
