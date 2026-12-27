import { loadEngine, wav } from './engine.mjs'

const get = id => document.getElementById(id)
const keys = ['hz', 'rate', 'block', 'routing']
const form = get('settings')
const status = get('notice')
const config = () => Object.fromEntries(keys.map(key => [key, Number(get(key).value)]))
const notes = ['C', 'C♯', 'D', 'D♯', 'E', 'F', 'F♯', 'G', 'G♯', 'A', 'A♯', 'B']
const mode = ['right', 'left', 'both', 'inverted', 'silent']
const insights = [
  'Only the right channel carries the tone. A detector that reads only the left channel would miss it.',
  'Only the left channel carries the tone. Switch to right only and compare the readings.',
  'Both channels carry the same tone. Try inverting the right channel.',
  'The channels cancel when added together. TeaVOX can still track the pitch in each signal.',
  'Both channels are silent. The detector should clear the previous note.',
]
let run, result

function draw(id, data, rate, center) {
  const end = rate / 50
  const path = []
  for (let i = 0; i <= end; i++) {
    path.push((i ? 'L' : 'M') + (i * 960 / end).toFixed(2) + ' ' + (center - data[i] * 152).toFixed(2))
  }
  get(id).setAttribute('d', path.join(''))
}

function update() {
  const spec = config()
  result = run(spec)
  const { note, confidence, latency, left, right, rate } = result
  const n = Math.round(note)
  get('frequency').textContent = spec.hz + ' Hz'
  get('hz').setAttribute('aria-valuetext', spec.hz + ' Hz')
  get('note').textContent = note < 0 ? '—' : notes[n % 12] + (Math.floor(n / 12) - 1)
  get('midi').textContent = note < 0 ? 'None' : note.toFixed(3)
  get('confidence').textContent = confidence.toFixed(4)
  get('delay').textContent = (latency * 1000 / rate).toFixed(2) + ' ms'
  get('insight').textContent = insights[spec.routing]
  get('plot').setAttribute('aria-label', get('routing').selectedOptions[0].textContent +
    (spec.routing === 4 ? '' : ', ' + spec.hz + ' Hz'))
  draw('left', left, rate, 50)
  draw('right', right, rate, 150)
  status.textContent = ''
}

function restore() {
  const params = new URLSearchParams(location.search)
  for (const id of keys) {
    const value = params.get(id)
    if (!value || !/^\d{1,5}$/.test(value)) continue
    const input = get(id)
    if (id === 'hz' ? +value >= 80 && +value <= 880 :
        [...input.options].some(option => option.value === value)) input.value = value
  }
}

get('save').addEventListener('click', () => {
  const { hz, rate, routing } = config()
  const link = document.createElement('a')
  link.download = ['teavox', mode[routing], hz + 'Hz', rate].join('-') + '.wav'
  link.href = URL.createObjectURL(new Blob([wav(result)], { type: 'audio/wav' }))
  link.click()
  setTimeout(() => URL.revokeObjectURL(link.href), 10000)
})

get('share').addEventListener('click', async () => {
  const url = new URL(location.href)
  url.search = new URLSearchParams(config())
  try {
    await navigator.clipboard.writeText(url.href)
    status.textContent = 'Test link copied.'
  } catch {
    status.textContent = url.href
  }
})

try {
  const response = await fetch('./pitch.wasm')
  if (!response.ok) throw new Error('Could not load pitch.wasm')
  run = await loadEngine(await response.arrayBuffer())
  restore()
  update()
  for (const id of ['controls', 'save', 'share', 'reset']) get(id).disabled = false
  form.addEventListener('input', update)
  form.addEventListener('reset', () => requestAnimationFrame(update))
  form.addEventListener('submit', event => event.preventDefault())
} catch (error) {
  get('insight').textContent = 'The pitch engine could not start. Reload in a browser with WebAssembly enabled or run the C++ example below.'
  console.error(error)
}
