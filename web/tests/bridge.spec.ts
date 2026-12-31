import { expect, test, type Page } from '@playwright/test'
import type { HostMessage } from '../src/bridge'
import type { Device, Scene } from '../src/model'

type Action = { type: string; tx: number; id: string; value: boolean; scene: Scene }
declare global {
  interface Window {
    replies: (message: HostMessage) => void
    calls: Action[]
    rejectNext?: boolean
    deferSync?: boolean
    startupDevices?: Device[]
  }
}
const node = (page: Page, id: string) => page.locator('[data-node="' + id + '"]')
const reply = (page: Page, m: HostMessage) => page.evaluate((msg) => window.replies(msg), m)
const phones: Device = { id: 'render:hd', kind: 'destination', name: '测试耳机', state: 'guarded' }
const virtual: Device = { id: 'mic:1', kind: 'destination', name: 'VB-CABLE · CABLE Output', state: 'online' }
const maximizer = { name: 'Sonic Maximizer', vendor: 'BBE Sound', category: 'Effect', buses: [] }
const vstCatalog: HostMessage = {
  type: 'catalog',
  vst2Enabled: true,
  scanned: true,
  list: [
    { ...maximizer, type: 'vst:two', format: 'VST2' },
    { ...maximizer, type: 'vst:three', format: 'VST3', category: 'Fx|EQ' },
  ],
  folders: ['C:\\VST3', 'C:\\Program Files\\Steinberg\\VSTPlugins', 'D:\\音乐\\VST2'],
  scanning: '',
  failures: 1,
  skipped: [{ path: 'D:\\音乐\\VST2\\旧版.dll', reason: '仅支持 Windows x64 插件' }],
}

test.beforeEach(async ({ page }) => {
  await page.addInitScript(() => {
    window.calls = []
    const webview = {
      addEventListener: (_: unknown, fn: (e: { data: HostMessage }) => void) => {
        window.replies = (data) => fn({ data })
      },
      postMessage: (action: Action) => {
        window.calls.push(structuredClone(action))
        if (action.type === 'ready')
          queueMicrotask(() =>
            window.replies({ type: 'devices', devices: window.startupDevices ?? [], driver: false }),
          )
        if (action.type === 'sync' && !window.deferSync) {
          const refuse = window.rejectNext
          window.rejectNext = false
          queueMicrotask(() =>
            window.replies(
              refuse
                ? { type: 'reject', tx: action.tx, error: '模拟宿主拒绝', path: ['music'] }
                : { type: 'ack', tx: action.tx, latency: {}, faults: {}, samples: {} },
            ),
          )
        }
      },
    }
    if (!window.chrome) Object.defineProperty(window, 'chrome', { value: {} })
    Object.defineProperty(window.chrome, 'webview', { value: webview })
  })
  await page.goto('/')
  await expect(page.locator('.node')).toHaveCount(11)
  await expect.poll(() => page.evaluate(() => window.calls.map((c) => c.type))).toEqual(['ready', 'sync'])
})
test('rejection rolls back both UI and saved data; asynchronous plugin faults surface', async ({
  page: p,
}) => {
  await p.evaluate(() => (window.rejectNext = true))
  await node(p, 'music').locator('.mute').click()
  await expect(p.getByRole('status')).toContainText('宿主拒绝')
  await expect(node(p, 'music').locator('.mute')).toHaveAttribute('aria-pressed', 'false')
  expect(
    await p.evaluate(
      () =>
        JSON.parse(localStorage.getItem('kotoa.scenes.v1')!)[0].nodes.find(
          (n: { id: string }) => n.id === 'music',
        ).mute,
    ),
  ).toBe(false)
  await reply(p, { type: 'ack', tx: 0, faults: { compress: '缺失插件' }, latency: {}, samples: {} })
  await expect(node(p, 'music').locator('.missing')).toHaveCount(1)
  await p.getByText('查看影响范围', { exact: true }).click()
  await expect(p.locator('.trace-bar')).toContainText('OBS 直播间')
  await expect(node(p, 'phones')).toHaveClass(/dim/)
  await expect(p.locator('[data-wire="voice-music"]')).toContainText('侧链暂停')
})

test('canvas meters default to mini and save the selection per mixer, live meters stay detailed', async ({
  page: p,
}) => {
  await p.setViewportSize({ width: 1016, height: 672 })
  await p.evaluate(() => document.fonts.ready)
  const style = p.getByRole('group', { name: '电平表' })
  const mini = style.getByRole('button', { name: '迷你' })
  const detailed = style.getByRole('button', { name: '详细' })
  await expect(p.locator('.mixer .meter.scaled')).toHaveCount(0)
  await expect(mini).toHaveAttribute('aria-pressed', 'true')
  await expect(node(p, 'music').locator('.meter')).toHaveCSS('width', '17px')
  await expect(node(p, 'master').locator('.controls')).toHaveCSS('height', '52px')
  const center = (id: string) =>
    node(p, id).evaluate((el) => {
      const style = getComputedStyle(el)
      return parseFloat(style.left) + parseFloat(style.width) / 2
    })
  const musicX = await center('music')
  const masterX = await center('master')
  await expect(node(p, 'music')).toHaveCSS('width', '192px')
  await expect(node(p, 'master')).toHaveCSS('width', '244px')
  await detailed.click()
  await expect(node(p, 'music')).toHaveCSS('width', '224px')
  expect(await center('music')).toBe(musicX)
  await node(p, 'master').locator('.node-name').click()
  await expect(mini).toHaveAttribute('aria-pressed', 'true')
  await detailed.click()
  await expect(node(p, 'master')).toHaveCSS('width', '276px')
  expect(await center('master')).toBe(masterX)
  await p.reload()
  await expect(detailed).toHaveAttribute('aria-pressed', 'true')
  const check = async (count: number) => {
    const meters = p.locator('.meter.scaled')
    await expect(meters).toHaveCount(count)
    for (const meter of await meters.all()) {
      await expect(meter.locator('.meter-scale small')).toHaveText(['-6', '-12', '-24', '-48'])
      const positions = await meter.evaluate((el) => {
        const bar = el.querySelector('.meter-bar')!.getBoundingClientRect()
        return Array.from(el.querySelectorAll('.meter-scale small'), (tick) => {
          const r = tick.getBoundingClientRect()
          return el.classList.contains('horizontal')
            ? (r.left + r.width / 2 - bar.left) / bar.width
            : (bar.bottom - r.top - r.height / 2) / bar.height
        })
      })
      expect(positions.map((v) => Math.round(v * 100))).toEqual([90, 80, 60, 20])
    }
  }
  await check(2)
  await mini.click()
  await expect(node(p, 'music')).toHaveCSS('width', '192px')
  expect(await center('music')).toBe(musicX)
  await expect(node(p, 'music').locator('.meter-scale')).toHaveCount(0)
  await expect(node(p, 'master').locator('.meter-scale')).toHaveCount(1)
  await p.keyboard.press('Control+z')
  await expect(detailed).toHaveAttribute('aria-pressed', 'true')
  await p.getByText('直播控台', { exact: true }).click()
  await check(5)
  await p.getByText('路由画布', { exact: true }).click()
  await check(2)
  await node(p, 'usb').locator('.node-name').click()
  await expect(style).toHaveCount(0)
})

test('host rejection restores send amount, cable opacity and solo without touching mute', async ({
  page: p,
}) => {
  const slider = p.locator('[data-send=music-master] input[type=range]')
  const line = p.locator('[data-wire=music-master] .wire')
  await slider.press('Home')
  await expect(line).toHaveCSS('opacity', '0.35')
  await p.evaluate(() => (window.rejectNext = true))
  await slider.press('End')
  await expect(p.getByRole('status')).toContainText('宿主拒绝')
  await expect(slider).toHaveValue('0')
  await expect(line).toHaveCSS('opacity', '0.35')
  await reply(p, { type: 'miniAction', action: 'mute', id: 'voice' })
  await reply(p, { type: 'miniAction', action: 'solo', id: 'music' })
  const solo = node(p, 'music').locator('.solo')
  await expect(solo).toHaveAttribute('aria-pressed', 'true')
  await p.evaluate(() => (window.rejectNext = true))
  await solo.click()
  await expect(solo).toHaveAttribute('aria-pressed', 'true')
  await expect(node(p, 'voice').locator('.mute')).toHaveAttribute('aria-pressed', 'true')
  await p.reload()
  await expect(slider).toHaveValue('0')
  await expect(solo).toHaveAttribute('aria-pressed', 'true')
})

test('unlabelled mini ticks sit behind each channel fill in both orientations', async ({ page: p }) => {
  await reply(p, {
    type: 'meters',
    cpu: 0,
    drops: 0,
    levels: [
      ['music', -18, -36, false, 0, -30, -40],
      ['master', -18, -36, false, 0, -30, -40],
    ],
  })
  for (const id of ['music', 'master']) {
    const meter = node(p, id).locator('.meter')
    await expect(meter).toHaveText('')
    const ticks = () =>
      meter.locator('.meter-bar').evaluateAll((bars) =>
        bars.map((bar) => {
          const rect = bar.getBoundingClientRect()
          const horizontal = rect.width > rect.height
          return Array.from(bar.querySelectorAll('.meter-tick'), (tick) => {
            const r = tick.getBoundingClientRect()
            const x = r.left + r.width / 2
            const y = r.top + r.height / 2
            const fraction = horizontal ? (x - rect.left) / rect.width : (rect.bottom - y) / rect.height
            const hit = document.elementFromPoint(x, y)
            return [Math.round(fraction * 100), hit === tick ? 'tick' : hit?.localName]
          })
        }),
      )
    const left = [
      [90, 'tick'],
      [80, 'tick'],
      [60, 'i'],
      [20, 'i'],
    ]
    const right = [
      [90, 'tick'],
      [80, 'tick'],
      [60, 'tick'],
      [20, 'i'],
    ]
    await expect.poll(ticks).toEqual(id === 'music' ? [left, right] : [left])
  }
})

test('clicking the red line on either mini meter clears just that mixer', async ({ page: p }) => {
  const levels = (music: boolean, master: boolean) =>
    reply(p, {
      type: 'meters',
      cpu: 0,
      drops: 0,
      levels: [
        ['music', -12, -15, music, 0, -24, -24],
        ['master', -6, -10, master, 0, -20, -20],
      ],
    })
  await levels(true, true)
  for (const id of ['music', 'master']) {
    const meter = node(p, id).locator('.meter')
    await expect(meter).toHaveClass(/clipped/)
    await expect(meter.locator('.clip-light')).toHaveCount(0)
    const line = await meter.evaluate((el) => {
      const style = getComputedStyle(el, '::after')
      const rect = el.getBoundingClientRect()
      const zoom = rect.height / el.clientHeight
      return {
        x: rect.left + zoom * (parseFloat(style.left) + parseFloat(style.width) / 2),
        y: rect.top + zoom * (parseFloat(style.top) + parseFloat(style.height) / 2),
        color: style.backgroundColor,
      }
    })
    expect(line.color).toBe('rgb(239, 68, 68)')
    await p.mouse.move(line.x, line.y)
    await expect(p.getByRole('tooltip')).toHaveText('点击清除')
    await p.mouse.click(line.x, line.y)
    expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'clearClip', id })
    await levels(false, id === 'music')
    await expect(meter).not.toHaveClass(/clipped/)
  }
})

