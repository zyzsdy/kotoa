// SPDX-License-Identifier: AGPL-3.0-only
import { expect, test, type Page } from '@playwright/test'
import { newNode, newScene, slotFor, stock, template, type Scene } from '../src/model'

const live = (p: Page) => p.getByText('直播控台', { exact: true }).click()
const scene = (p: Page) => p.evaluate(() => JSON.parse(localStorage.getItem('kotoa.scenes.v1')!)[0] as Scene)

test('floating channels can include unpinned mixers, hide every mixer, or follow pins again', async ({
  page: p,
}) => {
  await p.goto('/')
  await p.locator('[data-node=music] .pin').click()
  await live(p)
  const choose = p.locator('.mini-choose')
  const list = p.locator('.popover.miniMixers')
  await expect(choose).toContainText('4/5')
  await choose.click()
  await expect(list.getByRole('checkbox', { name: '音乐' })).not.toBeChecked()
  await list.getByText('全部隐藏').click()
  await expect(choose).toContainText('0/5')
  await list.getByRole('checkbox', { name: '音乐' }).check()
  await expect(choose).toContainText('1/5')
  await expect(p.locator('.live-card')).toHaveCount(4)
  await p.keyboard.press('Escape')
  await expect(list).toHaveCount(0)
  await p.locator('.loud-source select').selectOption('music')
  await p.reload()
  await live(p)
  await expect(choose).toContainText('1/5')
  await expect(p.locator('.loud-source select')).toHaveValue('music')
  await p.locator('.view-switch button').first().click()
  await p.locator('[data-node=music] .node-name').click()
  await p.keyboard.press('Delete')
  expect((await scene(p)).miniMixers).toEqual([])
  expect((await scene(p)).loudnessSource).toBe('')
  await p.keyboard.press('Control+z')
  expect((await scene(p)).miniMixers).toEqual(['music'])
  expect((await scene(p)).loudnessSource).toBe('music')
  await live(p)
  await choose.click()
  await list.getByText('全部显示').click()
  await expect(choose).toContainText('5/5')
  await list.getByText('跟随控台图钉').click()
  await expect(choose).toContainText('4/5')
  expect((await scene(p)).miniMixers).toBeUndefined()
})

test('live settings copy with the scene and can then diverge', async ({ page: p }) => {
  await p.goto('/')
  await live(p)
  const source = p.locator('.loud-source select')
  const choose = p.locator('.mini-choose')
  await source.selectOption('obs')
  await choose.click()
  await p.locator('.miniMixers').getByText('全部隐藏').click()
  await p.keyboard.press('Escape')
  await expect(choose).toBeFocused()
  await p.locator('.scene').click()
  await p.getByText('另存为副本', { exact: true }).click()
  await p.locator('.dialog input').fill('夜间')
  await p.keyboard.press('Enter')
  await expect(p.locator('.scene span')).toHaveText('夜间')
  await expect(source).toHaveValue('obs')
  await expect(choose).toContainText('0/5')
  await source.selectOption('')
  await choose.click()
  await p.locator('.miniMixers').getByText('全部显示').click()
  await p.locator('.scene').click()
  await p.locator('.scene-entry').getByText('日常连麦直播', { exact: true }).click()
  await expect(source).toHaveValue('obs')
  await expect(choose).toContainText('0/5')
})

test('live order follows the canvas rows until a manual reorder', async ({ page: p }) => {
  const mix = newScene('测试')
  mix.nodes = [
    newNode('mixer', '母带', { x: 512, y: 528, compact: true }),
    newNode('mixer', '音频原声', {
      x: 640,
      y: 162,
      slots: [slotFor(stock[0]), slotFor(stock[1]), slotFor(stock[3])],
    }),
    newNode('mixer', '激励', { x: 896, y: 176 }),
    newNode('mixer', '混响2', { x: 352, y: 176 }),
    newNode('mixer', '混响1', { x: 96, y: 176 }),
  ]
  await p.addInitScript((s) => {
    if (!localStorage.getItem('kotoa.scenes.v1')) localStorage.setItem('kotoa.scenes.v1', JSON.stringify([s]))
  }, mix)
  await p.goto('/')
  await live(p)
  const names = p.locator('.live-card .node-name')
  const initial = ['混响1', '混响2', '音频原声', '激励', '母带']
  await expect(names).toHaveText(initial)
  expect(await scene(p)).toEqual(mix)
  await p.locator('.live-grip').last().press('ArrowLeft')
  const moved = ['混响1', '混响2', '音频原声', '母带', '激励']
  await expect(names).toHaveText(moved)
  await p.keyboard.press('Control+z')
  await expect(names).toHaveText(initial)
  await p.keyboard.press('Control+y')
  await p.reload()
  await live(p)
  await expect(names).toHaveText(moved)
})

