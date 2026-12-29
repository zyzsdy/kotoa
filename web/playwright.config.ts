import { defineConfig } from '@playwright/test'

export default defineConfig({
  testDir: 'tests',
  testMatch: '*.spec.ts',
  timeout: 20000,
  expect: { timeout: 3000 },
  workers: 3,
  fullyParallel: true,
  use: {
    baseURL: 'http://127.0.0.1:43161',
    channel: process.env.KOTOA_BROWSER || 'msedge',
    headless: true,
    locale: 'zh-CN',
    colorScheme: 'dark',
    viewport: { width: 1440, height: 900 },
    screenshot: 'only-on-failure',
  },
  webServer: {
    command: 'npm run preview -- --host 127.0.0.1 --port 43161 --strictPort',
    url: 'http://127.0.0.1:43161',
    reuseExistingServer: false,
  },
})