test('clip lights follow the host latch and reset only the selected mixer', async ({ page: p }) => {
  const music = node(p, 'music').locator('.meter')
  const master = node(p, 'master').locator('.meter')
  const levels = (peak: number, clipped: boolean) =>
    reply(p, {
      type: 'meters',
      cpu: 0,
      drops: 0,
      levels: [
        ['music', -24, peak, clipped, 0, -30, -30],
        ['master', 1, -12, true, 0, -20, -20],
      ],
    })
  await p.getByRole('button', { name: '详细', exact: true }).click()
  const lamp = music.locator('.clip-light')
  await expect(lamp).toBeVisible()
  await lamp.hover()
  await expect(p.getByRole('tooltip')).toHaveText('点击清除')
  const off = await lamp.evaluate((el) => getComputedStyle(el).backgroundColor)
  await levels(0, true)
  await expect(lamp).not.toHaveCSS('background-color', off)
  await levels(-12, true)
  await expect(music).toHaveAccessibleName(/已削波/)
  await expect(music.locator('.meter-bar').first()).toHaveCSS('--v', '60%')
  await lamp.click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'clearClip', id: 'music' })
  await levels(-12, false)
  await expect(lamp).toHaveCSS('background-color', off)
  await expect(master).toHaveClass(/clipped/)
  await node(p, 'master').locator('.node-name').click()
  await p.getByRole('button', { name: '详细', exact: true }).click()
  await expect(master).toHaveClass(/clipped/)
  await master.locator('.clip-light').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'clearClip', id: 'master' })
  await p.getByText('直播控台', { exact: true }).click()
  const live = p.locator('.live-card').filter({ hasText: '音乐' }).locator('.meter')
  await levels(0, true)
  await expect(live).toHaveAccessibleName(/已削波/)
  await live.locator('.clip-light').hover()
  await expect(p.getByRole('tooltip')).toHaveText('点击清除')
  await live.press('Enter')
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'clearClip', id: 'music' })
})

test('physical cards follow the Windows format, preserve manual selection and never auto-resume', async ({
  page: p,
}) => {
  const mono: Device = {
    id: 'capture:mono',
    name: '单声道麦克风',
    state: 'online',
    kind: 'source',
    active: true,
    sampleRate: 44100,
    channels: 1,
    streamRate: 48000,
    streamChannels: 1,
  }
  const stereo: Device = {
    ...mono,
    id: 'capture:stereo',
    name: '录音接口',
    channels: 2,
    streamChannels: 2,
    sampleRate: 96000,
  }
  const surround: Device = { ...phones, channels: 8, sampleRate: 48000 }
  const report = (...devices: Device[]) => reply(p, { type: 'devices', devices, driver: false })
  const mic = node(p, 'usb')
  const inspector = p.locator('.inspector')
  const format = inspector.locator('.hardware-format')
  const selected = (id: string) =>
    p.evaluate(
      (id) =>
        window.calls
          .filter((c) => c.type === 'sync')
          .at(-1)!
          .scene.nodes.find((n) => n.id === id),
      id,
    )
  await report(mono, stereo, surround)
  await expect(p.locator('.node .channel-picker')).toHaveCount(2)
  await mic.locator('.node-name').click()
  await inspector.locator('select').first().selectOption(mono.id)
  await expect(mic.locator('[data-mode=auto]')).toHaveText('自动 1ch')
  await expect(mic.locator('.channel-picker')).toHaveAttribute('data-mode', 'auto')
  await expect(mic.locator('.meter span')).toHaveCount(1)
  await expect(format).toContainText('44.1 kHz')
  await expect(format).toContainText('1 · 单声道')
  await expect(format).toContainText('48 kHz · 单声道')
  await expect(format.locator('.input-peaks')).toHaveCount(0)
  await inspector.locator('select').first().selectOption(stereo.id)
  await expect(mic.locator('[data-mode=auto]')).toHaveText('自动 2ch')
  await expect(mic.locator('.meter span')).toHaveCount(2)
  await expect(format).toContainText('96 kHz')
  await expect(format).toContainText('2 · 立体声')
  await expect(mic.locator('[data-mode]')).toHaveCount(1)
  await expect(format.locator('[data-mode]')).toHaveCount(4)
  await mic.locator('.channel-picker').click()
  await expect(p.getByRole('menuitemradio')).toHaveCount(4)
  await expect(p.getByRole('menuitemradio', { checked: true })).toHaveText('自动 2ch')
  await p.getByRole('menu').locator('[data-mode=left]').click()
  await expect(p.getByRole('menu')).toHaveCount(0)
  await expect(mic.locator('.channel-picker')).toHaveText('L→LR')
  await expect(format.locator('[data-mode=left]')).toHaveAttribute('aria-pressed', 'true')
  await expect(format.locator('.input-side')).toHaveCount(2)
  await reply(p, {
    type: 'meters',
    cpu: 0,
    drops: 0,
    levels: [['usb', -12, -12, false, 0, -15, -15, -12, -120]],
  })
  await expect(format.locator('.input-side code')).toHaveText(['-12.0', '−∞'])
  await expect(mic.locator('.meter span').nth(1)).toHaveCSS('--v', '80%')
  expect(await selected('usb')).toMatchObject({ channelMode: 'left', channels: 2, device: stereo.id })
  await format.locator('[data-mode=right]').click()
  await expect(mic.locator('.channel-picker')).toHaveAttribute('data-mode', 'right')
  await report({ ...stereo, state: 'offline', active: false })
  await expect(format.locator('.input-peaks')).toHaveCount(0)
  await expect(format).toContainText('未知')
  await expect(format).not.toContainText('96 kHz')
  await report(mono, { ...stereo, state: 'guarded', active: false, sampleRate: 48000 }, surround)
  await expect(mic.locator('.channel-picker')).toHaveAttribute('data-mode', 'right')
  await expect(format).not.toContainText('应用音频流')
  await expect(format).toContainText('48 kHz')
  await p.reload()
  await report(mono, stereo, surround)
  await expect(mic.locator('.channel-picker')).toHaveAttribute('data-mode', 'right')
  await mic.locator('.node-name').click()
  await inspector.locator('select').first().selectOption(mono.id)
  await expect(mic.locator('.channel-picker')).toHaveAttribute('data-mode', 'auto')
  const output = node(p, 'phones')
  await output.locator('.node-name').click()
  await inspector.locator('select').first().selectOption(surround.id)
  await expect(format).toContainText('8 声道')
  await output.locator('.channel-picker').click()
  await expect(p.getByRole('menu')).toBeInViewport({ ratio: 1 })
  await p.keyboard.press('ArrowDown')
  await p.keyboard.press('Enter')
  await expect(output.locator('.channel-picker')).toHaveText('合并')
  await expect(output.locator('.channel-picker')).toBeFocused()
  await expect(format.locator('[data-mode=sum]')).toHaveAttribute('aria-pressed', 'true')
  expect(await selected('phones')).toMatchObject({ channelMode: 'sum', device: phones.id })
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'resume'))).toBe(false)
  await node(p, 'player').locator('.node-name').click()
  await expect(format).toHaveCount(0)
})

test('host rejection restores a built-in panel and preserves previously accepted mixer edits', async ({
  page: p,
}) => {
  const music = node(p, 'music')
  await music.locator('.swap').click()
  await music.locator('.slot-label').click()
  const field = p.locator('[data-param=threshold] input[type=number]')
  await field.fill('-35')
  await field.press('Enter')
  await expect(field).toHaveValue('-35')
  await p.evaluate(() => (window.rejectNext = true))
  await field.fill('-20')
  await field.press('Enter')
  await expect(p.getByRole('status')).toContainText('宿主拒绝')
  await expect(music.locator('.swap')).toHaveAttribute('aria-pressed', 'true')
  if (!(await field.isVisible())) await music.locator('.slot-label').click()
  await expect(field).toHaveValue('-35')
  await p.reload()
  await music.locator('.slot-label').click()
  await expect(field).toHaveValue('-35')
})

test('installs OBS only after explicit confirmation and never sends a path from the UI', async ({
  page: p,
}) => {
  const open = async () => {
    await p.locator('footer button[data-hint="音频连接与虚拟后端"]').click()
    await p.getByRole('button', { name: '安装 OBS 插件', exact: true }).click()
    await expect(p.getByRole('dialog')).toContainText('%ProgramData%\\obs-studio\\plugins\\kotoa-audio')
  }
  await open()
  await p.getByRole('button', { name: '取消', exact: true }).click()
  expect(await p.evaluate(() => window.calls.some((c) => c.type === 'installObs'))).toBe(false)
  await open()
  await p.getByRole('button', { name: '安装插件', exact: true }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'installObs' })
  await reply(p, { type: 'notice', message: '已安装。重新打开 OBS' })
  await expect(p.getByRole('status')).toContainText('已安装')
})

test('binds application audio to the conference return without recording on selection or restart', async ({
  page: p,
}) => {
  const app: Device = {
    id: 'process:c:/apps/meeting.exe',
    name: 'Meeting.exe',
    pid: 178,
    playing: true,
    kind: 'source',
    state: 'online',
  }
  const report = (devices: Device[]) =>
    reply(p, { type: 'devices', devices, driver: false, cable: true, processCapture: true })
  await report([app, virtual])
  await node(p, 'return').getByText('选择应用', { exact: true }).click()
  await p.locator('.inspector select').first().selectOption(app.id)
  const bound = await p.evaluate(() => window.calls.at(-1)!.scene)
  expect(bound.nodes.find((t) => t.id === 'meeting')?.returnDevice).toBe(app.id)
  await report([{ ...app, state: 'guarded' }, virtual])
  await expect(node(p, 'return').locator('.resume')).toBeVisible()
  await report([virtual])
  await expect(node(p, 'return')).toContainText('应用已退出')
  await report([{ ...app, pid: 335, state: 'guarded' }, virtual])
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'resume'))).toBe(false)
  await node(p, 'return').locator('.resume').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'resume', id: app.id })
  await p.getByRole('button', { name: '添加节点', exact: true }).click()
  await p.getByText('应用进程', { exact: true }).click()
  await p.getByPlaceholder('搜索应用名称或 PID').fill('335')
  await p.locator('.popover').getByText('Meeting.exe', { exact: true }).click()
  await expect(p.locator('.node.source')).toHaveCount(4)
})

