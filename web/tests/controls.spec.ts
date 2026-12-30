// SPDX-License-Identifier: AGPL-3.0-only
import { expect, test, type Page } from '@playwright/test'

const node = (page: Page, id: string) => page.locator('[data-node="' + id + '"]')
const slot = (page: Page, id: string) => page.locator('[data-slot="' + id + '"] .slot-label')
const number = (page: Page, key: string) => page.locator('[data-param="' + key + '"] input[type=number]')
const panel = (page: Page) => page.locator('.popover.settings')
const close = (page: Page) => page.locator('.effect-title .icon').click()

test.beforeEach(async ({ page }) => {
  await page.goto('/')
  await expect(page.locator('.node')).toHaveCount(11)
})

test('pan and width follow vertical drag and wheel direction without moving the canvas', async ({
  page: p,
}) => {
  const music = node(p, 'music')
  const transform = () => p.locator('.world').evaluate((el) => getComputedStyle(el).transform)
  const start = await transform()
  for (const control of ['pan', 'width']) {
    const knob = music.locator('[data-dial=' + control + ']')
    await knob.hover()
    await expect(knob).toHaveCSS('cursor', 'ns-resize')
    const hint = p.getByRole('tooltip')
    await expect(hint).toContainText(control === 'pan' ? '声相' : '立体声宽度')
    await expect(hint).toContainText('0%')
    await expect(hint).toContainText(
      control === 'pan' ? '向左调节使声音偏左，向右调节使声音偏右' : '向左调节加宽声场，向右调节收窄声场',
    )
    await expect(hint).toContainText('按住 Shift 微调')
    const value = (v: number) => expect(knob).toHaveAttribute('aria-valuenow', String(v))
    const box = (await knob.boundingBox())!
    const x = box.x + box.width / 2,
      y = box.y + box.height / 2
    await p.mouse.move(x, y)
    await p.mouse.down()
    await p.mouse.move(x, y - 36, { steps: 4 })
    await value(36)
    await expect(hint).toContainText(control === 'pan' ? 'R 36%' : '+36%')
    await p.keyboard.down('Shift')
    await p.mouse.move(x, y - 41)
    await value(37)
    await p.keyboard.up('Shift')
    await p.mouse.move(x, y + 20, { steps: 5 })
    await p.mouse.up()
    await value(-24)
    await p.keyboard.press('Control+z')
    await value(0)
    await knob.hover()
    await p.mouse.wheel(0, -120)
    await value(5)
    await expect(hint).toContainText(control === 'pan' ? 'R 5%' : '+5%')
    await p.keyboard.down('Control')
    await p.mouse.wheel(0, 120)
    await p.keyboard.up('Control')
    await value(0)
    await p.keyboard.down('Shift')
    await p.mouse.wheel(0, -120)
    await p.keyboard.up('Shift')
    await value(1)
    await knob.dispatchEvent('wheel', { deltaX: 120, shiftKey: true })
    await value(0)
    await knob.press('Shift+ArrowRight')
    await value(1)
    await knob.press('ArrowDown')
    await value(-4)
    await knob.press('Home')
    await value(-100)
    await knob.press('End')
    await value(100)
    await knob.dblclick()
    await value(0)
  }
  expect(await transform()).toBe(start)
  for (const id of ['voice', 'music', 'call'])
    await expect(node(p, id).locator('.stereo-controls')).toHaveCount(1)
  for (const id of ['master', 'monitor']) await expect(node(p, id).locator('.stereo-controls')).toHaveCount(0)
  await expect(p.locator('.node .mixer-switch')).toHaveCount(5)
})

