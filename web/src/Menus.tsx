import { tr, hostText } from './i18n'
import { useEffect, useLayoutEffect, useRef, useState } from 'react'
import {
  Activity,
  ArrowRight,
  AudioLines,
  Check,
  Copy,
  FilePlus2,
  Keyboard,
  PencilLine,
  Play,
  Plus,
  Power,
  RefreshCw,
  Save,
  Search,
  SlidersHorizontal,
  Trash2,
  X,
} from 'lucide-react'
import { native, send } from './bridge'
import { orderedMixers } from './geometry'
import { AsioSetup, AsioStats, useAsioChoice } from './Asio'
import { channelModes, modeDescription, modeName } from './builtins'
import { EffectPicker } from './EffectPicker'
import { EffectSettings } from './EffectSettings'
import { channelLabels, NodeIcon, openEffect, rename, Resume, tint } from './Controls'
import { WireOptions } from './Inspector'
import {
  nameOf,
  miniMixerIds,
  incoming,
  isNative,
  isVirtual,
  isProcess,
  isObs,
  asioDriver,
  isAsio,
  backendNames,
  devicePeriodText,
  periodText,
  layoutText,
  nodeOf,
  type Track,
} from './model'
import { Connections } from './Connections'
import {
  addNode,
  bypass,
  close,
  connect,
  createScene,
  deleteScene,
  edit,
  focus,
  locked,
  manageSlot,
  menu,
  patch,
  promptText,
  read,
  removeSelected,
  select,
  switchTo,
  updateNode,
  useHealth,
  useStudio,
} from './studio'