test('backend switching requires live confirmation and Banana takes over only on demand', async ({
  page: p,
}) => {
  await reply(p, {
    type: 'devices',
    devices: [virtual],

    driver: false,
    cable: true,
    banana: true,
  })
  await p.locator('footer button[data-hint="音频连接与虚拟后端"]').click()
  await p.locator('.backend-option').filter({ hasText: 'Banana' }).click()
  await p.getByRole('button', { name: '切换后端', exact: true }).click()
  expect(await p.evaluate(() => window.calls.at(-1)?.scene.backend)).toBe('banana')
  await reply(p, {
    type: 'devices',
    devices: [{ ...virtual, name: 'Voicemeeter Out B1', state: 'guarded' }],

    driver: false,
    banana: true,
  })
  await node(p, 'meeting').locator('.resume').click()
  await expect(p.getByRole('dialog')).toContainText('接管 B1')
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'resume'))).toBe(false)
  await p.getByRole('button', { name: '连接 Banana', exact: true }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'resume', id: 'mic:1' })
})
test('WASAPI exclusive is per endpoint and requires confirmation without changing OBS', async ({
  page: p,
}) => {
  const mic: Device = { id: 'capture:usb', name: 'USB Mic', state: 'guarded', kind: 'source' }
  const report = (headset: Device) =>
    reply(p, { type: 'devices', driver: false, devices: [headset, mic, virtual] })
  const scene = () => p.evaluate(() => window.calls.filter((a) => a.type === 'sync').at(-1)!.scene)
  const original = await scene()
  const panel = p.locator('.inspector')
  const mode = panel.locator('.wasapi-mode')
  const choose = (id: string) => node(p, id).locator('.node-name').click()
  await report(phones)
  for (const id of ['obs', 'player', 'meeting', 'phones']) {
    await choose(id)
    await expect(mode).toHaveCount(0)
  }
  await panel.locator('select').first().selectOption(phones.id)
  await expect(mode.getByText('共享')).toHaveAttribute('aria-pressed', 'true')
  await mode.getByText('独占', { exact: true }).click()
  await expect(mode.locator('select')).toHaveValue('0')
  await expect(panel.locator('.hardware-format')).toContainText('共享格式参考')
  await mode.locator('select').selectOption('5')
  expect((await scene()).wasapiExclusive).toEqual([{ device: phones.id, periodMs: 5 }])
  await choose('usb')
  await panel.locator('select').first().selectOption(mic.id)
  await mode.getByText('独占', { exact: true }).click()
  await panel.locator('.resume').click()
  const confirmation = p.getByRole('dialog')
  await expect(confirmation).toContainText('其他应用将无法同时采集')
  await confirmation.getByText('取消').click()
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'resume'))).toBe(false)
  expect((await scene()).wires).toEqual(original.wires)
  await p.reload()
  await report({ ...phones, exclusiveMs: 5 })
  await choose('phones')
  await expect(mode.locator('select')).toHaveValue('5')
  await node(p, 'phones').locator('.resume').click()
  await expect(confirmation).toContainText(phones.name)
  await expect(confirmation).toContainText('调低监听音量')
  await confirmation.getByText('确认独占').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'resume',
    id: phones.id,
    sceneId: original.id,
    exclusiveMs: 5,
  })
  await report({ ...phones, exclusiveMs: 5, detail: '连接中' })
  await expect(mode.locator('select')).toBeDisabled()
  await report({
    ...phones,
    exclusiveMs: 5,
    detail: '独占失败，设备正被占用。请关闭占用它的应用或选择共享模式 · 0x8889000a',
  })
  await expect(panel).toContainText('0x8889000a')
  await expect(mode.locator('select')).toBeEnabled()
  await report({
    ...phones,
    exclusiveMs: 5,
    active: true,
    state: 'online',
    streamRate: 48000,
    sampleRate: 44100,
    streamBits: 24,
    streamChannels: 2,
    periodFrames: 256,
    streamLatencyMs: 6.4,
  })
  await expect(panel.locator('.hardware-format')).toContainText('256 帧 · 5.33 ms')
  await expect(panel.locator('.hardware-format')).toContainText('6.40 ms')
  await expect(panel.locator('.hardware-format')).not.toContainText('44.1 kHz')
  await expect(mode.getByText('共享')).toBeDisabled()
  await reply(p, { type: 'meters', timerFrames: 240, cpu: 0, drops: 0, levels: [] })
  await p.locator('footer .health').click()
  await expect(p.locator('.popover.health')).toContainText('WASAPI 独占 · 256 帧 · 5.33 ms')
  await expect(p.locator('.popover.health')).toContainText('内部处理周期240 帧 · 5.00 ms')
  await reply(p, { type: 'meters', timerFrames: 120, cpu: 0, drops: 0, levels: [] })
  await expect(p.locator('.popover.health')).toContainText('内部处理周期120 帧 · 2.50 ms')
  await p.keyboard.press('Escape')
  await panel.getByText('停止输出').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'hold', id: phones.id })
  await report({ ...phones, exclusiveMs: 5 })
  await mode.getByText('共享').click()
  expect((await scene()).wasapiExclusive).toEqual([{ device: mic.id, periodMs: 0 }])
  await report(phones)
  await panel.locator('.resume').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'resume', id: phones.id })
  await report({ ...phones, exclusiveAvailable: false })
  await expect(mode).toHaveCount(0)
})

test('WASAPI exclusive fits all languages and themes at minimum desktop size', async ({ page: p }) => {
  await p.setViewportSize({ width: 1016, height: 672 })
  const panel = p.locator('.inspector')
  await reply(p, { type: 'devices', driver: false, devices: [phones] })
  await node(p, 'phones').locator('.node-name').click()
  await panel.locator('select').first().selectOption(phones.id)
  await panel.getByRole('button', { name: '独占', exact: true }).click()
  const active: Device = {
    ...phones,
    exclusiveMs: 0,
    active: true,
    state: 'online',
    streamRate: 44100,
    sampleRate: 48000,
    streamBits: 24,
    streamChannels: 2,
    periodFrames: 128,
    streamLatencyMs: 3.8,
  }
  const failure: Device = {
    ...phones,
    exclusiveMs: 0,
    detail: '独占失败，设备正被占用。请关闭占用它的应用或选择共享模式 · 0x8889000a',
  }
  for (const theme of ['dark', 'light'] as const) {
    await p.emulateMedia({ colorScheme: theme })
    for (const lang of ['zh', 'en', 'ja']) {
      await p.locator('.global-trigger').click()
      await p.locator('.preferences select').selectOption(lang)
      await p.locator('.close-settings').click()
      await node(p, 'phones').locator('.node-name').click()
      for (const d of [active, failure]) {
        await reply(p, { type: 'devices', driver: false, devices: [d] })
        await expect(panel).toContainText(d.active ? '2.90 ms' : '0x8889000a')
        if (lang !== 'zh') await expect(panel).not.toContainText('独占失败')
        const clipped = await panel
          .locator('.wasapi-mode, .setting, .notice, .seg button, .resume')
          .evaluateAll((els) =>
            els.filter((e) => e.scrollWidth > e.clientWidth + 1).map((e) => e.textContent),
          )
        expect.soft(clipped, theme + ' ' + lang).toEqual([])
      }
    }
  }
})

test('disconnect retains binding, replug requires explicit resume and safety event updates both views', async ({
  page: p,
}) => {
  const hardware = (...devices: Device[]) => reply(p, { type: 'devices', devices, driver: false })
  await hardware(phones)
  const output = node(p, 'phones')
  await output.locator('.device-fault button').click()
  await p.locator('.inspector select').first().selectOption(phones.id)
  await expect(output).toHaveClass(/guarded/)
  await hardware()
  await expect(output).toContainText('设备已断开')
  await expect(output).toContainText(phones.name)
  await expect(p.locator('[data-wire="monitor-phones"]')).toHaveCount(1)
  await hardware({ ...phones, detail: '已重连 · 安全静音中' })
  await expect(output).toContainText('已重连')
  expect(await p.evaluate(() => window.calls.some((c) => c.type === 'resume'))).toBe(false)
  await output.locator('.resume').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'resume', id: phones.id })
  await hardware({ ...phones, state: 'online', active: true })
  await expect(output).toHaveClass(/online/)
  await p.getByText('停止输出', { exact: true }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'hold', id: phones.id })
  await reply(p, { type: 'safety', panic: true, reason: '系统休眠' })
  await expect(p.locator('.panic')).toHaveAttribute('aria-pressed', 'true')
  await p.getByText('直播控台', { exact: true }).click()
  await expect(p.locator('.dest-monitor').last()).toContainText('总静音中')
})
test('prefer VST3 on insert, allow VST2 replacement and keep its type across restart', async ({
  page: p,
}) => {
  await reply(p, vstCatalog)
  const mixer = node(p, 'music')
  await mixer.locator('.add-effect').click()
  const menu = p.locator('.popover.plugins')
  const matches = menu.locator('.effect-choice').filter({ hasText: maximizer.name })
  await expect(menu.getByText('优先 VST3')).toHaveAttribute('aria-pressed', 'true')
  await expect(matches).toHaveCount(1)
  await expect(matches).toContainText('VST3')
  await matches.click()
  const slot = mixer.locator('[data-slot]').filter({ hasText: maximizer.name })
  await expect(slot.locator('.slot-tag')).toHaveText('VST3')
  const id = await slot.getAttribute('data-slot')
  await slot.locator('.slot-tag').click()
  await p.getByText('替换插件', { exact: true }).click()
  await menu.getByRole('button', { name: 'VST2', exact: true }).click()
  await menu.locator('input').fill('BBE Sonic')
  await expect(matches).toHaveCount(1)
  await expect(matches).toContainText('VST2')
  await matches.click()
  await expect(slot.locator('.slot-tag')).toHaveText('VST2')
  await expect(slot).toHaveAttribute('data-slot', id!)
  await p.reload()
  await reply(p, vstCatalog)
  await expect(slot.locator('.slot-tag')).toHaveText('VST2')
  const saved = await p.evaluate(() => window.calls.find((call) => call.type === 'sync')!.scene)
  expect(saved.nodes.find((n) => n.id === 'music')!.slots.at(-1)).toMatchObject({ id, type: 'vst:two' })
  await slot.locator('.slot-label').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'editor', id })
})
test('VST shell scan reports progress and selects the matching WLM meter', async ({ page: p }) => {
  await reply(p, vstCatalog)
  const mixer = node(p, 'music')
  await mixer.locator('.add-effect').click()
  const menu = p.locator('.popover.plugins')
  await menu.locator('.effect-scan-link').click()
  await expect(menu).toHaveCount(0)
  await expect(p.locator('.vst2-switch')).toBeChecked()
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'scan'))).toBe(false)
  await p.locator('.scan-info .primary').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'scan' })
  const scanning = '6/7  WaveShell9-VST3.vst3  ·  28/29  WLM Meter Mono'
  await reply(p, { type: 'pluginProgress', scanning })
  await expect(p.locator('.scan-info')).toContainText(scanning)
  await expect(p.locator('.scan-info .primary')).toBeDisabled()
  await expect(p.locator('.vst2-switch')).toBeDisabled()
  await p.locator('.close-settings').click()
  await mixer.locator('.add-effect').click()
  await expect(menu.locator('.effect-footer')).toContainText(scanning)
  const stereo = { ...maximizer, name: 'WLM Meter Stereo', vendor: 'Waves' }
  await reply(p, {
    ...vstCatalog,
    list: [
      { ...stereo, type: 'vst:wlm2', format: 'VST2', layouts: [2] },
      { ...stereo, type: 'vst:wlm3', format: 'VST3', layouts: [2] },
      { ...stereo, type: 'vst:mono', format: 'VST3', name: 'WLM Meter Mono', layouts: [1] },
    ],
  })
  await menu.locator('input').fill('Waves WLM Meters')
  await expect(menu.locator('.effect-choice')).toHaveCount(2)
  await expect(menu.getByRole('button', { name: /WLM Meter Mono/ })).toBeDisabled()
  const match = menu.getByRole('button', { name: /WLM Meter Stereo/ })
  await expect(match).toContainText('VST3')
  await match.click()
  const scene = await p.evaluate(() => window.calls.filter((c) => c.type === 'sync').at(-1)!.scene)
  expect(scene.nodes.find((n) => n.id === 'music')!.slots.at(-1)?.type).toBe('vst:wlm3')
})

