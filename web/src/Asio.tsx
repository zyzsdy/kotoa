// SPDX-License-Identifier: AGPL-3.0-only
import { AudioLines, RefreshCw, SlidersHorizontal, Square } from 'lucide-react'
import { useState } from 'react'
import { native, send } from './bridge'
import { hostText, tr } from './i18n'
import { asioDriver } from './model'
import { confirmAction, edit, locked, useStudio } from './studio'

const ms = (rate?: number, frames?: number) =>
  frames === undefined || !rate ? '—' : ((frames * 1000) / rate).toFixed(2) + ' ms'
const hz = (rate: number) => rate / 1000 + ' kHz'
const commonBuffers = new Set([
  16, 32, 48, 64, 96, 128, 192, 240, 256, 384, 480, 512, 768, 960, 1024, 1536, 2048,
])

function bufferOptions(sizes: number[], rate?: number) {
  const option = (n: number) => (
    <option key={n} value={n}>
      {tr('{0} 帧', n)} · {ms(rate, n)}
    </option>
  )
  if (sizes.length <= 24) return sizes.map(option)
  const common = sizes.filter((n) => commonBuffers.has(n))
  if (!common.length) return sizes.map(option)
  return (
    <>
      <optgroup label={tr('常用缓冲')}>{common.map(option)}</optgroup>
      <optgroup label={tr('其他缓冲')}>{sizes.filter((n) => !commonBuffers.has(n)).map(option)}</optgroup>
    </>
  )
}

export function AsioStats() {
  const { asio } = useStudio()
  if (!asio.frames) return null
  return (
    <div className="asio-stats">
      <strong>{asio.drivers.find((d) => d.id === asio.driver)?.name}</strong>
      {asio.rate && (
        <div className="setting">
          {tr('硬件采样率')}
          <code>{hz(asio.rate)}</code>
        </div>
      )}
      <div className="setting">
        {tr('缓冲周期')}
        <code>
          {tr('{0} 帧', asio.frames)} · {ms(asio.rate, asio.frames)}
        </code>
      </div>
      <div className="setting">
        {tr('驱动报告 · 输入 / 输出')}
        <code>
          {ms(asio.rate, asio.inputLatency)} / {ms(asio.rate, asio.outputLatency)}
        </code>
      </div>
      {asio.inputSrcMs !== undefined && asio.outputSrcMs !== undefined && (
        <div className="setting">
          {tr('重采样 · 输入 / 输出')}
          <code>
            {asio.inputSrcMs.toFixed(2)} ms / {asio.outputSrcMs.toFixed(2)} ms
          </code>
        </div>
      )}
      <div className="setting">
        {tr('ASIO 过载')}
        <code>{asio.xruns ?? 0}</code>
      </div>
      <button className="full" onClick={() => send('holdAsio')}>
        <Square size={12} />
        {tr('停止全部 ASIO 通道')}
      </button>
    </div>
  )
}

export function useAsioChoice() {
  const { asio, scene } = useStudio()
  const [chosen, choose] = useState('')
  const linked = scene.nodes.map((n) => asioDriver(n.device)).find(Boolean)
  const id = [asio.frames ? asio.driver : undefined, chosen, asio.driver, linked].find((id) =>
    asio.drivers.some((d) => d.id === id),
  )
  return { id: scene.asioEnabled === false ? undefined : id || asio.drivers[0]?.id, choose }
}

export function AsioSwitch() {
  const s = useStudio()
  const enabled = s.scene.asioEnabled !== false
  const toggle = () =>
    edit((scene) => {
      scene.asioEnabled = !enabled
    })
  return (
    <button
      className="audio-switch"
      role="switch"
      aria-label={tr('启用 ASIO')}
      aria-checked={enabled}
      disabled={locked(s)}
      onClick={() => {
        if (enabled && (s.asio.frames || s.asio.busy))
          confirmAction(
            tr('关闭 ASIO？'),
            tr('将停止所有 ASIO 通道。保留绑定和连线，重新启用后需确认连接。'),
            tr('关闭 ASIO'),
            toggle,
          )
        else toggle()
      }}
    >
      <span />
    </button>
  )
}