function AddMenu() {
  const s = useStudio()
  const [tab, setTab] = useState<'virtual' | 'physical' | 'process' | 'asio'>('physical')
  const asio = useAsioChoice()
  const [filter, setFilter] = useState('')
  const [direction, setDirection] = useState('')
  const [width, setWidth] = useState(0)
  const manyChannels =
    tab === 'asio' &&
    s.devices.filter((d) => isAsio(d.id) && asioDriver(d.id) === asio.id && d.name).length > 6
  const devices = s.devices.filter(
    (d) =>
      (isObs(d.id) || isVirtual(d.id)
        ? 'virtual'
        : isProcess(d.id)
          ? 'process'
          : isAsio(d.id)
            ? 'asio'
            : 'physical') === tab &&
      (tab !== 'asio' || (asioDriver(d.id) === asio.id && d.name)) &&
      (!manyChannels || ((!direction || direction === d.kind) && (!width || width === d.channels))) &&
      (d.name + ' ' + (d.pid ?? '')).toLowerCase().includes(filter.toLowerCase()),
  )
  return (
    <>
      <button className="menu-row emphasize" disabled={locked(s)} onClick={() => addNode()}>
        <SlidersHorizontal />
        {tr('新建混音器')}
        <Plus />
      </button>
      <div className="seg fluid device-tabs">
        {(['physical', 'asio', 'process', 'virtual'] as const).map((key, i) => (
          <button
            key={key}
            className={tab === key ? 'active' : ''}
            onClick={() => {
              setTab(key)
              setFilter('')
            }}
          >
            {[tr('物理设备'), 'ASIO', tr('应用进程'), tr('虚拟 / OBS')][i]}
          </button>
        ))}
      </div>
      {tab === 'asio' && (
        <AsioSetup
          id={asio.id}
          choose={(id) => {
            asio.choose(id)
            setFilter('')
            setDirection('')
            setWidth(0)
          }}
        />
      )}
      {manyChannels && (
        <div className="asio-filters">
          <select
            aria-label={tr('通道方向')}
            value={direction}
            onChange={(e) => setDirection(e.target.value)}
          >
            <option value="">{tr('全部通道')}</option>
            <option value="source">{tr('来源')}</option>
            <option value="destination">{tr('目的地')}</option>
          </select>
          <select
            aria-label={tr('声道布局')}
            value={width}
            onChange={(e) => setWidth(Number(e.target.value))}
          >
            <option value={0}>{tr('全部布局')}</option>
            <option value={1}>{tr('单声道')}</option>
            <option value={2}>{tr('立体声')}</option>
          </select>
        </div>
      )}
      {tab !== 'virtual' && (tab !== 'asio' || manyChannels) && (
        <label className="search">
          <Search size={15} />
          <input
            placeholder={
              tab === 'process'
                ? tr('搜索应用名称或 PID')
                : tab === 'asio'
                  ? tr('搜索 ASIO 通道')
                  : tr('搜索 WASAPI 设备')
            }
            value={filter}
            onChange={(e) => setFilter(e.target.value)}
          />
        </label>
      )}
      {tab === 'process' && (
        <p>
          {s.processCapture
            ? tr('捕获所选进程及其子进程。原应用仍会正常播放。')
            : tr('需要 Windows 版本 20348 或更高。')}
        </p>
      )}
      {!devices.length && (tab !== 'asio' || manyChannels) && (
        <p>
          {filter || manyChannels
            ? tr('没有匹配项')
            : native
              ? tr('未发现可用来源，请先启动应用或检查连接。')
              : tr('请在 Windows 客户端中选择设备或应用。')}
        </p>
      )}
      {(['source', 'destination'] as const).map((kind) => {
        const list = devices.filter((d) => d.kind === kind)
        return !list.length ? null : (
          <div key={kind}>
            <h4>
              {kind === 'source'
                ? tab === 'virtual'
                  ? tr('来源 · 应用选择此扬声器')
                  : tab === 'process'
                    ? tr('来源 · 应用音频')
                    : tr('来源 · 录音设备')
                : tab === 'virtual'
                  ? s.scene.backend === 'none'
                    ? tr('OBS 音频源')
                    : tr('目的地 · 虚拟麦克风与 OBS 插件')
                  : tr('目的地 · 播放设备')}
            </h4>
            {list.map((d) => {
              const count = s.scene.nodes.filter((n) => n.device === d.id).length
              return (
                <button
                  key={d.id}
                  className="menu-row"
                  data-hint={d.pid ? d.id.slice(8) : d.name}
                  disabled={locked(s)}
                  onClick={() => addNode(d)}
                >
                  <i className={'led ' + (d.state === 'online' ? '' : 'off')} />
                  <span>{d.name}</span>
                  {tab === 'asio' && d.channels && <small>{d.channels}ch</small>}
                  {d.pid && <small>{d.playing ? tr('播放中') : 'PID ' + d.pid}</small>}
                  {count > 0 && (
                    <small>
                      {tr('引用 ×')}
                      {count}
                    </small>
                  )}
                  <Plus />
                </button>
              )
            })}
          </div>
        )
      })}
      {tab === 'virtual' && (
        <button className="full" onClick={(e) => menu({ kind: 'connections' }, e.currentTarget)}>
          {tr('设置后端与 OBS 插件')}
        </button>
      )}
      {native && tab === 'process' && (
        <button className="full" onClick={() => send('refresh')}>
          <RefreshCw size={13} />
          {tr('刷新应用')}
        </button>
      )}
      <small>{tr('添加仅在画布上建立引用。设备未连接时保留接线。')}</small>
    </>
  )
}
function SceneMenu() {
  const s = useStudio()
  return (
    <>
      <h4>{tr('本地场景')}</h4>
      {s.scenes.map((scene) => (
        <div className="scene-entry" key={scene.id}>
          <button className="menu-row" onClick={() => (scene.id === s.scene.id ? close() : switchTo(scene))}>
            <AudioLines />
            <span>{nameOf(scene)}</span>
            {scene.id === s.scene.id && <Check />}
          </button>
          <button
            className="icon remove"
            disabled={locked(s)}
            data-hint={tr('删除场景')}
            aria-label={tr('删除场景「{0}」', nameOf(scene))}
            onClick={() => deleteScene(scene)}
          >
            <Trash2 size={14} />
          </button>
        </div>
      ))}
      <hr />
      <button className="menu-row" onClick={() => createScene(false)}>
        <FilePlus2 />
        {tr('新建场景')}
      </button>
      <button className="menu-row" onClick={() => createScene(true)}>
        <Save />
        {tr('另存为副本')}
      </button>
      <button
        className="menu-row"
        disabled={locked(s)}
        onClick={() =>
          promptText(tr('场景名称'), nameOf(s.scene), (name) =>
            edit((scene) => {
              scene.name = name
              scene.preset = false
            }),
          )
        }
      >
        <PencilLine />
        {tr('重命名场景')}
      </button>
      <small>{tr('保存在本机，每次更改后自动保存。')}</small>
    </>
  )
}
function Context({ n, id }: { n: Track; id?: string }) {
  const s = useStudio()
  const p = n.slots.find((f) => f.id === id)
  const shortcuts = (
    <button
      className="menu-row"
      onClick={() =>
        patch({
          menu: undefined,
          global: 'shortcuts',
          shortcutTarget: p
            ? { node: n.id, key: 'slot', slot: p.id, plugin: p.type }
            : { node: n.id, key: 'mute' },
        })
      }
    >
      <Keyboard />
      {tr('绑定快捷键')}
    </button>
  )
  if (p)
    return (
      <>
        <h4>{nameOf(p)}</h4>
        {shortcuts}
        <button className="menu-row" onClick={(e) => openEffect(n, p.id, e.currentTarget)}>
          <SlidersHorizontal />
          {isNative(p) ? tr('打开插件窗口') : tr('调整参数')}
        </button>
        <button
          className="menu-row"
          onClick={() => {
            bypass(n.id, p.id)
            close()
          }}
        >
          <Power />
          {p.bypass ? tr('启用') : tr('旁通')}
        </button>
        <button
          className="menu-row"
          disabled={locked(s)}
          onClick={(e) => menu({ kind: 'plugins', node: n.id, replace: p.id }, e.currentTarget)}
        >
          <RefreshCw />
          {tr('替换插件')}
        </button>
        <button className="menu-row red" disabled={locked(s)} onClick={() => manageSlot(p.id)}>
          <Trash2 />
          {tr('移除插件')}
        </button>
      </>
    )
  return (
    <>
      <h4>{nameOf(n)}</h4>
      {shortcuts}
      <button className="menu-row" disabled={locked(s)} onClick={() => rename(n)}>
        <PencilLine />
        {tr('重命名')}
      </button>
      {n.kind === 'mixer' ? (
        <>
          <button
            className="menu-row"
            disabled={locked(s)}
            onClick={(e) => menu({ kind: 'plugins', node: n.id }, e.currentTarget)}
          >
            <Plus />
            {tr('添加插件')}
          </button>
          <button
            className="menu-row"
            disabled={locked(s)}
            onClick={() => {
              updateNode(n.id, { compact: !n.compact })
              close()
            }}
          >
            <SlidersHorizontal />
            {n.compact ? tr('竖向推子') : tr('紧凑横向推子')}
          </button>
        </>
      ) : (
        <button className="menu-row" disabled={locked(s)} onClick={() => addNode(undefined, n)}>
          <Copy />
          {tr('再次引用此设备')}
        </button>
      )}
      <button
        className="menu-row red"
        disabled={locked(s)}
        onClick={() => {
          select([n.id])
          removeSelected()
        }}
      >
        <Trash2 />
        {tr('移除节点')}
      </button>
    </>
  )
}

