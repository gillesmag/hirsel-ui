// WebGL2 GPU fallback renderer for Hirsel UI (GLSL ES 3.00).
// Stores 128 B Instances and Windfoil outlines in RGBA32UI 2D data textures (texelFetch)
// so browsers without WebGPU enabled still run on the GPU. Like renderer_webgpu.js it draws
// into an offscreen target, composites KIND_LAYER groups from offscreen layers at their
// opacity, and blurs the backdrop for KIND_BACKDROP_BLUR in two separable passes.

const TEX_W = 1024;
const KIND_LAYER = 8;
const KIND_LAYER_END = 9;
const KIND_BACKDROP_BLUR = 11;
const INSTANCE_WORDS = 32;
const MAX_LAYERS = 4;

const VS_SRC = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;

uniform vec2 u_viewport;
uniform float u_depth_scale;
uniform int u_opaque_pass;
uniform uint u_inst_base;
uniform usampler2D u_instances;

out vec2 v_local_pos;
flat out uint v_inst_id;

uvec4 load_inst_vec(uint iid, uint slot) {
  uint idx = iid * 8u + slot;
  return texelFetch(u_instances, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
}

void main() {
  // WebGL2 has no base instance: a range of instances starts at u_inst_base.
  uint iid = uint(gl_InstanceID) + u_inst_base;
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
const uint KIND_IMAGE = 7u;
const uint KIND_LAYER = 8u;
const uint KIND_LAYER_END = 9u;
const uint KIND_DASHED = 10u;
const uint KIND_BACKDROP_BLUR = 11u;
const uint KIND_CARD_FIELD = 12u;
const uint KIND_FIELD_DATA = 13u;
const uint KIND_ARC = 14u;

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

// Signed distance to a round-capped arc of radius ra around the origin, hw half thick,
// from from_t through sweep turns clockwise from 12 o'clock on a y-down screen.
float arc_sdf(vec2 lp, float ra, float from_t, float sweep, float hw) {
  if (sweep >= 1.0) return abs(length(lp) - ra) - hw;
  float mid = (from_t + sweep * 0.5) * 6.2831853;
  vec2 dir = vec2(sin(mid), -cos(mid));
  vec2 q = vec2(abs(dir.y * lp.x - dir.x * lp.y), dot(lp, dir));
  float ha = sweep * 3.14159265;
  vec2 sc = vec2(sin(ha), cos(ha));
  return ((sc.y * q.x > sc.x * q.y) ? length(q - sc * ra) : abs(length(q) - ra)) - hw;
}

float approx_erf(float x) {
  float s = sign(x);
  float ax = abs(x);
  float t = 1.0 / (1.0 + 0.3275911 * ax);
  float y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-ax * ax);
  return s * y;
}

// The blur (std dev sigma) of the box lo..hi at p, its corners rounded by radii. A square
// box has the exact separable erf integral. A rounded one uses Evan Wallace's approximation:
// the exact blur across x of each row of the rounded box, summed over four Gaussian-weighted
// rows in y. Mirrors box_shadow in ui_test/raster.hirsel.
float box_shadow(vec2 p, vec2 lo, vec2 hi, float sigma, vec4 radii) {
  float s = max(sigma, 0.5);
  float inv_s = 1.0 / (s * 1.41421356);
  vec2 half_sz = (hi - lo) * 0.5;
  vec2 q = p - (lo + half_sz);
  float raw_r = (q.x < 0.0) ? ((q.y < 0.0) ? radii.x : radii.w)
                            : ((q.y < 0.0) ? radii.y : radii.z);
  float corner = min(abs(raw_r), min(half_sz.x, half_sz.y));
  if (corner <= 0.0) {
    float gx = 0.5 * (approx_erf((hi.x - p.x) * inv_s) - approx_erf((lo.x - p.x) * inv_s));
    float gy = 0.5 * (approx_erf((hi.y - p.y) * inv_s) - approx_erf((lo.y - p.y) * inv_s));
    return clamp(gx * gy, 0.0, 1.0);
  }
  float y0 = clamp(-3.0 * s, q.y - half_sz.y, q.y + half_sz.y);
  float y1 = clamp(3.0 * s, q.y - half_sz.y, q.y + half_sz.y);
  float step_y = (y1 - y0) * 0.25;
  float norm = step_y / (s * 2.50662827);
  float y = y0 + step_y * 0.5;
  float sum = 0.0;
  for (int i = 0; i < 4; ++i) {
    float delta = min(half_sz.y - corner - abs(q.y - y), 0.0);
    float curved = half_sz.x - corner + sqrt(max(0.0, corner * corner - delta * delta));
    float across = 0.5 * (approx_erf((q.x + curved) * inv_s) - approx_erf((q.x - curved) * inv_s));
    sum += across * exp(-(y * y) / (2.0 * s * s)) * norm;
    y += step_y;
  }
  return clamp(sum, 0.0, 1.0);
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

// KIND_CARD_FIELD: an endless grid of control cards, evaluated per pixel. Mirrors
// shaders/uber.metal, which documents the field instance and its KIND_FIELD_DATA records.
const float FIELD_TICK_S = 0.25;
const float FIELD_MARGIN = 0.07;
const float FIELD_RADIUS = 0.11;

uint field_hash(uint x) {
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}

float field_unit(uint h) {
  return float(h >> 8u) * (1.0 / 16777216.0);
}

float field_spring(float t, float decay, float freq, float ratio) {
  return 1.0 - exp(-decay * t) * (cos(freq * t) + ratio * sin(freq * t));
}

// Returns which of the control's moves this is; since is the seconds since it began.
uint field_epoch(uint ticks, float frac, uint h, uint n_min, uint n_span, out float since) {
  uint n = n_min + (h & 0xffffu) % n_span;
  float s = frac + field_unit(field_hash(h ^ 0x68bc21ebu));
  uint whole = uint(s);
  uint i = ticks + (h >> 16u) % n + n + whole;
  since = (float(i % n) + (s - float(whole))) * FIELD_TICK_S;
  return i / n;
}

float field_box_sdf(vec2 p, vec2 half_sz, float r) {
  vec2 q = abs(p) - half_sz + r;
  return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

float field_cover(float d, float px) {
  return clamp(0.5 - d / px, 0.0, 1.0);
}

vec4 field_card(uint field_id, vec4 time_uv, uint counts, ivec2 cell, ivec2 origin, vec2 local, float px) {
  float m = FIELD_MARGIN;
  float hw = 0.5 * px;
  vec2 ov = clamp((min(local + hw, vec2(1.0 - m)) - max(local - hw, vec2(m))) / px, 0.0, 1.0);
  float cov = ov.x * ov.y;
  if (cov <= 0.0) return vec4(0.0);
  float card_d = field_box_sdf(local - 0.5, vec2(0.5 - m), FIELD_RADIUS);
  vec2 cq = abs(local - 0.5) - (0.5 - m) + FIELD_RADIUS;
  if (cq.x > 0.0 && cq.y > 0.0) {
    float corner_w = 1.0 - smoothstep(0.4 * FIELD_RADIUS, 0.9 * FIELD_RADIUS, px);
    cov = mix(cov, field_cover(card_d, px), corner_w);
    if (cov <= 0.0) return vec4(0.0);
  }

  uint ticks = uint(time_uv.x) * 4096u + uint(time_uv.y);
  float frac = time_uv.z;
  uvec2 gc = uvec2(cell + origin);
  uint h = field_hash(gc.x + field_hash(gc.y + 0x9e3779b9u));

  uint hs = field_hash(h + 1u);
  float s_since;
  uint s_index = field_epoch(ticks, frac, hs, 8u, 13u, s_since);
  float v_to = 0.06 + 0.9 * field_unit(field_hash(hs ^ (s_index * 0x9e3779b9u)));
  float v_from = 0.06 + 0.9 * field_unit(field_hash(hs ^ ((s_index - 1u) * 0x9e3779b9u)));
  float value = v_from + (v_to - v_from) * field_spring(s_since, 3.8, 9.25, 0.4108);

  uint hsw = field_hash(h + 2u);
  float w_since;
  uint w_index = field_epoch(ticks, frac, hsw, 10u, 27u, w_since);
  float on_to = float(field_hash(hsw ^ (w_index * 0x9e3779b9u)) >> 31u);
  float on_from = float(field_hash(hsw ^ ((w_index - 1u) * 0x9e3779b9u)) >> 31u);
  float sw = on_to;
  if (on_to != on_from) {
    sw = on_from + (on_to - on_from) * field_spring(w_since, 7.14, 15.43, 0.4628);
  }
  float sw_on = clamp(sw, 0.0, 1.0);

  float glow = 0.0;
  float stain = 0.0;
  vec3 tint = vec3(0.0);
  float kick = 0.0;
  uint n_waves = counts & 0xffu;
  vec2 centre = vec2(cell) + 0.5;
  for (uint i = 0u; i < n_waves; ++i) {
    uint wi = field_id + 1u + i;
    vec4 w = uintBitsToFloat(load_inst_vec(wi, 1u));
    vec2 lim = uintBitsToFloat(load_inst_vec(wi, 3u)).xy;
    float d = distance(centre, w.xy);
    float since = w.z - d / w.w;
    if (since <= 0.0 || d >= lim.x) continue;
    float fall = 1.0 - (d / lim.x) * (d / lim.x);
    float amp = fall * fall * lim.y * (1.0 - exp(-16.0 * since));
    glow += amp * exp(-2.6 * since);
    float st = amp * exp(-0.45 * since);
    stain += st;
    tint += uintBitsToFloat(load_inst_vec(wi, 2u)).rgb * st;
    kick += amp * exp(-3.5 * since) * sin(12.0 * since);
  }
  glow = clamp(glow, 0.0, 1.0);
  value = clamp(value + 0.22 * kick, 0.0, 1.0);

  vec3 surface = vec3(0.110, 0.118, 0.180);
  vec3 raised = vec3(0.200, 0.212, 0.300);
  vec3 ink = vec3(0.835, 0.867, 0.965);
  vec3 ink_dim = vec3(0.470, 0.498, 0.620);
  vec3 accent = mix(vec3(0.380, 0.520, 1.000), vec3(0.300, 0.760, 0.900), 0.6 * field_unit(field_hash(h + 3u)));
  accent = mix(accent, tint / max(stain, 1e-4), clamp(stain, 0.0, 1.0));
  vec3 tile = mix(surface, accent, 0.09 + 0.17 * sw_on + 0.5 * glow);
  vec3 fill_col = mix(mix(raised, accent, 0.35), accent, sw_on);
  fill_col = mix(fill_col, vec3(1.0), 0.3 * glow);
  vec3 groove = mix(tile, vec3(0.035, 0.039, 0.070), 0.55);
  vec3 sw_track = mix(vec3(0.275, 0.290, 0.380), accent, sw_on);
  vec3 knob = vec3(0.965, 0.970, 0.985);
  vec3 digit_col = mix(ink_dim, ink, sw_on);

  float span = 1.0 - 2.0 * m;
  vec2 u = (local - m) / span;
  float upx = px / span;
  float card_px = span / px;
  float f_slider = smoothstep(5.0, 14.0, card_px);
  float f_switch = smoothstep(16.0, 40.0, card_px);
  float f_digits = smoothstep(26.0, 64.0, card_px);
  float f_edge = smoothstep(24.0, 60.0, card_px);

  vec3 col = tile;

  vec2 s_c = vec2(0.80, 0.50);
  vec2 s_half = vec2(0.065, 0.39);
  float fill_h = 0.13 + 0.65 * value;
  float fill_part = fill_h / 0.78;
  col = mix(col, mix(groove, fill_col, fill_part), (1.0 - f_slider) * 0.098);
  if (f_slider > 0.0) {
    col = mix(col, groove, field_cover(field_box_sdf(u - s_c, s_half, s_half.x), upx) * f_slider);
    float bottom = s_c.y + s_half.y;
    vec2 f_c = vec2(s_c.x, bottom - 0.5 * fill_h);
    float fd = field_box_sdf(u - f_c, vec2(s_half.x, 0.5 * fill_h), s_half.x);
    col = mix(col, fill_col, field_cover(fd, upx) * f_slider);
    vec2 thumb_c = vec2(s_c.x, bottom - fill_h + s_half.x);
    col = mix(col, knob, field_cover(length(u - thumb_c) - 0.036, upx) * f_slider * f_switch);
  }

  vec2 w_c = vec2(0.30, 0.235);
  vec2 w_half = vec2(0.17, 0.095);
  col = mix(col, sw_track, (1.0 - f_switch) * 0.057);
  col = mix(col, knob, (1.0 - f_switch) * 0.0154);
  if (f_switch > 0.0) {
    col = mix(col, sw_track, field_cover(field_box_sdf(u - w_c, w_half, w_half.y), upx) * f_switch);
    vec2 k_c = vec2(w_c.x - 0.075 + 0.15 * sw, w_c.y);
    col = mix(col, knob, field_cover(length(u - k_c) - 0.07, upx) * f_switch);
  }

  uint n_digits = (counts >> 8u) & 0xffu;
  col = mix(col, digit_col, (1.0 - f_digits) * 0.035);
  if (f_digits > 0.0 && n_digits >= 10u) {
    float size = 0.30;
    vec2 base = vec2(0.125, 0.865);
    float adv = time_uv.w;
    vec2 em = vec2((u.x - base.x) / size, (base.y - u.y) / size);
    float em_px = upx / size;
    if (em.x > -em_px && em.x < 3.0 * adv + em_px && em.y > -0.3 && em.y < 1.1) {
      uint number = uint(round(value * 999.0));
      uint slot = min(uint(max(em.x, 0.0) / adv), 2u);
      uint digit = (slot == 0u) ? number / 100u : ((slot == 1u) ? (number / 10u) % 10u : number % 10u);
      uint gi = field_id + 1u + n_waves + digit;
      vec4 gb = uintBitsToFloat(load_inst_vec(gi, 1u));
      float g_adv = uintBitsToFloat(load_inst_vec(gi, 3u)).x;
      uvec4 g_aux = load_inst_vec(gi, 7u);
      vec2 gp = vec2(em.x - float(slot) * adv - 0.5 * (adv - g_adv), em.y);
      if (gp.x > gb.x - em_px && gp.x < gb.z + em_px && gp.y > gb.y - em_px && gp.y < gb.w + em_px) {
        float g_cov = eval_windfoil_coverage(g_aux.x, g_aux.y, gb.y, gb.w, gp, em_px);
        col = mix(col, digit_col, g_cov * f_digits);
      }
    }
  }

  if (f_edge > 0.0) {
    float ring = field_cover(card_d, px) - field_cover(card_d + 0.012, px);
    col = mix(col, tile + 0.07, max(ring, 0.0) * f_edge);
  }

  return vec4(col * cov, cov);
}

vec4 eval_card_field(uint field_id, vec4 rect, vec4 radii, vec4 fill, vec4 uv, uvec4 aux, vec2 p) {
  float pitch = max(radii.z, 1e-3);
  // A pixel is px cells wide: it lies across at most two cells on each axis.
  float px = min(1.0 / (pitch * max(u_scale, 0.25)), 1.0);
  vec2 pc = (p - rect.xy) / pitch + radii.xy;
  vec2 lo = floor(pc - 0.5 * px);
  vec2 hi = floor(pc + 0.5 * px);
  ivec2 origin = ivec2(int(aux.x), int(aux.y));
  vec4 acc = vec4(0.0);
  for (int j = 0; j < 2; ++j) {
    if (j == 1 && hi.y == lo.y) break;
    for (int i = 0; i < 2; ++i) {
      if (i == 1 && hi.x == lo.x) break;
      vec2 c = lo + vec2(float(i), float(j));
      acc += field_card(field_id, uv, aux.w, ivec2(c), origin, pc - c, px);
    }
  }
  return acc * fill.a;
}

// The premultiplied colour of instance iid at p, before its clip.
vec4 shade(uint iid, vec4 rect, vec4 radii, vec4 fill, vec4 border, uvec4 params, vec4 uv, uvec4 aux, vec2 p) {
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
      return fill * inner + border * ring;
    }
    return fill * cov;
  } else if (kind == KIND_GRADIENT) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    float t = clamp((p.y - rect.y) / max(rect.w, 1e-4), 0.0, 1.0);
    return mix(fill, border, t) * cov;
  } else if (kind == KIND_SHADOW) {
    return fill * box_shadow(p, uv.xy, uv.zw, sigma, radii);
  } else if (kind == KIND_INSET_SHADOW) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float inside = clamp(0.5 - d * u_scale, 0.0, 1.0);
    return fill * (inside * (1.0 - box_shadow(p, uv.xy, uv.zw, sigma, radii)));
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
    return fill * (ring * dash_cov);
  } else if (kind == KIND_SEGMENT) {
    vec2 pa = p - uv.xy;
    vec2 ba = uv.zw - uv.xy;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    float d = length(pa - ba * h) - border_w;
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    return fill * cov;
  } else if (kind == KIND_ARC) {
    float d = arc_sdf(p - center, uv.x, uv.y, uv.z, border_w);
    return fill * clamp(0.5 - d * u_scale, 0.0, 1.0);
  } else if (kind == KIND_IMAGE) {
    float d = rounded_box_sdf(p - center, half_sz, radii);
    float cov = clamp(0.5 - d * u_scale, 0.0, 1.0);
    vec2 t = (p - rect.xy) / max(rect.zw, vec2(1e-5));
    vec2 suv = mix(uv.xy, uv.zw, t);
    uint img_w = aux.y & 0xFFFFu;
    uint img_h = (aux.y >> 16u) & 0xFFFFu;
    vec4 tex = sample_image_bilinear(aux.x, img_w, img_h, suv);
    // ImageStore pixels are already premultiplied, like the colours the pipeline blends.
    return tex * fill * cov;
  } else if (kind == KIND_CARD_FIELD) {
    return eval_card_field(iid, rect, radii, fill, uv, aux, p);
  } else if (kind == KIND_GLYPH) {
    vec2 t = (p - rect.xy) / max(rect.zw, vec2(1e-5));
    vec2 em_pt = vec2(mix(uv.x, uv.z, t.x), mix(uv.w, uv.y, t.y));
    float cov = eval_windfoil_coverage(aux.x, aux.y, border.x, border.y, em_pt, sigma / max(u_scale, 0.25));
    return fill * cov;
  }
  return vec4(0.0);
}

