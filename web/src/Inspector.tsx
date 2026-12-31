import { tr, hostText } from './i18n'
import { iconHint } from './Tooltip'
import { AsioSetup } from './Asio'
import { Parameter } from './Parameter'
import { modeDescription } from './builtins'
import { midX, size } from './geometry'
import {
  ArrowRight,
  ChevronRight,
  CircleDot,
  MoreHorizontal,
  PencilLine,
  Plug,
  Plus,
  Trash2,
  X,
} from 'lucide-react'
import {
  nameOf,
  conversion,
  dbText,
  deviceLabel,
  devicePeriodText,
  disabledReason,
  exclusivePeriod,
  getTaps,
  hasSrc,
  isNative,
  isVirtual,
  isObs,
  isAsio,
  isWasapi,
  asioDriver,
  isPhysical,
  isProcess,
  rebind,
  layoutText,
  localFault,
  nodeOf,
  outgoing,
  rateText,
  refs,
  sendLevel,
  sendOpen,
  sendPercent,
  soloRoutes,
  setExclusive,
  srcDelay,
  tapName,
  wasapiPeriods,
  wireColor,
  type Device,
  type Slot,
  type Track,
  type Wire,
} from './model'
import {
  DeviceChannels,
  guardState,
  InputPeaks,
  NodeIcon,
  openEffect,
  Pin,
  rename,
  Resume,
  tint,
} from './Controls'
import { native, send } from './bridge'
import {
  bypass,
  disconnect,
  edit,
  focus,
  previousFormat,
  locked,
  menu,
  patch,
  removeSelected,
  select,
  setSendLevel,
  toggleTrace,
  updateNode,
  useStudio,
} from './studio'

const sendSpec = {
  key: 'sendLevel',
  label: () => tr('发送量'),
  unit: '%',
  min: 0,
  max: 100,
  step: 1,
  initial: 100,
} as const

function SendLevel({ wire: w, target }: { wire: Wire; target?: string }) {
  const value = sendPercent(w)
  const db = Math.round(200 * Math.log10(sendLevel(w))) / 10
  return (
    <Parameter
      spec={sendSpec}
      value={value}
      name={target && tr('发送量') + ' · ' + target}
      detail={value + '% · ' + dbText(db)}
      change={(percent) => setSendLevel(w.id, percent)}
    />
  )
}

function auxName(node: Track, slot: Slot, wire: Wire) {
  const bus = slot.buses.find((b) => b.index === wire.bus)
  return [node.slots.indexOf(slot) + 1 + '. ' + nameOf(slot), bus?.name].filter(Boolean).join(' · ')
}