test('VST2 stays hidden until the host opts in and first scan opens settings without scanning', async ({
  page: p,
}) => {
  const add = node(p, 'music').locator('.add-effect')
  const menu = p.locator('.popover.plugins')
  const empty = { ...vstCatalog, list: [], vst2Enabled: false, scanned: false, failures: 0, skipped: [] }
  await reply(p, empty)
  await add.click()
  await expect(menu.locator('.seg')).toHaveCount(0)
  await expect(menu.locator('.effect-footer')).toContainText('首次使用外部插件')
  await expect(menu.locator('.effect-choice').first()).toBeEnabled()
  await menu.getByText('前往设置').click()
  const toggle = p.getByRole('switch', { name: '启用 VST2 插件' })
  await expect(toggle).not.toBeChecked()
  await expect(p.locator('.scan-info')).toContainText('首次扫描')
  await expect(p.locator('.scan-info .primary')).toHaveText('开始扫描')
  await toggle.click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'setVst2Enabled', value: true })
  await expect(toggle).not.toBeChecked()
  await reply(p, vstCatalog)
  await expect(toggle).toBeChecked()
  await toggle.click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'setVst2Enabled', value: false })
  expect(await p.evaluate(() => window.calls.some((c) => c.type === 'scan'))).toBe(false)
  await reply(p, { ...vstCatalog, vst2Enabled: false })
  await expect(toggle).not.toBeChecked()
  await expect(p.locator('.scan-info')).not.toContainText('VST2')
  await p.locator('.close-settings').click()
  await add.click()
  await expect(menu.locator('.seg')).toHaveCount(0)
  await expect(menu.locator('.effect-scan-link')).toHaveText('')
  await menu.locator('input').fill('VST2')
  await expect(menu.locator('.effect-choice')).toHaveCount(0)
  await menu.locator('input').fill('sonic')
  await expect(menu.locator('.effect-choice')).toContainText('VST3')
  await reply(p, { ...vstCatalog, vst2Enabled: undefined, list: [vstCatalog.list[0]] })
  await expect(menu.locator('.effect-choice')).toHaveCount(0)
  await expect(menu.locator('.effect-footer')).toContainText('检查扫描目录')
})

test('plugin library stars and inline notes persist, combine with sidechains and never insert a slot', async ({
  page: p,
}) => {
  await reply(p, vstCatalog)
  const add = node(p, 'music').locator('.add-effect')
  const menu = p.locator('.popover.plugins')
  const sonic = menu.locator('[data-effect="vst:three"]')
  const duck = menu.locator('[data-effect="duck"]')
  const search = menu.locator('.search input')
  const stars = menu.locator('.filter-star')
  const side = menu.locator('.filter-side')
  await add.click()
  await expect(stars).toHaveText('')
  await expect(side).toHaveText('')
  await stars.hover()
  await expect(p.getByRole('tooltip')).toContainText('仅星标')
  await stars.click()
  await expect(menu.locator('.no-effects')).toContainText('星形图标')
  await stars.click()
  await sonic.locator('.effect-star').click()
  await expect(sonic.locator('.effect-star')).toHaveAttribute('aria-pressed', 'true')
  await sonic.locator('.effect-edit').click()
  const note = p.getByRole('textbox', { name: '插件备注' })
  await note.fill('  唱歌 Vocal  ')
  await note.press('Enter')
  await expect(sonic.locator('.effect-note')).toHaveText('唱歌 Vocal')
  await sonic.locator('.effect-edit').click()
  await note.fill('取消')
  await note.press('Escape')
  await expect(sonic.locator('.effect-note')).toHaveText('唱歌 Vocal')
  // Saving a note must not move another row away during a pointer click.
  const gate = menu.locator('[data-effect="gate"]')
  await gate.locator('.effect-edit').click()
  await note.fill('人声')
  await duck.locator('.effect-star').click()
  await expect(gate.locator('.effect-note')).toHaveText('人声')
  await expect(duck.locator('.effect-star')).toHaveAttribute('aria-pressed', 'true')
  await gate.locator('.effect-edit').click()
  await note.fill('麦克风')
  await duck.locator('.effect-edit').click()
  await expect(duck.locator('input')).toBeFocused()
  await note.fill('取消')
  await duck.locator('.effect-edit').click()
  await expect(duck.locator('.effect-note')).toHaveCount(0)
  await expect(gate.locator('.effect-note')).toHaveText('麦克风')
  await stars.click()
  await expect(menu.locator('.effect-choice')).toHaveCount(2)
  await side.click()
  await expect(menu.locator('.effect-choice')).toHaveCount(1)
  await expect(duck).toBeVisible()
  await side.click()
  await reply(p, { ...vstCatalog, list: [...vstCatalog.list].reverse() })
  await search.fill('bbe 唱歌 VOCAL')
  await expect(menu.locator('.effect-choice')).toHaveCount(1)
  await expect(sonic).toBeVisible()
  expect(await p.evaluate(() => window.calls.filter((c) => c.type === 'sync'))).toHaveLength(1)
  await p.reload()
  await reply(p, vstCatalog)
  await add.click()
  await search.fill('vocal')
  await expect(sonic.locator('.effect-star')).toHaveAttribute('aria-pressed', 'true')
  await expect(sonic.locator('.effect-note')).toHaveText('唱歌 Vocal')
  await menu.locator('.search button').click()
  await expect(search).toBeFocused()
  await sonic.locator('.effect-edit').click()
  await note.fill('直播')
  await search.click()
  await expect(sonic.locator('.effect-note')).toHaveText('直播')
  await sonic.locator('.effect-edit').click()
  await note.fill('')
  await menu.getByRole('button', { name: '保存备注' }).click()
  await expect(sonic.locator('.effect-note')).toHaveCount(0)
  await stars.click()
  await sonic.locator('.effect-star').click()
  await expect(sonic).toHaveCount(0)
  await expect(duck).toBeVisible()
})

test('plugin library commits the focused note before closing and leaves invalid storage intact', async ({
  page: p,
}) => {
  const add = node(p, 'music').locator('.add-effect')
  const menu = p.locator('.popover.plugins')
  const row = menu.locator('[data-effect="duck"]')
  const draft = row.locator('input')
  const save = row.getByRole('button', { name: '保存备注' })
  await add.click()
  await row.locator('.effect-edit').click()
  await draft.fill('播客')
  await row.locator('.effect-star').click()
  await expect(row.locator('.effect-note')).toHaveText('播客')
  await expect(row.locator('.effect-star')).toHaveAttribute('aria-pressed', 'true')
  await row.locator('.effect-edit').click()
  await draft.fill('不保存')
  await draft.press('Tab')
  await expect(save).toBeFocused()
  await p.keyboard.press('Escape')
  await expect(row.locator('.effect-note')).toHaveText('播客')
  await row.locator('.effect-edit').click()
  await draft.fill('人声闪避')
  await draft.press('Tab')
  await expect(save).toBeFocused()
  await p.locator('.global-trigger').click()
  await p.locator('.close-settings').click()
  await add.click()
  await expect(row.locator('.effect-note')).toHaveText('人声闪避')
  await p.keyboard.press('Escape')
  await p.evaluate(() => localStorage.setItem('kotoa.effects.v1', '{bad data'))
  await add.click()
  await expect(menu.getByRole('alert')).toContainText('已保留原数据')
  await row.locator('.effect-star').click()
  expect(await p.evaluate(() => localStorage.getItem('kotoa.effects.v1'))).toBe('{bad data')
  await expect(row.locator('.effect-choice')).toBeEnabled()
})

test('plugin library switches between the flat list, collapsed vendors and nested categories', async ({
  page: p,
}) => {
  const plug = { ...maximizer, vendor: 'FabFilter', format: 'VST3' as const }
  const catalog: HostMessage = {
    ...vstCatalog,
    vst2Enabled: false,
    list: [
      vstCatalog.list[1],
      { ...plug, name: 'Pro-R', category: 'Fx/Reverb', type: 'vst:pro-r' },
      { ...plug, name: 'Pro-L', category: 'Fx', type: 'vst:pro-l' },
      { ...plug, name: 'Concert Hall', category: 'Fx|Reverb|Hall', type: 'vst:hall' },
    ],
  }
  await reply(p, catalog)
  const add = node(p, 'music').locator('.add-effect')
  const menu = p.locator('.popover.plugins')
  const change = menu.locator('.effect-group > button')
  const folder = (name: string) => menu.getByRole('button', { name, exact: true })
  const item = (name: string) => menu.locator('[data-effect="vst:' + name + '"]')
  const search = menu.locator('.search input')
  await add.click()
  await expect(menu.locator('.effect-folder')).toHaveCount(0)
  await change.click()
  await expect(menu.getByRole('menuitemradio', { name: '列表' })).toBeFocused()
  await p.keyboard.press('ArrowDown')
  await p.keyboard.press('Enter')
  await expect(menu.locator('.effect-folder')).toHaveCount(3)
  await expect(menu.locator('.effect-line')).toHaveCount(0)
  await expect(folder('FabFilter')).toHaveAttribute('aria-expanded', 'false')
  await folder('FabFilter').click()
  await expect(menu.locator('.effect-choice')).toHaveCount(3)
  await expect(item('pro-r')).toBeVisible()
  await expect(item('three')).toHaveCount(0)
  await change.click()
  await menu.getByRole('menuitemradio', { name: '按分类分组' }).click()
  await expect(folder('Fx')).toHaveAttribute('aria-expanded', 'false')
  await expect(item('pro-l')).toHaveCount(0)
  await folder('Fx').click()
  await expect(item('pro-l')).toBeVisible()
  await expect(item('pro-r')).toHaveCount(0)
  await folder('Reverb').click()
  await expect(item('pro-r')).toBeVisible()
  await expect(item('hall')).toHaveCount(0)
  await search.fill('Fx/Reverb Hall')
  await expect(item('hall')).toBeVisible()
  await expect(menu.locator('.effect-choice')).toHaveCount(1)
  await search.clear()
  await expect(folder('Reverb')).toHaveAttribute('aria-expanded', 'true')
  await expect(folder('Hall')).toHaveAttribute('aria-expanded', 'false')
  await p.reload()
  await reply(p, catalog)
  await add.click()
  await expect(folder('Fx')).toHaveAttribute('aria-expanded', 'false')
  await change.click()
  await expect(menu.getByRole('menuitemradio', { name: '按分类分组' })).toBeChecked()
  await menu.getByRole('menuitemradio', { name: '列表' }).click()
  await expect(menu.locator('.effect-folder')).toHaveCount(0)
  await expect(item('hall')).toBeVisible()
})