// Coverage of the instance's clip at p: 1 inside a square clip, and the rounded-box SDF of
// the clip rect with the corner radii packed in aux.z (see ui_core/scene.hirsel) otherwise.
float clip_coverage(vec4 clip, uint flags, vec2 p) {
  if ((flags & 0xFFFFFFF0u) == 0u) return 1.0;
  vec4 radii = vec4(
    float((flags >> 4u) & 127u),
    float((flags >> 11u) & 127u),
    float((flags >> 18u) & 127u),
    float((flags >> 25u) & 127u)
  ) * 0.5;
  vec2 half_sz = (clip.zw - clip.xy) * 0.5;
  float d = rounded_box_sdf(p - clip.xy - half_sz, half_sz, radii);
  return clamp(0.5 - d * u_scale, 0.0, 1.0);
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
  // Layers and backdrop blur are the post passes' work (POST_FS_SRC); field data is never drawn.
  if (kind == KIND_LAYER || kind == KIND_LAYER_END || kind == KIND_BACKDROP_BLUR || kind == KIND_FIELD_DATA) discard;
  out_color = shade(iid, rect, radii, fill, border, params, uv, aux, p) * clip_coverage(clip, aux.z, p);
}
`;

// Full-screen post passes, matching ui_host_web/web/shaders/post.wgsl: mode 0 blurs across,
// mode 1 blurs down inside the rounded rect, mode 2 composites a layer at its opacity.
const POST_VS_SRC = `#version 300 es
precision highp float;