function wireSettings(w: Wire, tap: Wire['tap']) {
  return edit((s) => {
    s.wires.find((e) => e.id === w.id)!.tap = tap
  })
}
export function WireOptions({ wire: w, quick = false }: { wire: Wire; quick?: boolean }) {
  const s = useStudio()
  const a = nodeOf(s.scene, w.from),
    b = nodeOf(s.scene, w.to)
  const p = b.slots.find((f) => f.id === w.plugin)
  return (
    <div className="wire-options">
      <div className="path">
        <strong>{nameOf(a)}</strong>
        <ArrowRight size={15} />
        <strong>{nameOf(b)}</strong>
      </div>
      {!quick && <SendLevel key={w.id} wire={w} />}
      {!quick && soloRoutes(s.scene).excluded.has(w.id) && (
        <p className="notice aux-note">{tr('独奏中，此路暂停发送')}</p>
      )}
      {p && (
        <p className="notice aux-note">
          {auxName(b, p, w)}
          <small>
            {b.bypass
              ? tr('混音器直通，侧链暂不生效')
              : p.bypass || s.faults[p.id]
                ? tr('插件已旁通，侧链暂不生效')
                : !sendOpen(s.scene, w)
                  ? tr('侧链暂停')
                  : tr('侧链仅控制插件，不混入主路')}
          </small>
          {isNative(p) && <small>{tr('请在插件窗口中确认已选择外部侧链输入。')}</small>}
          {!!s.alignMain[p.id] && (
            <small>
              {tr('主路延迟')} {s.alignMain[p.id]} {tr('个采样以对齐侧链')}
            </small>
          )}
        </p>
      )}
      {a.kind === 'mixer' &&
        getTaps(a).map((t) => (
          <button
            className={'option ' + (w.tap === t.tap ? 'chosen' : '')}
            key={t.tap}
            disabled={locked(s)}
            onClick={() => {
              if (w.tap === t.tap || wireSettings(w, t.tap)) patch({ menu: undefined })
            }}
          >
            <i />
            <span>
              {t.label}
              {t.tap === 'post' ? tr(' · 默认') : ''}
              <small>{t.hint}</small>
            </span>
          </button>
        ))}
      <p className="sub">
        {hasSrc(a, b)
          ? tr('自动重采样 · ') + conversion(a, b) + ' · ' + srcDelay(a.rate) + ' ms'
          : tr('同采样率 · ') + rateText(a.rate) + tr('Hz · 无重采样')}
      </p>
      {!!s.wireDelay[w.id] && (
        <p className="sub">
          {tr(
            '汇合补偿 · {0} 个采样（{1} ms）',
            s.wireDelay[w.id],
            ((s.wireDelay[w.id] * 1000) / b.rate).toFixed(2),
          )}
        </p>
      )}
      <button className="danger full" disabled={locked(s)} onClick={() => disconnect(w.id)}>
        <Trash2 size={14} />
        {tr('断开此连线')}
        <span className="shortcut">Del</span>
      </button>
    </div>
  )
}

