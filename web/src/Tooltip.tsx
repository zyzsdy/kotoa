// SPDX-License-Identifier: AGPL-3.0-only
import { useId, useLayoutEffect, useRef, useState } from 'react'

export const iconHint = (label: string) => ({ 'aria-label': label, 'data-hint': label })

type Hint = {
  anchor: Element
  label: string
  value?: string
  detail?: string
  point?: { x: number; y: number }
}

// One layer for the entire window, outside the canvas transform, scroll
// containers and dialogs. Delegation also covers disabled buttons and SVG.
export function Tooltip() {
  const id = useId()
  const [hint, setHint] = useState<Hint>()
  const tip = useRef<HTMLDivElement>(null)
  useLayoutEffect(() => {
    let anchor: Element | undefined
    let timer: number | undefined
    let refresh: (() => void) | undefined
    const target = (e: Event) =>
      e.target instanceof Element ? e.target.closest<HTMLElement | SVGElement>('[data-hint]') : null
    const hide = () => {
      if (!anchor) return
      clearTimeout(timer)
      observer.disconnect()
      refresh = undefined
      anchor = undefined
      setHint(undefined)
    }
    const show = (e: Event, immediate = false) => {
      const el = target(e)
      if (!el || !el.dataset.hint) return hide()
      if (anchor === el && (refresh || !immediate)) return
      hide()
      anchor = el
      const point =
        el instanceof SVGElement && e instanceof PointerEvent ? { x: e.clientX, y: e.clientY } : undefined
      const display = () => {
        if (!el.isConnected || !el.dataset.hint) return hide()
        const { hintValue: value, hintDetail: detail } = el.dataset
        setHint({ anchor: el, label: el.dataset.hint, value, detail, point })
        if (refresh) return
        // Only the visible control needs live readouts while editing.
        observer.observe(el, { attributeFilter: ['data-hint', 'data-hint-value', 'data-hint-detail'] })
        observer.observe(document.body, { childList: true, subtree: true })
        refresh = display
      }
      if (immediate || el.dataset.hintValue) display()
      else timer = window.setTimeout(display, 320)
    }
    const observer = new MutationObserver((changes) => {
      if (!anchor?.isConnected) hide()
      else if (changes.some((c) => c.type === 'attributes')) refresh?.()
    })
    const controller = new AbortController()
    const options = { capture: true, signal: controller.signal }
    document.addEventListener(
      'pointerover',
      (e) => {
        if (!e.buttons && e.pointerType !== 'touch') show(e)
      },
      options,
    )
    document.addEventListener(
      'pointerout',
      (e) => {
        if (anchor && !(e.relatedTarget instanceof Node && anchor.contains(e.relatedTarget))) hide()
      },
      options,
    )
    document.addEventListener(
      'pointerdown',
      (e) => {
        if (e.button === 0 && target(e)?.dataset.hintValue) show(e, true)
        else hide()
      },
      options,
    )
    document.addEventListener('pointercancel', hide, options)
    document.addEventListener(
      'focusin',
      (e) => {
        if (target(e)?.matches(':focus-visible')) show(e, true)
        else if (target(e) !== anchor) hide()
      },
      options,
    )
    document.addEventListener(
      'focusout',
      (e) => {
        if (anchor === e.target) hide()
      },
      options,
    )
    document.addEventListener(
      'keydown',
      (e) => {
        if (e.key === 'Escape') hide()
        else if (target(e)?.matches('[role=slider],input[type=range]')) show(e, true)
      },
      options,
    )
    document.addEventListener(
      'wheel',
      (e) => {
        if (target(e)?.matches('[role=slider],.mini-track')) show(e, true)
        else if (e.ctrlKey) hide()
      },
      { ...options, passive: true },
    )
    document.addEventListener('scroll', hide, options)
    window.addEventListener('blur', hide, { signal: controller.signal })
    window.addEventListener('resize', hide, { signal: controller.signal })
    return () => {
      clearTimeout(timer)
      observer.disconnect()
      controller.abort()
    }
  }, [])

  useLayoutEffect(() => {
    const el = tip.current
    if (!hint || !el) return
    const { anchor, point } = hint
    const box = anchor.getBoundingClientRect()
    const x = point?.x ?? box.left + box.width / 2
    const top = (point?.y ?? box.top) - el.offsetHeight - 8
    const bottom = (point?.y ?? box.bottom) + 8
    const clamp = (v: number, max: number) => Math.max(4, Math.min(v, max - 4)) + 'px'
    const menu = anchor.closest('.popover')?.getBoundingClientRect()
    const side =
      menu &&
      (menu.right + 12 + el.offsetWidth < innerWidth
        ? menu.right + 8
        : menu.left - 12 > el.offsetWidth
          ? menu.left - el.offsetWidth - 8
          : undefined)
    el.style.left = clamp(side ?? x - el.offsetWidth / 2, innerWidth - el.offsetWidth)
    el.style.top = clamp(
      side !== undefined ? box.top + (box.height - el.offsetHeight) / 2 : top < 4 ? bottom : top,
      innerHeight - el.offsetHeight,
    )
    anchor.setAttribute('aria-describedby', id)
    return () => anchor.removeAttribute('aria-describedby')
  }, [hint, id])

  return (
    hint && (
      <div className="control-hint" ref={tip} id={id} role="tooltip">
        <div>
          <strong>{hint.label}</strong>
          {hint.value && <code>{hint.value}</code>}
        </div>
        {hint.detail && <small>{hint.detail}</small>}
      </div>
    )
  )
}