test('mixer controls, physical formats and parameter panels fit all locales and themes at minimum size', async ({
  page: p,
}) => {
  test.setTimeout(45000)
  await p.setViewportSize({ width: 1016, height: 672 })
  const mic: Device = {
    kind: 'source',
    id: 'capture:device',
    name: 'Mic',
    state: 'online',
    active: true,
    sampleRate: 44100,
    channels: 2,
    streamChannels: 2,
    streamRate: 48000,
  }
  await reply(p, { type: 'devices', devices: [mic], driver: false })
  await node(p, 'usb').locator('.node-name').click()
  await p.locator('.inspector select').first().selectOption(mic.id)
  await node(p, 'call').locator('.add-effect').click()
  await p.locator('.effect-choice').filter({ hasText: '单声道合并' }).click()
  await node(p, 'music').locator('[data-dial=width]').press('Home')
  await node(p, 'voice').locator('[data-dial=pan]').press('End')
  await node(p, 'voice').locator('.solo').click()
  const overflow = (selector: string) =>
    p
      .locator(selector)
      .evaluateAll((els) =>
        els
          .filter((el) => el.scrollWidth > el.clientWidth + 1)
          .map((el) => [el.className, el.textContent?.slice(0, 30), el.scrollWidth - el.clientWidth]),
      )
  for (const theme of ['dark', 'light'] as const) {
    await p.emulateMedia({ colorScheme: theme })
    for (const lang of ['zh', 'en', 'ja']) {
      await p.locator('.global-trigger').click()
      await p.locator('.preferences select').selectOption(lang)
      await p.locator('.close-settings').click()
      await node(p, 'music').locator('.node-name').click()
      await expect(p.locator('.inspect-plugin .sidechain-status')).toBeVisible()
      const panel =
        '.inspector, .inspect-plugin, .sidechain-status, .send-row, .send-target, .parameter, .param-number'
      expect.soft(await overflow(panel), lang + ' ' + theme).toEqual([])
      await expect(p.locator('footer .solo-clear')).toBeInViewport({ ratio: 1 })
      await node(p, 'voice').locator('.node-name').click()
      expect.soft(await overflow(panel), lang + ' ' + theme + ' sidechain').toEqual([])
      await node(p, 'usb').locator('.node-name').click()
      await expect(p.locator('.hardware-format')).toContainText('44.1 kHz')
      await expect(node(p, 'usb').locator('[data-mode=auto]')).toContainText('2ch')
      const cards =
        '.hardware-format,.hardware-format .setting,.channel-picker,.device-channels,.device-channels button,.mixer-head,.controls,.primary-gain,.stereo-controls,.dial-face,.stereo-controls button,.mute-solo,.mute-solo button'
      expect.soft(await overflow(cards), lang + ' ' + theme).toEqual([])
      await node(p, 'voice').locator('[data-dial=pan]').hover()
      await expect(p.getByRole('tooltip')).toBeInViewport({ ratio: 1 })
      await expect(p.getByRole('tooltip')).toContainText('R 100%')
      await expect(node(p, 'voice').locator('.stereo-controls')).toHaveText('')
      for (const id of ['voice', 'music', 'call', 'master']) {
        await node(p, id).locator('.slot-label').last().click()
        await expect(p.locator('.popover.settings')).toBeInViewport({ ratio: 0.999 })
        expect
          .soft(
            await overflow(
              '.parameter,.mono-options,.mono-options button,.effect-actions,.popover.settings,.effect-settings,.effect-actions button',
            ),
            lang + ' ' + theme + ' ' + id,
          )
          .toEqual([])
        await p.keyboard.press('Escape')
      }
    }
  }
})

test('VST picker and skipped modules fit both themes and all locales at minimum size', async ({
  page: p,
}) => {
  await p.setViewportSize({ width: 1016, height: 672 })
  await reply(p, vstCatalog)
  for (const theme of ['dark', 'light'] as const) {
    await p.emulateMedia({ colorScheme: theme })
    for (const lang of ['zh', 'en', 'ja']) {
      await p.locator('.global-trigger').click()
      await p.locator('.preferences select').selectOption(lang)
      await p.locator('.preferences nav [data-section=plugins]').click()
      await expect(p.locator('.scan-info')).toContainText(/VST3.*1.*VST2.*1/)
      await p.locator('.scan-skipped summary').click()
      await expect(p.locator('.scan-skipped code')).toContainText('旧版.dll')
      await expect(p.locator('.scan-skipped span')).toContainText('Windows x64')
      await expect(p.locator('.scan-info .primary')).toBeInViewport()
      const fits = (selector: string) =>
        p.locator(selector).evaluateAll((els) => els.every((el) => el.scrollWidth <= el.clientWidth + 1))
      expect(await fits('.pref-body,.path-list,.scan-info,.scan-skipped,.legacy-vst,.vst2-switch')).toBe(true)
      await p.locator('.close-settings').click()
      await node(p, 'music').locator('.add-effect').click()
      await expect(p.locator('.popover.plugins')).toBeInViewport({ ratio: 1 })
      await expect(p.locator('.popover.plugins .seg button')).toHaveCount(3)
      await p.locator('.effect-group > button').click()
      await expect(p.locator('.effect-group-options')).toBeInViewport({ ratio: 1 })
      expect(
        await fits(
          '.plugins,.plugins .seg button,.effect-heading,.effect-footer,.effect-scan-link,.effect-group-options button',
        ),
      ).toBe(true)
      await p.keyboard.press('Escape')
      await expect(p.locator('.effect-group-options')).toHaveCount(0)
      await p.locator('.popover.plugins input').fill('VST2 sonic')
      await expect(p.locator('.effect-choice')).toHaveCount(1)
      await expect(p.locator('.effect-choice')).toContainText('Sonic Maximizer')
      await p.keyboard.press('Escape')
    }
  }
})
test('aux menu binds to chosen bus and destination has no signal generator', async ({ page: p }) => {
  await reply(p, {
    type: 'catalog',
    list: [
      {
        type: 'vst:test',
        name: 'Dual Bus',
        vendor: 'test',
        category: 'Dynamics',
        buses: [
          { name: 'A', channels: 1, index: 1 },
          { name: 'B', channels: 2, index: 2 },
        ],
      },
    ],
    scanning: '',
    failures: 0,
  })
  await node(p, 'music').locator('.add-effect').click()
  await p.getByText('Dual Bus', { exact: true }).click()
  const plugin = p.locator('.inspector .inspect-plugin').filter({ hasText: 'Dual Bus' })
  const status = plugin.locator('.aux-note, .sidechain-status')
  await expect(plugin).toBeVisible()
  await expect(status).toHaveCount(0)
  await expect(p.locator('.inspector header small')).toHaveText('混音器')
  await expect(p.locator('.inspector h4').first()).toHaveText('音频格式')
  const a = await node(p, 'voice').locator('.out').boundingBox()
  const b = await node(p, 'music').locator('.aux').last().boundingBox()
  await p.mouse.move(a!.x + 5, a!.y + 5)
  await p.mouse.down()
  await p.mouse.move(b!.x + 5, b!.y + 5, { steps: 8 })
  await p.mouse.up()
  await p.getByText('B · 立体声 · 空闲').click()
  expect(await p.evaluate(() => window.calls.at(-1)?.scene.wires.at(-1)?.bus)).toBe(2)
  await expect(p.locator('.wire-badge').filter({ hasText: '侧链 · Aux 2' })).toHaveCount(1)
  await expect(p.locator('.wire-options')).toContainText('请在插件窗口中确认已选择外部侧链输入。')
  await node(p, 'voice').locator('.node-name').click()
  await expect(p.locator('.send-row.side .send-target')).toHaveText([
    /1\. 侧链压缩器 · Aux In 1/,
    /2\. Dual Bus · B/,
  ])
  await expect(p.getByRole('slider', { name: /发送量.*Dual Bus · B/ })).toHaveValue('100')
  await node(p, 'music').locator('.node-name').click()
  await expect(status).toHaveText(['侧链已连接'])
  await p.keyboard.press('Control+z')
  await expect(plugin).toBeVisible()
  await expect(status).toHaveCount(0)
  await reply(p, { type: 'devices', devices: [virtual], driver: true })
  await expect(node(p, 'meeting').getByText('测试音')).toHaveCount(0)
  expect(
    await p.evaluate(() => window.calls.some((c) => ['live', 'test', 'stopTest'].includes(c.type))),
  ).toBe(false)
})
test('live loudness follows one host stream, resets on selection and shares its history with the bar', async ({
  page: p,
}) => {
  const scene = await p.evaluate(() => window.calls.at(-1)!.scene)
  const frame = {
    scene: scene.id,
    id: 'master',
    available: true as const,
    intervals: 80,
    shortTerm: -15.2,
    momentary: -17.1,
    truePeak: -0.5,
    maximum: 0.3,
    history: [-165, -150, -152],
  }
  const meters = { type: 'meters' as const, cpu: 0, drops: 0, levels: [] }
  await reply(p, { ...meters, loudness: frame })
  await p.getByText('直播控台', { exact: true }).click()
  const select = p.locator('.loud-source select')
  const stats = p.locator('.loud-stat strong')
  const curve = p.locator('.loud-history polyline')
  await expect(select.locator('option')).toHaveCount(9)
  await expect(select.locator('[value=usb]')).toHaveCount(0)
  await expect(stats).toHaveText(['-15.2', '-17.1', '-0.5', '+0.3'])
  await expect(stats.nth(2)).toHaveClass('near')
  await expect(stats.last()).toHaveClass('over')
  await expect(curve).toHaveAttribute('points', '298,165 299,150 300,152')
  const chart = p.locator('.loud-history svg')
  const bounds = (await chart.boundingBox())!
  await p.mouse.move(Math.round(bounds.x + (bounds.width * 299) / 300), bounds.y + 20)
  await expect(p.getByRole('tooltip')).toContainText('-0.2 s · -15.0 LUFS')
  await p.locator('.loud-source button').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'resetLoudness',
    sceneId: scene.id,
    id: 'master',
  })
  await select.selectOption('obs')
  await reply(p, { ...meters, loudness: frame })
  await reply(p, { ...meters, loudness: { ...frame, id: 'obs', scene: 'earlier' } })
  await expect(stats).toHaveText(['—', '—', '—', '—'])
  await expect(curve).toHaveCount(0)
  const output = { ...frame, id: 'obs' }
  await reply(p, { ...meters, loudness: { ...output, intervals: 5, history: [] } })
  await expect(stats).toHaveText(['—', '-17.1', '-0.5', '+0.3'])
  await reply(p, { ...meters, loudness: output })
  await expect(stats.first()).toHaveText('-15.2')
  await p.locator('.mini-choose').click()
  await p.locator('.miniMixers').getByText('全部隐藏').click()
  const filtered = await p.evaluate(() => window.calls.at(-1)!.scene)
  expect(filtered.nodes).toEqual(scene.nodes)
  expect(filtered.wires).toEqual(scene.wires)
  expect(filtered.loudnessSource).toBe('obs')
  await p.goto('/?mini')
  for (const horizontal of [false, true]) {
    await p.setViewportSize(horizontal ? { width: 370, height: 64 } : { width: 110, height: 253 })
    await reply(p, { type: 'miniState', scene: filtered, panic: false, horizontal })
    await reply(p, { ...meters, loudness: output })
    await expect(p.locator('.mini-track')).toHaveCount(0)
    await expect(p.locator('.mini-loudness b')).toHaveText('OBS 直播间')
    await expect(stats).toHaveText(['-15.2', '-0.5'])
    await expect(curve).toHaveAttribute('points', '298,165 299,150 300,152')
    await expect(p.locator('.panic')).toBeInViewport({ ratio: 1 })
    await expect(p.locator('.restore')).toBeInViewport({ ratio: 1 })
    expect(
      await p.locator('.loud-history svg').evaluate((el) => {
        const chart = el.getBoundingClientRect()
        const panel = el.closest('.mini-loudness')!.getBoundingClientRect()
        return chart.height > 10 && chart.bottom <= panel.bottom && chart.right <= panel.right
      }),
    ).toBe(true)
  }
  await reply(p, { ...meters, loudness: { scene: scene.id, id: 'obs', available: false } })
  await expect(p.locator('.loud-history')).toHaveText('不可用')
  await expect(curve).toHaveCount(0)
  await reply(p, {
    type: 'miniState',
    scene: { ...filtered, miniMixers: ['monitor', 'voice'], loudnessSource: '' },
    panic: false,
    horizontal: false,
  })
  await expect(p.locator('.mini-loudness')).toHaveCount(0)
  await expect(p.locator('.mini-name')).toHaveText(['人声', '耳机监听'])
})