test('compact stereo controls use only icons and show names and values on hover or keyboard focus', async ({
  page: p,
}) => {
  const controls = node(p, 'voice').locator('.stereo-controls')
  await expect(controls).toHaveText('')
  await expect(controls.locator('svg')).toHaveCount(4)
  await expect(controls.locator('.dial-face').first()).toHaveCSS('width', '37px')
  const hint = p.getByRole('tooltip')
  for (const [selector, label] of [
    ['.swap', '左右声道互换'],
    ['.invert', '极性反转'],
  ]) {
    const button = controls.locator(selector)
    await button.hover()
    await expect(hint).toContainText(label)
    await expect(hint).toContainText('已关闭')
    await expect(button).toHaveAccessibleName(new RegExp(label))
    await button.click()
    await expect(hint).toContainText('已开启')
    await p.mouse.move(1, 1)
    await expect(hint).toHaveCount(0)
  }
  await p.keyboard.press('Shift+Tab')
  await expect(hint).toContainText('左右声道互换')
  await p.keyboard.press('Shift+Tab')
  await expect(hint).toContainText('立体声宽度')
  await p.keyboard.press('Home')
  await expect(hint).toContainText('−100%')
  await expect(controls).toHaveText('')
  await node(p, 'music').locator('.invert').hover()
  await expect(hint).toHaveCount(1)
  await expect(hint).toContainText('极性反转')
  await p.keyboard.press('Escape')
  await expect(hint).toHaveCount(0)
})
test('custom hints cover ordinary controls, live faders and Chinese dial values without serif fallback', async ({
  page: p,
}) => {
  const hint = p.getByRole('tooltip')
  await p.setViewportSize({ width: 1024, height: 680 })
  await expect(p.locator('body [title],svg title')).toHaveCount(0)
  for (const control of [
    p.locator('.global-trigger'),
    p.locator('footer [data-hint]').first(),
    p.locator('.undo-pair button').first(),
  ]) {
    await control.hover()
    await expect(hint).toHaveText((await control.getAttribute('data-hint'))!)
    await expect(control).toHaveAttribute('aria-describedby', (await hint.getAttribute('id'))!)
    await expect(hint).toBeInViewport({ ratio: 1 })
  }
  const music = node(p, 'music')
  const fader = music.locator('[role=slider][aria-valuemax="12"]')
  await fader.hover()
  await p.mouse.wheel(0, -120)
  await expect(fader).toHaveAttribute('aria-valuenow', '-7.5')
  await expect(hint.locator('code')).toHaveText((await fader.getAttribute('aria-valuetext'))!)
  await music.locator('[data-dial=pan]').hover()
  await expect(hint.locator('code')).toHaveText('居中 0%')
  await expect(hint).toBeInViewport({ ratio: 1 })
  // Check the rendered glyphs, including the CJK fallback after JetBrains Mono.
  const cdp = await p.context().newCDPSession(p)
  await cdp.send('DOM.enable')
  await cdp.send('CSS.enable')
  const { root } = await cdp.send('DOM.getDocument')
  for (const selector of ['.control-hint code', '.control-hint strong', '.control-hint small']) {
    const { nodeId } = await cdp.send('DOM.querySelector', { nodeId: root.nodeId, selector })
    const { fonts } = await cdp.send('CSS.getPlatformFontsForNode', { nodeId })
    expect(fonts.length).toBeGreaterThan(0)
    expect(fonts.map((f) => f.familyName).join(',')).not.toMatch(/SimSun|宋体/i)
  }
  await cdp.detach()
  await p.mouse.move(1, 1)
  await expect(hint).toHaveCount(0)
  await p.locator('.global-trigger').click()
  await expect(p.locator('body [title],svg title')).toHaveCount(0)
})

test('whole-strip direct mode is independent of mute, survives reload and pauses auxiliary processing', async ({
  page: p,
}) => {
  const music = node(p, 'music')
  const power = music.locator('.mixer-switch')
  const sc = p.locator('[data-wire="voice-music"]')
  await music.locator('[data-dial=width]').press('Home')
  await music.locator('[data-dial=pan]').press('ArrowUp')
  await music.locator('.swap').click()
  await music.locator('.invert').click()
  await music.locator('.mute').click()
  await power.click()
  await expect(power).toHaveAttribute('aria-pressed', 'false')
  await expect(power.locator('.led.off')).toBeVisible()
  await expect(music.locator('.mute')).toHaveAttribute('aria-pressed', 'true')
  await expect(sc).toContainText('侧链暂停')
  await music.locator('.mute').click()
  await p.reload()
  await expect(power).toHaveAttribute('aria-pressed', 'false')
  await expect(music.locator('.mute')).toHaveAttribute('aria-pressed', 'false')
  await expect(music.locator('.swap')).toHaveAttribute('aria-pressed', 'true')
  await expect(music.locator('.invert')).toHaveAttribute('aria-pressed', 'true')
  await expect(music.locator('[data-dial=pan]')).toHaveAttribute('aria-valuenow', '5')
  await expect(music.locator('[data-dial=width]')).toHaveAttribute('aria-valuenow', '-100')
  await slot(p, 'compress').click()
  await expect(panel(p)).toContainText('静音仍然有效')
  await close(p)
  await p.getByRole('button', { name: '锁定路由', exact: true }).click()
  await power.click()
  await expect(sc).not.toContainText('侧链暂停')
  await expect(music.locator('.fader')).toHaveAttribute('aria-valuenow', '-8.5')
  await node(p, 'master').locator('.mixer-switch').click()
  await p.getByText('直播控台', { exact: true }).click()
  const compact = p.locator('.live-card').nth(3)
  await expect(compact.locator('.mixer-switch')).toHaveAttribute('aria-pressed', 'false')
  await compact.locator('.mixer-switch').click()
  await expect(compact.locator('.mixer-switch')).toHaveAttribute('aria-pressed', 'true')
})

