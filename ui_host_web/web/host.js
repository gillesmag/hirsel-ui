// Reusable browser host shell for Hirsel UI WASM (Compute ABI v2) apps.
// Connects a Hirsel WASM machine to WebGPU (with WebGL2 fallback), DOM input/IME/clipboard,
// ResizeObserver HiDPI scaling, on-demand requestAnimationFrame, and an A11yWire DOM mirror.

import { createWebGpuRenderer } from './renderer_webgpu.js';
import { createWebGl2Renderer } from './renderer_webgl2.js';

const LIMITS = { bytes: 60_000_000n, steps: 2_000_000_000n };
const FONT_CHUNK_BYTES = 262_144;
const CURSORS = ['default', 'pointer', 'text', 'col-resize', 'row-resize', 'grab'];
const A11Y_ROLES = ['region', 'group', 'button', 'note', 'textbox', 'region', 'img', 'dialog'];
const utf8Dec = new TextDecoder('utf-8');

function mapMods(e) {
  let m = 0;
  if (e.shiftKey) m |= 1;
  if (e.ctrlKey) m |= 2;
  if (e.altKey) m |= 4;
  if (e.metaKey) m |= 8;
  return m;
}

function mapKey(e) {
  const mods = mapMods(e);
  switch (e.key) {
    case 'Backspace': return { cp: 0, kc: 8, mods };
    case 'Tab':       return { cp: 0, kc: 9, mods };
    case 'Enter':     return { cp: 13, kc: 13, mods };
    case 'Escape':    return { cp: 0, kc: 27, mods };
    // ui_core.root navigation key codes sit above the printable ASCII range.
    case 'PageUp':    return { cp: 0, kc: 0x121, mods };
    case 'PageDown':  return { cp: 0, kc: 0x122, mods };
    case 'End':       return { cp: 0, kc: 0x123, mods };
    case 'Home':      return { cp: 0, kc: 0x124, mods };
    case 'ArrowLeft': return { cp: 0, kc: 0x125, mods };
    case 'ArrowUp':   return { cp: 0, kc: 0x126, mods };
    case 'ArrowRight':return { cp: 0, kc: 0x127, mods };
    case 'ArrowDown': return { cp: 0, kc: 0x128, mods };
    case 'Delete':    return { cp: 0, kc: 127, mods };
    default: break;
  }
  // One character, which is two UTF-16 units outside the basic plane; named keys ("Dead",
  // "Shift", "F1") are longer.
  if ([...e.key].length === 1) {
    const cp = e.key.codePointAt(0) >>> 0;
    const upper = e.key.toUpperCase();
    const ucp = upper.codePointAt(0) >>> 0;
    const kc = (ucp >= 65 && ucp <= 90) ? ucp : (cp === 32 ? 32 : cp);
    const hasCmd = (mods & (2 | 4 | 8)) !== 0;
    return { cp: hasCmd ? 0 : cp, kc, mods };
  }
  return null;
}

function mapButton(domBtn) {
  if (domBtn === 0) return 0;
  if (domBtn === 2) return 1; // Hirsel SigRightClick triggers on button == 1
  return 2;
}

function unwrapOutcome(label, out) {
  if (out && out.tag === 'Returned') return out.value;
  throw new Error(`${label} failed: ${JSON.stringify(out)}`);
}