test('mini-bar reflects the host and forwards fine/coarse gain changes without a second scene', async ({
  page: p,
}) => {
  await p.getByText('直播控台', { exact: true }).click()
  await p.locator('.live-grip').nth(1).press('ArrowLeft')
  const scene = await p.evaluate(() => window.calls.at(-1)!.scene)
  await p.setViewportSize({ width: 88, height: 545 })
  await p.goto('/?mini')
  await expect.poll(() => p.evaluate(() => window.calls.map((c) => c.type))).toEqual(['miniReady'])
  await reply(p, { type: 'miniState', scene, panic: false, horizontal: false })
  const first = p.locator('.mini-track').first()
  await expect(first.locator('.mini-name')).toHaveText('音乐')
  const fitsNames = () =>
    p
      .locator('.mini-name > b')
      .evaluateAll((names) => names.length === 5 && names.every((el) => el.scrollWidth <= el.clientWidth + 1))
  expect(await fitsNames()).toBe(true)
  await first.hover()
  await p.mouse.wheel(0, 120)
  await p.keyboard.down('Shift')
  await p.mouse.wheel(0, -120)
  await p.keyboard.up('Shift')
  await p.keyboard.down('Control')
  await p.mouse.wheel(0, -120)
  await p.keyboard.up('Control')
  await first.dispatchEvent('wheel', { shiftKey: true, deltaX: 120 })
  await expect
    .poll(() => p.evaluate(() => window.calls.filter((c) => c.type === 'miniAction')))
    .toEqual([
      { type: 'miniAction', action: 'adjust', delta: -1, id: 'music' },
      { type: 'miniAction', action: 'adjust', delta: 0.1, id: 'music' },
      { type: 'miniAction', action: 'adjust', delta: 1, id: 'music' },
      { type: 'miniAction', action: 'adjust', delta: -0.1, id: 'music' },
    ])
  await first.locator('.mixer-switch').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'miniAction',
    action: 'bypass',
    id: 'music',
  })
  await expect(first.locator('.mute-solo button')).toHaveText(['M', 'S'])
  await first.locator('.solo').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'miniAction',
    action: 'solo',
    id: 'music',
  })
  await expect(first.locator('.solo')).toHaveAttribute('aria-pressed', 'false')
  scene.nodes.find((n) => n.id === 'music')!.solo = true
  scene.nodes.find((n) => n.id === 'music')!.bypass = true
  await p.setViewportSize({ width: 895, height: 64 })
  await reply(p, { type: 'miniState', scene, panic: true, horizontal: true })
  await expect(first.locator('.mixer-switch')).toHaveAttribute('aria-pressed', 'false')
  await expect(first.locator('.solo')).toHaveAttribute('aria-pressed', 'true')
  await first.locator('.mute').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'miniAction',
    action: 'mute',
    id: 'music',
  })
  expect(await fitsNames()).toBe(true)
  await expect(p.locator('.minibar')).toHaveClass(/row/)
  await expect(p.locator('.panic')).toBeInViewport({ ratio: 1 })
  await expect(p.locator('.panic')).toHaveText('恢复')
  await reply(p, { type: 'meters', cpu: 0, drops: 0, levels: [['music', 0, -24, true, 0, -20, -30]] })
  await first.locator('.clipped .clip-light').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'clearClip', id: 'music' })
})

test('integrated caption and status, no mode switch, compact controls at minimum size', async ({
  page: p,
}) => {
  await p.setViewportSize({ width: 1016, height: 672 })
  await expect(p).toHaveTitle('Kotoa')
  await expect(p.locator('footer .health')).toContainText('48 kHz')
  await expect(p.locator('footer .health')).toContainText('CPU')
  await expect(p.locator('body')).not.toContainText(
    /试音|测试音|外部音频 · 内部时钟|撤销栈|直播音频路由工作站/,
  )
  await expect(p.locator('.toolbar .health')).toHaveCount(0)
  await p.locator('footer .health').click()
  await expect(p.locator('.popover')).toContainText('引擎与设备')
  await expect(p.locator('.popover')).not.toContainText('试音')
  await p.keyboard.press('Escape')
  await p.locator('footer button[data-hint="音频连接与虚拟后端"]').click()
  await expect(p.locator('.popover')).not.toContainText('引擎与设备')
  await p.keyboard.press('Escape')
  for (const label of ['一键整理', '锁定路由'])
    await expect(p.getByRole('button', { name: label, exact: true })).toHaveText('')
  for (const [label, action] of [
    ['最小化', 'minimize'],
    ['最大化', 'maximize'],
    ['关闭', 'close'],
  ]) {
    await p.getByRole('button', { name: label, exact: true }).click()
    expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'window', action })
  }
  await reply(p, {
    type: 'windowState',
    maximized: true,
    dragRegions: true,
    profile: 'X:\\Kotoa',
    defaultProfile: 'X:\\Default',
  })
  await expect(p.getByRole('button', { name: '还原', exact: true })).toBeVisible()
  await p.locator('.global-trigger').click()
  for (const lang of ['zh', 'en', 'ja']) {
    await p.locator('.preferences select').selectOption(lang)
    const failed = await p
      .locator(
        '.toolbar,.pref-body,.preference,.scene-entry,.device-fault,.controls,.rack,.bus-strip,.slot,.primary-gain,.inspector .setting,.device-actions',
      )
      .evaluateAll((els) =>
        els
          .filter((el) => el.scrollWidth > el.clientWidth + 4)
          .map((el) => [el.className, el.scrollWidth - el.clientWidth]),
      )
    expect(failed, lang).toEqual([])
  }
})
test('scan roots, profile confirmation and release checks are host-mediated', async ({ page: p }) => {
  await reply(p, {
    type: 'catalog',
    folders: ['C:\\VST3', 'D:\\音乐\\VST3'],
    list: [],
    scanning: '',
    failures: 0,
  })
  await reply(p, {
    type: 'windowState',
    maximized: false,
    dragRegions: true,
    profile: 'X:\\Kotoa',
    defaultProfile: 'X:\\Default',
  })
  await p.locator('.global-trigger').click()
  const last = () => p.evaluate(() => window.calls.at(-1))
  await p.getByText('选择目录…').click()
  expect(await last()).toEqual({ type: 'pickProfile' })
  await reply(p, { type: 'profileChoice', path: 'D:\\配置', existing: false })
  await expect(p.locator('.dialog')).toContainText('D:\\配置')
  await p.getByText('取消', { exact: true }).click()
  expect(await last()).toEqual({ type: 'pickProfile' })
  await p.getByText('VST 插件', { exact: true }).click()
  await expect(p.locator('.path-row')).toHaveCount(2)
  await p.getByText('添加目录…').click()
  expect(await last()).toEqual({ type: 'addFolder' })
  await p.locator('.path-row .remove').last().click()
  expect(await last()).toEqual({ type: 'removeFolder', index: 1 })
  await p.getByText('恢复默认').click()
  expect(await last()).toEqual({ type: 'resetFolders' })
  await p.getByRole('button', { name: '开始扫描', exact: true }).click()
  expect(await last()).toEqual({ type: 'scan' })
  await p.getByText('关于与更新').click()
  await p.getByText('检查更新').click()
  expect(await last()).toEqual({ type: 'checkUpdate' })
  await expect(p.locator('.about .primary')).toBeDisabled()
  await reply(p, { type: 'update', status: 'unpublished', tag: '' })
  await expect(p.locator('.about')).toContainText('暂无公开的正式版本')
  await p.getByText('检查更新').click()
  await reply(p, { type: 'update', status: 'available', tag: 'v0.10.0' })
  await p.getByText('查看发布页').click()
  expect(await last()).toEqual({ type: 'openResource', id: 'releases' })
})
test('saved scenes prepare once, switch directly and retain separate parameters across queued edits', async ({
  page: p,
}) => {
  const choose = async (name: string) => {
    await p.locator('.scene').click()
    await p.locator('.scene-entry').getByText(name, { exact: true }).click()
    await expect(p.locator('.scene')).toContainText(name)
    await expect(p.getByRole('dialog')).toHaveCount(0)
  }
  await p.locator('.scene').click()
  await p.getByText('另存为副本', { exact: true }).click()
  await p.getByRole('dialog').locator('input').fill('唱歌')
  await p.getByText('确定', { exact: true }).click()
  await expect(p.locator('.scene')).toContainText('唱歌')
  const [original, copy] = await p.evaluate(() => window.calls.filter((c) => c.type === 'sync'))
  expect(copy).toMatchObject({ copyFrom: original.scene.id })
  expect(copy.scene.id).not.toBe(original.scene.id)
  await p.reload()
  await expect
    .poll(() => p.evaluate(() => window.calls.map((c) => c.type)))
    .toEqual(['ready', 'prepareScene', 'sync'])
  const knob = node(p, 'music').locator('[data-dial=pan]')
  await p.evaluate(() => {
    window.deferSync = true
    window.calls = []
  })
  await knob.hover()
  await p.mouse.wheel(0, -120)
  await expect(knob).toHaveAttribute('aria-valuenow', '5')
  await choose('日常连麦直播')
  await expect(knob).toHaveAttribute('aria-valuenow', '0')
  await choose('唱歌')
  await expect(knob).toHaveAttribute('aria-valuenow', '5')
  const edits = await p.evaluate(() => window.calls)
  expect(edits.map((c) => c.type)).toEqual(['sync', 'sync', 'sync'])
  for (const { tx } of edits) await reply(p, { type: 'ack', tx, latency: {}, samples: {}, faults: {} })
  await p.reload()
  await expect(knob).toHaveAttribute('aria-valuenow', '5')
  await choose('日常连麦直播')
  await expect(knob).toHaveAttribute('aria-valuenow', '0')
  await p.locator('.view-switch').getByText('直播控台').click()
  await choose('唱歌')
  await expect(p.locator('.live-card').first()).toBeVisible()
  await p.locator('.view-switch').getByText('路由画布').click()
  await expect(knob).toHaveAttribute('aria-valuenow', '5')
})

