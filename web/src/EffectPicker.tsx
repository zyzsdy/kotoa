// SPDX-License-Identifier: AGPL-3.0-only
import { useLayoutEffect, useMemo, useRef, useState } from 'react'
import {
  Check,
  ChevronDown,
  ChevronRight,
  Factory,
  Folder,
  FolderOpen,
  Folders,
  List,
  ListFilter,
  ListTree,
  MessageSquareText,
  Search,
  Settings2,
  Star,
  X,
} from 'lucide-react'
import { native } from './bridge'
import {
  annotate,
  categoryOf,
  effectChoices,
  groupEffects,
  libraryKey,
  readLibrary,
  type Annotation,
  type EffectFolder,
  type FormatFilter,
  type Grouping,
  type Library,
} from './effects'
import { hostText, tr } from './i18n'
import { formatOf, nameOf, nodeOf, supportsChannels, type Effect } from './model'
import { addEffect, locked, notify, patch, useStudio } from './studio'
import { iconHint } from './Tooltip'

function GroupMenu({ group, change }: { group: Grouping; change: (group: Grouping) => void }) {
  const [open, setOpen] = useState(false)
  const trigger = useRef<HTMLButtonElement>(null)
  const menu = useRef<HTMLDivElement>(null)
  const modes = [
    ['list', List, tr('列表')],
    ['vendor', Factory, tr('按厂商分组')],
    ['category', Folders, tr('按分类分组')],
  ] as const
  const dismiss = () => {
    setOpen(false)
    trigger.current?.focus()
  }
  useLayoutEffect(() => {
    if (open) menu.current?.querySelector<HTMLButtonElement>('[aria-checked=true]')?.focus()
  }, [open])
  return (
    <div
      className="effect-group"
      onBlur={(e) => {
        if (!e.currentTarget.contains(e.relatedTarget)) setOpen(false)
      }}
    >
      <button
        className="icon"
        ref={trigger}
        {...iconHint(tr('插件分组'))}
        data-hint-detail={modes.find(([mode]) => mode === group)?.[2]}
        aria-haspopup="menu"
        aria-expanded={open}
        onClick={() => setOpen(!open)}
        onKeyDown={(e) => {
          if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
            e.preventDefault()
            setOpen(true)
          }
        }}
      >
        {group === 'list' ? <List size={17} /> : <ListTree size={17} />}
        <ChevronDown size={11} />
      </button>
      {open && (
        <div
          className="effect-group-options"
          ref={menu}
          role="menu"
          aria-label={tr('插件分组')}
          onKeyDown={(e) => {
            if (e.key === 'Tab') return
            e.stopPropagation()
            if (e.key === 'Escape') return dismiss()
            const choices = Array.from(e.currentTarget.querySelectorAll('button'))
            const i = choices.indexOf(e.target as HTMLButtonElement)
            const next: Record<string, number> = {
              ArrowDown: (i + 1) % choices.length,
              ArrowUp: (i + choices.length - 1) % choices.length,
              Home: 0,
              End: choices.length - 1,
            }
            if (Object.hasOwn(next, e.key)) {
              e.preventDefault()
              choices[next[e.key]].focus()
            }
          }}
        >
          {modes.map(([mode, Icon, label]) => (
            <button
              className="menu-row"
              role="menuitemradio"
              tabIndex={-1}
              aria-checked={group === mode}
              key={mode}
              onClick={() => {
                change(mode)
                dismiss()
              }}
            >
              <Icon />
              <span>{label}</span>
              <Check />
            </button>
          ))}
        </div>
      )}
    </div>
  )
}

function getLibrary() {
  try {
    return readLibrary(localStorage.getItem(libraryKey))
  } catch {
    return null
  }
}