function Health() {
  const s = useStudio()
  const h = useHealth()
  const latency = s.scene.nodes
    .flatMap((n) => n.slots.map((p) => ({ n, p, samples: s.samples[p.id] || 0 })))
    .sort((a, b) => b.samples - a.samples)
  return (
    <>
      <h3>
        <Activity size={16} />
        {tr('引擎与设备')}
      </h3>
      {s.safe && (
        <div className="notice aux-note">
          <b>{tr('安全模式 · 第三方插件已旁通')}</b>
          <small>{tr('保留了插件参数和连线。排除异常插件后正常退出并重新启动即可恢复加载。')}</small>
        </div>
      )}
      <div className="notice">
        <small>
          {native
            ? tr('仅使用指定的设备。设备断开后不会切换至其他扬声器。')
            : tr('本页可以编辑和保存场景。请使用 Kotoa.exe 处理声音。')}
        </small>
      </div>
      <h4>
        {s.asio.frames && s.asio.rate
          ? tr('主时钟 · ASIO {0} kHz', s.asio.rate / 1000)
          : tr('主时钟 · 内部 48 kHz')}
      </h4>
      <AsioStats />
      {!!h.timerFrames && !s.asio.frames && (
        <div className="setting">
          {tr('内部处理周期')}
          <code>{periodText(h.timerFrames, 48000)}</code>
        </div>
      )}
      {s.asio.error && (
        <div className="notice aux-note" role="alert">
          {hostText(s.asio.error)}
        </div>
      )}
      <div className="setting">
        {tr('音频线程占用')}
        <code>{h.cpu.toFixed(1)}%</code>
      </div>
      <div className="setting">
        {tr('调度延迟 / 总异常')}
        <code>
          {h.late} / {h.drops}
        </code>
      </div>
      <button className="full" onClick={(e) => menu({ kind: 'connections' }, e.currentTarget)}>
        {tr('音频连接 ·')} {backendNames[s.scene.backend]} <ArrowRight size={13} />
      </button>
      {h.clip && (
        <button className="full danger" onClick={() => send('clearClip', { id: '' })}>
          {tr('清除全部削波指示')}
        </button>
      )}
      <h4>{tr('插件延迟')}</h4>
      {s.latencyChanged && (
        <div className="notice aux-note">
          <b>{tr('插件报告的延迟已改变')}</b>
          <small>{tr('重新对齐会保存效果器参数并重建当前处理图。')}</small>
          <button disabled={locked(s)} onClick={() => send('rebuild')}>
            {tr('重新对齐')}
          </button>
        </div>
      )}
      {latency.map(({ n, p, samples }) => (
        <button
          className="menu-row"
          key={p.id}
          style={tint(n.color)}
          onClick={() => {
            patch({ liveView: false })
            focus(n.id)
          }}
        >
          <NodeIcon node={n} />
          <span>{nameOf(p)}</span>
          <code>{samples} smp</code>
        </button>
      ))}
      <h4>{tr('已引用设备')}</h4>
      {s.devices
        .filter((d) => s.scene.nodes.some((n) => n.device === d.id))
        .map((d) => (
          <div className="device-detail" key={d.id}>
            <b>{d.name || s.scene.nodes.find((n) => n.device === d.id)?.deviceName}</b>
            <small>
              {hostText(d.detail || '') ||
                (d.state === 'online'
                  ? tr('已连接')
                  : d.state === 'guarded'
                    ? tr('安全静音中')
                    : tr('未连接'))}
            </small>
            {d.exclusiveMs !== undefined && devicePeriodText(d) && (
              <small>
                {tr('WASAPI 独占')} · {devicePeriodText(d)}
              </small>
            )}
            {d.fill !== undefined && !isObs(d.id) && (
              <small>
                {tr('缓冲')} {d.fill} {tr('帧 · 校正')} {d.drift} ppm
                <br />
                {tr('欠载')} {d.underruns ?? 0} {tr('· 溢出')} {d.overruns ?? 0} {tr('· 断流')} {d.gaps ?? 0}
                {!!d.initialGaps && tr(' · 首包标记 ') + d.initialGaps}
              </small>
            )}
            {native && d.state === 'guarded' && <Resume device={d} />}
          </div>
        ))}
      <small>{tr('主路和侧链在汇合处自动对齐。引擎路径延迟不含设备缓冲。')}</small>
    </>
  )
}