function FormatPanel({ node: n }: { node: Track }) {
  const s = useStudio()
  const outputs = outgoing(s.scene, n.id)
    .map((w) => nodeOf(s.scene, w.to))
    .filter((t) => hasSrc(n, t))
  const inputs = s.scene.wires.filter((w) => w.to === n.id && nodeOf(s.scene, w.from).rate !== n.rate)
  return (
    <section>
      <h4>{tr('音频格式')}</h4>
      <div className="setting">
        {tr('声道布局')}
        <div className="seg">
          {([1, 2] as const).map((c) => (
            <button
              key={c}
              className={c === n.channels ? 'active' : ''}
              disabled={locked(s)}
              onClick={() => {
                if (c !== n.channels) updateNode(n.id, { channels: c })
              }}
            >
              {layoutText(c)}
            </button>
          ))}
        </div>
      </div>
      <div className="setting">
        {tr('采样率')}
        <div className="seg">
          {([44100, 48000] as const).map((rate) => (
            <button
              key={rate}
              className={rate === n.rate ? 'active' : ''}
              disabled={locked(s)}
              onClick={() => {
                if (rate !== n.rate) updateNode(n.id, { rate })
              }}
            >
              {rate / 1000} kHz
            </button>
          ))}
        </div>
      </div>
      {(outputs.length > 0 || inputs.length > 0) && (
        <div className="notice src-note">
          <b>{tr('自动跨速率转换 (SRC) 已启用')}</b>
          <small>
            {outputs.length
              ? tr(
                  '发送至 {0} 时转换为 {1} kHz',
                  [...new Set(outputs.map(nameOf))].join(tr('、')),
                  outputs[0].rate / 1000,
                )
              : inputs.length + tr(' 路输入自动转为 ') + n.rate / 1000 + ' kHz'}
          </small>
        </div>
      )}
    </section>
  )
}
function RackPanel({ node: n }: { node: Track }) {
  const s = useStudio()
  return (
    <section>
      <h4>{tr('插件链与侧链绑定')}</h4>
      {n.bypass && (
        <div className="notice bypass-info">
          {tr('混音器直通中。插件、声相和推子增益暂停，静音仍然有效。')}
        </div>
      )}
      {n.slots.map((p, i) => {
        const fault = s.faults[p.id] || localFault(p, n)
        const format = fault && !s.safe && previousFormat(n, p)
        const sidechainConnected = s.scene.wires.some((w) => w.plugin === p.id)
        return (
          <div key={p.id} className="inspect-plugin">
            <div className="flex">
              <button
                className={'power ' + (p.bypass ? 'bypassed' : '')}
                {...iconHint(p.bypass ? tr('启用') : tr('旁通'))}
                onClick={() => bypass(n.id, p.id)}
              >
                <i />
              </button>
              <button
                className="inspect-name"
                data-hint={nameOf(p)}
                onClick={(e) => openEffect(n, p.id, e.currentTarget)}
              >
                {i + 1}. {nameOf(p)}
              </button>
              <button className="mini-button" onClick={(e) => openEffect(n, p.id, e.currentTarget)}>
                {isNative(p) ? tr('打开窗口') : tr('参数')}
              </button>
              <button
                className="icon"
                {...iconHint(tr('插件操作'))}
                onClick={(e) => menu({ kind: 'context', node: n.id, slot: p.id }, e.currentTarget)}
              >
                <MoreHorizontal size={14} />
              </button>
            </div>
            {fault && (
              <div className="notice aux-note">
                {hostText(fault)} {tr('· 已自动旁通')}
                <div className="flex">
                  <button onClick={() => patch({ impact: p.id, trace: '' })}>{tr('查看影响范围')}</button>
                  {fault.includes('缺失') ? (
                    <button
                      disabled={locked(s)}
                      onClick={(e) => menu({ kind: 'plugins', node: n.id, replace: p.id }, e.currentTarget)}
                    >
                      {tr('替换插件')}
                    </button>
                  ) : (
                    <>
                      {format && (
                        <button disabled={locked(s)} onClick={() => updateNode(n.id, format)}>
                          {format.rate !== n.rate
                            ? tr('切回 ') + rateText(format.rate)
                            : tr('切回') + layoutText(format.channels)}
                        </button>
                      )}
                      <button disabled={p.bypass} onClick={() => bypass(n.id, p.id)}>
                        {tr('保持旁通')}
                      </button>
                    </>
                  )}
                </div>
              </div>
            )}
            {sidechainConnected && <small className="sidechain-status">{tr('侧链已连接')}</small>}
          </div>
        )
      })}
      <button
        className="full"
        disabled={locked(s)}
        onClick={(e) => menu({ kind: 'plugins', node: n.id }, e.currentTarget)}
      >
        <Plus size={14} />
        {tr('插入插件')}
      </button>
    </section>
  )
}
function Sends({ node: n }: { node: Track }) {
  const s = useStudio()
  const edges = outgoing(s.scene, n.id)
  return (
    <section>
      <h4>
        {tr('输出连线与取点位置')}{' '}
        <small>
          {edges.length} {tr('条')}
        </small>
      </h4>
      {!edges.length && <p className="sub">{tr('从底部端口拖线到下游输入')}</p>}
      {edges.map((w) => {
        const b = nodeOf(s.scene, w.to)
        const src = hasSrc(n, b)
        const tap = tapName(n, w.tap)
        const slot = b.slots.find((p) => p.id === w.plugin)
        const aux = slot && auxName(b, slot, w)
        const target = [nameOf(b), tap, aux].filter(Boolean).join(' · ')
        return (
          <div
            key={w.id}
            className={'send-row ' + (w.plugin ? 'side' : w.tap !== 'post' ? 'early' : '')}
            data-send={w.id}
          >
            <button className="send-target" data-hint={target} onClick={() => select([], w.id)}>
              <span>
                <i />
                <ArrowRight size={12} />
                <strong>{nameOf(b)}</strong>
                <b>
                  {tap}
                  <ChevronRight size={11} />
                </b>
              </span>
              <small>
                {aux
                  ? tr('插件侧链') + ' · ' + aux
                  : n.bypass
                    ? tr('混音器直通')
                    : w.tap === 'raw'
                      ? tr('绕过插件、推子与静音')
                      : w.tap === 'post'
                        ? tr('跟随主输出音量与静音')
                        : tr('不受主推子和静音影响')}
                {src ? ' · ' + conversion(n, b) + ' SRC' : ''}
              </small>
            </button>
            <SendLevel wire={w} target={target} />
          </div>
        )
      })}
    </section>
  )
}