function syncA11yDom(rootEl, frame, onActivateNode) {
  if (!rootEl || !frame.a11y_dirty) return;
  const bytes = frame.a11y_nodes_le;
  const utf8 = frame.a11y_utf8;
  const words = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
  const fwords = new Float32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
  const count = (words.length / 12) | 0;

  const frag = document.createDocumentFragment();
  for (let i = 0; i < count; i++) {
    const b = i * 12;
    const roleId = words[b + 1];
    const flags = words[b + 2];
    const x = fwords[b + 3];
    const y = fwords[b + 4];
    const w = fwords[b + 5];
    const h = fwords[b + 6];
    const lblOff = words[b + 7];
    const lblLen = words[b + 8];
    const valOff = words[b + 9];
    const valLen = words[b + 10];
    if (w <= 0 || h <= 0) continue;

    // Mirror interactive controls and labeled elements (matches macOS c712a9d pruning).
    const isInteractive = roleId === 2 || roleId === 4;
    if (!isInteractive && lblLen === 0 && valLen === 0) continue;

    const label = lblLen > 0 ? utf8Dec.decode(utf8.subarray(lblOff, lblOff + lblLen)) : '';
    const value = valLen > 0 ? utf8Dec.decode(utf8.subarray(valOff, valOff + valLen)) : '';

    const el = document.createElement(roleId === 2 ? 'button' : 'div');
    if (roleId !== 2) el.setAttribute('role', A11Y_ROLES[roleId] || 'group');
    if (label) el.setAttribute('aria-label', label);
    if (value && roleId === 4) el.setAttribute('aria-valuetext', value);
    if (flags & 2) el.setAttribute('aria-disabled', 'true');
    el.style.position = 'absolute';
    el.style.left = `${x}px`;
    el.style.top = `${y}px`;
    el.style.width = `${w}px`;
    el.style.height = `${h}px`;
    if (isInteractive) {
      el.addEventListener('click', (ev) => {
        ev.preventDefault();
        onActivateNode(x + w * 0.5, y + h * 0.5);
      });
    }
    frag.appendChild(el);
  }
  rootEl.replaceChildren(frag);
}

