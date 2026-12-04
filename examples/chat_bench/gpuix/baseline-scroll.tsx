// profile-chat-scroll.tsx with an explicit exit (the original never exits on
// Linux) and more samples. Added locally for the hirsel-ui baseline.
import React from 'react'
import { createTestRoot } from '@gpuix/react/testing'
import { ChatApp } from './chat'

const count = Number(process.env.TURNS ?? 1000)
const root = createTestRoot()
const mountStart = performance.now()
root.render(<ChatApp turnCount={count} includeSafeMdx={process.env.SAFE_MDX === '1'} />)
const mountMs = performance.now() - mountStart
if (process.env.MOUNT_ONLY === '1') {
  console.log(JSON.stringify({ turns: count, mountMs: +mountMs.toFixed(1) }))
  process.exit(0)
}
const stat = (xs: number[]) => {
  const s = [...xs].sort((a, b) => a - b)
  const p = (q: number) => s[Math.min(s.length - 1, Math.ceil(q * s.length) - 1)]!
  return { p50: +p(0.5).toFixed(2), p95: +p(0.95).toFixed(2), max: +s.at(-1)!.toFixed(2) }
}
for (let i = 0; i < 10; i++) root.renderer.flush()
const idle: number[] = []
for (let i = 0; i < 40; i++) {
  const t = performance.now(); root.renderer.flush(); idle.push(performance.now() - t)
}
for (let i = 0; i < 10; i++) root.renderer.dispatchScrollWheel(700, 400, 0, i % 2 === 0 ? -160 : 160)
// Alternating: stays near the top. Then a long run downwards through new rows.
const alt: number[] = []
for (let i = 0; i < 40; i++) {
  const t = performance.now()
  root.renderer.dispatchScrollWheel(700, 400, 0, i % 2 === 0 ? -160 : 160)
  alt.push(performance.now() - t)
}
const down: number[] = []
for (let i = 0; i < 200; i++) {
  const t = performance.now()
  root.renderer.dispatchScrollWheel(700, 400, 0, -160)
  down.push(performance.now() - t)
}
console.log(JSON.stringify({ turns: count, mountMs: +mountMs.toFixed(1), idle: stat(idle), wheelAlt: stat(alt), wheelDown: stat(down) }))
process.exit(0)