export function EffectPicker({ node, replace }: { node: string; replace?: string }) {
  const s = useStudio()
  const [saved, setSaved] = useState(getLibrary)
  const library = saved ?? readLibrary(null)
  const [onlySide, setOnlySide] = useState(false)
  const [onlyStars, setOnlyStars] = useState(false)
  const [query, setQuery] = useState('')
  const [filter, setFilter] = useState<FormatFilter>('auto')
  const [open, setOpen] = useState(new Set<string>())
  const [collapsed, setCollapsed] = useState(new Set<string>())
  const catalog = useRef<HTMLDivElement>(null)
  const channels = nodeOf(s.scene, node).channels
  const format = s.vst2Enabled ? filter : 'auto'
  const tree = useMemo(() => {
    const list = effectChoices(s.catalog, channels, format, query, onlySide, library.marks, onlyStars)
    return groupEffects(list, library.group)
  }, [s.catalog, channels, format, query, onlySide, library, onlyStars])
  const filtering = !!query.trim() || onlySide || onlyStars
  useLayoutEffect(() => {
    if (catalog.current) catalog.current.scrollTop = 0
    setCollapsed(new Set())
  }, [format, onlyStars, onlySide, query, library.group])
  const save = (next: Library) => {
    if (!saved) {
      notify(tr('无法读取插件星标和备注，已保留原数据'), true)
      return false
    }
    try {
      localStorage.setItem(libraryKey, JSON.stringify(next))
      setSaved(next)
      return true
    } catch {
      notify(tr('无法保存插件星标和备注，请检查剩余存储空间'), true)
      return false
    }
  }
  const toggle = (key: string) => {
    const next = new Set(filtering ? collapsed : open)
    if (!next.delete(key)) next.add(key)
    if (filtering) setCollapsed(next)
    else setOpen(next)
  }
  const content = (folder: EffectFolder): React.ReactNode => (
    <>
      {folder.folders.map((child) => {
        const expanded = filtering ? !collapsed.has(child.key) : open.has(child.key)
        const Icon = expanded ? FolderOpen : Folder
        return (
          <div className="effect-directory" key={child.key}>
            <button
              className="menu-row effect-folder"
              aria-expanded={expanded}
              onClick={() => toggle(child.key)}
              data-hint={child.name}
            >
              <ChevronRight />
              <Icon />
              <span>{child.name}</span>
              <small aria-hidden="true">{child.count}</small>
            </button>
            {expanded && (
              <div className="effect-children" role="group" aria-label={child.name}>
                {content(child)}
              </div>
            )}
          </div>
        )
      })}
      {folder.effects.map((effect) => (
        <EffectRow
          key={effect.type}
          effect={effect}
          mark={library.marks[effect.type]}
          update={(changes) => save(annotate(library, effect.type, changes))}
          disabled={locked(s)}
          incompatible={
            supportsChannels(effect, channels) ? '' : channels === 1 ? tr('仅支持立体声') : tr('仅支持单声道')
          }
          insert={() => addEffect(node, effect, replace)}
        />
      ))}
    </>
  )
  const guide = native && !s.safe && !s.scanning && !s.catalog.length
  const status = !native
    ? tr('浏览器预览不加载原生插件')
    : s.safe
      ? tr('安全模式已停用第三方插件')
      : s.scanning
        ? hostText(s.scanning)
        : guide
          ? s.scanned
            ? tr('未找到外部插件，请检查扫描目录。')
            : tr('首次使用外部插件？请先在设置中扫描。')
          : tr('显示 {0} 个效果器', tree.count)
  return (
    <>
      <div className="effect-heading">
        <h3>{replace ? tr('替换插件') : tr('添加效果器')}</h3>
        <button
          className="icon filter-star"
          aria-pressed={onlyStars}
          {...iconHint(tr('仅星标'))}
          onClick={() => setOnlyStars(!onlyStars)}
        >
          <Star size={16} fill={onlyStars ? 'currentColor' : 'none'} />
        </button>
        <button
          className="icon filter-side"
          aria-pressed={onlySide}
          {...iconHint(tr('仅侧链'))}
          onClick={() => setOnlySide(!onlySide)}
        >
          <ListFilter size={17} />
        </button>
        <GroupMenu
          group={library.group}
          change={(group) => {
            if (save({ ...library, group })) setOpen(new Set())
          }}
        />
      </div>
      {s.vst2Enabled && (
        <div className="seg fluid" role="group" aria-label={tr('插件格式')}>
          {(['auto', 'VST3', 'VST2'] as const).map((mode) => (
            <button
              key={mode}
              className={format === mode ? 'active' : ''}
              aria-pressed={format === mode}
              onClick={() => setFilter(mode)}
            >
              {mode === 'auto' ? tr('优先 VST3') : mode}
            </button>
          ))}
        </div>
      )}
      <label className="search">
        <Search size={15} />
        <input
          autoFocus
          value={query}
          aria-label={tr('搜索插件')}
          placeholder={tr('名称、厂商、分类、格式或备注')}
          onChange={(e) => setQuery(e.target.value)}
        />
        {query && (
          <button
            className="icon"
            {...iconHint(tr('清除搜索'))}
            onClick={(e) => {
              setQuery('')
              e.currentTarget.parentElement?.querySelector('input')?.focus()
            }}
          >
            <X size={14} />
          </button>
        )}
      </label>
      {!saved && (
        <p role="alert" className="red">
          {tr('无法读取插件星标和备注，已保留原数据')}
        </p>
      )}
      <div className="catalog" ref={catalog} data-stock-only={!s.catalog.length}>
        {content(tree)}
        {!tree.count && (
          <p className="no-effects">
            {onlyStars && !Object.values(library.marks).some((m) => m.starred)
              ? tr('点击插件旁的星形图标，即可将它加入星标。')
              : tr('没有匹配的效果器。')}
          </p>
        )}
      </div>
      <div className="effect-footer">
        <small data-hint={s.scanning ? status : undefined}>{status}</small>
        <button
          className={guide ? 'effect-scan-link' : 'icon effect-scan-link'}
          {...iconHint(tr('打开 VST 插件设置'))}
          onClick={() => patch({ menu: undefined, global: 'plugins' })}
        >
          <Settings2 size={16} />
          {guide && tr('前往设置')}
        </button>
      </div>
    </>
  )
}

