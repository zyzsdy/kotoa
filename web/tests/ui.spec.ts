import { expect, test, type Locator, type Page } from '@playwright/test'

const node = (p: Page, id: string) => p.locator('[data-node="' + id + '"]')
const wire = (p: Page, id: string) => p.locator('[data-wire="' + id + '"]')
const center = async (el: Locator) => {
  const b = (await el.boundingBox())!
  return { x: b.x + b.width / 2, y: b.y + b.height / 2 }
}
const drag = async (p: Page, start: Locator, end: Locator) => {
  const a = await center(start),
    b = await center(end)
  await p.mouse.move(a.x, a.y)
  await p.mouse.down()
  await p.mouse.move(b.x, b.y, { steps: 12 })
  await p.mouse.up()
}
const errorLog = new WeakMap<Page, string[]>()
test.beforeEach(async ({ page }) => {
  const list: string[] = []
  errorLog.set(page, list)
  page.on('pageerror', (e) => list.push(e.message))
  page.on('console', (entry) => {
    if (entry.type() === 'error') list.push(entry.text().slice(0, 300))
  })
  await page.goto('/')
  await expect(page.locator('[data-node]')).toHaveCount(11)
  await page.evaluate(() => document.fonts.ready)
})
test.afterEach(async ({ page }) => {
  expect(errorLog.get(page)).toEqual([])
})

test('direct sends clear the bus row and the SRC badge stays clickable at crossings', async ({ page }) => {
  const route = wire(page, 'voice-meeting').locator('path.wire')
  const blockedBy = await route.evaluate((element) => {
    const line = element as SVGPathElement
    const matrix = line.getScreenCTM()!
    const barriers = [...document.querySelectorAll<HTMLElement>('[data-node]')]
      .filter((node) => !['voice', 'meeting'].includes(node.dataset.node!))
      .map((node) => ({ id: node.dataset.node!, box: node.getBoundingClientRect() }))
    const length = line.getTotalLength()
    for (let i = 0; i < length; i += 2) {
      const { x, y } = line.getPointAtLength(i).matrixTransform(matrix)
      for (const { id, box } of barriers) {
        if (x >= box.left && x <= box.right && y >= box.top && y <= box.bottom) return id
      }
    }
    return null
  })
  expect(blockedBy).toBeNull()
  const badge = wire(page, 'music-master').locator('.wire-badge')
  const target = await badge.evaluate((item) => {
    const r = item.getBoundingClientRect()
    const hit = document.elementFromPoint(r.left + r.width * 0.7, r.bottom - 3)
    return hit?.closest('[data-wire]')?.getAttribute('data-wire')
  })
  expect(target).toBe('music-master')
})

test('trace, detect an echo, delete and undo without adding sidechain as audible input', async ({
  page: p,
}) => {
  const meeting = node(p, 'meeting')
  await meeting.locator('.trace-button').click()
  await expect(p.locator('.trace-bar')).toContainText('未混入连麦回传')
  await expect(node(p, 'return')).toHaveClass(/dim/)
  await expect(node(p, 'voice')).toHaveClass(/glow/)
  await p.keyboard.press('Escape')
  await drag(p, node(p, 'call').locator('.jack.out'), meeting.locator('.input'))
  await expect(p.locator('[data-wire]')).toHaveCount(13)
  await meeting.locator('.trace-button').click()
  await expect(p.locator('.trace-bar')).toContainText('连麦声音正流向')
  await p.keyboard.press('Escape')
  await p.keyboard.press('Delete')
  await expect(p.locator('[data-wire]')).toHaveCount(12)
  await p.keyboard.press('Control+z')
  await expect(p.locator('[data-wire]')).toHaveCount(13)
  await p.keyboard.press('Control+y')
  await expect(p.locator('[data-wire]')).toHaveCount(12)
})

