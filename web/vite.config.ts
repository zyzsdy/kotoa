import { defineConfig } from 'vitest/config'
import react from '@vitejs/plugin-react'

export default defineConfig({
  base: './',
  define: { 'import.meta.env.KOTOA_VERSION': JSON.stringify(process.env.npm_package_version) },
  plugins: [
    react(),
    {
      name: 'offline-desktop-policy',
      apply: 'build',
      transformIndexHtml() {
        return [
          {
            tag: 'meta',
            attrs: {
              'http-equiv': 'Content-Security-Policy',
              content:
                "default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; font-src 'self'; base-uri 'none'; form-action 'none'",
            },
            injectTo: 'head-prepend',
          },
        ]
      },
    },
  ],
  // Keep even tiny font subsets as files. The desktop CSP only accepts
  // fonts served from the local application origin.
  build: { target: 'es2022', assetsInlineLimit: 0 },
  server: { host: '127.0.0.1' },
  test: { include: ['tests/*.test.ts'] },
})