export async function mountHirselApp({
  canvas,
  a11yRoot,
  imeInput,
  sdkModule,
  wasmUrl,
  shaderBaseUrl,
  fonts = [],
  onStatus = () => {},
}) {
  onStatus('Initializing GPU renderer...');
  const params = new URLSearchParams(window.location.search);
  const forceGl = params.get('renderer') === 'webgl2';

  let renderer = null;
  if (!forceGl) {
    try {
      renderer = await createWebGpuRenderer(canvas, shaderBaseUrl);
    } catch (err) {
      console.warn('WebGPU unavailable, falling back to WebGL2:', err);
    }
  }
  if (!renderer) {
    renderer = createWebGl2Renderer(canvas);
  }

  onStatus(`Loading WASM (${renderer.backend})...`);
  const binding = await sdkModule.load(await fetch(wasmUrl));

  function readSize() {
    const rect = canvas.getBoundingClientRect();
    const dpr = Math.max(1, Math.min(window.devicePixelRatio || 1, 3));
    const cssW = Math.max(320, Math.round(rect.width || window.innerWidth));
    const cssH = Math.max(240, Math.round(rect.height || window.innerHeight));
    const physW = Math.max(1, Math.round(cssW * dpr));
    const physH = Math.max(1, Math.round(cssH * dpr));
    if (canvas.width !== physW || canvas.height !== physH) {
      canvas.width = physW;
      canvas.height = physH;
    }
    return { cssW, cssH, dpr, physW, physH };
  }

  let dims = readSize();
  const machine = unwrapOutcome('open', binding.open.web.open(dims.cssW, dims.cssH, dims.dpr, LIMITS));

  for (let slot = 0; slot < fonts.length; slot++) {
    onStatus(`Loading font ${slot + 1}/${fonts.length}...`);
    const resp = await fetch(fonts[slot]);
    if (!resp.ok) {
      console.warn(`Font fetch failed (${fonts[slot]}): ${resp.status}`);
      continue;
    }
    const buf = new Uint8Array(await resp.arrayBuffer());
    for (let off = 0; off < buf.length; off += FONT_CHUNK_BYTES) {
      unwrapOutcome('stage_font_chunk', machine.step.web.stage_font_chunk(buf.subarray(off, off + FONT_CHUNK_BYTES), LIMITS));
    }
    unwrapOutcome('commit_font', machine.step.web.commit_font(slot, LIMITS));
  }

  const queue = [];
  let rafId = 0;
  let wantsFrames = true;
  let lastInstCount = 0;
  let lastStepMs = 0;

  function schedule() {
    if (!rafId) {
      rafId = requestAnimationFrame(tick);
    }
  }

  function pushEvent(ev) {
    const len = queue.length;
    if (len > 0) {
      const prev = queue[len - 1];
      if (ev.tag === 'EvPointerMove' && prev.tag === 'EvPointerMove') {
        prev.values[0] = ev.values[0];
        prev.values[1] = ev.values[1];
        schedule();
        return;
      }
      if (ev.tag === 'EvWheel' && prev.tag === 'EvWheel' && prev.values[4] === ev.values[4]) {
        prev.values[0] = ev.values[0];
        prev.values[1] = ev.values[1];
        prev.values[2] += ev.values[2];
        prev.values[3] += ev.values[3];
        schedule();
        return;
      }
      if (ev.tag === 'EvResize' && prev.tag === 'EvResize') {
        prev.values[0] = ev.values[0];
        prev.values[1] = ev.values[1];
        prev.values[2] = ev.values[2];
        schedule();
        return;
      }
    }
    queue.push(ev);
    schedule();
  }

  function tick(nowMs) {
    rafId = 0;
    const batch = queue.splice(0, queue.length);
    const t0 = performance.now();
    const frame = unwrapOutcome('step', machine.step.web.step(batch, nowMs, LIMITS));
    lastStepMs = performance.now() - t0;

    if (frame.outlines_dirty && frame.outlines_le.byteLength > 0) {
      renderer.uploadOutlines(frame.outlines_le, frame.outlines_offset_words);
    }
    if (frame.images_dirty && frame.images_le.byteLength > 0) {
      renderer.uploadImages(frame.images_le, frame.images_offset_words);
    }
    if (frame.rendered) {
      renderer.render(frame, dims.physW, dims.physH);
      lastInstCount = frame.instance_count;
    }
    if (frame.a11y_dirty) {
      syncA11yDom(a11yRoot, frame, (cx, cy) => {
        pushEvent({ tag: 'EvPointerMove', values: [cx, cy] });
        pushEvent({ tag: 'EvPointerDown', values: [cx, cy, 0] });
        pushEvent({ tag: 'EvPointerUp', values: [cx, cy, 0] });
      });
    }

    canvas.style.cursor = CURSORS[frame.cursor] || 'default';
    if (frame.title && document.title !== frame.title) {
      document.title = frame.title;
    }
    if (frame.clipboard_write && frame.clipboard_write.tag === 'Some' && navigator.clipboard) {
      navigator.clipboard.writeText(frame.clipboard_write.value).catch(() => {});
    }
    if (imeInput) {
      if (frame.ime_active) {
        imeInput.style.left = `${frame.ime_x}px`;
        imeInput.style.top = `${frame.ime_y}px`;
        if (document.activeElement !== imeInput) {
          imeInput.focus({ preventScroll: true });
        }
      } else if (document.activeElement === imeInput) {
        imeInput.blur();
      }
    }

    wantsFrames = frame.wants_frames;
    const heldMb = (Number(machine.held) / (1024 * 1024)).toFixed(1);
    onStatus(`${renderer.backend} | ${lastInstCount} quads | ${lastStepMs.toFixed(1)} ms | ${heldMb} MB WASM`);

    if (wantsFrames || queue.length > 0) {
      schedule();
    }
  }

  function canvasCoords(e) {
    const r = canvas.getBoundingClientRect();
    return [e.clientX - r.left, e.clientY - r.top];
  }

  canvas.addEventListener('pointermove', (e) => {
    const [x, y] = canvasCoords(e);
    pushEvent({ tag: 'EvPointerMove', values: [x, y] });
  });

  canvas.addEventListener('pointerdown', (e) => {
    canvas.setPointerCapture(e.pointerId);
    const [x, y] = canvasCoords(e);
    pushEvent({ tag: 'EvPointerDown', values: [x, y, mapButton(e.button), mapMods(e), Math.max(1, e.detail | 0)] });
  });

  canvas.addEventListener('pointerup', (e) => {
    if (canvas.hasPointerCapture(e.pointerId)) {
      canvas.releasePointerCapture(e.pointerId);
    }
    const [x, y] = canvasCoords(e);
    pushEvent({ tag: 'EvPointerUp', values: [x, y, mapButton(e.button), mapMods(e)] });
  });

  canvas.addEventListener('pointerleave', () => {
    pushEvent({ tag: 'EvPointerLeave' });
  });

  canvas.addEventListener('contextmenu', (e) => {
    e.preventDefault();
  });

  canvas.addEventListener('wheel', (e) => {
    e.preventDefault();
    const [x, y] = canvasCoords(e);
    const scale = e.deltaMode === 1 ? 24 : (e.deltaMode === 2 ? dims.cssH : 1);
    // ui_core moves content by the delta (positive dy shows what is above), the opposite of a DOM wheel delta.
    // A trackpad pinch arrives as a wheel with ctrlKey set.
    pushEvent({ tag: 'EvWheel', values: [x, y, -e.deltaX * scale, -e.deltaY * scale, mapMods(e)] });
  }, { passive: false });

  let composing = false;
  if (imeInput) {
    imeInput.addEventListener('compositionstart', () => { composing = true; });
    imeInput.addEventListener('compositionupdate', (e) => {
      const txt = e.data || '';
      pushEvent({ tag: 'EvImePreedit', values: [txt, txt.length, txt.length] });
    });
    imeInput.addEventListener('compositionend', (e) => {
      composing = false;
      const txt = e.data || '';
      imeInput.value = '';
      if (txt.length > 0) {
        pushEvent({ tag: 'EvImeCommit', value: txt });
      }
    });
  }

  window.addEventListener('keydown', (e) => {
    // Key code 229 is a key the input method took: Safari sends the one that ends a
    // composition after compositionend, with isComposing already false.
    if (composing || e.isComposing || e.keyCode === 229) return;
    const cmd = e.ctrlKey || e.metaKey;
    // Allow browser native paste event to fire so we receive clipboard text cleanly.
    if (cmd && e.key.toLowerCase() === 'v') return;
    const mapped = mapKey(e);
    if (!mapped) return;
    // Prevent Tab/Backspace/Arrow/Space/Ctrl+R/Ctrl+F/Ctrl+A from triggering browser chrome.
    if (
      mapped.kc === 8 || mapped.kc === 9 || mapped.kc === 27 || mapped.kc === 32 ||
      (mapped.kc >= 35 && mapped.kc <= 40) || mapped.kc === 127 ||
      (cmd && ['a', 'c', 'f', 'r', 'x', 'y', 'z'].includes(e.key.toLowerCase()))
    ) {
      e.preventDefault();
    }
    pushEvent({ tag: 'EvKeyDown', values: [mapped.cp, mapped.kc, mapped.mods] });
  });

  window.addEventListener('keyup', (e) => {
    const mapped = mapKey(e);
    if (!mapped) return;
    pushEvent({ tag: 'EvKeyUp', values: [mapped.kc, mapped.mods] });
  });

  window.addEventListener('paste', (e) => {
    const text = e.clipboardData ? e.clipboardData.getData('text/plain') : '';
    if (text) {
      e.preventDefault();
      pushEvent({ tag: 'EvPaste', value: text });
    }
  });

  const ro = new ResizeObserver(() => {
    const next = readSize();
    if (next.cssW !== dims.cssW || next.cssH !== dims.cssH || next.dpr !== dims.dpr) {
      dims = next;
      pushEvent({ tag: 'EvResize', values: [dims.cssW, dims.cssH, dims.dpr] });
    }
  });
  ro.observe(canvas);

  window.addEventListener('beforeunload', () => {
    if (rafId) cancelAnimationFrame(rafId);
    ro.disconnect();
    if (!machine.retired) machine.close();
  });

  schedule();
  return { renderer, machine };
}