test('lock protects topology and retained history, gain and panic are still available', async ({
  page: p,
}) => {
  await p.getByRole('button', { name: '锁定路由', exact: true }).click()
  await expect(p.getByRole('button', { name: '添加节点', exact: true })).toBeDisabled()
  await expect(node(p, 'voice').locator('.out')).toBeDisabled()
  await p.keyboard.press('Delete')
  await expect(node(p, 'music')).toHaveCount(1)
  await node(p, 'music').locator('.mute').click()
  await p.getByText('直播控台', { exact: true }).click()
  await expect(p.locator('.live-card')).toHaveCount(5)
  await expect(p.locator('.live-card').nth(1).locator('.mute')).toHaveText('已静音')
  await p.locator('.live-card').nth(1).locator('.mute').click()
  const slider = p.locator('.live-card').nth(1).getByRole('slider')
  await slider.press('ArrowUp')
  await expect(slider).toHaveAttribute('aria-valuenow', '-7.5')
  await p.locator('.panic').click()
  await expect(p.locator('.panic')).toHaveText('恢复输出')
  await p.locator('.panic').click()
  await p.getByText('取消', { exact: true }).click()
  await expect(p.locator('.panic')).toHaveText('恢复输出')
  await p.locator('.panic').click()
  await p.getByText('确认恢复', { exact: true }).click()
  await p.locator('.dest-monitor').nth(1).locator('button').first().click()
  await expect(p.locator('.trace-bar')).toContainText('麦克风')
  await expect(p.getByRole('button', { name: '添加节点', exact: true })).toBeDisabled()
})
test('feedback via sidechain is rejected with path', async ({ page: p }) => {
  await drag(p, node(p, 'music').locator('.out'), node(p, 'voice').locator('.input'))
  await expect(p.getByRole('status')).toContainText('音乐 → 人声 → 音乐')
  await expect(p.locator('[data-wire]')).toHaveCount(12)
  await expect(p.locator('.invalid')).toHaveCount(2)
})
test('mixer channel badges stay left of the pin and follow channel changes', async ({ page: p }) => {
  await expect(p.locator('.mixer-head .format')).toHaveText(['M', 'S', 'S', 'S', 'S'])
  await expect(p.locator('.mixer-head .format + .pin')).toHaveCount(5)
  const card = node(p, 'voice')
  const badge = card.locator('.format')
  const before = await center(badge)
  await badge.click()
  await p.locator('.inspector').getByText('立体声', { exact: true }).click()
  await expect(badge).toHaveText('S')
  await expect(badge).toHaveAccessibleName(/立体声/)
  await card.locator('.node-name').dblclick()
  await p.getByRole('dialog').locator('input').fill('人声混音器很长的自定义名称')
  await p.keyboard.press('Enter')
  await expect(card.locator('.node-name')).toContainText('自定义名称')
  expect(await center(badge)).toEqual(before)
  await p.locator('.inspector').getByText('单声道', { exact: true }).click()
  await expect(badge).toHaveText('M')
  await expect(badge).toHaveAccessibleName(/单声道/)
})
test('change tap from badge and edit a mixer format', async ({ page: p }) => {
  await wire(p, 'music-monitor').locator('text').click()
  await p.locator('.popover').getByText('推子后 · 默认').click()
  await expect(wire(p, 'music-monitor')).toContainText('44.1→48k')
  await node(p, 'music').locator('.format').click()
  await p.locator('.inspector').getByText('48 kHz', { exact: true }).click()
  await expect(node(p, 'music').locator('.format')).toHaveText('S')
  await expect(wire(p, 'music-monitor').locator('text')).toHaveCount(0)
  await p.keyboard.press('Control+z')
  await expect(wire(p, 'music-monitor').locator('text')).toHaveCount(1)
})
test('plugin rack reorders, bypasses and disconnects by instance ID, undo restores', async ({ page: p }) => {
  const music = node(p, 'music')
  await music.locator('.add-effect').click()
  await p.locator('.search input').fill('EQ')
  await p.locator('.effect-choice').first().click()
  await expect(music.locator('.slot')).toHaveCount(2)
  const before = await center(music.locator('.aux'))
  await drag(p, music.locator('.drag-grip').first(), music.locator('.slot').last())
  await expect(music.locator('.slot').last()).toHaveAttribute('data-slot', 'compress')
  const after = await center(music.locator('.aux'))
  expect(after.y).toBeGreaterThan(before.y + 20)
  await music.locator('[data-slot=compress] .power').click()
  await expect(wire(p, 'voice-music')).toContainText('侧链暂停')
  await music.locator('[data-slot=compress]').click({ button: 'right' })
  await p.getByText('移除插件', { exact: true }).click()
  await expect(wire(p, 'voice-music')).toHaveCount(0)
  await p.keyboard.press('Control+z')
  await expect(wire(p, 'voice-music')).toHaveCount(1)
})
test('rack preview follows the pointer, shows a real insertion gap and cancels without an edit', async ({
  page: p,
}) => {
  const card = node(p, 'voice')
  const slots = card.locator('.slot-list > .slot')
  const store = () => p.evaluate(() => localStorage.getItem('kotoa.scenes.v1'))
  const initial = await store()
  const name = await slots.first().locator('.slot-label').textContent()
  const ghost = p.locator('.slot-ghost')
  const gap = card.locator('.slot-drop')
  const lift = async () => {
    await slots.evaluateAll(async (rows) => {
      await Promise.all(rows.flatMap((row) => row.getAnimations().map((a) => a.finished)))
    })
    const grip = await center(slots.first().locator('.drag-grip'))
    const last = await center(slots.last())
    await p.mouse.move(grip.x, grip.y)
    await p.mouse.down()
    await p.mouse.move(last.x, last.y, { steps: 6 })
    await expect(slots).toHaveCount(1)
    await expect(ghost).toHaveCount(1)
    await expect(ghost).toContainText(name!)
    await expect(ghost).toHaveCSS('pointer-events', 'none')
    await expect(gap).toHaveCSS('border-top-style', 'dashed')
    await expect.poll(async () => (await center(gap)).y).toBeCloseTo(last.y, 0)
    expect((await ghost.boundingBox())!.x).toBeGreaterThan(last.x)
    expect(await store()).toBe(initial)
    return last
  }
  const point = await lift()
  await p.mouse.move(point.x + 220, point.y)
  await expect(gap).toHaveCount(0)
  await expect(ghost).toBeVisible()
  await p.mouse.up()
  await expect(ghost).toHaveCount(0)
  await expect(slots).toHaveCount(2)
  await lift()
  await p.keyboard.press('Escape')
  await expect(ghost).toHaveCount(0)
  await p.mouse.up()
  await expect(slots.first()).toContainText(name!)
  await expect(node(p, 'music')).toHaveClass(/selected/)
  expect(await store()).toBe(initial)
  await p.mouse.move(point.x, point.y)
  const scale = (await card.boundingBox())!.width
  await p.keyboard.down('Control')
  await p.mouse.wheel(0, 240)
  await p.keyboard.up('Control')
  await expect.poll(async () => (await card.boundingBox())!.width).toBeLessThan(scale)
  await lift()
  await p.mouse.up()
  await expect(slots.last()).toContainText(name!)
  await expect(gap).toHaveCount(0)
  await p.keyboard.press('Control+z')
  await expect(slots.first()).toContainText(name!)
})

