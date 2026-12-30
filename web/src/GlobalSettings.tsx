// SPDX-License-Identifier: AGPL-3.0-only
import { lazy, Suspense, useEffect, useRef } from 'react'
import {
  AppWindow,
  Keyboard,
  Info,
  FolderOpen,
  Plus,
  Plug,
  Moon,
  Sun,
  Monitor,
  X,
  RotateCcw,
  RefreshCw,
  ExternalLink,
  Trash2,
} from 'lucide-react'
import { native, send } from './bridge'
import { hostText, tr } from './i18n'
import { iconHint } from './Tooltip'
import { setPreference, usePreferences, type Language } from './preferences'
import { patch, useStudio, notify } from './studio'
import './shortcuts.css'

const ShortcutSettings = lazy(() => import('./ShortcutSettings'))

function General() {
  const s = useStudio()
  const prefs = usePreferences()
  function change(key: 'theme' | 'language', value: Parameters<typeof setPreference>[1]) {
    try {
      setPreference(key, value)
    } catch {
      notify(tr('无法保存显示设置'), true)
    }
  }
  return (
    <>
      <h3>{tr('外观与语言')}</h3>
      <div className="preference">
        <strong>{tr('主题')}</strong>
        <div className="seg">
          {(
            [
              ['system', Monitor, tr('跟随系统')],
              ['light', Sun, tr('浅色')],
              ['dark', Moon, tr('深色')],
            ] as const
          ).map(([theme, Icon, label]) => (
            <button
              key={theme}
              aria-pressed={prefs.theme === theme}
              className={prefs.theme === theme ? 'active' : ''}
              onClick={() => change('theme', theme)}
            >
              <Icon size={14} />
              {label}
            </button>
          ))}
        </div>
      </div>
      <label className="preference">
        <strong>{tr('显示语言')}</strong>
        <select value={prefs.language} onChange={(e) => change('language', e.target.value as Language)}>
          <option value="system">{tr('跟随系统')}</option>
          <option value="zh" lang="zh-CN">
            简体中文
          </option>
          <option value="en" lang="en">
            English
          </option>
          <option value="ja" lang="ja">
            日本語
          </option>
        </select>
      </label>
      <hr />
      <h3>{tr('本机用户目录')}</h3>
      <p>{tr('保存场景、插件状态、扫描目录和显示设置。更换目录后需重新启动 Kotoa。')}</p>
      {native ? (
        <>
          {s.profileFallback && (
            <p role="alert" className="red">
              {tr('所选用户目录不可用，已打开默认目录并暂停自动连接')}
            </p>
          )}
          <div className="path-row">
            <FolderOpen size={16} />
            <code>{s.profile}</code>
          </div>
          <div className="pref-actions">
            <button disabled={!!s.scanning} onClick={() => send('pickProfile')}>
              {tr('选择目录…')}
            </button>
            <button
              disabled={!!s.scanning || (!s.profileFallback && s.profile === s.defaultProfile)}
              onClick={() => send('pickProfile', { reset: true })}
            >
              <RotateCcw size={14} />
              {tr('恢复默认')}
            </button>
          </div>
        </>
      ) : (
        <p>{tr('目录设置需要 Windows 客户端。')}</p>
      )}
    </>
  )
}
function Plugins() {
  const s = useStudio()
  const disabled = !native || !!s.scanning
  const vst2 = s.catalog.filter((e) => e.format === 'VST2').length
  return (
    <>
      <div className="preference legacy-vst">
        <div>
          <strong id="vst2-title">{tr('启用 VST2 插件')}</strong>
          <p id="vst2-help">{tr('关闭后只扫描和加载 VST3。场景中的 VST2 将旁通，设置和连线会保留。')}</p>
        </div>
        <button
          className="vst2-switch"
          role="switch"
          aria-labelledby="vst2-title"
          aria-describedby="vst2-help"
          aria-checked={s.vst2Enabled}
          disabled={disabled}
          onClick={() => send('setVst2Enabled', { value: !s.vst2Enabled })}
        >
          <span />
        </button>
      </div>
      <div className="folder-intro">
        <h3>{s.vst2Enabled ? tr('VST2 / VST3 扫描目录') : tr('VST3 扫描目录')}</h3>
        <p>
          {s.vst2Enabled
            ? tr(
                '递归查找 64 位效果器（.dll 和 .vst3）。请只添加可信目录，修改后重新扫描。同厂商同名插件优先使用 VST3。',
              )
            : tr('在以下目录及子目录中查找 64 位 .vst3 效果器。请只添加可信目录，修改后重新扫描。')}
        </p>
      </div>
      <div className="path-list">
        {s.folders.map((path, index) => (
          <div className="path-row" key={path}>
            <FolderOpen size={16} />
            <code>{path}</code>
            <button
              disabled={disabled}
              className="icon remove"
              data-hint={tr('移除目录')}
              aria-label={tr('移除目录 {0}', path)}
              onClick={() => send('removeFolder', { index })}
            >
              <Trash2 size={15} />
            </button>
          </div>
        ))}
        {!s.folders.length && <p>{native ? tr('尚未添加目录') : tr('目录设置需要 Windows 客户端。')}</p>}
      </div>
      <div className="pref-actions">
        <button disabled={disabled} onClick={() => send('addFolder')}>
          <Plus size={15} />
          {tr('添加目录…')}
        </button>
        <button disabled={disabled} onClick={() => send('resetFolders')}>
          <RotateCcw size={14} />
          {tr('恢复默认')}
        </button>
      </div>
      <div className="scan-info">
        <small role="status">
          {s.safe
            ? tr('安全模式已停用第三方插件扫描')
            : s.scanning
              ? hostText(s.scanning)
              : !s.scanned && !s.catalog.length
                ? tr('确认目录后，开始首次扫描。')
                : s.vst2Enabled
                  ? tr('VST3 {0} 个 · VST2 {1} 个 · 跳过 {2} 个', s.catalog.length - vst2, vst2, s.failures)
                  : tr('VST3 {0} 个 · 跳过 {1} 个', s.catalog.length, s.failures)}
        </small>
        <button
          disabled={disabled || s.safe || !s.folders.length}
          className="primary"
          onClick={() => send('scan')}
        >
          <RefreshCw size={14} />
          {s.scanning ? tr('扫描中…') : s.scanned ? tr('重新扫描') : tr('开始扫描')}
        </button>
      </div>
      {!s.scanning && !!s.skipped.length && (
        <details className="scan-skipped">
          <summary>{tr('查看跳过的插件及原因')}</summary>
          <ul>
            {s.skipped.map(({ path, reason }) => (
              <li key={path}>
                <code>{path}</code>
                <span>{hostText(reason)}</span>
              </li>
            ))}
          </ul>
        </details>
      )}
    </>
  )
}
function About() {
  const { update } = useStudio()
  const status = update?.status
  const label =
    update?.status === 'available'
      ? tr('发现新版本 {0}', update.tag)
      : status === 'current'
        ? tr('已是最新版本')
        : status === 'unpublished'
          ? tr('暂无公开的正式版本')
          : status === 'invalid'
            ? tr('无法识别 GitHub 返回的版本标签')
            : status === 'failed'
              ? tr('检查失败，请检查网络连接后重试')
              : ''
  return (
    <div className="about">
      <img src="./mark.svg" width={82} height={82} alt="" />
      <h2>Kotoa</h2>
      <code>v{import.meta.env.KOTOA_VERSION}</code>
      <button
        disabled={!native || status === 'checking'}
        className="primary"
        onClick={() => {
          patch({ update: { status: 'checking', tag: '' } })
          send('checkUpdate')
        }}
      >
        <RefreshCw size={14} />
        {status === 'checking' ? tr('正在检查…') : tr('检查更新')}
      </button>
      <p role="status">{native ? label : tr('请在 Windows 客户端中检查更新。')}</p>
      {status === 'available' && (
        <button onClick={() => send('openResource', { id: 'releases' })}>
          {tr('查看发布页')}
          <ExternalLink size={13} />
        </button>
      )}
      <div className="credits">
        <strong>Authored by Zyzsdy</strong>
        <div>
          <button disabled={!native} onClick={() => send('openResource', { id: 'license' })}>
            {tr('开源协议 AGPLv3')}
          </button>
          ·
          <button
            onClick={() =>
              patch({
                menu: undefined,
                dialog: {
                  kind: 'confirm',
                  title: tr('开源致谢'),
                  body: tr(
                    '感谢 JUCE、FST、React、Vite、TypeScript、Lucide、Plus Jakarta Sans、JetBrains Mono、OBS Studio、ASIO SDK 和 VST3 SDK 等开源项目。',
                  ),
                  button: tr('查看完整声明'),
                  run: () => send('openResource', { id: 'credits' }),
                },
              })
            }
          >
            {tr('开源致谢')}
          </button>
        </div>
      </div>
    </div>
  )
}
export function GlobalSettings() {
  const s = useStudio()
  const box = useRef<HTMLDivElement>(null)
  const dismiss = () => patch({ global: undefined })
  useEffect(() => {
    const before = document.activeElement as HTMLElement
    box.current?.querySelector<HTMLButtonElement>('nav .active')?.focus()
    return () => before?.focus()
  }, [])
  return (
    <div
      className="shade preferences-shade"
      onPointerDown={(e) => {
        if (e.target === e.currentTarget) dismiss()
      }}
    >
      <div
        role="dialog"
        aria-label={tr('全局设置')}
        aria-modal="true"
        className={'preferences' + (s.global === 'shortcuts' ? ' hk-settings' : '')}
        ref={box}
        onKeyDown={(e) => {
          if (e.key !== 'Tab') return
          const all = box.current!.querySelectorAll<HTMLElement>(
            'button:not(:disabled),select:not(:disabled),input:not(:disabled),summary',
          )
          const first = all[0],
            last = all[all.length - 1]
          if (e.shiftKey && e.target === first) {
            e.preventDefault()
            last.focus()
          }
          if (!e.shiftKey && e.target === last) {
            e.preventDefault()
            first.focus()
          }
        }}
      >
        <nav>
          <h2>{tr('全局设置')}</h2>
          {(
            [
              ['general', AppWindow, tr('常规')],
              ['shortcuts', Keyboard, tr('快捷键')],
              ['plugins', Plug, tr('VST 插件')],
              ['about', Info, tr('关于与更新')],
            ] as const
          ).map(([key, Icon, label]) => (
            <button
              key={key}
              data-section={key}
              className={s.global === key ? 'active' : ''}
              aria-pressed={s.global === key}
              onClick={() => patch({ global: key })}
            >
              <Icon size={16} />
              {label}
            </button>
          ))}
        </nav>
        <div className="pref-body">
          {s.global === 'general' ? (
            <General />
          ) : s.global === 'plugins' ? (
            <Plugins />
          ) : s.global === 'shortcuts' ? (
            <Suspense fallback={<p>{tr('快捷键')}…</p>}>
              <ShortcutSettings key={s.scene.id} />
            </Suspense>
          ) : (
            <About />
          )}
        </div>
        <button {...iconHint(tr('关闭设置'))} className="icon close-settings" onClick={dismiss}>
          <X size={18} />
        </button>
      </div>
    </div>
  )
}
