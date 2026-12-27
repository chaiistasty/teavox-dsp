// Only scalar math and in-memory buffers are needed. Some libc++ builds
// reference I/O for diagnostic paths. Fail closed if any are ever reached.
export async function loadEngine(bytes) {
  const unsupported = () => { throw new Error('Unexpected WASI system call') }
  const { instance } = await WebAssembly.instantiate(bytes, {
    wasi_snapshot_preview1: {
      fd_close: unsupported, fd_seek: unsupported, fd_write: unsupported, poll_oneoff: unsupported,
    },
  })
  const engine = instance.exports
  engine._initialize()
  return ({ rate, block, hz, routing }) => {
    if (![rate, block, hz, routing].every(Number.isSafeInteger) ||
        !engine.probe(rate, block, hz, routing)) throw new RangeError('Invalid probe settings')
    const channel = i => new Float32Array(engine.memory.buffer, engine.input(i), rate).slice()
    return { note: engine.note(), confidence: engine.confidence(), latency: engine.latency(),
      rate, left: channel(0), right: channel(1) }
  }
}

// IEEE float stereo preserves the exact samples passed to the detector.
export function wav({ rate, left, right }) {
  const size = left.length * 8
  const bytes = new ArrayBuffer(58 + size)
  const view = new DataView(bytes)
  const u32 = (pos, value) => view.setUint32(pos, value, true)
  const u16 = (pos, value) => view.setUint16(pos, value, true)
  const tag = (pos, name) => [...name].forEach((char, i) => view.setUint8(pos + i, char.charCodeAt(0)))
  tag(0, 'RIFF')
  u32(4, bytes.byteLength - 8)
  tag(8, 'WAVE')
  tag(12, 'fmt ')
  u32(16, 18)
  u16(20, 3)
  u16(22, 2)
  u32(24, rate)
  u32(28, rate * 8)
  u16(32, 8)
  u16(34, 32)
  u16(36, 0)
  tag(38, 'fact')
  u32(42, 4)
  u32(46, left.length)
  tag(50, 'data')
  u32(54, size)
  for (let i = 0; i < left.length; i++) {
    view.setFloat32(58 + i * 8, left[i], true)
    view.setFloat32(62 + i * 8, right[i], true)
  }
  return bytes
}