test('can add a duplicate endpoint, isolate delete, and persist state across reload', async ({ page: p }) => {
  await p.getByRole('button', { name: '添加节点', exact: true }).click()
  await p.getByText('虚拟 / OBS', { exact: true }).click()
  await p.locator('.popover').getByText('OBS 1', { exact: true }).click()
  await expect(p.locator('.references')).toHaveCount(2)
  await p.keyboard.press('Delete')
  await expect(p.locator('.references')).toHaveCount(0)
  await p.keyboard.press('Control+z')
  await p.reload()
  await expect(p.locator('.references')).toHaveCount(2)
  await expect(p.locator('.node')).toHaveCount(12)
})
test('empty scene and template switching', async ({ page: p }) => {
  await p.locator('.scene').click()
  await p.getByText('新建场景', { exact: true }).click()
  await p.getByRole('dialog').locator('input').fill('晚间测试')
  await p.getByText('确定', { exact: true }).click()
  await expect(p.locator('.empty-canvas')).toBeVisible()
  await p.getByText('单人游戏直播', { exact: true }).click()
  await expect(p.locator('.node')).toHaveCount(8)
  await p.locator('.scene').click()
  await p.locator('.popover').getByText('日常连麦直播', { exact: true }).click()
  await expect(p.locator('.node')).toHaveCount(11)
})
test('moves, undoes, renames and resets a fader', async ({ page: p }) => {
  const title = node(p, 'music').locator('.node-name')
  const at = await center(title)
  await p.mouse.move(at.x, at.y)
  await p.mouse.down()
  await p.mouse.move(at.x + 65, at.y + 18, { steps: 7 })
  await p.mouse.up()
  const scale = await p.locator('.world').evaluate((el) => new DOMMatrix(getComputedStyle(el).transform).a)
  expect((await center(title)).x - at.x).toBeCloseTo(Math.round(65 / scale / 16) * 16 * scale, 0)
  await p.keyboard.press('Control+z')
  await title.dblclick()
  await p.getByRole('dialog').locator('input').fill('音乐总线', { timeout: 2000 })
  await p.keyboard.press('Enter')
  await expect(title).toHaveText('音乐总线')
  const fader = node(p, 'music').getByRole('slider', { name: /输出增益/ })
  await fader.dblclick()
  await expect(fader).toHaveAttribute('aria-valuenow', '0')
})
test('direct wire from a mid-FX tap to a plugin aux port', async ({ page: p }) => {
  await node(p, 'voice').hover()
  await drag(p, node(p, 'voice').locator('[data-tap="after:gate"]'), node(p, 'music').locator('.aux'))
  await expect(p.locator('[data-wire]')).toHaveCount(13)
  await expect(p.locator('.inspector')).toContainText('侧链')
  await node(p, 'music').locator('.node-name').click()
  await expect(p.locator('.inspect-plugin .sidechain-status')).toHaveText(['侧链已连接'])
})
test('minimum window all cards reachable and no clipping of controls', async ({ page: p }) => {
  await p.setViewportSize({ width: 1024, height: 680 })
  await expect(p.locator('.panic')).toBeInViewport({ ratio: 1 })
  const all = p.locator('.node')
  for (const n of await all.all()) await expect(n).toBeInViewport({ ratio: 0.995 })
  await node(p, 'obs').locator('.trace-button').click()
  await expect(p.locator('.trace-bar')).toContainText('OBS')
})