function ChannelMenu({ node: n, trigger }: { node: Track; trigger: HTMLButtonElement }) {
  const s = useStudio()
  const labels = channelLabels(s.devices.find((d) => d.id === n.device))
  const options = useRef<HTMLDivElement>(null)
  const dismiss = () => {
    close()
    trigger.focus({ preventScroll: true })
  }
  useLayoutEffect(() => {
    options.current?.querySelector<HTMLButtonElement>('[aria-checked=true]')?.focus({ preventScroll: true })
  }, [])
  return (
    <div
      ref={options}
      id="channel-options"
      role="menu"
      aria-label={tr('声道模式')}
      onKeyDown={(e) => {
        if (e.key === 'Tab') return dismiss()
        e.stopPropagation()
        if (e.key === 'Escape') return dismiss()
        const buttons = Array.from(e.currentTarget.querySelectorAll('button'))
        const i = buttons.indexOf(e.target as HTMLButtonElement)
        const next: Record<string, number> = {
          ArrowDown: (i + 1) % buttons.length,
          ArrowUp: (i + buttons.length - 1) % buttons.length,
          Home: 0,
          End: buttons.length - 1,
        }
        if (Object.hasOwn(next, e.key)) {
          e.preventDefault()
          buttons[next[e.key]].focus()
        }
      }}
    >
      {channelModes.map((mode) => (
        <button
          key={mode}
          className="menu-row"
          role="menuitemradio"
          tabIndex={-1}
          data-mode={mode}
          data-hint={modeDescription(mode)}
          aria-checked={mode === n.channelMode}
          onClick={() => {
            if (mode !== n.channelMode) updateNode(n.id, { channelMode: mode })
            dismiss()
          }}
        >
          {mode === 'auto' ? labels.auto : modeName(mode)}
          {(mode === 'left' || mode === 'right') && <small>{labels[mode]}</small>}
          {mode === n.channelMode && <Check />}
        </button>
      ))}
    </div>
  )
}