function WasapiMode({ node: n, device: d }: { node: Track; device?: Device }) {
  const s = useStudio()
  const ms = exclusivePeriod(s.scene, n.device)
  const exclusive = ms !== undefined
  const busy = d?.active || d?.detail === '连接中'
  const disabled = locked(s) || busy
  if (!exclusive && d?.exclusiveAvailable === false) return null
  return (
    <div className="wasapi-mode">
      <div className="setting">
        WASAPI
        <div className="seg" role="group" aria-label={tr('WASAPI 模式')}>
          {[false, true].map((on) => (
            <button
              key={String(on)}
              className={exclusive === on ? 'active' : ''}
              aria-pressed={exclusive === on}
              disabled={disabled}
              onClick={() => {
                if (exclusive !== on) edit((scene) => setExclusive(scene, n.device, on ? 0 : undefined))
              }}
            >
              {on ? tr('独占') : tr('共享')}
            </button>
          ))}
        </div>
      </div>
      {exclusive && (
        <label className="setting">
          {tr('请求周期')}
          <select
            value={ms}
            disabled={disabled}
            onChange={(event) => {
              const next = wasapiPeriods.find((period) => period === Number(event.target.value))
              if (next !== undefined) edit((scene) => setExclusive(scene, n.device, next))
            }}
          >
            {wasapiPeriods.map((period) => (
              <option key={period} value={period}>
                {period ? period + ' ms' : tr('设备最小周期')}
              </option>
            ))}
          </select>
        </label>
      )}
      <small>
        {d?.exclusiveAvailable === false
          ? tr('此端点不支持 WASAPI 独占，请选择共享模式')
          : busy
            ? tr('请先停止此设备，再更改模式或周期。')
            : exclusive
              ? tr('独占可缩短监听延迟。其他应用无法同时使用此设备。')
              : tr('可与其他应用同时使用。')}
        {refs(s.scene, n).length > 1 && ' ' + tr('此设置适用于本场景中的全部引用。')}
      </small>
    </div>
  )
}

function HardwareFormat({ node: n, device }: { node: Track; device?: Device }) {
  const s = useStudio()
  const d = device?.state !== 'offline' ? device : undefined
  const exclusive = d?.active && d.exclusiveMs !== undefined
  const mode = isAsio(n.device)
    ? 'ASIO'
    : exclusive
      ? tr('WASAPI 独占')
      : exclusivePeriod(s.scene, n.device) !== undefined
        ? tr('共享格式参考')
        : tr('Windows 共享模式')
  const channels = exclusive ? d.streamChannels : d?.channels
  const rate = exclusive ? d.streamRate : d?.sampleRate
  const description =
    channels === 1 || channels === 2
      ? channels + ' · ' + layoutText(channels)
      : channels
        ? tr('{0} 声道', channels)
        : tr('未知')
  return (
    <section className="hardware-format">
      <h4>
        {tr('设备格式')} <small>{mode}</small>
      </h4>
      <div className="well">
        <div className="setting">
          {tr('采样率')}
          <code>{rate ? rate / 1000 + ' kHz' : tr('未知')}</code>
        </div>
        <div className="setting">
          {tr('声道布局')}
          <code>{description}</code>
        </div>
        {exclusive && (
          <>
            {!!d.streamBits && (
              <div className="setting">
                {tr('采样格式')}
                <code>
                  {d.floatingPoint ? 'Float' : 'PCM'} {d.streamBits} bit
                </code>
              </div>
            )}
            {devicePeriodText(d) && (
              <div className="setting">
                {tr('缓冲周期')}
                <code>{devicePeriodText(d)}</code>
              </div>
            )}
            {d.streamLatencyMs !== undefined && (
              <div className="setting">
                {tr('驱动报告的流延迟')}
                <code>{d.streamLatencyMs.toFixed(2)} ms</code>
              </div>
            )}
          </>
        )}
        {!exclusive && !isAsio(n.device) && d?.active && d.streamRate && d.streamChannels && (
          <div className="setting">
            {tr('应用音频流')}
            <code>
              {d.streamRate / 1000} kHz · {layoutText(d.streamChannels)}
            </code>
          </div>
        )}
        {n.kind === 'source' && d?.active && d.streamChannels === 2 && <InputPeaks key={n.device} node={n} />}
      </div>
      {isAsio(n.device) && <AsioSetup id={asioDriver(n.device)} />}
      <DeviceChannels node={n} device={d} />
      <small>
        {n.channelMode === 'auto'
          ? n.kind === 'source'
            ? tr('自动跟随设备。若麦克风仅一边有声，选择有声的一侧复制到两边。')
            : tr('自动跟随设备。只戴一只耳机时，可选合并来听到左右两边。')
          : modeDescription(n.channelMode)}
      </small>
    </section>
  )
}