void main() {
  vec2 xy = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(xy * 2.0 - 1.0, 0.0, 1.0);
}
`;

const POST_FS_SRC = `#version 300 es
precision highp float;

uniform sampler2D u_src;
uniform vec4 u_rect;
uniform vec4 u_radii;
uniform vec2 u_viewport;
uniform float u_scale;
uniform float u_sigma;
uniform int u_mode;

out vec4 out_color;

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

void main() {
  vec2 tex_sz = vec2(textureSize(u_src, 0));
  vec2 uv = gl_FragCoord.xy / tex_sz;
  if (u_mode == 2) {
    out_color = texture(u_src, uv) * clamp(u_sigma, 0.0, 1.0);
    return;
  }
  vec2 inv_tex = 1.0 / max(tex_sz, vec2(1.0));
  int rad = clamp(int(round(u_sigma * max(u_scale, 0.25))), 1, 16);
  if (u_mode == 0) {
    vec3 acc = vec3(0.0);
    for (int i = -rad; i <= rad; ++i) {
      acc += texture(u_src, clamp(uv + vec2(float(i) * inv_tex.x, 0.0), vec2(0.0), vec2(1.0))).rgb;
    }
    out_color = vec4(acc / float(2 * rad + 1), 1.0);
    return;
  }
  // GL rows run bottom up; the scene's points run top down.
  vec2 logical_pos = vec2(uv.x, 1.0 - uv.y) * u_viewport;
  vec2 half_sz = u_rect.zw * 0.5;
  float d = rounded_box_sdf(logical_pos - u_rect.xy - half_sz, half_sz, u_radii);
  float cov = clamp(0.5 - d * max(u_scale, 0.25), 0.0, 1.0);
  if (cov <= 1e-4) discard;
  vec3 acc = vec3(0.0);
  for (int i = -rad; i <= rad; ++i) {
    acc += texture(u_src, clamp(uv + vec2(0.0, float(i) * inv_tex.y), vec2(0.0), vec2(1.0))).rgb;
  }
  out_color = vec4(acc / float(2 * rad + 1) * cov, cov);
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

function link(gl, vsSrc, fsSrc) {
  const prog = gl.createProgram();
  gl.attachShader(prog, compile(gl, gl.VERTEX_SHADER, vsSrc));
  gl.attachShader(prog, compile(gl, gl.FRAGMENT_SHADER, fsSrc));
  gl.linkProgram(prog);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    throw new Error(gl.getProgramInfoLog(prog) || 'program link failed');
  }
  return prog;
}

