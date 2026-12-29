import { chromium } from '@playwright/test'
import { preview } from 'vite'
import { mkdirSync } from 'node:fs'
const folder = '../build/previews'
mkdirSync(folder, { recursive: true })
const server = await preview({ preview: { host: '127.0.0.1', port: 43160 } })
const browser = await chromium.launch({ channel: process.env.KOTOA_BROWSER || 'msedge' })
try {
  const page = await browser.newPage({ locale: 'zh-CN', colorScheme: 'dark' })
  page.on('console', (m) => {
    if (m.type() === 'error') {
      console.error(m.text().slice(0, 300))
      process.exitCode = 1
    }
  })
  page.on('pageerror', (e) => {
    console.error(e)
    process.exitCode = 1
  })
  await page.goto(server.resolvedUrls.local[0])
  await page.evaluate(() => document.fonts.ready)
  const shot = async (name) => {
    await page.waitForTimeout(230)
    await page.screenshot({ path: folder + '/' + name + '.png' })
  }
  for (const [width, height] of [
    [1440, 900],
    [1280, 800],
    [1024, 680],
  ]) {
    await page.setViewportSize({ width, height })
    await shot('canvas-' + width)
    await page.locator('footer button[data-hint="音频连接与虚拟后端"]').click()
    await shot('connections-' + width)
    const extra = await page
      .locator('.popover.connections')
      .evaluate((node) => node.scrollHeight - node.clientHeight)
    if (extra > 1) {
      console.error(width, 'connection panel scrolls by', extra)
      process.exitCode = 1
    }
    await page.keyboard.press('Escape')
    await page.getByRole('button', { name: '添加节点', exact: true }).click()
    await page.getByText('虚拟 / OBS', { exact: true }).click()
    await shot('outputs-' + width)
    await page.keyboard.press('Escape')
    // Connector handles intentionally protrude from the node boundary.
    // Check the controls inside the cards and the toolbar for clipping.
    const overflow = await page
      .locator('.toolbar,.rack,.slot,.inspector .setting,.device-actions,.primary-gain')
      .evaluateAll((nodes) =>
        nodes
          .filter((n) => n.scrollWidth > n.clientWidth + 10 || n.scrollHeight > n.clientHeight + 12)
          .map((n) => [n.className, n.scrollWidth - n.clientWidth, n.scrollHeight - n.clientHeight]),
      )
    console.log(width, 'overflowing controls', overflow)
    if (overflow.length) process.exitCode = 1
  }
  await page.getByText('直播控台', { exact: true }).click()
  await shot('live-small')
  await page.setViewportSize({ width: 1440, height: 900 })
  await shot('live')
  await page.locator('.dest-monitor').nth(1).locator('button').first().click()
  await shot('trace')
} finally {
  await browser.close()
  await server.close()
}
