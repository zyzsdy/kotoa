// SPDX-License-Identifier: AGPL-3.0-only
import { spawnSync } from 'node:child_process'
import { checkScene, template } from '../src/model.ts'

// Match the JSON that WebView2 sends, without duplicating either preset in C++.
const scenes = [template(true), template(false)]
scenes.forEach(checkScene)
const result = spawnSync(process.argv[2], [], {
  input: JSON.stringify(scenes),
  stdio: ['pipe', 'inherit', 'inherit'],
  windowsHide: true,
  timeout: 20000,
})
if (result.error) throw result.error
process.exitCode = result.status ?? 1
