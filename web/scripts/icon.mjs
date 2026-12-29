// SPDX-License-Identifier: AGPL-3.0-only
// Rasterise the same mark the web shell uses. The resource file is checked in,
// so a normal desktop build does not require a browser.
import { chromium } from '@playwright/test'
import { readFileSync, writeFileSync } from 'node:fs'
const mark = readFileSync(new URL('../public/mark.svg', import.meta.url), 'utf8')
const sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
const browser = await chromium.launch({ channel: process.env.KOTOA_BROWSER || 'msedge' })
try {
  const page = await browser.newPage()
  const images = await page.evaluate(
    async ({ mark, sizes }) => {
      const icon = new Image()
      icon.src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(mark)
      await icon.decode()
      return sizes.map((size) => {
        const canvas = document.createElement('canvas')
        canvas.width = canvas.height = size
        canvas.getContext('2d').drawImage(icon, 0, 0, size, size)
        return canvas.toDataURL().split(',')[1]
      })
    },
    { mark, sizes },
  )
  const header = Buffer.alloc(6 + 16 * sizes.length)
  header.writeUInt16LE(1, 2)
  header.writeUInt16LE(sizes.length, 4)
  let offset = header.length
  const entries = images.map((png, i) => {
    const bytes = Buffer.from(png, 'base64')
    const pos = 6 + 16 * i
    header[pos] = header[pos + 1] = sizes[i] % 256
    header.writeUInt16LE(1, pos + 4)
    header.writeUInt16LE(32, pos + 6)
    header.writeUInt32LE(bytes.length, pos + 8)
    header.writeUInt32LE(offset, pos + 12)
    offset += bytes.length
    return bytes
  })
  writeFileSync(new URL('../../native/Kotoa.ico', import.meta.url), Buffer.concat([header, ...entries]))
} finally {
  await browser.close()
}
