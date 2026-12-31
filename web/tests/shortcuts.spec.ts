// SPDX-License-Identifier: AGPL-3.0-only
import { expect, test, type Page } from '@playwright/test'
import type { Scene } from '../src/model'
import { targetId } from '../src/shortcuts'
const button = (page: Page, name: string) => page.getByRole('button', { name, exact: true })
const open = async (p: Page) => {
  await p.locator('.global-trigger').click()
  await p.locator('.preferences nav [data-section=shortcuts]').click()
}
const record = async (p: Page, key: string) => {
  await button(p, '录入按键').click()
  await p.keyboard.press(key)
  await expect(p.locator('.hk-chips')).toHaveCount(1)
}
const saved = (p: Page) => p.evaluate(() => JSON.parse(localStorage.getItem('kotoa.scenes.v1')!)[0] as Scene)
const mute = (p: Page, node: string) => p.locator('[data-node="' + node + '"] .mute')
const close = async (p: Page) => {
  await p.keyboard.press('Escape')
  await expect(p.locator('.preferences')).toHaveCount(0)
}

test('toggle, manual edit, restart, collision and scoped PTT release', async ({ page: p }) => {
  await p.goto('/')
  await open(p)
  await p.locator('.hk-start button').nth(1).click()
  await record(p, 'Control+F8')
  await button(p, '保存').click()
  await close(p)
  await p.keyboard.press('Control+F8')
  await expect(mute(p, 'voice')).toHaveAttribute('aria-pressed', 'true')
  await mute(p, 'voice').click()
  await p.keyboard.press('Control+F8')
  await expect(mute(p, 'voice')).toHaveAttribute('aria-pressed', 'true')
  await p.reload()
  await p.keyboard.press('Control+F8')
  await expect(mute(p, 'voice')).toHaveAttribute('aria-pressed', 'false')
  await open(p)
  await button(p, '新建快捷键').click()
  await p.getByRole('combobox', { name: '触发方式', exact: true }).selectOption('ptt')
  await record(p, 'Control+F8')
  await expect(button(p, '保存')).toBeDisabled()
  await expect(p.locator('.hk-footer')).toContainText('输入已绑定')
  await p.locator('.hk-chips button').click()
  await record(p, 'Control+F9')
  await record(p, 'F6')
  await button(p, '保存').click()
  await close(p)
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'true')
  await p.keyboard.down('Control')
  await p.keyboard.down('F9')
  await p.keyboard.press('Shift')
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'false')
  expect((await saved(p)).nodes.find((n) => n.id === 'usb')!.mute).toBe(true)
  await p.keyboard.up('Control')
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'true')
  await p.keyboard.up('F9')
  await p.keyboard.down('F6')
  await p.keyboard.press('Control+F9')
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'false')
  await p.keyboard.up('F6')
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'true')
  await p.keyboard.press('Control+z')
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'true')
  await p.reload()
  await expect(mute(p, 'usb')).toHaveAttribute('aria-pressed', 'true')
  await mute(p, 'usb').click({ button: 'right' })
  await expect(p.getByLabel('动作目标')).toHaveValue(targetId({ key: 'mute', node: 'usb' }))
})
test('temporary solo via S context menu survives a send edit without persisting the hold', async ({
  page: p,
}) => {
  await p.goto('/')
  const solo = p.locator('[data-node=music] .solo')
  await solo.click({ button: 'right' })
  await expect(p.getByLabel('动作目标')).toHaveValue(targetId({ key: 'solo', node: 'music' }))
  await p.getByRole('combobox', { name: '触发方式', exact: true }).selectOption('hold')
  await record(p, 'F7')
  await button(p, '保存').click()
  await close(p)
  await p.keyboard.down('F7')
  await expect(solo).toHaveAttribute('aria-pressed', 'true')
  await p.locator('[data-send=music-monitor] input[type=range]').press('Home')
  await expect(solo).toHaveAttribute('aria-pressed', 'true')
  const scene = await saved(p)
  expect(scene.nodes.some((n) => n.solo)).toBe(false)
  expect(scene.wires.find((w) => w.id === 'music-monitor')!.sendLevel).toBe(0)
  await p.locator('.solo-clear').click()
  await expect(p.getByRole('status')).toContainText('松开快捷键')
  await p.keyboard.up('F7')
  await expect(solo).toHaveAttribute('aria-pressed', 'false')
})

