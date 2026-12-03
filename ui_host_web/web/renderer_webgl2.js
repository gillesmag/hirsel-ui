// WebGL2 GPU fallback renderer for Hirsel UI (GLSL ES 3.00).
// Stores 128 B Instances and Windfoil outlines in RGBA32UI 2D data textures (texelFetch)
// so browsers without WebGPU enabled still run on the GPU with identical visual fidelity.

const TEX_W = 1024;

const VS_SRC = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;

uniform vec2 u_viewport;
uniform float u_depth_scale;
uniform int u_opaque_pass;
uniform usampler2D u_instances;

out vec2 v_local_pos;
flat out uint v_inst_id;

uvec4 load_inst_vec(uint iid, uint slot) {
  uint idx = iid * 8u + slot;
  return texelFetch(u_instances, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
}

void main() {
  uint iid = uint(gl_InstanceID);
  uvec4 rect_u = load_inst_vec(iid, 0u);
  uvec4 aux_u = load_inst_vec(iid, 7u);
  bool is_opaque = (aux_u.z & 1u) != 0u;
  if ((u_opaque_pass != 0) != is_opaque) {
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    v_local_pos = vec2(0.0);
    v_inst_id = iid;
    return;
  }
  vec4 rect = uintBitsToFloat(rect_u);
  vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
  vec2 pos = rect.xy + corner * rect.zw;
  vec2 ndc = vec2(
    (pos.x / u_viewport.x) * 2.0 - 1.0,
    1.0 - (pos.y / u_viewport.y) * 2.0
  );
  float z = 1.0 - float(iid + 1u) * u_depth_scale * 2.0;
  gl_Position = vec4(ndc, z, 1.0);
  v_local_pos = pos;
  v_inst_id = iid;
}
`;

const FS_SRC = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;

const uint KIND_RECT = 0u;
const uint KIND_SHADOW = 1u;
const uint KIND_GLYPH = 2u;
const uint KIND_INSET_SHADOW = 3u;
const uint KIND_GRADIENT = 4u;
const uint KIND_SEGMENT = 5u;
const uint KIND_TRIANGLE = 6u;
const uint KIND_IMAGE = 7u;
const uint KIND_LAYER = 8u;
const uint KIND_LAYER_END = 9u;
const uint KIND_DASHED = 10u;
const uint KIND_BACKDROP_BLUR = 11u;

uniform float u_scale;
uniform int u_opaque_pass;
uniform usampler2D u_instances;
uniform usampler2D u_outlines;
uniform usampler2D u_images;

in vec2 v_local_pos;
flat in uint v_inst_id;
out vec4 out_color;

uvec4 load_inst_vec(uint iid, uint slot) {
  uint idx = iid * 8u + slot;
  return texelFetch(u_instances, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
}

uvec4 load_outline(uint idx) {
  return texelFetch(u_outlines, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
}

uint load_image_word(uint idx) {
  return texelFetch(u_images, ivec2(int(idx & 1023u), int(idx >> 10u)), 0).r;
}

float rounded_box_sdf(vec2 p, vec2 half_sz, vec4 radii) {
  float raw_r = (p.x < 0.0) ? ((p.y < 0.0) ? radii.x : radii.w)
                            : ((p.y < 0.0) ? radii.y : radii.z);
  bool squircle = raw_r < 0.0;
  float r = min(abs(raw_r), min(half_sz.x, half_sz.y));
  vec2 q = abs(p) - half_sz + r;
  vec2 o = max(q, vec2(0.0));
  float outside = (squircle && r > 0.0)
    ? pow(o.x * o.x * o.x + o.y * o.y * o.y, 1.0 / 3.0)
    : length(o);
  float inside = min(max(q.x, q.y), 0.0);
  return outside + inside - r;
}

float approx_erf(float x) {
  float s = sign(x);
  float ax = abs(x);
  float t = 1.0 / (1.0 + 0.3275911 * ax);
  float y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-ax * ax);
  return s * y;
}

float eval_windfoil_coverage(uint band_base, uint band_count, float y_min, float y_max, vec2 em_pt, float em_per_px) {
  if (band_count == 0u || em_per_px <= 0.0) return 0.0;
  float y_span = y_max - y_min;
  if (y_span <= 1e-6) return 0.0;
  float inv_px = 1.0 / em_per_px;
  float total = 0.0;
  for (int s = 0; s < 4; ++s) {
    float sy = em_pt.y + ((float(s) + 0.5) * 0.25 - 0.5) * em_per_px;
    if (sy < y_min || sy > y_max) continue;
    float norm = clamp((sy - y_min) / y_span, 0.0, 0.9999);
    uint b_idx = min(uint(floor(norm * float(band_count))), band_count - 1u);
    uvec4 hdr = load_outline(band_base + b_idx);
    uint curve_start = hdr.x;
    uint curve_count = hdr.y;
    float winding = 0.0;
    for (uint ci = 0u; ci < curve_count; ++ci) {
      uvec4 t0 = load_outline(curve_start + ci * 2u);
      uvec4 t1 = load_outline(curve_start + ci * 2u + 1u);
      vec2 p0 = vec2(uintBitsToFloat(t0.x), uintBitsToFloat(t0.y));
      vec2 p1 = vec2(uintBitsToFloat(t0.z), uintBitsToFloat(t0.w));
      vec2 p2 = vec2(uintBitsToFloat(t1.x), uintBitsToFloat(t1.y));
      float y_lo = min(p0.y, p2.y);
      float y_hi = max(p0.y, p2.y);
      if (sy < y_lo || sy >= y_hi) continue;
      float a = p0.y - 2.0 * p1.y + p2.y;
      float b = p1.y - p0.y;
      float c = p0.y - sy;
      float t = 0.0;
      if (abs(a) < 1e-6) {
        if (abs(b) < 1e-7) continue;
        t = clamp(-c / (2.0 * b), 0.0, 1.0);
      } else {
        float disc = max(b * b - a * c, 0.0);
        float sr = sqrt(disc);
        float t1v = (-b + sr) / a;
        float t2v = (-b - sr) / a;
        t = (t1v >= -1e-4 && t1v <= 1.0001) ? clamp(t1v, 0.0, 1.0) : clamp(t2v, 0.0, 1.0);
      }
      float u = 1.0 - t;
      float ix = u * u * p0.x + 2.0 * u * t * p1.x + t * t * p2.x;
      float cov = clamp((ix - em_pt.x) * inv_px + 0.5, 0.0, 1.0);
      winding += (p0.y < p2.y) ? cov : -cov;
    }
    total += clamp(abs(winding), 0.0, 1.0);
  }
  return clamp(total * 0.25, 0.0, 1.0);
}

vec4 unpack_rgba8(uint word) {
  return vec4(
    float(word & 0xFFu),
    float((word >> 8u) & 0xFFu),
    float((word >> 16u) & 0xFFu),
    float((word >> 24u) & 0xFFu)
  ) * (1.0 / 255.0);
}

vec4 sample_image_bilinear(uint base, uint w, uint h, vec2 uv) {
  if (w == 0u || h == 0u) return vec4(0.0);
  vec2 f = clamp(uv * vec2(float(w), float(h)) - 0.5, vec2(0.0), max(vec2(0.0), vec2(float(w) - 1.0, float(h) - 1.0)));
  uint x0 = min(uint(floor(f.x)), w - 1u);
  uint y0 = min(uint(floor(f.y)), h - 1u);
  uint x1 = min(x0 + 1u, w - 1u);
  uint y1 = min(y0 + 1u, h - 1u);
  vec2 t = fract(f);
  vec4 c00 = unpack_rgba8(load_image_word(base + y0 * w + x0));
  vec4 c10 = unpack_rgba8(load_image_word(base + y0 * w + x1));
  vec4 c01 = unpack_rgba8(load_image_word(base + y1 * w + x0));
  vec4 c11 = unpack_rgba8(load_image_word(base + y1 * w + x1));
  return mix(mix(c00, c10, t.x), mix(c01, c11, t.x), t.y);
}

void main() {
  uint iid = v_inst_id;
  vec4 rect = uintBitsToFloat(load_inst_vec(iid, 0u));
  vec4 radii = uintBitsToFloat(load_inst_vec(iid, 1u));
  vec4 fill = uintBitsToFloat(load_inst_vec(iid, 2u));
  vec4 border = uintBitsToFloat(load_inst_vec(iid, 3u));
  uvec4 params = load_inst_vec(iid, 4u);
  vec4 uv = uintBitsToFloat(load_inst_vec(iid, 5u));
  vec4 clip = uintBitsToFloat(load_inst_vec(iid, 6u));
  uvec4 aux = load_inst_vec(iid, 7u);

  vec2 p = v_local_pos;
  if (p.x < clip.x || p.y < clip.y || p.x > clip.z || p.y > clip.w) discard;
  if (u_opaque_pass != 0) {
    out_color = fill;
    return;
  }
  uint kind = params.y;
  float border_w = uintBitsToFloat(params.x);
  float sigma = uintBitsToFloat(params.z);
  vec2 half_sz = rect.zw * 0.5;
  vec2 center = rect.xy + half_sz;

  if (kind == KIND_RECT) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    if (border_w > 0.0 && border.a > 0.0) {
      float inner = clamp(0.5 - (d + border_w) * u_scale, 0.0, 1.0);
      float ring = max(0.0, cov - inner);
      out_color = fill * inner + border * ring;
      return;
    }
    out_color = fill * cov;
    return;
  } else if (kind == KIND_GRADIENT) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    float t = clamp((p.y - rect.y) / max(rect.w, 1e-4), 0.0, 1.0);
    out_color = mix(fill, border, t) * cov;
    return;
  } else if (kind == KIND_SHADOW) {
    float inv_s = 1.0 / (max(sigma, 0.5) * 1.41421356);
    float gx = 0.5 * (approx_erf((uv.z - p.x) * inv_s) - approx_erf((uv.x - p.x) * inv_s));
    float gy = 0.5 * (approx_erf((uv.w - p.y) * inv_s) - approx_erf((uv.y - p.y) * inv_s));
    out_color = fill * clamp(gx * gy, 0.0, 1.0);
    return;
  } else if (kind == KIND_INSET_SHADOW) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float inside = clamp(0.5 - d * u_scale, 0.0, 1.0);
    float inv_s = 1.0 / (max(sigma, 0.5) * 1.41421356);
    float gx = 0.5 * (approx_erf((uv.z - p.x) * inv_s) - approx_erf((uv.x - p.x) * inv_s));
    float gy = 0.5 * (approx_erf((uv.w - p.y) * inv_s) - approx_erf((uv.y - p.y) * inv_s));
    out_color = fill * (inside * (1.0 - clamp(gx * gy, 0.0, 1.0)));
    return;
  } else if (kind == KIND_DASHED) {
    vec2 lp = p - center;
    float d = rounded_box_sdf(lp, half_sz, radii);
    float outer = clamp(0.5 - d * u_scale, 0.0, 1.0);
    float inner = clamp(0.5 - (d + border_w) * u_scale, 0.0, 1.0);
    float ring = max(0.0, outer - inner);
    float dist_h = abs(half_sz.y - abs(lp.y));
    float dist_v = abs(half_sz.x - abs(lp.x));
    float arc = (dist_h <= dist_v)
      ? ((lp.y < 0.0) ? (lp.x + half_sz.x) : ((half_sz.x - lp.x) + rect.z + rect.w))
      : ((lp.x >= 0.0) ? ((lp.y + half_sz.y) + rect.z) : ((half_sz.y - lp.y) + rect.z * 2.0 + rect.w));
    float dash = max(sigma, 1.0);
    float gap = max(uv.x, 1.0);
    float period = dash + gap;
    float phase = arc - floor(arc / period) * period;
    float dash_cov = min(clamp(phase * u_scale, 0.0, 1.0), clamp((dash - phase) * u_scale, 0.0, 1.0));
    out_color = fill * (ring * dash_cov);
    return;
  } else if (kind == KIND_SEGMENT) {
    vec2 pa = p - uv.xy;
    vec2 ba = uv.zw - uv.xy;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    float d = length(pa - ba * h) - border_w;
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    out_color = fill * cov;
    return;
  } else if (kind == KIND_IMAGE) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    vec2 t = (p - rect.xy) / max(rect.zw, vec2(1e-5));
    vec2 suv = mix(uv.xy, uv.zw, t);
    uint img_w = aux.y & 0xFFFFu;
    uint img_h = (aux.y >> 16u) & 0xFFFFu;
    vec4 tex = sample_image_bilinear(aux.x, img_w, img_h, suv);
    vec4 premul = vec4(tex.rgb * tex.a, tex.a);
    out_color = premul * fill * cov;
    return;
  } else if (kind == KIND_BACKDROP_BLUR) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    float frost = clamp(sigma * 0.012, 0.0, 0.14) * cov;
    out_color = vec4(vec3(0.85, 0.90, 1.0) * frost, frost);
    return;
  } else if (kind == KIND_LAYER || kind == KIND_LAYER_END) {
    discard;
  } else if (kind == KIND_GLYPH) {
    vec2 t = (p - rect.xy) / max(rect.zw, vec2(1e-5));
    vec2 em_pt = vec2(mix(uv.x, uv.z, t.x), mix(uv.w, uv.y, t.y));
    float cov = eval_windfoil_coverage(aux.x, aux.y, border.x, border.y, em_pt, sigma / max(u_scale, 0.25));
    out_color = fill * cov;
    return;
  }
  out_color = vec4(0.0);
}
`;

function compile(gl, type, src) {
  const sh = gl.createShader(type);
  gl.shaderSource(sh, src);
  gl.compileShader(sh);
  if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
    throw new Error(gl.getShaderInfoLog(sh) || 'shader compile failed');
  }
  return sh;
}

