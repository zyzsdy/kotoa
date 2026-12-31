import { tr } from './i18n'
import { lazy, Suspense, useEffect } from 'react'
import { createRoot } from 'react-dom/client'
import {
  Activity,
  Settings2,
  Minus,
  Square,
  Copy,
  X,
  AlignCenterHorizontal,
  Check,
  ChevronDown,
  CircleAlert,
  LockKeyhole,
  PanelRightOpen,
  Plus,
  Redo2,
  Undo2,
  UnlockKeyhole,
  VolumeX,
} from 'lucide-react'
import '@fontsource-variable/plus-jakarta-sans/index.css'
import '@fontsource-variable/jetbrains-mono/index.css'
import './studio.css'
import './canvas.css'
import './panels.css'
import './live.css'
import './preferences.css'
import './effect-picker.css'
import { iconHint, Tooltip } from './Tooltip'
import { GlobalSettings } from './GlobalSettings'
import { usePreferences } from './preferences'
import { mini, native, send } from './bridge'
import { Canvas } from './Canvas'
import { Logo } from './Controls'
import { Inspector } from './Inspector'
import { nameOf, backendNames, isProcess } from './model'
import { Dialog, Menus } from './Menus'
import {
  canUndo,
  clearSolo,
  close,
  exitHighlight,
  historyStep,
  locked,
  menu,
  notify,
  organize,
  patch,
  read,
  removeSelected,
  select,
  start,
  togglePanic,
  useHealth,
  useStudio,
} from './studio'

const LiveView = lazy(() => import('./Live'))
function Live() {
  return (
    <Suspense fallback={null}>
      <LiveView />
    </Suspense>
  )
}