test('context target, gamepad chord, OSC, multi-action cycle and one undo', async ({ page: p }) => {
  await p.goto('/')
  await mute(p, 'music').click({ button: 'right' })
  await expect(p.getByLabel('动作目标')).toHaveValue(targetId({ key: 'mute', node: 'music' }))
  await p.getByRole('combobox', { name: '触发方式', exact: true }).selectOption('cycle')
  await record(p, 'F7')
  await button(p, '手柄').click()
  await button(p, 'LB').click()
  await button(p, 'A').click()
  await button(p, '添加输入').click()
  await button(p, 'OSC').click()
  await p.getByLabel('OSC 地址').fill('/mix')
  await button(p, '添加输入').click()
  for (let i = 0; i < 2; i++) {
    const step = p.locator('.hk-step').nth(i)
    await step.getByText('同时执行').click()
    await step
      .getByLabel('动作目标')
      .nth(1)
      .selectOption(targetId({ node: 'music', key: 'db' }))
    await step.getByLabel('数值').fill(i ? '-9' : '-19')
  }
  await button(p, '保存').click()
  await close(p)
  expect((await saved(p)).shortcuts![0].inputs).toEqual(['key:118', 'pad:*:LB&A', 'osc:/mix'])
  await p.keyboard.press('F7')
  await expect(mute(p, 'music')).toHaveAttribute('aria-pressed', 'true')
  expect((await saved(p)).nodes.find((n) => n.id === 'music')!.db).toBe(-19)
  await p.keyboard.press('F7')
  expect((await saved(p)).nodes.find((n) => n.id === 'music')!.db).toBe(-9)
  await p.keyboard.press('Control+z')
  expect((await saved(p)).nodes.find((n) => n.id === 'music')!.db).toBe(-19)
})
for (const locale of ['zh', 'en', 'ja'])
  for (const theme of ['dark', 'light']) {
    test('small desktop ' + locale + ' ' + theme, async ({ page: p }) => {
      await p.setViewportSize({ width: 1016, height: 672 })
      await p.addInitScript(
        ([language, theme]) => {
          localStorage.setItem('kotoa.language', language)
          localStorage.setItem('kotoa.theme', theme)
        },
        [locale, theme],
      )
      await p.goto('/')
      await open(p)
      await p.evaluate(() => document.fonts.ready)
      const check = async (name: string) => {
        await p.screenshot({
          path: '../build/shortcut-previews/' + locale + '-' + theme + '-' + name + '.png',
          animations: 'disabled',
        })
        expect(
          await p
            .locator('.hk-body,.hk-row,.hk-head,.hk-footer')
            .evaluateAll((els) =>
              els.filter((el) => el.scrollWidth > el.clientWidth + 1).map((el) => el.className),
            ),
        ).toEqual([])
      }
      await check('start')
      await p.locator('.hk-start button').first().click()
      await p.locator('.hk-inputs .seg button').nth(1).click()
      await check('pad')
      await p.locator('.hk-fields select').last().selectOption('absolute')
      await p.locator('.hk-inputs .seg button').last().click()
      await check('axis')
      await p.locator('.hk-head .icon').first().click()
      await p.locator('.hk-head .seg button').last().click()
      await p.locator('.hk-network input[type=checkbox]').first().check()
      await p.locator('.hk-network input[type=checkbox]').last().check()
      await check('network')
    })
  }

test('right-click parameter links, separate edges and global scene cycle', async ({ page: p }) => {
  await p.goto('/')
  await p.locator('[data-slot=gate] .slot-label').click()
  await p.locator('[data-param=threshold] input[type=range]').click({ button: 'right' })
  await expect(p.getByLabel('动作目标')).toHaveValue(
    targetId({ key: 'param', node: 'voice', slot: 'gate', plugin: 'gate', arg: 'threshold' }),
  )
  await p.getByRole('combobox', { name: '触发方式' }).selectOption('both')
  await record(p, 'F6')
  const values = p.getByRole('spinbutton', { name: '数值' })
  await values.first().fill('-30')
  await values.last().fill('-44')
  await button(p, '保存').click()
  await close(p)
  const gate = async () => (await saved(p)).nodes.find((n) => n.id === 'voice')!.slots[0].params!.threshold
  await p.keyboard.down('F6')
  expect(await gate()).toBe(-30)
  await p.keyboard.up('F6')
  expect(await gate()).toBe(-44)
  const first = (await saved(p)).id
  await p.locator('.scene').click()
  await button(p, '新建场景').click()
  await p.locator('.dialog input').fill('Second')
  await p.keyboard.press('Enter')
  const second = (await saved(p)).id
  await open(p)
  await button(p, '新建快捷键').click()
  await p.getByRole('combobox', { name: '作用范围' }).selectOption('global')
  await p.getByRole('combobox', { name: '触发方式' }).selectOption('cycle')
  await p
    .getByLabel('动作目标')
    .first()
    .selectOption(targetId({ key: 'scene', arg: first }))
  await p
    .getByLabel('动作目标')
    .last()
    .selectOption(targetId({ key: 'scene', arg: second }))
  await record(p, 'F10')
  await button(p, '保存').click()
  await close(p)
  await p.keyboard.press('F10')
  expect((await saved(p)).id).toBe(first)
  await p.keyboard.press('F10')
  expect((await saved(p)).id).toBe(second)
})
