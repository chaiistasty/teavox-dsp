import { strict as assert } from 'node:assert'
import { readFile } from 'node:fs/promises'
import { loadEngine, wav } from './engine.mjs'

const run = await loadEngine(await readFile('build-browser/pitch.wasm'))
const defaults = { rate: 48000, block: 127, hz: 220, routing: 0 }
const first = run(defaults)
assert.equal(first.latency, 2048)
assert.ok(first.left.every(x => x === 0))
assert.ok(first.right.some(x => x > .24))
assert.ok(Math.abs(first.note - 57.001) < .001)
assert.ok(Math.abs(first.confidence - .998677) < .00001)
assert.throws(() => run({ ...defaults, block: 0 }), RangeError)
const bytes = new DataView(wav(first))
assert.equal(bytes.byteLength, 58 + first.rate * 8)
assert.equal(bytes.getUint32(46, true), first.rate)
for (let i = 0; i < first.rate; ++i) {
  assert.equal(bytes.getFloat32(58 + i * 8, true), first.left[i])
  assert.equal(bytes.getFloat32(62 + i * 8, true), first.right[i])
}

let cases = 0
for (const rate of [44100, 48000, 96000]) {
  for (const block of [64, 127, 256, 512, 1024]) {
    for (const hz of [80, 110, 220, 440, 880]) {
      for (const routing of [0, 1, 2, 3, 4]) {
        const result = run({ rate, block, hz, routing })
        if (routing === 4) {
          assert.equal(result.note, -1)
          assert.equal(result.confidence, 0)
        } else {
          const expected = 69 + 12 * Math.log2(hz / 440)
          assert.ok(Math.abs(result.note - expected) < .1, JSON.stringify({rate, block, hz, routing, detected: result.note}))
          assert.ok(result.confidence > .9)
        }
        if (routing === 3) assert.ok(result.left.every((x, i) => x === -result.right[i]))
        cases++
      }
    }
  }
}
console.log(cases, 'WebAssembly cases and lossless stereo WAV export passed')
