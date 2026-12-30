import { tr } from './i18n'
import { iconHint } from './Tooltip'
// SPDX-License-Identifier: AGPL-3.0-only
import {
  Check,
  Download,
  ExternalLink,
  FolderOpen,
  Mic2,
  Monitor,
  RefreshCw,
  SlidersHorizontal,
  X,
} from 'lucide-react'
import { native, send } from './bridge'
import { AsioSetup, AsioSwitch, useAsioChoice } from './Asio'
import { nameOf, backendNames, isObs, isProcess, isVirtual, virtualDevices, type Backend } from './model'
import { close, confirmAction, edit, locked, useStudio } from './studio'

export function Connections() {
  const s = useStudio()
  const current = s.scene.backend
  const asio = useAsioChoice()
  const asioEnabled = s.scene.asioEnabled !== false
  const installed = { cable: s.cable, banana: s.banana, native: s.driver }
  const capacities = { cable: tr('1 路麦克风'), banana: tr('2 入 / 2 出'), native: tr('4 入 / 4 出') }
  const obsBuses = s.devices.filter((d) => isObs(d.id) && d.listening)
  const change = (mode: Backend) => {
    if (mode === current || locked(s)) return
    const supported = virtualDevices(mode)
    const missing = s.scene.nodes.filter(
      (n) => isVirtual(n.device) && !supported.some((d) => d.id === n.device),
    )
    const run = () =>
      edit((scene) => {
        scene.backend = mode
        for (const n of scene.nodes) {
          if (!isVirtual(n.device) || mode === 'none') continue
          const next = supported.find((d) => d.id === n.device)?.name
          if (next && n.name === n.deviceName) n.name = next
          n.deviceName = next
        }
      })
    if (mode === 'none') {
      if (!missing.length && !s.bananaConnected) return run()
      return confirmAction(
        tr('关闭虚拟音频？'),
        (s.bananaConnected ? tr('Banana 将恢复自身路由，请先在通话应用中静音。') : '') +
          (missing.length
            ? tr('以下节点将保留连线并离线，直到重新绑定或切回原后端。') +
              missing.map((n) => nameOf(n)).join(tr('、'))
            : ''),
        tr('关闭虚拟音频'),
        run,
      )
    }
    if (native || missing.length)
      confirmAction(
        tr('切换到 {0}？', backendNames[mode]),
        (native
          ? current === 'none'
            ? tr('新后端接管的 Windows 端点将断开，虚拟设备需确认连接。')
            : tr('将停止所有外部音频，切换后需逐路确认。')
          : '') +
          (missing.length
            ? tr('以下节点将保留连线并离线，直到重新绑定或切回原后端。') +
              missing.map((n) => nameOf(n)).join(tr('、'))
            : tr('同编号的虚拟设备会改用新后端。')),
        tr('切换后端'),
        run,
      )
    else run()
  }
  return (
    <>
      <h3>
        <SlidersHorizontal size={16} />
        {tr('音频连接')}
        <button
          className="icon"
          {...iconHint(tr('刷新设备与应用'))}
          disabled={!native}
          onClick={() => send('refresh')}
        >
          <RefreshCw size={14} />
        </button>
        <button className="icon" {...iconHint(tr('关闭音频连接'))} onClick={close}>
          <X size={16} />
        </button>
      </h3>
      <h4>{tr('来源')}</h4>
      <p>{tr('在画布选择麦克风或应用，进入「设备绑定」。进程捕获保留应用原声，避免用同一耳机重复监听。')}</p>
      <div className="setting">
        {tr('应用进程')}{' '}
        <code>
          {!native
            ? tr('仅桌面端')
            : s.processCapture
              ? s.devices.filter((d) => isProcess(d.id)).length + tr(' 个可选')
              : tr('系统版本过低')}
        </code>
      </div>
      <hr />
      <h4>
        <SlidersHorizontal size={14} />
        {tr('ASIO 低延迟设备')}
        <small>
          {!asioEnabled
            ? tr('已关闭')
            : s.asio.frames
              ? tr('已连接')
              : s.asio.busy
                ? tr('连接中')
                : tr('未连接')}
        </small>
        <AsioSwitch />
      </h4>
      {asioEnabled && <AsioSetup {...asio} />}
      <hr />
      <h4>
        <Monitor size={14} /> {tr('OBS 音频源')}{' '}
        <small>
          {obsBuses.length
            ? obsBuses.map((d) => d.name).join(tr('、')) + tr(' 已连接')
            : tr('独立输出 · 4 路')}
        </small>
      </h4>
      <p>{tr('安装随附的 x64 插件，在 OBS 添加「Kotoa 音频源」，选择与画布相同的编号。默认使用 OBS 1。')}</p>
      <div className="resource-row">
        <button
          disabled={!native}
          onClick={() =>
            confirmAction(
              tr('安装 OBS 插件？'),
              tr(
                '请先退出 OBS。将为本机标准安装的 OBS 32 或更新版本添加 Kotoa 音频源，位置为 %ProgramData%\\obs-studio\\plugins\\kotoa-audio。已有文件会保留。便携版请使用目录内的手动安装说明。',
              ),
              tr('安装插件'),
              () => send('installObs'),
            )
          }
        >
          <Download size={14} />
          {tr('安装 OBS 插件')}
        </button>
        <button disabled={!native} onClick={() => send('openResource', { id: 'obs' })}>
          <FolderOpen size={14} />
          {tr('打开插件目录')}
        </button>
      </div>
      <hr />
      <h4>
        <Mic2 size={14} />
        {tr('虚拟音频后端')} <small>{tr('随当前场景保存')}</small>
      </h4>
      <button
        className="backend-option"
        aria-pressed={current === 'none'}
        disabled={locked(s)}
        onClick={() => change('none')}
      >
        <span>{current === 'none' && <Check size={13} />}</span>
        <b>{tr('不使用虚拟音频')}</b>
        <small>{tr('OBS 仍可用')}</small>
      </button>
      {(['cable', 'banana', 'native'] as const).map((mode) => (
        <button
          key={mode}
          className="backend-option"
          aria-pressed={mode === current}
          disabled={locked(s)}
          onClick={() => change(mode)}
        >
          <span>{mode === current && <Check size={13} />}</span>
          <b>{backendNames[mode]}</b>
          <small>{capacities[mode]}</small>
          <i
            data-hint={installed[mode] ? tr('已检测到') : tr('未检测到')}
            className={'led ' + (installed[mode] ? '' : 'off')}
          />
        </button>
      ))}
      {current !== 'none' && (
        <div className="notice">
          <b>
            {backendNames[current]} ·{' '}
            {!native
              ? tr('桌面端检测')
              : current === 'banana' && s.bananaConnected
                ? tr('已接管 B1 / B2')
                : installed[current]
                  ? tr('已检测到')
                  : tr('未检测到')}
          </b>
          {current === 'cable' ? (
            <>
              <small>{tr('腾讯会议麦克风选择 CABLE Output。Kotoa 自动发送到 CABLE Input。')}</small>
              {!s.cable && (
                <small>
                  {tr('解压原版安装包，以管理员身份运行 VBCABLE_Setup_x64.exe，安装后重启电脑。')}
                </small>
              )}
              <small>{tr('VB-Audio 捐赠软件 · www.vb-cable.com。欢迎支持作者，专业使用请购买许可。')}</small>
              <div className="resource-row">
                <button disabled={!native} onClick={() => send('openResource', { id: 'cable' })}>
                  <FolderOpen size={13} />
                  {tr('原版安装包')}
                </button>
                <button disabled={!native} onClick={() => send('openResource', { id: 'vbweb' })}>
                  {tr('官网与捐赠')} <ExternalLink size={12} />
                </button>
              </div>
            </>
          ) : current === 'banana' ? (
            <>
              <small>
                {tr(
                  '安装 Banana 后，首次确认虚拟设备时自动连接。在接管期间 B1 / B2 仅接收 Kotoa 混音。退出后恢复 Banana 自身路由。',
                )}
              </small>
              <small>
                {tr('VB-Audio 捐赠软件 · www.voicemeeter.com。欢迎支持作者，专业使用请购买许可。')}
              </small>
              <button
                className="full"
                disabled={!native}
                onClick={() => send('openResource', { id: 'banana' })}
              >
                {tr('从 VB-Audio 官网下载')} <ExternalLink size={12} />
              </button>
            </>
          ) : (
            <small>
              {tr('仅供隔离测试机。需要自行对独立驱动包完成测试签名并安装，日常电脑请使用其他后端。')}
            </small>
          )}
        </div>
      )}
    </>
  )
}