test('refused scene switch preserves the active scene on disk during deletion', async ({ page: p }) => {
  await p.locator('.scene').click()
  await p.getByRole('button', { name: /^删除场景/ }).click()
  await p.evaluate(() => (window.rejectNext = true))
  await p.getByText('删除', { exact: true }).click()
  await expect(p.getByRole('status')).toContainText('宿主拒绝')
  await expect(p.locator('.node')).toHaveCount(11)
  expect(await p.evaluate(() => JSON.parse(localStorage.getItem('kotoa.scenes.v1')!)[0].name)).toBe(
    '日常连麦直播',
  )
})

test('first launch assigns only default hardware, reload keeps existing bindings', async ({ page: p }) => {
  await p.evaluate(() => localStorage.clear())
  await p.addInitScript(() => {
    const id = sessionStorage.getItem('wasOpened') ? 'new' : 'mic'
    sessionStorage.setItem('wasOpened', 'yes')
    window.startupDevices = [
      { kind: 'source', id: 'capture:other', name: 'Other', state: 'online' },
      { kind: 'source', id: 'capture:' + id, name: 'Mic', state: 'online', systemDefault: true },
      { kind: 'destination', id: 'render:hp', name: 'Headphones', state: 'online', systemDefault: true },
    ]
  })
  await p.reload()
  const scene = () => p.evaluate(() => window.calls.find((a) => a.type === 'sync')?.scene)
  await expect
    .poll(async () => (await scene())?.nodes.find((n) => n.id === 'usb')?.device)
    .toBe('capture:mic')
  expect((await scene())?.nodes.find((n) => n.id === 'phones')?.device).toBe('render:hp')
  expect((await scene())?.nodes.find((n) => n.id === 'player')?.device).toBe('unbound:process:1')
  await p.reload()
  await expect
    .poll(async () => (await scene())?.nodes.find((n) => n.id === 'usb')?.device)
    .toBe('capture:mic')
  await expect(node(p, 'usb')).toContainText('设备已断开')
})
test('profile migration preserves scene data, locale and colors, excluding other web storage', async ({
  page: p,
}) => {
  const library = JSON.stringify({ group: 'vendor', marks: { duck: { starred: true, note: '旁白' } } })
  await p.evaluate((data) => {
    localStorage.setItem('unrelated', 'other')
    localStorage.setItem('kotoa.effects.v1', data)
  }, library)
  await p.locator('.global-trigger').click()
  await p.locator('.preferences select').selectOption('ja')
  await p.getByText('ライト', { exact: true }).click()
  await reply(p, { type: 'profileChoice', path: 'D:\\ユーザー', existing: false })
  await p.locator('.dialog .primary').click()
  const data = await p.evaluate(() => window.calls.at(-1) as unknown as { storage: Record<string, string> })
  expect(data.storage['kotoa.language']).toBe('ja')
  expect(data.storage['kotoa.theme']).toBe('light')
  expect(data.storage.unrelated).toBeUndefined()
  expect(data.storage['kotoa.effects.v1']).toBe(library)
  const id = JSON.parse(data.storage['kotoa.scenes.v1'])[0].id
  await p.addInitScript((storage) => {
    localStorage.clear()
    window.kotoaHost = { language: 'zh-CN', dragRegions: true, storage }
  }, data.storage)
  await p.reload()
  await expect(p.locator('html')).toHaveAttribute('lang', 'ja')
  await expect(p.locator('html')).toHaveAttribute('data-theme', 'light')
  expect(await p.evaluate(() => localStorage.getItem('kotoa.effects.v1'))).toBe(library)
  await expect.poll(() => p.evaluate(() => window.calls.find((a) => a.type === 'sync')?.scene.id)).toBe(id)
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'imported'))).toBe(true)
})

test('system language comes from Windows and the fallback directory can be reset', async ({ page: p }) => {
  await p.addInitScript(() => {
    window.kotoaHost = { language: 'ja-JP', dragRegions: true }
  })
  await p.reload()
  await expect(p.locator('html')).toHaveAttribute('lang', 'ja')
  await expect(p.locator('.scene span')).toHaveText('通話配信')
  const profile = 'X:\\Default'
  await reply(p, {
    type: 'windowState',
    maximized: false,
    profile,
    defaultProfile: profile,
    profileFallback: true,
    dragRegions: true,
  })
  await p.locator('.global-trigger').click()
  await expect(p.locator('.preferences select')).toHaveValue('system')
  await expect(p.locator('.preferences [role=alert]')).toBeVisible()
  await p.getByRole('button', { name: '既定に戻す' }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'pickProfile', reset: true })
  await reply(p, { type: 'profileChoice', path: profile, existing: true })
  await p.locator('.dialog .primary').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'activateProfile',
    path: profile,
    storage: {},
  })
})

const asioDriver = {
  id: '{00000000-1234-1234-1234-123456789ABC}',
  name: 'Studio Audio Interface 16x16 USB ASIO',
  rate: 96000,
  rates: [44100, 48000, 96000],
  preferred: 512,
  buffers: Array.from({ length: 249 }, (_, i) => 64 + i * 8),
}
const asioIn: Device = {
  id: 'asio:in:' + asioDriver.id + ':2:4c:52',
  name: '3/4 Mic L / Mic R · ' + asioDriver.name,
  kind: 'source',
  channels: 2,
  state: 'guarded',
}
const asioOut: Device = {
  id: 'asio:out:' + asioDriver.id + ':0:6f7574',
  name: '1 Monitor · ' + asioDriver.name,
  kind: 'destination',
  channels: 1,
  state: 'guarded',
}
const asioActive = {
  drivers: [asioDriver],
  driver: asioDriver.id,
  frames: 128,
  rate: 48000,
  inputLatency: 192,
  outputLatency: 288,
  xruns: 2,
}

test('turning off virtual audio and ASIO preserves wiring and stays off after reload', async ({
  page: p,
}) => {
  const open = () => p.locator('footer button').first().click()
  const panel = p.locator('.connections')
  const toggle = panel.getByRole('switch', { name: '启用 ASIO' })
  const scene = () => p.evaluate(() => window.calls.filter((c) => c.type === 'sync').at(-1)!.scene)
  const initial = await scene()
  await reply(p, { type: 'devices', driver: false, devices: [virtual], asio: { drivers: [asioDriver] } })
  await open()
  await expect(toggle).not.toBeChecked()
  await expect(panel.locator('.asio-setup')).toHaveCount(0)
  await toggle.click()
  await expect(panel.locator('.asio-setup')).toBeVisible()
  await panel.getByText('不使用虚拟音频').click()
  await expect(p.getByRole('dialog')).toContainText('腾讯会议麦克风')
  await p.getByRole('button', { name: '关闭虚拟音频', exact: true }).click()
  expect(await scene()).toMatchObject({ backend: 'none', asioEnabled: true, wires: initial.wires })
  await reply(p, { type: 'devices', driver: false, devices: [asioIn], asio: { drivers: [asioDriver] } })
  await node(p, 'usb').locator('.node-name').click()
  await p.locator('.inspector select').first().selectOption(asioIn.id)
  await reply(p, { type: 'devices', driver: false, devices: [asioIn], asio: asioActive })
  await open()
  await toggle.click()
  await p.getByRole('button', { name: '关闭 ASIO', exact: true }).click()
  await p.reload()
  await expect(node(p, 'meeting')).toContainText('已关闭')
  await expect(node(p, 'usb')).toContainText('已关闭')
  const saved = await scene()
  expect(saved).toMatchObject({ backend: 'none', asioEnabled: false, wires: initial.wires })
  expect(saved.nodes.find((n) => n.id === 'usb')?.device).toBe(asioIn.id)
  expect(saved.nodes.find((n) => n.id === 'meeting')?.device).toBe('mic:1')
  await expect(p.locator('footer')).not.toContainText('未检出')
  await open()
  await expect(toggle).not.toBeChecked()
  await expect(panel.locator('.backend-option[aria-pressed=true]')).toContainText('不使用虚拟音频')
  await expect(panel.locator('.notice')).toHaveCount(0)
  await p.keyboard.press('Escape')
  await p.locator('.view-switch').getByText('直播控台').click()
  await expect(p.locator('.dest-monitor.disabled')).toContainText('当前场景已关闭虚拟音频')
})