test('format recovery does not roll back a more recent volume change', async ({ page: p }) => {
  const music = node(p, 'music')
  await music.locator('.add-effect').click()
  await p.locator('.effect-choice').filter({ hasText: '单声道合并' }).click()
  await p.locator('.inspector').getByText('单声道', { exact: true }).click()
  await expect(music.locator('.incompatible')).toHaveCount(1)
  const fader = music.getByRole('slider', { name: /输出增益/ })
  await fader.press('ArrowDown')
  await p.getByText('切回立体声', { exact: true }).click()
  await expect(music.locator('.incompatible')).toHaveCount(0)
  await expect(fader).toHaveAttribute('aria-valuenow', '-9.5')
  await expect(p.locator('[data-wire]')).toHaveCount(12)
})

test('build a split mix from an empty scene and inspect both endpoints', async ({ page: p }) => {
  await p.locator('.scene').click()
  await p.getByText('新建场景', { exact: true }).click()
  await p.getByRole('dialog').locator('input').fill('双路验证')
  await p.getByText('确定', { exact: true }).click()
  await p.locator('footer button[data-hint="音频连接与虚拟后端"]').click()
  await p.getByRole('button', { name: /Kotoa 测试驱动/ }).click()
  await p.keyboard.press('Escape')
  for (const name of ['Kotoa Play 1', '新建混音器', 'Kotoa Mic 1', 'Kotoa Mic 2']) {
    await p.getByRole('button', { name: '添加节点', exact: true }).click()
    if (name !== '新建混音器') await p.getByText('虚拟 / OBS', { exact: true }).click()
    await p.locator('.popover').getByText(name, { exact: true }).click()
  }
  const strip = p.locator('.node.mixer'),
    source = p.locator('.node.source')
  const outputs = p.locator('.node.destination')
  await drag(p, source.locator('.out'), strip.locator('.input'))
  for (const output of await outputs.all()) await drag(p, strip.locator('.out'), output.locator('.input'))
  await expect(p.locator('[data-wire]')).toHaveCount(3)
  await p.getByRole('button', { name: '一键整理', exact: true }).click()
  for (const output of await outputs.all()) {
    await output.locator('.trace-button').click()
    await expect(p.locator('.trace-bar')).toContainText('1 个来源（Kotoa Play 1）')
    await p.keyboard.press('Escape')
  }
})