type RowProps = {
  effect: Effect
  mark?: Annotation
  update: (changes: Partial<Annotation>) => boolean
  disabled: boolean
  incompatible: string
  insert: () => void
}

function EffectRow({ effect, mark, update, disabled, incompatible, insert }: RowProps) {
  const [draft, setDraft] = useState<string>()
  const note = mark?.note ?? ''
  const starred = !!mark?.starred
  const edit = useRef<HTMLButtonElement>(null)
  const input = useRef<HTMLInputElement>(null)
  const name = nameOf(effect)
  const info = incompatible || [effect.vendor, categoryOf(effect)].filter(Boolean).join(' · ')
  const finish = (save: boolean, focus = true) => {
    if (draft === undefined) return
    if (save && draft.trim() !== note && !update({ note: draft })) return
    setDraft(undefined)
    if (focus) edit.current?.focus()
  }
  useLayoutEffect(() => {
    if (!input.current) return
    input.current.focus({ preventScroll: true })
    input.current.select()
    input.current.closest('.effect-line')?.scrollIntoView({ block: 'nearest' })
  }, [draft !== undefined])
  return (
    <div
      className="effect-line"
      data-effect={effect.type}
      onBlur={(e) => {
        if (!e.currentTarget.contains(e.relatedTarget) || e.relatedTarget?.matches('.effect-star'))
          finish(true, false)
      }}
      onKeyDown={(e) => {
        if (draft !== undefined && e.key === 'Escape' && !e.nativeEvent.isComposing) {
          e.stopPropagation()
          finish(false)
        }
      }}
    >
      <button
        className="icon effect-star"
        {...iconHint(starred ? tr('取消星标') : tr('添加星标'))}
        aria-pressed={starred}
        onClick={() => update({ starred: !starred })}
      >
        <Star size={15} fill={starred ? 'currentColor' : 'none'} />
      </button>
      {draft === undefined ? (
        <button
          className="menu-row effect-choice"
          disabled={disabled || !!incompatible}
          onClick={insert}
          data-hint={name}
          data-hint-detail={[info, note].filter(Boolean).join('\n')}
        >
          <span>
            <b>{name}</b>
            <small>
              {note && !incompatible && <span className="effect-note">{note}</span>}
              {note && !incompatible && info && ' · '}
              {info}
            </small>
          </span>
          {!!effect.buses.length && <em>SC</em>}
          <small>{formatOf(effect)}</small>
        </button>
      ) : (
        <form
          className="effect-note-editor"
          onSubmit={(e) => {
            e.preventDefault()
            finish(true)
          }}
        >
          <label>
            <b>{name}</b>
            <input
              ref={input}
              value={draft}
              aria-label={tr('插件备注')}
              placeholder={tr('输入备注，可用于搜索')}
              onChange={(e) => setDraft(e.currentTarget.value)}
            />
          </label>
          <button type="submit" className="icon" {...iconHint(tr('保存备注'))}>
            <Check size={16} />
          </button>
        </form>
      )}
      <button
        ref={edit}
        className="icon effect-edit"
        {...iconHint(draft !== undefined ? tr('取消') : note ? tr('编辑备注') : tr('添加备注'))}
        data-hint-detail={draft === undefined && note ? note : undefined}
        aria-expanded={draft !== undefined}
        onClick={() => (draft === undefined ? setDraft(note) : finish(false))}
      >
        {draft === undefined ? <MessageSquareText size={15} /> : <X size={15} />}
      </button>
    </div>
  )
}