function MiniMixerMenu() {
  const { scene } = useStudio()
  const mixers = orderedMixers(scene)
  const shown = miniMixerIds(scene)
  const setList = (ids?: string[]) =>
    edit((s) => {
      if (ids) s.miniMixers = ids
      else delete s.miniMixers
    }, false)
  return (
    <>
      <h3>{tr('悬浮条通道')}</h3>
      <button autoFocus className="menu-row" aria-pressed={!scene.miniMixers} onClick={() => setList()}>
        {tr('跟随控台图钉')}
        {!scene.miniMixers && <Check />}
      </button>
      <hr />
      {mixers.map((n) => (
        <label key={n.id} className="menu-row" style={tint(n.color)}>
          <input
            type="checkbox"
            checked={shown.has(n.id)}
            onChange={(e) => {
              const next = new Set(shown)
              if (e.target.checked) next.add(n.id)
              else next.delete(n.id)
              setList([...next])
            }}
          />
          <i className="led" />
          <span>{nameOf(n)}</span>
        </label>
      ))}
      <div className="mini-bulk">
        <button onClick={() => setList(mixers.map((n) => n.id))}>{tr('全部显示')}</button>
        <button onClick={() => setList([])}>{tr('全部隐藏')}</button>
      </div>
    </>
  )
}