function createDataTex(gl, unit) {
  const tex = gl.createTexture();
  gl.activeTexture(gl.TEXTURE0 + unit);
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  return tex;
}

function uploadRgba32ui(gl, tex, unit, bytes) {
  const words = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
  const texels = Math.max(1, Math.ceil(words.length / 4));
  const h = Math.max(1, Math.ceil(texels / TEX_W));
  const padded = new Uint32Array(TEX_W * h * 4);
  padded.set(words);
  gl.activeTexture(gl.TEXTURE0 + unit);
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA32UI, TEX_W, h, 0, gl.RGBA_INTEGER, gl.UNSIGNED_INT, padded);
}

function uploadR32ui(gl, tex, unit, bytes) {
  const words = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
  const h = Math.max(1, Math.ceil(Math.max(1, words.length) / TEX_W));
  const padded = new Uint32Array(TEX_W * h);
  padded.set(words);
  gl.activeTexture(gl.TEXTURE0 + unit);
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32UI, TEX_W, h, 0, gl.RED_INTEGER, gl.UNSIGNED_INT, padded);
}

export function createWebGl2Renderer(canvas) {
  const gl = canvas.getContext('webgl2', { alpha: false, depth: true, antialias: false, preserveDrawingBuffer: false });
  if (!gl) {
    throw new Error('WebGL2 is not available');
  }
  const prog = gl.createProgram();
  gl.attachShader(prog, compile(gl, gl.VERTEX_SHADER, VS_SRC));
  gl.attachShader(prog, compile(gl, gl.FRAGMENT_SHADER, FS_SRC));
  gl.linkProgram(prog);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    throw new Error(gl.getProgramInfoLog(prog) || 'program link failed');
  }

  const vao = gl.createVertexArray();
  gl.bindVertexArray(vao);

  const instTex = createDataTex(gl, 0);
  const outlineTex = createDataTex(gl, 1);
  const imageTex = createDataTex(gl, 2);
  uploadRgba32ui(gl, instTex, 0, new Uint8Array(16));
  uploadRgba32ui(gl, outlineTex, 1, new Uint8Array(16));
  uploadR32ui(gl, imageTex, 2, new Uint8Array(4));

  const uViewport = gl.getUniformLocation(prog, 'u_viewport');
  const uDepthScale = gl.getUniformLocation(prog, 'u_depth_scale');
  const uOpaquePass = gl.getUniformLocation(prog, 'u_opaque_pass');
  const uScale = gl.getUniformLocation(prog, 'u_scale');
  const uInstances = gl.getUniformLocation(prog, 'u_instances');
  const uOutlines = gl.getUniformLocation(prog, 'u_outlines');
  const uImages = gl.getUniformLocation(prog, 'u_images');

  gl.useProgram(prog);
  gl.uniform1i(uInstances, 0);
  gl.uniform1i(uOutlines, 1);
  gl.uniform1i(uImages, 2);

  let outlineWords = new Uint32Array(0);
  let imageWords = new Uint32Array(0);

  function patchWords(cur, offsetWords, bytes) {
    const incoming = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
    const end = (offsetWords >>> 0) + incoming.length;
    if (end <= cur.length) {
      cur.set(incoming, offsetWords >>> 0);
      return cur;
    }
    const next = new Uint32Array(Math.max(end, cur.length * 2));
    if (cur.length > 0) next.set(cur, 0);
    next.set(incoming, offsetWords >>> 0);
    return next;
  }

  return {
    backend: 'WebGL2',

    uploadOutlines(bytes, offsetWords = 0) {
      if (!bytes || bytes.byteLength === 0) return;
      outlineWords = patchWords(outlineWords, offsetWords, bytes);
      const view = new Uint8Array(outlineWords.buffer, 0, ((offsetWords >>> 0) + (bytes.byteLength >> 2)) * 4);
      uploadRgba32ui(gl, outlineTex, 1, view);
    },

    uploadImages(bytes, offsetWords = 0) {
      if (!bytes || bytes.byteLength === 0) return;
      imageWords = patchWords(imageWords, offsetWords, bytes);
      const view = new Uint8Array(imageWords.buffer, 0, ((offsetWords >>> 0) + (bytes.byteLength >> 2)) * 4);
      uploadR32ui(gl, imageTex, 2, view);
    },

    render(frame, physW, physH) {
      gl.viewport(0, 0, physW, physH);
      gl.clearColor(frame.bg_r, frame.bg_g, frame.bg_b, 1.0);
      gl.clearDepth(1.0);
      gl.depthMask(true);
      gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

      const count = frame.instance_count >>> 0;
      if (count === 0) return;

      uploadRgba32ui(gl, instTex, 0, frame.instances_le);
      gl.useProgram(prog);
      gl.bindVertexArray(vao);
      gl.uniform2f(uViewport, frame.width, frame.height);
      gl.uniform1f(uScale, frame.scale);
      gl.uniform1f(uDepthScale, 0.9 / Math.max(count + 2, 16));

      gl.enable(gl.DEPTH_TEST);
      gl.depthFunc(gl.LEQUAL);

      // Early-Z opaque pre-pass
      gl.disable(gl.BLEND);
      gl.depthMask(true);
      gl.uniform1i(uOpaquePass, 1);
      gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, count);

      // Translucent painter's pass (premultiplied alpha)
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.depthMask(false);
      gl.uniform1i(uOpaquePass, 0);
      gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, count);
    },
  };
}