test('pan on blank space, Ctrl+click multi-select, move, undo and zoom around the pointer', async ({
  page: p,
}) => {
  await p.getByRole('button', { name: '关闭检查器' }).click()
  await expect(p.locator('.inspector')).toHaveCount(0)
  await p.evaluate(
    () => new Promise<void>((done) => requestAnimationFrame(() => requestAnimationFrame(() => done()))),
  )
  const a = node(p, 'usb'),
    b = node(p, 'player')
  const start = (await a.boundingBox())!
  const blank = { x: start.x - 15, y: start.y - 10 }
  await p.mouse.move(blank.x, blank.y)
  await p.mouse.down()
  await p.mouse.move(blank.x + 68, blank.y + 47, { steps: 12 })
  await p.mouse.up()
  await expect(p.locator('.node.selected')).toHaveCount(0)
  const moved = (await a.boundingBox())!
  expect(moved.x - start.x).toBeCloseTo(68)
  expect(moved.y - start.y).toBeCloseTo(47)
  await a.locator('.node-name').click()
  const toggle = () => b.locator('.node-name').click({ modifiers: ['Control'] })
  await toggle()
  await expect(p.locator('.node.selected')).toHaveCount(2)
  await toggle()
  await expect(p.locator('.node.selected')).toHaveCount(1)
  await toggle()
  await expect(p.locator('.node.selected')).toHaveCount(2)
  const before = [await center(a), await center(b)]
  const name = await center(a.locator('.node-name'))
  await p.mouse.move(name.x, name.y)
  await p.mouse.down()
  await p.mouse.move(name.x + 56, name.y + 30, { steps: 9 })
  await p.mouse.up()
  const delta = (await center(a)).x - before[0].x
  expect(delta).toBeGreaterThan(40)
  expect((await center(b)).x - before[1].x).toBeCloseTo(delta, 1)
  await p.keyboard.press('Control+z')
  expect((await center(a)).x).toBeCloseTo(before[0].x, 1)
  const end = (await b.boundingBox())!
  const world = () => p.locator('.world').evaluate((el) => getComputedStyle(el).transform)
  const view = await world()
  await p.mouse.move(blank.x, blank.y)
  await p.mouse.wheel(0, -120)
  await p.mouse.move(before[1].x, before[1].y)
  await p.mouse.wheel(0, -120)
  await p.evaluate(
    () => new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve))),
  )
  expect(await world()).toBe(view)
  await p.keyboard.down('Control')
  await p.mouse.wheel(0, -120)
  await p.keyboard.up('Control')
  await expect.poll(async () => (await b.boundingBox())!.width).toBeGreaterThan(end.width)
  expect((await center(b)).x).toBeCloseTo(before[1].x, 0)
})