export function Menus() {
  const s = useStudio()
  const m = s.menu
  const el = useRef<HTMLDivElement>(null)
  useLayoutEffect(() => {
    const node = el.current
    if (!node || !m) return
    const position = () => {
      const w = node.offsetWidth,
        h = node.offsetHeight
      const trigger = 'trigger' in m && m.trigger.getBoundingClientRect()
      const x = trigger ? trigger.right - w : m.x
      const y = trigger
        ? trigger.bottom + h + 12 > innerHeight
          ? trigger.top - h - 5
          : trigger.bottom + 5
        : m.y
      const right =
        m.kind === 'wire'
          ? (document.querySelector('.inspector')?.getBoundingClientRect().left ?? innerWidth)
          : innerWidth
      node.style.left = Math.max(8, Math.min(x, right - w - 8)) + 'px'
      node.style.top = Math.max(8, Math.min(y, innerHeight - h - 8)) + 'px'
    }
    position()
    const observer = new ResizeObserver(position)
    observer.observe(node)
    window.addEventListener('resize', position)
    return () => {
      window.removeEventListener('resize', position)
      observer.disconnect()
    }
  }, [m])
  useEffect(() => {
    const outside = (e: Event) => {
      const menu = read().menu
      if (!menu || el.current?.contains(e.target as Element)) return
      if ('trigger' in menu && menu.trigger.contains(e.target as Element)) return
      // Dismissing on pointerdown unmounts inline editors before their
      // normal blur. Commit the edit even if focus moved to a form button.
      const focused = document.activeElement
      if (focused instanceof HTMLElement && el.current?.contains(focused)) focused.blur()
      patch({ menu: undefined })
    }
    document.addEventListener('pointerdown', outside, true)
    return () => document.removeEventListener('pointerdown', outside, true)
  }, [])
  if (!m) return null
  const content = () => {
    switch (m.kind) {
      case 'add':
        return <AddMenu />
      case 'scenes':
        return <SceneMenu />
      case 'health':
        return <Health />
      case 'connections':
        return <Connections />
      case 'miniMixers':
        return <MiniMixerMenu />
      case 'channels': {
        const n = nodeOf(s.scene, m.node)
        return n && <ChannelMenu node={n} trigger={m.trigger} />
      }
      case 'plugins':
        return <EffectPicker node={m.node} replace={m.replace} />
      case 'context':
        return <Context n={nodeOf(s.scene, m.node)} id={m.slot} />
      case 'settings': {
        const node = nodeOf(s.scene, m.node)
        const slot = node?.slots.find((p) => p.id === m.slot)
        return slot && <EffectSettings key={slot.id} node={node} slot={slot} />
      }
      case 'wire': {
        const w = s.scene.wires.find((t) => t.id === m.id)
        return (
          w && (
            <>
              <h3>{tr('连线取点位置')}</h3>
              <WireOptions wire={w} quick />
            </>
          )
        )
      }
      case 'aux': {
        const n = nodeOf(s.scene, m.wire.to)
        const p = n.slots.find((f) => f.id === m.wire.plugin)!
        return (
          <>
            <h3>{tr('选择侧链总线')}</h3>
            <p>{nameOf(p)}</p>
            {p.buses.map((b) => {
              const count = incoming(s.scene, n.id).filter(
                (w) => w.plugin === p.id && w.bus === b.index,
              ).length
              return (
                <button
                  key={b.index}
                  className="menu-row"
                  onClick={() => {
                    close()
                    connect({ ...m.wire, bus: b.index }, m)
                  }}
                >
                  <Play />
                  {b.name} · {layoutText(b.channels)} · {count ? count + tr(' 路已连接') : tr('空闲')}
                  <ArrowRight />
                </button>
              )
            })}
          </>
        )
      }
    }
  }
  return (
    <div
      ref={el}
      role={m.kind === 'channels' ? undefined : 'dialog'}
      aria-label={m.kind === 'miniMixers' ? tr('悬浮条通道') : undefined}
      onKeyDown={(e) => {
        if (m.kind === 'miniMixers' && e.key === 'Escape') {
          e.stopPropagation()
          close()
          m.trigger.focus({ preventScroll: true })
        }
      }}
      className={'popover ' + m.kind}
      key={m.kind}
    >
      {content()}
    </div>
  )
}

export function Dialog() {
  const d = useStudio().dialog
  const input = useRef<HTMLInputElement>(null)
  useEffect(() => {
    input.current?.select()
  }, [d])
  if (!d) return null
  return (
    <div
      className="shade"
      onPointerDown={(e) => {
        if (e.target === e.currentTarget) close()
      }}
    >
      <form
        className="dialog"
        role="dialog"
        aria-modal="true"
        onSubmit={(e) => {
          e.preventDefault()
          const value = input.current?.value.trim()
          if (d.kind === 'prompt' && !value) return
          close()
          if (d.kind === 'prompt') d.run(value!)
          else d.run()
        }}
      >
        <h3>
          {d.title}
          <button
            type="button"
            className="icon"
            aria-label={tr('关闭')}
            data-hint={tr('关闭')}
            onClick={close}
          >
            <X size={15} />
          </button>
        </h3>
        {d.kind === 'prompt' ? (
          <input ref={input} maxLength={48} required autoFocus defaultValue={d.value} />
        ) : (
          <p>{d.body}</p>
        )}
        <div>
          <button type="button" onClick={close}>
            {tr('取消')}
          </button>
          <button className={d.kind === 'confirm' && d.danger ? 'danger' : 'primary'}>
            {d.kind === 'confirm' ? d.button : tr('确定')}
          </button>
        </div>
      </form>
    </div>
  )
}