function EngineHealth() {
  const s = useStudio()
  const h = useHealth()
  const clock = s.asio.frames && s.asio.rate ? `ASIO · ${s.asio.rate / 1000} kHz` : '48 kHz'
  const delay = Math.max(
    0,
    ...s.scene.nodes.filter((n) => n.kind === 'destination').map((n) => s.latency[n.id] || 0),
  )
  return (
    <button
      className={
        'health ' +
        (h.clip || h.cpu >= 95
          ? 'bad'
          : h.drops || h.cpu >= 80 || s.latencyChanged || s.safe || s.asio.error
            ? 'warn'
            : '')
      }
      onClick={(e) => menu({ kind: 'health' }, e.currentTarget)}
      data-hint={tr('引擎诊断与设备 · 路径延迟不含设备缓冲')}
    >
      {native ? <i className="led" /> : <Activity size={14} />}
      <b>{!native ? tr('离线预览') : s.safe ? tr('安全模式') : clock}</b>
      {native && (
        <>
          <span>{delay.toFixed(1)} ms</span>
          <span>CPU {Math.round(h.cpu)}%</span>
          {h.clip ? (
            <b>{tr('削波')}</b>
          ) : s.latencyChanged ? (
            <b>{tr('待对齐')}</b>
          ) : h.drops ? (
            <b>
              {h.drops} {tr('次异常')}
            </b>
          ) : null}
        </>
      )}
    </button>
  )
}
function Header() {
  const s = useStudio()
  return (
    <header
      className="toolbar"
      onPointerDown={(e) => {
        if (
          native &&
          !window.kotoaHost?.dragRegions &&
          e.button === 0 &&
          !(e.target as Element).closest('button')
        )
          send('window', { action: 'drag' })
      }}
    >
      <Logo />
      <button
        className="scene"
        onClick={(e) => menu({ kind: 'scenes' }, e.currentTarget)}
        data-hint={nameOf(s.scene)}
      >
        <i className="led" />
        <span>{nameOf(s.scene)}</span>
        <ChevronDown size={14} />
      </button>
      <div className="seg view-switch">
        <button className={!s.liveView ? 'active' : ''} onClick={() => patch({ liveView: false })}>
          {tr('路由画布')}
        </button>
        <button
          className={s.liveView ? 'active' : ''}
          onClick={() => patch({ liveView: true, trace: '', impact: '' })}
        >
          {tr('直播控台')}
        </button>
        <button
          {...iconHint(tr('弹出置顶悬浮条'))}
          onClick={() => (native ? send('mini') : notify(tr('置顶悬浮条需要 Windows 客户端')))}
        >
          <PanelRightOpen size={15} />
        </button>
      </div>
      <div className="tools">
        {!s.liveView && (
          <>
            <button
              className="primary"
              disabled={locked(s)}
              onClick={(e) => menu({ kind: 'add' }, e.currentTarget)}
              data-hint={tr('添加节点')}
            >
              <Plus size={16} />
              {tr('添加节点')}
            </button>
            <button disabled={locked(s)} onClick={organize} {...iconHint(tr('一键整理'))}>
              <AlignCenterHorizontal size={17} />
            </button>
          </>
        )}
        <button
          aria-pressed={locked(s)}
          className={locked(s) ? 'locked' : ''}
          {...iconHint(locked(s) ? tr('路由已锁定') : tr('锁定路由'))}
          onClick={() =>
            s.liveView
              ? notify(tr('直播控台自动锁定路由，请切回路由画布编辑'))
              : patch({ pinLock: !s.pinLock })
          }
        >
          {locked(s) ? <LockKeyhole size={14} /> : <UnlockKeyhole size={14} />}
        </button>
        {!s.liveView && (
          <div className="undo-pair">
            <button disabled={!canUndo()} onClick={() => historyStep()} {...iconHint(tr('撤销 (Ctrl+Z)'))}>
              <Undo2 size={16} />
            </button>
            <button
              disabled={!canUndo(true)}
              onClick={() => historyStep(true)}
              {...iconHint(tr('重做 (Ctrl+Y)'))}
            >
              <Redo2 size={16} />
            </button>
          </div>
        )}
      </div>
      <span className="spacer" />
      <button
        className="global-trigger icon"
        {...iconHint(tr('全局设置'))}
        onClick={() => patch({ global: 'general', menu: undefined })}
      >
        <Settings2 size={18} />
      </button>
      <button className={'panic ' + (s.panic ? 'engaged' : '')} aria-pressed={s.panic} onClick={togglePanic}>
        <VolumeX size={15} />
        {s.panic ? tr('恢复输出') : tr('紧急总静音')}
      </button>
      {native && (
        <div className="window-buttons">
          <button {...iconHint(tr('最小化'))} onClick={() => send('window', { action: 'minimize' })}>
            <Minus />
          </button>
          <button
            {...iconHint(s.maximized ? tr('还原') : tr('最大化'))}
            onClick={() => send('window', { action: 'maximize' })}
          >
            {s.maximized ? <Copy /> : <Square />}
          </button>
          <button {...iconHint(tr('关闭'))} onClick={() => send('window', { action: 'close' })}>
            <X />
          </button>
        </div>
      )}
    </header>
  )
}
function Footer() {
  const s = useStudio()
  const solos = s.scene.nodes.filter((n) => n.solo)
  const installed = { none: undefined, cable: s.cable, banana: s.banana, native: s.driver }[s.scene.backend]
  const apps = new Set(s.scene.nodes.map((n) => n.device).filter(isProcess))
  const bound = [...apps].filter((id) => id.startsWith('process:')).length
  const obs = new Set(s.scene.nodes.map((n) => n.device).filter((id) => id.startsWith('obs:'))).size
  return (
    <footer>
      <button
        onClick={(e) => menu({ kind: 'connections' }, e.currentTarget)}
        data-hint={tr('音频连接与虚拟后端')}
      >
        {s.scene.backend !== 'none' && <span className={'driver-light ' + (installed ? 'online' : '')} />}
        {backendNames[s.scene.backend]}
        {native && s.scene.backend !== 'none' && !installed ? tr(' · 未检出') : ''}
        <span>{tr('进程绑定 {0}/{1} · OBS {2} 路', bound, apps.size, obs)}</span> <ChevronDown size={13} />
      </button>
      {!!solos.length && (
        <button
          className="solo-clear"
          {...iconHint(tr('取消全部独奏'))}
          data-hint-detail={solos.map(nameOf).join(tr('、'))}
          onClick={clearSolo}
        >
          <strong>
            {tr('独奏')} {solos.length}
          </strong>
          <X size={13} />
        </button>
      )}
      {s.panic && <b className="red">{tr('所有目的地已静音')}</b>}
      <EngineHealth />
    </footer>
  )
}
function App() {
  const s = useStudio()
  useEffect(() => {
    const keyboard = (e: KeyboardEvent) => {
      if (e.isComposing) return
      const current = read()
      if (e.key === 'Escape') {
        if (current.menu || current.dialog) close()
        else if (current.global) patch({ global: undefined })
        else if (current.trace || current.impact) exitHighlight()
        else select([])
        return
      }
      if (
        current.global ||
        current.menu?.kind === 'plugins' ||
        current.dialog ||
        (e.target as Element)?.matches('input:not([type=range]),select,textarea,[contenteditable]')
      )
        return
      const key = e.key.toLowerCase()
      if (e.ctrlKey && (key === 'z' || key === 'y')) {
        e.preventDefault()
        historyStep(key === 'y' || e.shiftKey)
      }
      if (
        !current.liveView &&
        !(e.target instanceof HTMLInputElement) &&
        (e.key === 'Delete' || e.key === 'Backspace')
      ) {
        e.preventDefault()
        removeSelected()
      }
    }
    window.addEventListener('keydown', keyboard)
    return () => window.removeEventListener('keydown', keyboard)
  }, [])
  return (
    <div className="app" onContextMenu={(e) => e.preventDefault()}>
      <Header />
      <main>
        {s.liveView ? (
          <Live />
        ) : (
          <>
            <Canvas />
            <Inspector />
          </>
        )}
      </main>
      <Footer />
      <Menus />
      {s.global && <GlobalSettings />}
      <Dialog />
      {s.toast && (
        <div className={'toast ' + (s.toast.error ? 'error' : '')} role="status">
          {s.toast.error ? <CircleAlert size={16} /> : <Check size={16} />} {s.toast.text}
          {s.toast.undo && <button onClick={() => historyStep()}>{tr('撤销 Ctrl+Z')}</button>}
        </div>
      )}
    </div>
  )
}
function Workspace() {
  usePreferences()
  return (
    <>
      {mini ? <Live /> : <App />}
      <Tooltip />
    </>
  )
}
start()
createRoot(document.getElementById('root')!).render(<Workspace />)