export function AsioSetup({ id, choose }: { id?: string; choose?: (id: string) => void }) {
  const s = useStudio()
  const { asio } = s
  const driver = asio.drivers.find((d) => d.id === id)
  const disabled = !!asio.frames || asio.busy
  const size = s.scene.asioBuffer ?? 0
  const rate = s.scene.asioRate ?? 0
  const active = id === asio.driver
  const unsupported = !!size && driver?.buffers && !driver.buffers.includes(size)
  if (s.scene.asioEnabled === false)
    return choose ? (
      <div className="setting">
        {tr('启用 ASIO')}
        <AsioSwitch />
      </div>
    ) : null
  if (!driver) return <p>{!native ? tr('仅桌面端') : tr('未找到 ASIO 驱动')}</p>
  const bound = new Set(s.scene.nodes.map((node) => node.device).filter((key) => asioDriver(key) === id))
  const group = s.devices.filter((d) => bound.has(d.id) && d.name && d.state !== 'offline')
  const connectTogether = () => {
    const list = group.map((d) => (d.kind === 'source' ? tr('来源') : tr('目的地')) + ' · ' + d.name)
    confirmAction(
      tr('同时连接 ASIO 通道？'),
      [tr('请核对采集和发声通道。连接时会重新打开此驱动，当前声音可能短暂停顿。'), ...list].join('\n'),
      tr('确认连接'),
      () => send('resumeAsio', { sceneId: s.scene.id, ids: group.map((d) => d.id) }),
    )
  }
  return (
    <div className="asio-setup">
      {choose && (
        <select
          aria-label={tr('ASIO 驱动')}
          value={driver.id}
          disabled={disabled}
          onChange={(e) => choose(e.target.value)}
        >
          {asio.drivers.map((d) => (
            <option key={d.id} value={d.id}>
              {d.name}
            </option>
          ))}
        </select>
      )}
      <div className="resource-row">
        <button disabled={disabled} onClick={() => send('inspectAsio', { id })}>
          {driver.buffers ? <RefreshCw size={13} /> : <AudioLines size={13} />}
          {active && asio.busy ? tr('读取中') : driver.buffers ? tr('刷新通道') : tr('读取通道')}
        </button>
        <button disabled={disabled} onClick={() => send('asioPanel', { id })}>
          <SlidersHorizontal size={13} />
          {tr('驱动面板')}
        </button>
      </div>
      {(active || !asio.driver) && asio.error && (
        <div className="notice aux-note" role="alert">
          {hostText(asio.error)}
        </div>
      )}
      {asio.frames ? (
        <AsioStats />
      ) : (
        driver.buffers && (
          <>
            <label className="asio-rate">
              {tr('硬件采样率')}
              <select
                disabled={disabled || locked(s)}
                value={rate}
                onChange={(e) => {
                  const sampleRate = Number(e.target.value)
                  edit((scene) => {
                    scene.asioRate = sampleRate
                  })
                }}
              >
                <option value={0}>
                  {tr('跟随硬件')}
                  {driver.rate ? ' · ' + hz(driver.rate) : ''}
                </option>
                {!!rate && !driver.rates?.includes(rate) && (
                  <option value={rate}>
                    {hz(rate)} · {tr('不可用')}
                  </option>
                )}
                {driver.rates?.map((r) => (
                  <option key={r} value={r}>
                    {hz(r)}
                  </option>
                ))}
              </select>
            </label>
            <label className="asio-buffer">
              {tr('场景缓冲')}
              <select
                disabled={disabled || locked(s)}
                value={size}
                onChange={(e) => {
                  const frames = Number(e.target.value)
                  edit((scene) => {
                    scene.asioBuffer = frames
                  })
                }}
              >
                <option value={0}>
                  {tr('驱动首选 · {0} 帧', driver.preferred ?? '—')}
                  {driver.preferred && !driver.buffers.includes(driver.preferred) ? ' · ' + tr('不可用') : ''}
                </option>
                {unsupported && <option value={size}>{tr('{0} 帧（不可用）', size)}</option>}
                {bufferOptions(driver.buffers, rate || driver.rate)}
              </select>
            </label>
          </>
        )
      )}
      <small>
        {asio.frames
          ? tr('更改驱动、采样率或缓冲前，请先停止所有 ASIO 通道。')
          : rate
            ? tr('连接时将请求硬件切换到 {0}。驱动可能独占设备。', hz(rate))
            : tr('一次使用一个驱动，可能独占设备。48 kHz 可免去设备端重采样。')}
      </small>
      {(!asio.frames || active) &&
        group.length > 1 &&
        group.length === bound.size &&
        group.some((d) => !d.active) && (
          <button className="full" disabled={asio.busy} onClick={connectTogether}>
            <AudioLines size={14} />
            {tr('同时连接 {0} 路', group.length)}
          </button>
        )}
    </div>
  )
}