test('each built-in opens on click, updates, saves and resets its own parameters', async ({ page: p }) => {
  for (const [id, title, key, initial, next, count] of [
    ['gate', '噪声门限', 'hold', '40', '91', 4],
    ['voice-eq', 'EQ', 'mid', '0', '6.3', 5],
    ['compress', '侧链压缩器', 'ratio', '20', '3.8', 5],
    ['limit', '母带限幅器', 'ceiling', '-1', '-4.2', 3],
  ] as const) {
    await slot(p, id).click()
    await expect(panel(p).locator('h3')).toHaveText(title)
    await expect(panel(p).getByRole('slider')).toHaveCount(count)
    const field = number(p, key)
    await expect(field).toHaveValue(initial)
    const curve = panel(p).locator('.eq-response polyline')
    const before = id === 'voice-eq' ? await curve.getAttribute('points') : null
    await field.fill(next)
    await field.press('Enter')
    await expect(field).toHaveValue(next)
    if (before) expect(await curve.getAttribute('points')).not.toBe(before)
    await field.fill('55')
    await field.press('Escape')
    await expect(field).toHaveValue(next)
    await close(p)
  }
  await p.reload()
  await slot(p, 'compress').click()
  await expect(number(p, 'ratio')).toHaveValue('3.8')
  await number(p, 'threshold').fill('-32')
  await p.mouse.click(100, 64)
  await expect(panel(p)).toHaveCount(0)
  await slot(p, 'compress').click()
  await expect(number(p, 'threshold')).toHaveValue('-32')
  await panel(p).getByRole('slider').first().press('ArrowRight')
  await expect(number(p, 'threshold')).toHaveValue('-31.5')
  await panel(p).getByText('恢复默认参数', { exact: true }).click()
  await expect(number(p, 'threshold')).toHaveValue('-22.5')
  await expect(number(p, 'ratio')).toHaveValue('20')
  await panel(p).getByText('旁通', { exact: true }).click()
  await expect(p.locator('[data-wire="voice-music"]')).toContainText('侧链暂停')
  await p.keyboard.press('Escape')
  await slot(p, 'gate').click()
  await expect(number(p, 'hold')).toHaveValue('91')
})

test('stereo-only Mono Sum offers three modes and remembers the chosen side', async ({ page: p }) => {
  const track = node(p, 'call')
  const choice = p.locator('.effect-choice').filter({ hasText: '单声道合并' })
  await node(p, 'voice').locator('.add-effect').click()
  await expect(choice).toBeDisabled()
  await p.keyboard.press('Escape')
  await track.locator('.add-effect').click()
  await expect(p.locator('.effect-choice')).toHaveCount(5)
  await expect(p.locator('.popover')).not.toContainText('立体声扩展')
  await choice.click()
  await track.locator('.slot-label').click()
  const modes = panel(p).locator('.mono-options button')
  await expect(modes).toHaveCount(3)
  await expect(modes.first()).toHaveAttribute('aria-pressed', 'true')
  for (const [i, title] of ['Mono Sum', 'L → L+R', 'R → L+R'].entries()) {
    await expect(modes.nth(i)).toContainText(title)
    await modes.nth(i).click()
    await expect(modes.nth(i)).toHaveAttribute('aria-pressed', 'true')
  }
  await p.reload()
  await track.locator('.slot-label').click()
  await expect(modes.nth(2)).toHaveAttribute('aria-pressed', 'true')
  await panel(p).getByText('恢复默认参数', { exact: true }).click()
  await expect(modes.first()).toHaveAttribute('aria-pressed', 'true')
})