export function createWebGl2Renderer(canvas) {
  const gl = canvas.getContext('webgl2', { alpha: false, depth: false, antialias: false, preserveDrawingBuffer: false });
  if (!gl) {
    throw new Error('WebGL2 is not available');
  }
  const prog = link(gl, VS_SRC, FS_SRC);
  const postProg = link(gl, POST_VS_SRC, POST_FS_SRC);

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
  const uInstBase = gl.getUniformLocation(prog, 'u_inst_base');
  const uOpaquePass = gl.getUniformLocation(prog, 'u_opaque_pass');
  const uScale = gl.getUniformLocation(prog, 'u_scale');
  const uInstances = gl.getUniformLocation(prog, 'u_instances');
  const uOutlines = gl.getUniformLocation(prog, 'u_outlines');
  const uImages = gl.getUniformLocation(prog, 'u_images');

  gl.useProgram(prog);
  gl.uniform1i(uInstances, 0);
  gl.uniform1i(uOutlines, 1);
  gl.uniform1i(uImages, 2);

  const post = {
    src: gl.getUniformLocation(postProg, 'u_src'),
    rect: gl.getUniformLocation(postProg, 'u_rect'),
    radii: gl.getUniformLocation(postProg, 'u_radii'),
    viewport: gl.getUniformLocation(postProg, 'u_viewport'),
    scale: gl.getUniformLocation(postProg, 'u_scale'),
    sigma: gl.getUniformLocation(postProg, 'u_sigma'),
    mode: gl.getUniformLocation(postProg, 'u_mode'),
  };
  gl.useProgram(postProg);
  gl.uniform1i(post.src, 3);

  // Offscreen colour targets (the frame, the blur scratch and nested layers) share one depth
  // buffer, which each range of instances clears, as in renderer_webgpu.js.
  let texW = 0;
  let texH = 0;
  let depthRb = null;
  let mainTarget = null;
  let blurTarget = null;
  let layerTargets = [];

  function createTarget() {
    const tex = gl.createTexture();
    gl.activeTexture(gl.TEXTURE3);
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8, texW, texH);
    const fbo = gl.createFramebuffer();
    gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
    gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.RENDERBUFFER, depthRb);
    return { tex, fbo };
  }

  function destroyTarget(t) {
    gl.deleteFramebuffer(t.fbo);
    gl.deleteTexture(t.tex);
  }

  function ensureTargets(pw, ph) {
    const w = Math.max(1, pw | 0);
    const h = Math.max(1, ph | 0);
    if (w === texW && h === texH && mainTarget) return;
    if (mainTarget) {
      destroyTarget(mainTarget);
      destroyTarget(blurTarget);
      for (const t of layerTargets) destroyTarget(t);
      gl.deleteRenderbuffer(depthRb);
    }
    texW = w;
    texH = h;
    depthRb = gl.createRenderbuffer();
    gl.bindRenderbuffer(gl.RENDERBUFFER, depthRb);
    gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH_COMPONENT24, texW, texH);
    mainTarget = createTarget();
    blurTarget = createTarget();
    layerTargets = [];
    for (let i = 0; i < MAX_LAYERS; i++) layerTargets.push(createTarget());
  }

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
      ensureTargets(physW, physH);
      gl.viewport(0, 0, texW, texH);
      gl.bindFramebuffer(gl.FRAMEBUFFER, mainTarget.fbo);
      gl.clearColor(frame.bg_r, frame.bg_g, frame.bg_b, 1.0);
      gl.clear(gl.COLOR_BUFFER_BIT);

      const count = frame.instance_count >>> 0;
      if (count > 0) {
        uploadRgba32ui(gl, instTex, 0, frame.instances_le);
        const bytes = frame.instances_le;
        const words = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
        const fwords = new Float32Array(bytes.buffer, bytes.byteOffset, bytes.byteLength >> 2);
        const depthScale = 0.9 / Math.max(count + 2, 16);

        // The target being drawn into is the top of the stack; a layer begins cleared.
        const stack = [{ target: mainTarget, opacity: 1.0 }];
        // Layers nested deeper than MAX_LAYERS draw straight into their parent.
        let flattened = 0;

        const drawRange = (start, end) => {
          if (end <= start) return;
          gl.bindFramebuffer(gl.FRAMEBUFFER, stack[stack.length - 1].target.fbo);
          // The previous translucent pass left depth writes disabled.
          // WebGL applies the mask to clear too, including between frames.
          gl.depthMask(true);
          gl.clear(gl.DEPTH_BUFFER_BIT);
          gl.useProgram(prog);
          gl.bindVertexArray(vao);
          gl.uniform2f(uViewport, frame.width, frame.height);
          gl.uniform1f(uScale, frame.scale);
          gl.uniform1f(uDepthScale, depthScale);
          gl.uniform1ui(uInstBase, start);
          gl.enable(gl.DEPTH_TEST);
          gl.depthFunc(gl.LEQUAL);

          // Early-Z opaque pre-pass
          gl.disable(gl.BLEND);
          gl.depthMask(true);
          gl.uniform1i(uOpaquePass, 1);
          gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, end - start);

          // Translucent painter's pass (premultiplied alpha)
          gl.enable(gl.BLEND);
          gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
          gl.depthMask(false);
          gl.uniform1i(uOpaquePass, 0);
          gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, end - start);
          gl.disable(gl.DEPTH_TEST);
        };

        const postPass = (src, dst, mode, sigma, rect, radii, blend) => {
          gl.bindFramebuffer(gl.FRAMEBUFFER, dst.fbo);
          gl.useProgram(postProg);
          gl.activeTexture(gl.TEXTURE3);
          gl.bindTexture(gl.TEXTURE_2D, src.tex);
          gl.uniform4f(post.rect, rect[0], rect[1], rect[2], rect[3]);
          gl.uniform4f(post.radii, radii[0], radii[1], radii[2], radii[3]);
          gl.uniform2f(post.viewport, frame.width, frame.height);
          gl.uniform1f(post.scale, frame.scale);
          gl.uniform1f(post.sigma, sigma);
          gl.uniform1i(post.mode, mode);
          gl.disable(gl.DEPTH_TEST);
          if (blend) {
            gl.enable(gl.BLEND);
            gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
          } else {
            gl.disable(gl.BLEND);
          }
          gl.drawArrays(gl.TRIANGLES, 0, 3);
        };

        let batchStart = 0;
        for (let i = 0; i < count; i++) {
          const base = i * INSTANCE_WORDS;
          const kind = words[base + 17];
          if (kind !== KIND_BACKDROP_BLUR && kind !== KIND_LAYER && kind !== KIND_LAYER_END) continue;
          drawRange(batchStart, i);
          batchStart = i + 1;
          const active = stack[stack.length - 1].target;
          if (kind === KIND_BACKDROP_BLUR) {
            const rect = [fwords[base], fwords[base + 1], fwords[base + 2], fwords[base + 3]];
            const radii = [fwords[base + 4], fwords[base + 5], fwords[base + 6], fwords[base + 7]];
            const sigma = fwords[base + 18];
            postPass(active, blurTarget, 0, sigma, rect, radii, false);
            postPass(blurTarget, active, 1, sigma, rect, radii, true);
          } else if (kind === KIND_LAYER) {
            if (stack.length <= MAX_LAYERS) {
              const target = layerTargets[stack.length - 1];
              stack.push({ target, opacity: fwords[base + 18] });
              gl.bindFramebuffer(gl.FRAMEBUFFER, target.fbo);
              gl.clearColor(0, 0, 0, 0);
              gl.clear(gl.COLOR_BUFFER_BIT);
            } else {
              flattened += 1;
            }
          } else if (flattened > 0) {
            flattened -= 1;
          } else if (stack.length > 1) {
            const done = stack.pop();
            postPass(done.target, stack[stack.length - 1].target, 2, done.opacity, [0, 0, 0, 0], [0, 0, 0, 0], true);
          }
        }
        drawRange(batchStart, count);
      }

      gl.bindFramebuffer(gl.READ_FRAMEBUFFER, mainTarget.fbo);
      gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, null);
      gl.blitFramebuffer(0, 0, texW, texH, 0, 0, texW, texH, gl.COLOR_BUFFER_BIT, gl.NEAREST);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    },
  };
}