test('ASIO discovery, buffer selection, binding, start and diagnostics stay independent of virtual routing', async ({
  page: p,
}) => {
  await reply(p, {
    type: 'devices',
    driver: false,
    devices: [phones, virtual],
    asio: { drivers: [{ id: asioDriver.id, name: asioDriver.name }] },
  })
  await p.getByRole('button', { name: '添加节点', exact: true }).click()
  const add = p.locator('.popover.add')
  await add.getByRole('button', { name: 'ASIO', exact: true }).click()
  expect(await p.evaluate(() => window.calls.map((c) => c.type))).toEqual(['ready', 'sync'])
  await add.getByRole('switch', { name: '启用 ASIO' }).click()
  expect(await p.evaluate(() => window.calls.at(-1)?.scene.asioEnabled)).toBe(true)
  await add.getByText('驱动面板').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'asioPanel', id: asioDriver.id })
  await add.getByText('读取通道').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({
    type: 'inspectAsio',
    id: asioDriver.id,
  })
  await reply(p, {
    type: 'devices',
    driver: false,
    devices: [phones, virtual, asioIn, asioOut],
    asio: { drivers: [asioDriver], driver: asioDriver.id },
  })
  await expect(add).not.toContainText(phones.name)
  await expect(add.locator('.asio-rate select')).toHaveValue('0')
  await expect(add.locator('.asio-buffer optgroup').first().locator('option[value="128"]')).toHaveCount(1)
  await expect(add.locator('.asio-buffer optgroup').last().locator('option[value="152"]')).toHaveCount(1)
  await expect(add.locator('.asio-buffer option[value="128"]')).toContainText('1.33 ms')
  await add.locator('.asio-rate select').selectOption('48000')
  await expect(add.locator('.asio-buffer option[value="128"]')).toContainText('2.67 ms')
  await add.locator('.asio-buffer select').selectOption('128')
  await add.getByText(asioIn.name, { exact: true }).click()
  await expect(p.locator('.node.source')).toHaveCount(4)
  const scene = await p.evaluate(() => window.calls.filter((c) => c.type === 'sync').at(-1)!.scene)
  expect(scene.asioBuffer).toBe(128)
  expect(scene.asioRate).toBe(48000)
  expect(scene.backend).toBe('cable')
  const input = node(p, scene.nodes.at(-1)!.id)
  await expect(input).toContainText('ASIO · 3/4')
  await expect(input).not.toContainText('WASAPI')
  await expect(input.locator('.channel-picker')).toContainText('2ch')
  await node(p, 'phones').locator('.node-name').click()
  await p.locator('.inspector select').first().selectOption(asioOut.id)
  await expect(node(p, 'phones')).toContainText('ASIO · 1 Monitor')
  await expect(p.locator('.inspector')).not.toContainText('Windows 共享模式')
  const together = p.locator('.inspector').getByRole('button', { name: '同时连接 2 路' })
  await together.click()
  const confirmation = p.getByRole('dialog')
  await expect(confirmation).toContainText(asioIn.name)
  await expect(confirmation).toContainText(asioOut.name)
  await confirmation.getByText('取消', { exact: true }).click()
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'resumeAsio'))).toBe(false)
  await together.click()
  await confirmation.getByText('确认连接', { exact: true }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({
    type: 'resumeAsio',
    sceneId: scene.id,
    ids: [asioIn.id, asioOut.id],
  })
  expect(await p.evaluate(() => window.calls.some((a) => a.type === 'resume'))).toBe(false)
  await input.locator('.resume').click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'resume', id: asioIn.id })
  await reply(p, {
    type: 'devices',
    driver: false,
    devices: [{ ...asioIn, active: true, state: 'online', sampleRate: 48000, streamChannels: 2 }, asioOut],
    asio: asioActive,
  })
  await expect(p.locator('footer .health')).toContainText('ASIO · 48 kHz')
  await p.locator('footer .health').click()
  const health = p.locator('.popover.health')
  await expect(health).toContainText('主时钟 · ASIO')
  await expect(health).toContainText('128 帧 · 2.67 ms')
  await expect(health).toContainText('4.00 ms / 6.00 ms')
  await health.getByRole('button', { name: '停止全部 ASIO 通道' }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toEqual({ type: 'holdAsio' })
  await p.keyboard.press('Escape')
  await input.locator('.node-name').click()
  await expect(p.locator('.inspector .asio-setup').getByText('驱动面板')).toBeDisabled()
  await p.locator('.inspector').getByText('停止采集', { exact: true }).click()
  expect(await p.evaluate(() => window.calls.at(-1))).toMatchObject({ type: 'hold', id: asioIn.id })
  await reply(p, {
    type: 'devices',
    driver: false,
    devices: [asioIn, asioOut],
    asio: {
      drivers: [asioDriver],
      driver: asioDriver.id,
      error: 'ASIO 无法切换到指定采样率，请检查硬件时钟 · -995',
    },
  })
  await expect(p.locator('.inspector [role=alert]')).toContainText('硬件时钟 · -995')
  await expect(p.locator('footer .health')).toHaveClass(/warn/)
  await expect(input.locator('.resume')).toBeVisible()
})

test('ASIO setup and driver latency fit both themes and three languages at minimum size', async ({
  page: p,
}) => {
  test.setTimeout(45000)
  await p.setViewportSize({ width: 1016, height: 672 })
  const devices: Device[] = [
    asioIn,
    asioOut,
    ...Array.from({ length: 16 }, (_, i) => ({
      ...asioIn,
      channels: 1,
      id: 'asio:in:' + asioDriver.id + ':' + i + ':41',
      name: i + 1 + ' Mic ' + (i + 1) + ' · ' + asioDriver.name,
    })),
  ]
  const ready = { drivers: [asioDriver], driver: asioDriver.id }
  await reply(p, { type: 'devices', driver: false, devices, asio: ready })
  await p.locator('footer button[data-hint="音频连接与虚拟后端"]').click()
  await p.locator('.connections').getByRole('switch').click()
  await p.keyboard.press('Escape')
  await node(p, 'usb').locator('.node-name').click()
  await p.locator('.inspector select').first().selectOption(asioIn.id)
  const check = async (selector: string) => {
    const overflow = await p
      .locator(selector)
      .evaluateAll((els) =>
        els
          .filter((el) => el.scrollWidth > el.clientWidth + 1)
          .map((el) => [el.className, el.textContent?.slice(0, 28)]),
      )
    expect.soft(overflow).toEqual([])
  }
  for (const scheme of ['light', 'dark'] as const) {
    await p.emulateMedia({ colorScheme: scheme })
    for (const lang of ['zh', 'en', 'ja']) {
      await p.locator('.global-trigger').click()
      await p.locator('.preferences select').selectOption(lang)
      await p.locator('.close-settings').click()
      await p.locator('footer button').first().click()
      await expect(p.locator('.connections').getByRole('switch')).toBeChecked()
      await check('.connections, .connections h4, .connections .backend-option')
      await p.keyboard.press('Escape')
      await p.locator('.tools .primary').first().click()
      const add = p.locator('.popover.add')
      await add.getByRole('button', { name: 'ASIO', exact: true }).click()
      await expect(add).toBeInViewport({ ratio: 0.999 })
      await expect(add.locator('.asio-buffer select')).toHaveValue('0')
      await check(
        '.asio-setup, .asio-setup button, .device-tabs, .device-tabs button, .asio-filters, .popover.add',
      )
      await add.locator('.asio-filters select').first().selectOption('destination')
      await expect(add.getByText(asioOut.name, { exact: true })).toBeVisible()
      await expect(add.getByText(asioIn.name, { exact: true })).toHaveCount(0)
      await add.locator('.asio-filters select').first().selectOption('source')
      await add.locator('.asio-filters select').last().selectOption('2')
      await expect(add.locator('.menu-row:not(.emphasize)')).toHaveCount(1)
      await expect(add.getByText(asioIn.name, { exact: true })).toBeVisible()
      if (process.env.KOTOA_ASIO_PREVIEW)
        await p.screenshot({
          path: '../build/asio/' + scheme + '-' + lang + '-add.png',
          animations: 'disabled',
        })
      await p.keyboard.press('Escape')
      await reply(p, { type: 'devices', driver: false, devices, asio: asioActive })
      await p.locator('footer .health').click()
      await expect(p.locator('.popover.health .asio-stats')).toContainText('4.00 ms')
      await check('.asio-stats, .asio-stats .setting, .popover.health, .inspector, footer, footer .health')
      await p.keyboard.press('Escape')
      await reply(p, { type: 'devices', driver: false, devices, asio: ready })
    }
  }
})

test('remote controls publish confirmed state and ignore old events across scene copies', async ({
  page: p,
}) => {
  await p.locator('.global-trigger').click()
  await p.locator('nav').getByText('快捷键').click()
  await p.getByText('外部控制', { exact: true }).click()
  await p.locator('.hk-network input[type=checkbox]').first().check()
  await p.getByText('保存设置').click()
  await p.locator('.hk-head').getByText('快捷键').click()
  await p.locator('.hk-start button').nth(1).click()
  await p.locator('.hk-inputs input[type=checkbox]').check()
  await p.getByRole('button', { name: '保存', exact: true }).click()
  await p.keyboard.press('Escape')
  type Snapshot = {
    epoch: number
    snapshot: { scene: { id: string }; actions: { id: string; active: boolean }[] }
  }
  const status = () =>
    p.evaluate(() => window.calls.findLast((c) => c.type === 'shortcutFeedback') as unknown as Snapshot)
  const before = await status()
  expect(before.snapshot.actions).toHaveLength(1)
  const trigger: HostMessage = {
    type: 'shortcut',
    id: before.snapshot.actions[0].id,
    epoch: before.epoch,
    phase: 'fire',
    source: 'ws:1',
    value: 1,
  }
  await p.evaluate(() => {
    window.rejectNext = true
  })
  await reply(p, trigger)
  await expect(p.getByRole('status')).toContainText('宿主拒绝')
  expect((await status()).snapshot.actions[0].active).toBe(false)
  await reply(p, trigger)
  await expect.poll(async () => (await status()).snapshot.actions[0].active).toBe(true)
  await p.locator('.scene').click()
  await p.getByText('另存为副本', { exact: true }).click()
  await p.locator('.dialog input').fill('Copy')
  await p.keyboard.press('Enter')
  await expect.poll(async () => (await status()).snapshot.scene.id).not.toBe(before.snapshot.scene.id)
  const copy = await status()
  expect(copy.snapshot.actions[0].id).toBe(trigger.id)
  await reply(p, trigger)
  expect((await status()).snapshot.actions[0].active).toBe(true)
  await reply(p, { ...trigger, epoch: copy.epoch })
  await expect.poll(async () => (await status()).snapshot.actions[0].active).toBe(false)
  await p.locator('.scene').click()
  await p.locator('.scene-entry').nth(1).locator('.menu-row').click()
  await expect.poll(async () => (await status()).snapshot.actions[0].active).toBe(true)
})
