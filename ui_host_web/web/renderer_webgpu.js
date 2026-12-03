// WebGPU renderer for Hirsel UI (uber.wgsl + post.wgsl).
// Implements early-Z opaque pre-pass, translucent painter's pass, Windfoil GPU glyph curves,
// bilinear images, multi-pass BackdropBlur frosted glass, and offscreen KIND_LAYER group opacity.

const KIND_LAYER = 8;
const KIND_LAYER_END = 9;
const KIND_BACKDROP_BLUR = 11;
const INSTANCE_WORDS = 32;
const MAX_POST_SLOTS = 64;
const POST_SLOT_STRIDE = 256;

function align16(n) {
  return Math.max(16, (n + 15) & ~15);
}

export async function createWebGpuRenderer(canvas, shaderBaseUrl) {
  if (!navigator.gpu) {
    throw new Error('navigator.gpu is not available');
  }
  const adapter = await navigator.gpu.requestAdapter();
  if (!adapter) {
    throw new Error('No WebGPU adapter found');
  }
  const device = await adapter.requestDevice();
  const context = canvas.getContext('webgpu');
  if (!context) {
    throw new Error('Failed to create webgpu canvas context');
  }
  const format = navigator.gpu.getPreferredCanvasFormat();
  context.configure({
    device,
    format,
    alphaMode: 'opaque',
    usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_DST,
  });

  const [uberCode, postCode] = await Promise.all([
    fetch(`${shaderBaseUrl}/uber.wgsl`).then((r) => {
      if (!r.ok) throw new Error(`Failed to fetch uber.wgsl: ${r.status}`);
      return r.text();
    }),
    fetch(`${shaderBaseUrl}/post.wgsl`).then((r) => {
      if (!r.ok) throw new Error(`Failed to fetch post.wgsl: ${r.status}`);
      return r.text();
    }),
  ]);

  const uberMod = device.createShaderModule({ label: 'hirsel-uber', code: uberCode });
  const postMod = device.createShaderModule({ label: 'hirsel-post', code: postCode });

  const uberBgl = device.createBindGroupLayout({
    entries: [
      { binding: 0, visibility: GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT, buffer: { type: 'uniform' } },
      { binding: 1, visibility: GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT, buffer: { type: 'read-only-storage' } },
      { binding: 2, visibility: GPUShaderStage.FRAGMENT, buffer: { type: 'read-only-storage' } },
      { binding: 3, visibility: GPUShaderStage.FRAGMENT, buffer: { type: 'read-only-storage' } },
    ],
  });
  const uberLayout = device.createPipelineLayout({ bindGroupLayouts: [uberBgl] });

  const premulBlend = {
    color: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' },
    alpha: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' },
  };

  const pipeOpaque = device.createRenderPipeline({
    label: 'uber-opaque',
    layout: uberLayout,
    vertex: { module: uberMod, entryPoint: 'vs_main' },
    fragment: { module: uberMod, entryPoint: 'fs_main', targets: [{ format }] },
    primitive: { topology: 'triangle-strip', stripIndexFormat: undefined },
    depthStencil: { format: 'depth32float', depthWriteEnabled: true, depthCompare: 'less-equal' },
  });

  const pipeBlend = device.createRenderPipeline({
    label: 'uber-blend',
    layout: uberLayout,
    vertex: { module: uberMod, entryPoint: 'vs_main' },
    fragment: { module: uberMod, entryPoint: 'fs_main', targets: [{ format, blend: premulBlend }] },
    primitive: { topology: 'triangle-strip', stripIndexFormat: undefined },
    depthStencil: { format: 'depth32float', depthWriteEnabled: false, depthCompare: 'less-equal' },
  });

  const postBgl = device.createBindGroupLayout({
    entries: [
      { binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: { sampleType: 'float' } },
      { binding: 1, visibility: GPUShaderStage.FRAGMENT, sampler: { type: 'filtering' } },
      { binding: 2, visibility: GPUShaderStage.FRAGMENT, buffer: { type: 'uniform', hasDynamicOffset: true } },
    ],
  });
  const postLayout = device.createPipelineLayout({ bindGroupLayouts: [postBgl] });

  const pipePostReplace = device.createRenderPipeline({
    label: 'post-replace',
    layout: postLayout,
    vertex: { module: postMod, entryPoint: 'vs_main' },
    fragment: { module: postMod, entryPoint: 'fs_main', targets: [{ format }] },
    primitive: { topology: 'triangle-list' },
  });

  const pipePostBlend = device.createRenderPipeline({
    label: 'post-blend',
    layout: postLayout,
    vertex: { module: postMod, entryPoint: 'vs_main' },
    fragment: { module: postMod, entryPoint: 'fs_main', targets: [{ format, blend: premulBlend }] },
    primitive: { topology: 'triangle-list' },
  });

  const sampler = device.createSampler({ magFilter: 'linear', minFilter: 'linear' });

  const globalsOpaqueBuf = device.createBuffer({
    size: 32,
    usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST,
  });
  const globalsBlendBuf = device.createBuffer({
    size: 32,
    usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST,
  });
  const postParamsBuf = device.createBuffer({
    size: MAX_POST_SLOTS * POST_SLOT_STRIDE,
    usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST,
  });

  let instBuf = device.createBuffer({ size: 256, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
  let outlineBuf = device.createBuffer({ size: 64, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC });
  let imageBuf = device.createBuffer({ size: 64, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC });
  let outlineMirror = new Uint8Array(0);
  let imageMirror = new Uint8Array(0);
  let bgOpaque = null;
  let bgBlend = null;

  function rebuildUberBindGroups() {
    bgOpaque = device.createBindGroup({
      layout: uberBgl,
      entries: [
        { binding: 0, resource: { buffer: globalsOpaqueBuf } },
        { binding: 1, resource: { buffer: instBuf } },
        { binding: 2, resource: { buffer: outlineBuf } },
        { binding: 3, resource: { buffer: imageBuf } },
      ],
    });
    bgBlend = device.createBindGroup({
      layout: uberBgl,
      entries: [
        { binding: 0, resource: { buffer: globalsBlendBuf } },
        { binding: 1, resource: { buffer: instBuf } },
        { binding: 2, resource: { buffer: outlineBuf } },
        { binding: 3, resource: { buffer: imageBuf } },
      ],
    });
  }
  rebuildUberBindGroups();

  let texW = 0;
  let texH = 0;
  let mainTex = null;
  let blurTex = null;
  let depthTex = null;
  let layerTexs = [];

  function ensureTargets(pw, ph) {
    if (pw === texW && ph === texH && mainTex) return;
    if (mainTex) mainTex.destroy();
    if (blurTex) blurTex.destroy();
    if (depthTex) depthTex.destroy();
    for (const lt of layerTexs) lt.destroy();
    layerTexs = [];

    texW = Math.max(1, pw | 0);
    texH = Math.max(1, ph | 0);
    const colorUsage = GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_SRC;
    mainTex = device.createTexture({ size: [texW, texH], format, usage: colorUsage });
    blurTex = device.createTexture({ size: [texW, texH], format, usage: colorUsage });
    depthTex = device.createTexture({
      size: [texW, texH],
      format: 'depth32float',
      usage: GPUTextureUsage.RENDER_ATTACHMENT,
    });
    for (let i = 0; i < 4; i++) {
      layerTexs.push(device.createTexture({ size: [texW, texH], format, usage: colorUsage }));
    }
  }

  function ensureStorageBuf(cur, byteLength) {
    const need = align16(byteLength);
    if (cur.size >= need) return { buf: cur, resized: false };
    cur.destroy();
    const grown = align16(Math.max(need, cur.size * 2));
    return {
      buf: device.createBuffer({ size: grown, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST }),
      resized: true,
    };
  }

  const globalsScratch = new ArrayBuffer(32);
  const globalsF32 = new Float32Array(globalsScratch);
  const globalsU32 = new Uint32Array(globalsScratch);
  const postScratch = new ArrayBuffer(64);
  const postF32 = new Float32Array(postScratch);
  const postU32 = new Uint32Array(postScratch);

  function patchShadow(shadow, byteOff, bytes) {
    const end = byteOff + bytes.byteLength;
    if (end <= shadow.byteLength) {
      shadow.set(bytes, byteOff);
      return shadow;
    }
    const next = new Uint8Array(Math.max(end, shadow.byteLength * 2));
    if (shadow.byteLength > 0) next.set(shadow, 0);
    next.set(bytes, byteOff);
    return next;
  }

  return {
    backend: 'WebGPU',

    uploadOutlines(bytes, offsetWords = 0) {
      if (!bytes || bytes.byteLength === 0) return;
      const byteOff = (offsetWords >>> 0) * 4;
      outlineMirror = patchShadow(outlineMirror, byteOff, bytes);
      const totalNeed = byteOff + bytes.byteLength;
      const res = ensureStorageBuf(outlineBuf, totalNeed);
      outlineBuf = res.buf;
      if (res.resized) {
        device.queue.writeBuffer(outlineBuf, 0, outlineMirror.buffer, 0, totalNeed);
        rebuildUberBindGroups();
      } else {
        device.queue.writeBuffer(outlineBuf, byteOff, bytes.buffer, bytes.byteOffset, bytes.byteLength);
      }
    },

    uploadImages(bytes, offsetWords = 0) {
      if (!bytes || bytes.byteLength === 0) return;
      const byteOff = (offsetWords >>> 0) * 4;
      imageMirror = patchShadow(imageMirror, byteOff, bytes);
      const totalNeed = byteOff + bytes.byteLength;
      const res = ensureStorageBuf(imageBuf, totalNeed);
      imageBuf = res.buf;
      if (res.resized) {
        device.queue.writeBuffer(imageBuf, 0, imageMirror.buffer, 0, totalNeed);
        rebuildUberBindGroups();
      } else {
        device.queue.writeBuffer(imageBuf, byteOff, bytes.buffer, bytes.byteOffset, bytes.byteLength);
      }
    },

    render(frame, physW, physH) {
      ensureTargets(physW, physH);

      const instBytes = frame.instances_le;
      const count = frame.instance_count >>> 0;
      if (count > 0 && instBytes.byteLength > 0) {
        const res = ensureStorageBuf(instBuf, instBytes.byteLength);
        instBuf = res.buf;
        device.queue.writeBuffer(instBuf, 0, instBytes.buffer, instBytes.byteOffset, instBytes.byteLength);
        if (res.resized) rebuildUberBindGroups();
      }

      const depthScale = 0.9 / Math.max(count + 2, 16);
      globalsF32[0] = frame.width;
      globalsF32[1] = frame.height;
      globalsF32[2] = frame.scale;
      globalsF32[3] = depthScale;
      globalsU32[4] = 1;
      device.queue.writeBuffer(globalsOpaqueBuf, 0, globalsScratch);
      globalsU32[4] = 0;
      device.queue.writeBuffer(globalsBlendBuf, 0, globalsScratch);

      const words = count > 0
        ? new Uint32Array(instBytes.buffer, instBytes.byteOffset, instBytes.byteLength >> 2)
        : null;
      const fwords = count > 0
        ? new Float32Array(instBytes.buffer, instBytes.byteOffset, instBytes.byteLength >> 2)
        : null;

      const encoder = device.createCommandEncoder();
      const targetStack = [{ tex: mainTex, clear: true, opacity: 1.0 }];
      let mainCleared = false;
      let postSlot = 0;

      function writePostParams(rect, radii, sigma, mode) {
        const slot = postSlot;
        postSlot = Math.min(postSlot + 1, MAX_POST_SLOTS - 1);
        postF32[0] = rect[0];
        postF32[1] = rect[1];
        postF32[2] = rect[2];
        postF32[3] = rect[3];
        postF32[4] = radii[0];
        postF32[5] = radii[1];
        postF32[6] = radii[2];
        postF32[7] = radii[3];
        postF32[8] = frame.width;
        postF32[9] = frame.height;
        postF32[10] = frame.scale;
        postF32[11] = sigma;
        postU32[12] = mode;
        postU32[13] = 0;
        postU32[14] = 0;
        postU32[15] = 0;
        device.queue.writeBuffer(postParamsBuf, slot * POST_SLOT_STRIDE, postScratch);
        return slot * POST_SLOT_STRIDE;
      }

      function drawRange(start, end) {
        const active = targetStack[targetStack.length - 1];
        const isMain = active.tex === mainTex;
        const loadColor = isMain ? (mainCleared ? 'load' : 'clear') : (active.clear ? 'clear' : 'load');
        if (isMain) mainCleared = true;
        active.clear = false;

        const clearColor = isMain
          ? { r: frame.bg_r, g: frame.bg_g, b: frame.bg_b, a: 1.0 }
          : { r: 0, g: 0, b: 0, a: 0 };

        const pass = encoder.beginRenderPass({
          colorAttachments: [{
            view: active.tex.createView(),
            loadOp: loadColor,
            storeOp: 'store',
            clearValue: clearColor,
          }],
          depthStencilAttachment: {
            view: depthTex.createView(),
            depthLoadOp: 'clear',
            depthStoreOp: 'store',
            depthClearValue: 1.0,
          },
        });
        const span = end - start;
        if (span > 0) {
          pass.setPipeline(pipeOpaque);
          pass.setBindGroup(0, bgOpaque);
          pass.draw(4, span, 0, start);

          pass.setPipeline(pipeBlend);
          pass.setBindGroup(0, bgBlend);
          pass.draw(4, span, 0, start);
        }
        pass.end();
      }

      let batchStart = 0;
      for (let i = 0; i < count; i++) {
        const base = i * INSTANCE_WORDS;
        const kind = words[base + 17];
        if (kind !== KIND_BACKDROP_BLUR && kind !== KIND_LAYER && kind !== KIND_LAYER_END) {
          continue;
        }
        if (i > batchStart || !mainCleared) {
          drawRange(batchStart, i);
        }

        if (kind === KIND_BACKDROP_BLUR && postSlot + 2 < MAX_POST_SLOTS) {
          const active = targetStack[targetStack.length - 1];
          const rect = [fwords[base + 0], fwords[base + 1], fwords[base + 2], fwords[base + 3]];
          const radii = [fwords[base + 4], fwords[base + 5], fwords[base + 6], fwords[base + 7]];
          const sigma = fwords[base + 18];

          // Horizontal blur pass: active -> blurTex
          const offH = writePostParams(rect, radii, sigma, 0);
          const bgH = device.createBindGroup({
            layout: postBgl,
            entries: [
              { binding: 0, resource: active.tex.createView() },
              { binding: 1, resource: sampler },
              { binding: 2, resource: { buffer: postParamsBuf, size: 64 } },
            ],
          });
          const pH = encoder.beginRenderPass({
            colorAttachments: [{
              view: blurTex.createView(),
              loadOp: 'clear',
              storeOp: 'store',
              clearValue: { r: 0, g: 0, b: 0, a: 1 },
            }],
          });
          pH.setPipeline(pipePostReplace);
          pH.setBindGroup(0, bgH, [offH]);
          pH.draw(3);
          pH.end();

          // Vertical blur + rounded-box SDF mask: blurTex -> active
          const offV = writePostParams(rect, radii, sigma, 1);
          const bgV = device.createBindGroup({
            layout: postBgl,
            entries: [
              { binding: 0, resource: blurTex.createView() },
              { binding: 1, resource: sampler },
              { binding: 2, resource: { buffer: postParamsBuf, size: 64 } },
            ],
          });
          const pV = encoder.beginRenderPass({
            colorAttachments: [{
              view: active.tex.createView(),
              loadOp: 'load',
              storeOp: 'store',
            }],
          });
          pV.setPipeline(pipePostBlend);
          pV.setBindGroup(0, bgV, [offV]);
          pV.draw(3);
          pV.end();
        } else if (kind === KIND_LAYER && targetStack.length <= layerTexs.length) {
          const opacity = fwords[base + 18];
          const ltex = layerTexs[targetStack.length - 1];
          targetStack.push({ tex: ltex, clear: true, opacity });
        } else if (kind === KIND_LAYER_END && targetStack.length > 1 && postSlot < MAX_POST_SLOTS) {
          const finished = targetStack.pop();
          const parent = targetStack[targetStack.length - 1];
          const offC = writePostParams([0, 0, frame.width, frame.height], [0, 0, 0, 0], finished.opacity, 2);
          const bgC = device.createBindGroup({
            layout: postBgl,
            entries: [
              { binding: 0, resource: finished.tex.createView() },
              { binding: 1, resource: sampler },
              { binding: 2, resource: { buffer: postParamsBuf, size: 64 } },
            ],
          });
          const pC = encoder.beginRenderPass({
            colorAttachments: [{
              view: parent.tex.createView(),
              loadOp: 'load',
              storeOp: 'store',
            }],
          });
          pC.setPipeline(pipePostBlend);
          pC.setBindGroup(0, bgC, [offC]);
          pC.draw(3);
          pC.end();
        }
        batchStart = i + 1;
      }

      if (batchStart < count || !mainCleared) {
        drawRange(batchStart, count);
      }

      const swapTex = context.getCurrentTexture();
      encoder.copyTextureToTexture(
        { texture: mainTex },
        { texture: swapTex },
        [Math.min(texW, swapTex.width), Math.min(texH, swapTex.height), 1],
      );
      device.queue.submit([encoder.finish()]);
    },
  };
}