test('a live drag commits once, preserves routing and survives reload', async ({ page: p }) => {
  await p.goto('/')
  await live(p)
  const names = p.locator('.live-card .node-name')
  const grips = p.locator('.live-grip')
  const initial = ['人声', '音乐', '连麦人声', '直播母带', '耳机监听']
  const moved = ['音乐', '连麦人声', '直播母带', '人声', '耳机监听']
  await expect(names).toHaveText(initial)
  const before = await scene(p)
  const target = (await grips.nth(3).boundingBox())!
  for (const cancel of [true, false]) {
    await grips.first().hover()
    await p.mouse.down()
    await p.mouse.move(target.x + target.width / 2, target.y + target.height / 2, { steps: 12 })
    expect(await scene(p)).toEqual(before)
    if (cancel) await p.keyboard.press('Escape')
    await p.mouse.up()
    await expect(names).toHaveText(cancel ? initial : moved)
  }
  const after = await scene(p)
  expect(after.wires).toEqual(before.wires)
  expect(after.nodes).toMatchObject(before.nodes)
  await p.keyboard.press('Control+z')
  await expect(names).toHaveText(initial)
  await p.keyboard.press('Control+y')
  await expect(names).toHaveText(moved)
  await p.reload()
  await live(p)
  await expect(names).toHaveText(moved)
})

test('dragging near the edge scrolls to mixers beyond the viewport', async ({ page: p }) => {
  const many = template()
  for (let i = 1; i <= 4; i++) many.nodes.push(newNode('mixer', 'Bus ' + i, { x: 736 + i * 320, y: 176 }))
  await p.addInitScript((s) => localStorage.setItem('kotoa.scenes.v1', JSON.stringify([s])), many)
  await p.setViewportSize({ width: 1016, height: 672 })
  await p.goto('/')
  await live(p)
  const row = p.locator('.live-row')
  const grips = row.locator('.live-grip')
  const bounds = (await row.boundingBox())!
  await expect(grips.last()).not.toBeInViewport()
  await grips.first().hover()
  await p.mouse.down()
  await p.mouse.move(bounds.x + bounds.width - 4, bounds.y + 32, { steps: 8 })
  await expect
    .poll(() => row.evaluate((el) => el.scrollWidth - el.clientWidth - el.scrollLeft))
    .toBeLessThan(2)
  await p.mouse.up()
  await expect(grips.last()).toHaveText('人声')
  await expect(grips.last()).toBeInViewport({ ratio: 1 })
})

test('live mixer and empty state use the same pushpin as the canvas', async ({ page: p }) => {
  await p.goto('/')
  const pins = p.locator('.mixer-head .pin')
  await expect(pins.locator('.lucide-pin')).toHaveCount(5)
  await expect(p.locator('.inspector .pin .lucide-pin')).toBeVisible()
  for (const pin of await pins.all()) await pin.click()
  await live(p)
  await expect(p.locator('.live-card')).toHaveCount(0)
  await expect(p.locator('.empty-live .lucide-pin')).toBeVisible()
  await expect(p.locator('.empty-live')).toContainText('图钉')
})

for (const [language, title, theme] of [
  ['en', 'Live mixer', 'light'],
  ['ja', 'ライブ卓', 'dark'],
] as const) {
  test(`keyboard moves only pinned mixers at minimum window size (${language}, ${theme})`, async ({
    page: p,
  }) => {
    await p.setViewportSize({ width: 1016, height: 672 })
    await p.emulateMedia({ colorScheme: theme })
    await p.addInitScript((locale) => localStorage.setItem('kotoa.language', locale), language)
    await p.goto('/')
    await p.getByText(title, { exact: true }).click()
    const names = p.locator('.live-card .node-name')
    await expect(names).toHaveCount(5)
    const initial = await names.allTextContents()
    await p.evaluate(() => document.fonts.ready)
    await expect(p.locator('.destinations')).toBeInViewport({ ratio: 1 })
    await expect(p.locator('.live-monitor')).toBeInViewport({ ratio: 1 })
    await expect(p.locator('.loud-source select')).toHaveValue('master')
    await p.locator('.mini-choose').click()
    await expect(p.locator('.miniMixers input:checked')).toHaveCount(5)
    await p.keyboard.press('Escape')
    expect(await names.evaluateAll((els) => els.every((el) => el.scrollWidth <= el.clientWidth + 1))).toBe(
      true,
    )
    await p.locator('.view-switch button').first().click()
    await p.locator('[data-node=music] .pin').click()
    await p.getByText(title, { exact: true }).click()
    await expect(names).toHaveCount(4)
    const [first, second, third, last] = await names.allTextContents()
    const grips = p.locator('.live-grip')
    await expect(grips.last()).toBeInViewport({ ratio: 1 })
    await grips.nth(1).press('ArrowLeft')
    await expect(names).toHaveText([second, first, third, last])
    await expect(grips.first()).toBeFocused()
    await p.keyboard.press('ArrowRight')
    await expect(names).toHaveText([first, second, third, last])
    await p.locator('.view-switch button').first().click()
    await p.locator('[data-node=music] .pin').click()
    await p.getByText(title, { exact: true }).click()
    await expect(names).toHaveText(initial)
  })
}
