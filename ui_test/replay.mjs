// Drives a compiled Hirsel WebHostState in-process. No browser, service,
// clipboard or wall clock. One step is one poll, not necessarily one key.
import { readFile } from 'node:fs/promises';
import { pathToFileURL } from 'node:url';
import { resolve } from 'node:path';
import { decodeA11yNodes, FLAG } from '../ui_host_web/web/a11y_dom.js';

const limits = { bytes: 160_000_000n, steps: 5_000_000_000n };
export function returned(out) {
  if (out.tag !== 'Returned') throw Error('Hirsel call failed: ' + out.tag);
  return out.value;
}

export const key = (code, mods = 0, cp = 0) => [
  { tag: 'EvKeyDown', values: [cp, code, mods] },
  { tag: 'EvKeyUp', values: [code, mods] }
];
export const commit = value => [{ tag: 'EvImeCommit', value }];
export const type = text => Array.from(text).flatMap(c => key(c.toUpperCase().codePointAt(0), 0, c.codePointAt(0)));
export const move = (x, y) => [{ tag: 'EvPointerMove', values: [x, y] }];
export const down = (x, y) => [{ tag: 'EvPointerDown', values: [x, y, 0, 0, 1] }];
export const up = (x, y) => [{ tag: 'EvPointerUp', values: [x, y, 0, 0] }];
export const click = (x, y) => [...move(x, y), ...down(x, y), ...up(x, y)];
export const wheel = (x, y, dy, dx = 0) => [{ tag: 'EvWheel', values: [x, y, dx, dy, 0] }];

// Bit i starts a new poll after gesture i. A key press is a down/up pair.
export function partition(gestures, mask) {
  const polls = [[]];
  for (const [i, events] of gestures.entries()) {
    if (i && (mask & 2 ** (i - 1))) polls.push([]);
    polls.at(-1).push(...events);
  }
  return polls;
}

function patch(prev, bytes, words) {
  const offset = words * 4;
  if (!offset) return bytes.slice();
  if (offset > prev.length) throw Error('Missing renderer asset update');
  const next = new Uint8Array(offset + bytes.length);
  next.set(prev.subarray(0, offset));
  next.set(bytes, offset);
  return next;
}

export async function replayFactory(sdk, fontPaths) {
  const { load } = await import(pathToFileURL(resolve(sdk, 'index.js')));
  const wasm = await readFile(resolve(sdk, 'compute.wasm'));
  const fonts = await Promise.all(fontPaths.map(path => readFile(path)));
  return async ({ width = 1190, height = 780, scale = 1, hz = 120, capture = false } = {}) => {
    const binding = await load(wasm);
    const machine = returned(binding.open.modules.web.entries.open(width, height, scale, limits));
    const host = machine.step.modules.web.entries;
    const call = (entry, ...args) => returned(host[entry](...args, limits));
    let now = 0, nodes = [], frame;
    let outlines = new Uint8Array(), images = new Uint8Array();
    try {
      for (const [slot, buf] of fonts.entries()) {
        for (let i = 0; i < buf.length; i += 262144) call('stage_font_chunk', buf.subarray(i, i + 262144));
        if (!call('commit_font', slot)) throw Error('Missing font in slot ' + slot);
      }
    } catch (e) {
      machine.close();
      throw e;
    }
    const step = (events = [], dt = 1000 / hz) => {
      if (!Number.isFinite(dt) || dt < 0) throw Error('Expected nonnegative time');
      now += dt;
      const f = call('step', events, now);
      if (f.a11y_dirty) nodes = decodeA11yNodes(f.a11y_nodes_le, f.a11y_utf8);
      if (capture && f.rendered) {
        frame = f;
        if (f.outlines_dirty) outlines = patch(outlines, f.outlines_le, f.outlines_offset_words);
        if (f.images_dirty) images = patch(images, f.images_le, f.images_offset_words);
      }
      return f;
    };
    const byLabel = label => {
      const match = nodes.find(n => n.label === label);
      if (!match) throw Error('Missing control: ' + label);
      return match;
    };
    return {
      get now() { return now; },
      get tree() { return nodes; },
      get focus() { return nodes.find(n => n.flags & FLAG.FOCUSED); },
      point(label) {
        const {x, y, w, h} = byLabel(label);
        return [x + w / 2, y + h / 2];
      },
      byLabel, step, call,
      // Snapshots read the final draw list. Never synthesize a fresh frame:
      // that could conceal a missed invalidation.
      snapshot() {
        if (!capture || !frame) throw Error('Snapshot requires a rendered capture frame');
        return { frame, outlines, images };
      },
      close: () => machine.close(),
    };
  };
}