function Hardware({ node: n }: { node: Track }) {
  const s = useStudio()
  const d = s.devices.find((t) => t.id === n.device)
  const status = guardState(s, n)
  const exclusive = exclusivePeriod(s.scene, n.device) !== undefined
  const period = exclusive && d && devicePeriodText(d)
  const connectionStatus = () => {
    const reason = disabledReason(s.scene, n.device)
    if (reason) return reason
    if (!native) return tr('浏览器预览')
    if (d?.detail) return hostText(d.detail)
    if (period) return tr('实际周期 · {0}', period)
    if (status === 'guarded') return exclusive ? tr('等待确认，设备尚未打开') : tr('已连接，保持安全静音')
    if (status === 'online') return d?.active ? tr('已连接，音频流已打开') : tr('已连接')
    return tr('设备不可用，请检查连接')
  }
  const list = refs(s.scene, n)
  const devices = s.devices.filter((d) => d.kind === n.kind && !disabledReason(s.scene, d.id))
  const uniqueInputs = Array.from(
    new Map(s.scene.nodes.filter((x) => x.kind === 'source').map((t) => [t.device, t])).values(),
  )
  const bind = (device: Device) => {
    edit((scene) => rebind(scene, n.id, device))
  }
  const groups = [
    { label: tr('应用进程'), list: devices.filter((item) => isProcess(item.id)) },
    {
      label: tr('物理设备与 WASAPI'),
      list: devices.filter(
        (item) => !isVirtual(item.id) && !isObs(item.id) && !isProcess(item.id) && !isAsio(item.id),
      ),
    },
    { label: 'ASIO', list: devices.filter((item) => isAsio(item.id) && item.name) },
    { label: tr('OBS 音频源'), list: devices.filter((item) => isObs(item.id)) },
    { label: tr('虚拟声卡'), list: devices.filter((item) => isVirtual(item.id)) },
  ]
  return (
    <>
      <section>
        <h4>{tr('设备绑定')}</h4>
        <label>
          {n.kind === 'source' ? tr('输入来源') : tr('输出目的地')}
          <select
            value={n.device}
            disabled={locked(s)}
            onChange={(e) => {
              const dev = devices.find((t) => t.id === e.target.value)
              if (dev) bind(dev)
            }}
          >
            {(!d?.name || status === 'disabled') && (
              <option value={n.device}>
                {status === 'disabled'
                  ? n.deviceName || n.device
                  : n.deviceName
                    ? n.deviceName + (status === 'offline' ? tr('（离线）') : '')
                    : isProcess(n.device)
                      ? tr('选择应用进程')
                      : tr('选择设备')}
              </option>
            )}
            {groups.map(
              ({ label, list }) =>
                list.length > 0 && (
                  <optgroup key={label} label={label}>
                    {list.map((item) => (
                      <option key={item.id} value={item.id}>
                        {item.name}
                        {item.pid
                          ? ' · ' + (item.playing ? tr('播放中 · ') : '') + 'PID ' + item.pid
                          : item.state === 'offline'
                            ? tr('（离线）')
                            : ''}
                      </option>
                    ))}
                  </optgroup>
                ),
            )}
          </select>
        </label>
        {isWasapi(n.device) && <WasapiMode node={n} device={d} />}
        <div className="notice">
          <b>{deviceLabel(n, d)}</b>
          {isVirtual(n.device) && s.scene.backend !== 'none' && d && (
            <small>
              {s.scene.backend === 'cable'
                ? tr('会议软件的麦克风选 CABLE Output，Kotoa 自动发送到 CABLE Input。')
                : (n.kind === 'source' ? tr('在播放软件将扬声器设为 ') : tr('在接收软件将麦克风设为 ')) +
                  d.name}
            </small>
          )}
          {isProcess(n.device) && (
            <small>
              {s.processCapture
                ? tr('选择目标应用即可捕获其进程树。保留应用原声，不要重复监听。应用重启后需再次确认。')
                : tr('此系统不支持进程捕获，需要 Windows Build 20348 或更高版本。')}
            </small>
          )}
          {isObs(n.device) && (
            <small>
              {tr('在 OBS 来源中添加「Kotoa 音频源」，选择 OBS')} {n.device.slice(-1)}
              {tr('。关闭重复的桌面和麦克风采集。')}
            </small>
          )}
          {n.id === 'phones' && !exclusive && (
            <small>{tr('如果应用已从同一耳机播放，可以让此路保持未绑定，避免重音。')}</small>
          )}
          {(isVirtual(n.device) ||
            isObs(n.device) ||
            isAsio(n.device) ||
            (isPhysical(n.device) && s.asio.drivers.length > 0)) && (
            <button className="full" onClick={(e) => menu({ kind: 'connections' }, e.currentTarget)}>
              {isPhysical(n.device) ? tr('ASIO 低延迟设备') : tr('音频连接与安装说明')}
            </button>
          )}
          <small>{connectionStatus()}</small>
          {d && status === 'guarded' && <Resume device={d} />}
          {native && d && status === 'online' && (
            <button className="full" onClick={() => send('hold', { id: d.id })}>
              {n.kind === 'source' ? tr('停止采集') : tr('停止输出')}
              {list.length > 1 ? tr('（全部引用）') : ''}
            </button>
          )}
        </div>
        <p className="device-id">{n.device}</p>
        {n.kind === 'destination' && (
          <>
            <label>
              {tr('防回声核对')}
              <select
                disabled={locked(s)}
                value={n.returnDevice || ''}
                onChange={(e) => updateNode(n.id, { returnDevice: e.target.value })}
              >
                <option value="">{tr('不指定回传来源')}</option>
                {uniqueInputs.map((t) => (
                  <option key={t.device} value={t.device}>
                    {nameOf(t)}
                  </option>
                ))}
              </select>
            </label>
            <button className="full trace-button" onClick={() => toggleTrace(n.id)}>
              <CircleDot size={13} />
              {tr('逆向溯源')}
            </button>
          </>
        )}
      </section>
      {isPhysical(n.device) && <HardwareFormat node={n} device={d} />}
      <section>
        <h4>
          {tr('同设备引用')}{' '}
          <small>
            {list.length} {tr('个')}
          </small>
        </h4>
        {list.map((t) => (
          <button className="ref-row" key={t.id} onClick={() => focus(t.id)}>
            <Plug size={14} />
            {nameOf(t)}
            <ArrowRight size={13} />
          </button>
        ))}
        <small>{tr('移除一个引用会保留系统设备与其他引用。')}</small>
      </section>
      {n.kind === 'source' && <Sends node={n} />}
    </>
  )
}

