// SPDX-License-Identifier: AGPL-3.0-only
import { spawnSync } from 'node:child_process'
import { checkScene, newNode, newScene, slotFor, stock, template } from '../src/model.ts'
import { eqResponse, paramSpecs } from '../src/builtins.ts'

// Match the JSON that WebView2 sends, without duplicating either preset in C++.
const scenes = [template(true), template(false)]
scenes.forEach(checkScene)
// Exercise the same JSON defaults and boundaries as the parameter editors.
const inserts = newScene('Offline controls')
for (const rate of [44100, 48000]) {
  for (const edge of ['initial', 'min', 'max', 'custom']) {
    const slots = stock.map((effect) => {
      const slot = slotFor(effect)
      if (edge === 'custom') {
        if (slot.type === 'eq') slot.params = { highPass: 65, low: 7.3, mid: -5, midHz: 1240, high: 8 }
      } else {
        for (const rule of paramSpecs(slot.type)) slot.params[rule.key] = rule[edge]
      }
      return slot
    })
    const params = slots.find((s) => s.type === 'eq').params
    const curve = [40, 120, 1000, 1240, 6000, 15000].map((hz) => [hz, eqResponse(params, rate, hz)])
    inserts.nodes.push({ ...newNode('mixer', edge, { rate, slots }), curve })
  }
}
checkScene(inserts)
const result = spawnSync(process.argv[2], [], {
  input: JSON.stringify([...scenes, inserts]),
  stdio: ['pipe', 'inherit', 'inherit'],
  windowsHide: true,
  timeout: 20000,
})
if (result.error) throw result.error
process.exitCode = result.status ?? 1