export function Inspector() {
  const s = useStudio()
  const w = s.scene.wires.find((e) => e.id === s.wire)
  const n = s.selected.length === 1 ? nodeOf(s.scene, s.selected[0]) : undefined
  if (!n && !w) return null
  const samples = n?.slots.reduce((sum, p) => sum + (s.samples[p.id] || 0), 0) || 0
  const type = n?.kind === 'mixer' ? tr('混音器') : n?.kind === 'source' ? tr('来源') : tr('目的地')
  const src = n && outgoing(s.scene, n.id).some((l) => hasSrc(n, nodeOf(s.scene, l.to)))
  const color = w ? wireColor(w, nodeOf(s.scene, w.from)) : n!.color
  return (
    <aside className="inspector" style={tint(color)} key={n?.id || w?.id}>
      <header>
        <i />
        <div>
          <strong>{n ? nameOf(n) : tr('连线设置')}</strong>
          <small>{n ? type : w?.plugin ? tr('插件侧链') : tr('主路信号')}</small>
        </div>
        {n && (
          <button className="icon" disabled={locked(s)} onClick={() => rename(n)} {...iconHint(tr('重命名'))}>
            <PencilLine size={14} />
          </button>
        )}
        <button className="icon close" {...iconHint(tr('关闭检查器'))} onClick={() => select([])}>
          <X size={16} />
        </button>
      </header>
      {w ? (
        <section>
          <WireOptions wire={w} />
        </section>
      ) : (
        n && (
          <>
            {n.kind === 'mixer' ? (
              <>
                <FormatPanel node={n} />
                <RackPanel node={n} />
                <Sends node={n} />
                <section>
                  <h4>{tr('节点延迟与状态')}</h4>
                  <div className="well">
                    <div className="setting">
                      {tr('插件处理延迟')}
                      <code>
                        {((samples * 1000) / n.rate).toFixed(1)} ms ({samples} smp)
                      </code>
                    </div>
                    <div className="setting">
                      {tr('输出重采样延迟')}
                      <code>{src ? srcDelay(n.rate) : '0'} ms</code>
                    </div>
                    {s.latency[n.id] !== undefined && (
                      <div className="setting">
                        {tr('到此节点的路径延迟')}
                        <code>{s.latency[n.id].toFixed(2)} ms</code>
                      </div>
                    )}
                    <div className="setting">
                      {tr('固定至直播控台')}
                      <Pin node={n} full />
                    </div>
                  </div>
                </section>
              </>
            ) : (
              <Hardware node={n} />
            )}
            <section>
              <h4>{tr('外观与布局')}</h4>
              <div className="setting">
                <span className="flex">
                  <NodeIcon node={n} size={14} />
                  {tr('识别色')}
                </span>
                <input
                  type="color"
                  value={n.color}
                  aria-label={tr('识别色')}
                  disabled={locked(s)}
                  onChange={(e) => updateNode(n.id, { color: e.target.value }, 'color' + n.id)}
                />
              </div>
              {n.kind === 'mixer' && (
                <>
                  <div className="setting">
                    {tr('电平表')}
                    <div className="seg" role="group" aria-label={tr('电平表')}>
                      {[false, true].map((detailed) => {
                        const selected = !!n.detailedMeter === detailed
                        return (
                          <button
                            key={String(detailed)}
                            className={selected ? 'active' : ''}
                            aria-pressed={selected}
                            disabled={locked(s)}
                            onClick={() => {
                              if (selected) return
                              // Keep main input and output jacks fixed while resizing.
                              const x = midX(n) - size({ ...n, detailedMeter: detailed }).w / 2
                              updateNode(n.id, { detailedMeter: detailed, x })
                            }}
                          >
                            {detailed ? tr('详细') : tr('迷你')}
                          </button>
                        )
                      })}
                    </div>
                  </div>
                  <label className="setting">
                    {tr('紧凑横向推子')}
                    <input
                      type="checkbox"
                      disabled={locked(s)}
                      checked={n.compact}
                      onChange={() => updateNode(n.id, { compact: !n.compact })}
                    />
                  </label>
                </>
              )}
              <button disabled={locked(s)} className="full danger" onClick={removeSelected}>
                <Trash2 size={14} />
                {tr('移除节点')}
              </button>
            </section>
          </>
        )
      )}
    </aside>
  )
}
