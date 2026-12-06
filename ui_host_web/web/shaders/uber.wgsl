// WebGPU (WGSL) uber-quad vertex + fragment shader matching ui_core/scene.hirsel
// (128 B Instance = 32 x u32) and ui_text/outline.hirsel (Windfoil Rgba32Uint bands).

const KIND_RECT: u32          = 0u;
const KIND_SHADOW: u32        = 1u;
const KIND_GLYPH: u32         = 2u;
const KIND_INSET_SHADOW: u32  = 3u;
const KIND_GRADIENT: u32      = 4u;
const KIND_SEGMENT: u32       = 5u;
const KIND_IMAGE: u32         = 7u;
const KIND_LAYER: u32         = 8u;
const KIND_LAYER_END: u32     = 9u;
const KIND_DASHED: u32        = 10u;
const KIND_BACKDROP_BLUR: u32 = 11u;
const KIND_CARD_FIELD: u32    = 12u;
const KIND_FIELD_DATA: u32    = 13u;
const KIND_ARC: u32           = 14u;

struct Globals {
    viewport_size: vec2<f32>,
    scale_factor: f32,
    depth_scale: f32,
    opaque_pass: u32,
    _pad0: u32,
    _pad1: u32,
    _pad2: u32,
}

struct Instance {
    rect: vec4<f32>,
    radii: vec4<f32>,
    fill: vec4<f32>,
    border: vec4<f32>,
    params: vec4<u32>,
    uv: vec4<f32>,
    clip: vec4<f32>,
    aux: vec4<u32>,
}

@group(0) @binding(0) var<uniform> g: Globals;
@group(0) @binding(1) var<storage, read> insts: array<Instance>;
@group(0) @binding(2) var<storage, read> outlines: array<vec4<u32>>;
@group(0) @binding(3) var<storage, read> image_pixels: array<u32>;

struct VsOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) local_pos: vec2<f32>,
    @location(1) @interpolate(flat) inst_id: u32,
}

@vertex
fn vs_main(
    @builtin(vertex_index) vid: u32,
    @builtin(instance_index) iid: u32,
) -> VsOut {
    let inst = insts[iid];
    let is_opaque = (inst.aux.z & 1u) != 0u;
    var out: VsOut;
    if ((g.opaque_pass != 0u) != is_opaque) {
        out.pos = vec4<f32>(-2.0, -2.0, 0.0, 1.0);
        out.local_pos = vec2<f32>(0.0, 0.0);
        out.inst_id = iid;
        return out;
    }
    let corner = vec2<f32>(f32(vid & 1u), f32((vid >> 1u) & 1u));
    let pos = inst.rect.xy + corner * inst.rect.zw;
    // WebGPU NDC: x in [-1, 1] left->right, y in [-1, 1] bottom->top, z in [0, 1].
    let ndc = vec2<f32>(
        (pos.x / g.viewport_size.x) * 2.0 - 1.0,
        1.0 - (pos.y / g.viewport_size.y) * 2.0,
    );
    let z = 1.0 - f32(iid + 1u) * g.depth_scale;
    out.pos = vec4<f32>(ndc, z, 1.0);
    out.local_pos = pos;
    out.inst_id = iid;
    return out;
}

fn rounded_box_sdf(p: vec2<f32>, half_sz: vec2<f32>, radii: vec4<f32>) -> f32 {
    var raw_r: f32;
    if (p.x < 0.0) {
        if (p.y < 0.0) { raw_r = radii.x; } else { raw_r = radii.w; }
    } else {
        if (p.y < 0.0) { raw_r = radii.y; } else { raw_r = radii.z; }
    }
    let squircle = raw_r < 0.0;
    let r = min(abs(raw_r), min(half_sz.x, half_sz.y));
    let q = abs(p) - half_sz + r;
    let o = max(q, vec2<f32>(0.0));
    var outside: f32;
    if (squircle && r > 0.0) {
        outside = pow(o.x * o.x * o.x + o.y * o.y * o.y, 1.0 / 3.0);
    } else {
        outside = length(o);
    }
    let inside = min(max(q.x, q.y), 0.0);
    return outside + inside - r;
}

// Signed distance to a round-capped arc of radius `ra` around the origin, `hw` half thick,
// from `from` through `sweep` turns clockwise from 12 o'clock on a y-down screen.
fn arc_sdf(lp: vec2<f32>, ra: f32, from_t: f32, sweep: f32, hw: f32) -> f32 {
    if (sweep >= 1.0) { return abs(length(lp) - ra) - hw; }
    let mid = (from_t + sweep * 0.5) * 6.2831853;
    let dir = vec2<f32>(sin(mid), -cos(mid));
    let q = vec2<f32>(abs(dir.y * lp.x - dir.x * lp.y), dot(lp, dir));
    let ha = sweep * 3.14159265;
    let sc = vec2<f32>(sin(ha), cos(ha));
    var d: f32;
    if (sc.y * q.x > sc.x * q.y) { d = length(q - sc * ra); } else { d = abs(length(q) - ra); }
    return d - hw;
}

fn approx_erf(x: f32) -> f32 {
    let s = sign(x);
    let ax = abs(x);
    let t = 1.0 / (1.0 + 0.3275911 * ax);
    let y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-ax * ax);
    return s * y;
}

// The blur (std dev sigma) of the box lo..hi at p, its corners rounded by radii. A square
// box has the exact separable erf integral. A rounded one uses Evan Wallace's approximation:
// the exact blur across x of each row of the rounded box, summed over four Gaussian-weighted
// rows in y. Mirrors box_shadow in ui_test/raster.hirsel.
fn box_shadow(p: vec2<f32>, lo: vec2<f32>, hi: vec2<f32>, sigma: f32, radii: vec4<f32>) -> f32 {
    let s = max(sigma, 0.5);
    let inv_s = 1.0 / (s * 1.41421356);
    let half_sz = (hi - lo) * 0.5;
    let q = p - (lo + half_sz);
    var raw_r: f32;
    if (q.x < 0.0) {
        if (q.y < 0.0) { raw_r = radii.x; } else { raw_r = radii.w; }
    } else {
        if (q.y < 0.0) { raw_r = radii.y; } else { raw_r = radii.z; }
    }
    let corner = min(abs(raw_r), min(half_sz.x, half_sz.y));
    if (corner <= 0.0) {
        let gx = 0.5 * (approx_erf((hi.x - p.x) * inv_s) - approx_erf((lo.x - p.x) * inv_s));
        let gy = 0.5 * (approx_erf((hi.y - p.y) * inv_s) - approx_erf((lo.y - p.y) * inv_s));
        return clamp(gx * gy, 0.0, 1.0);
    }
    let y0 = clamp(-3.0 * s, q.y - half_sz.y, q.y + half_sz.y);
    let y1 = clamp(3.0 * s, q.y - half_sz.y, q.y + half_sz.y);
    let step_y = (y1 - y0) * 0.25;
    let norm = step_y / (s * 2.50662827);
    var y = y0 + step_y * 0.5;
    var sum = 0.0;
    for (var i: i32 = 0; i < 4; i = i + 1) {
        let delta = min(half_sz.y - corner - abs(q.y - y), 0.0);
        let curved = half_sz.x - corner + sqrt(max(0.0, corner * corner - delta * delta));
        let across = 0.5 * (approx_erf((q.x + curved) * inv_s) - approx_erf((q.x - curved) * inv_s));
        sum = sum + across * exp(-(y * y) / (2.0 * s * s)) * norm;
        y = y + step_y;
    }
    return clamp(sum, 0.0, 1.0);
}

fn eval_windfoil_coverage(
    band_base: u32,
    band_count: u32,
    y_min: f32,
    y_max: f32,
    em_pt: vec2<f32>,
    em_per_px: f32,
) -> f32 {
    if (band_count == 0u || em_per_px <= 0.0) { return 0.0; }
    let y_span = y_max - y_min;
    if (y_span <= 1e-6) { return 0.0; }
    let inv_px = 1.0 / em_per_px;
    var total = 0.0;

    for (var s: i32 = 0; s < 4; s = s + 1) {
        let sy = em_pt.y + ((f32(s) + 0.5) * 0.25 - 0.5) * em_per_px;
        if (sy < y_min || sy > y_max) { continue; }
        let norm = clamp((sy - y_min) / y_span, 0.0, 0.9999);
        let b_idx = min(u32(floor(norm * f32(band_count))), band_count - 1u);
        let hdr = outlines[band_base + b_idx];
        let curve_start = hdr.x;
        let curve_count = hdr.y;

        var winding = 0.0;
        for (var ci: u32 = 0u; ci < curve_count; ci = ci + 1u) {
            let t0 = outlines[curve_start + ci * 2u];
            let t1 = outlines[curve_start + ci * 2u + 1u];
            let p0 = vec2<f32>(bitcast<f32>(t0.x), bitcast<f32>(t0.y));
            let p1 = vec2<f32>(bitcast<f32>(t0.z), bitcast<f32>(t0.w));
            let p2 = vec2<f32>(bitcast<f32>(t1.x), bitcast<f32>(t1.y));
            let y_lo = min(p0.y, p2.y);
            let y_hi = max(p0.y, p2.y);
            if (sy < y_lo || sy >= y_hi) { continue; }

            let a = p0.y - 2.0 * p1.y + p2.y;
            let b = p1.y - p0.y;
            let c = p0.y - sy;
            var t = 0.0;
            if (abs(a) < 1e-6) {
                if (abs(b) < 1e-7) { continue; }
                t = clamp(-c / (2.0 * b), 0.0, 1.0);
            } else {
                let disc = max(b * b - a * c, 0.0);
                let sr = sqrt(disc);
                let t1v = (-b + sr) / a;
                let t2v = (-b - sr) / a;
                if (t1v >= -1e-4 && t1v <= 1.0001) {
                    t = clamp(t1v, 0.0, 1.0);
                } else {
                    t = clamp(t2v, 0.0, 1.0);
                }
            }
            let u = 1.0 - t;
            let ix = u * u * p0.x + 2.0 * u * t * p1.x + t * t * p2.x;
            let cov = clamp((ix - em_pt.x) * inv_px + 0.5, 0.0, 1.0);
            if (p0.y < p2.y) {
                winding = winding + cov;
            } else {
                winding = winding - cov;
            }
        }
        total = total + clamp(abs(winding), 0.0, 1.0);
    }
    return clamp(total * 0.25, 0.0, 1.0);
}

fn unpack_rgba8(word: u32) -> vec4<f32> {
    return vec4<f32>(
        f32(word & 0xFFu),
        f32((word >> 8u) & 0xFFu),
        f32((word >> 16u) & 0xFFu),
        f32((word >> 24u) & 0xFFu),
    ) * (1.0 / 255.0);
}

fn sample_image_bilinear(base: u32, w: u32, h: u32, uv: vec2<f32>) -> vec4<f32> {
    if (w == 0u || h == 0u) { return vec4<f32>(0.0); }
    let max_coord = max(vec2<f32>(0.0), vec2<f32>(f32(w) - 1.0, f32(h) - 1.0));
    let f = clamp(uv * vec2<f32>(f32(w), f32(h)) - 0.5, vec2<f32>(0.0), max_coord);
    let x0 = min(u32(floor(f.x)), w - 1u);
    let y0 = min(u32(floor(f.y)), h - 1u);
    let x1 = min(x0 + 1u, w - 1u);
    let y1 = min(y0 + 1u, h - 1u);
    let t = fract(f);
    let c00 = unpack_rgba8(image_pixels[base + y0 * w + x0]);
    let c10 = unpack_rgba8(image_pixels[base + y0 * w + x1]);
    let c01 = unpack_rgba8(image_pixels[base + y1 * w + x0]);
    let c11 = unpack_rgba8(image_pixels[base + y1 * w + x1]);
    return mix(mix(c00, c10, t.x), mix(c01, c11, t.x), t.y);
}

// ============================================================================
// KIND_CARD_FIELD: an endless grid of control cards, evaluated per pixel
// ============================================================================
//
// Mirrors shaders/uber.metal, which documents the layout of the field instance and of the
// KIND_FIELD_DATA records (waves, then digit outlines) that follow it.

const FIELD_TICK_S: f32 = 0.25;   // one tick of the field's clock, in seconds
const FIELD_MARGIN: f32 = 0.07;   // gap around a card, as a fraction of its cell
const FIELD_RADIUS: f32 = 0.11;   // card corner radius, in cells

fn field_hash(x_in: u32) -> u32 {
    var x = x_in;
    x = x ^ (x >> 16u);
    x = x * 0x7feb352du;
    x = x ^ (x >> 15u);
    x = x * 0x846ca68bu;
    x = x ^ (x >> 16u);
    return x;
}

fn field_unit(h: u32) -> f32 {
    return f32(h >> 8u) * (1.0 / 16777216.0);
}

// How far a spring released `t` seconds ago has come towards its target.
fn field_spring(t: f32, decay: f32, freq: f32, ratio: f32) -> f32 {
    return 1.0 - exp(-decay * t) * (cos(freq * t) + ratio * sin(freq * t));
}

// x: which of the control's moves this is; y: seconds since it began.
struct FieldEpoch {
    index: u32,
    since: f32,
}

fn field_epoch(ticks: u32, frac: f32, h: u32, n_min: u32, n_span: u32) -> FieldEpoch {
    let n = n_min + (h & 0xffffu) % n_span;
    let s = frac + field_unit(field_hash(h ^ 0x68bc21ebu));
    let whole = u32(s);
    let i = ticks + (h >> 16u) % n + n + whole;
    var e: FieldEpoch;
    e.index = i / n;
    e.since = (f32(i % n) + (s - f32(whole))) * FIELD_TICK_S;
    return e;
}

fn field_box_sdf(p: vec2<f32>, half_sz: vec2<f32>, r: f32) -> f32 {
    let q = abs(p) - half_sz + r;
    return length(max(q, vec2<f32>(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

fn field_cover(d: f32, px: f32) -> f32 {
    return clamp(0.5 - d / px, 0.0, 1.0);
}

fn field_card(
    field_id: u32,
    time_uv: vec4<f32>,
    counts: u32,
    cell: vec2<i32>,
    origin: vec2<i32>,
    local: vec2<f32>,
    px: f32,
) -> vec4<f32> {
    let m = FIELD_MARGIN;
    let hw = 0.5 * px;
    let ov = clamp((min(local + hw, vec2<f32>(1.0 - m)) - max(local - hw, vec2<f32>(m))) / px, vec2<f32>(0.0), vec2<f32>(1.0));
    var cov = ov.x * ov.y;
    if (cov <= 0.0) { return vec4<f32>(0.0); }
    let card_d = field_box_sdf(local - 0.5, vec2<f32>(0.5 - m), FIELD_RADIUS);
    let cq = abs(local - 0.5) - (0.5 - m) + FIELD_RADIUS;
    if (cq.x > 0.0 && cq.y > 0.0) {
        let corner_w = 1.0 - smoothstep(0.4 * FIELD_RADIUS, 0.9 * FIELD_RADIUS, px);
        cov = mix(cov, field_cover(card_d, px), corner_w);
        if (cov <= 0.0) { return vec4<f32>(0.0); }
    }

    let ticks = u32(time_uv.x) * 4096u + u32(time_uv.y);
    let frac = time_uv.z;
    let gc = bitcast<vec2<u32>>(cell + origin);
    let h = field_hash(gc.x + field_hash(gc.y + 0x9e3779b9u));

    let hs = field_hash(h + 1u);
    let es = field_epoch(ticks, frac, hs, 8u, 13u);
    let v_to = 0.06 + 0.9 * field_unit(field_hash(hs ^ (es.index * 0x9e3779b9u)));
    let v_from = 0.06 + 0.9 * field_unit(field_hash(hs ^ ((es.index - 1u) * 0x9e3779b9u)));
    var value = v_from + (v_to - v_from) * field_spring(es.since, 3.8, 9.25, 0.4108);

    let hsw = field_hash(h + 2u);
    let ew = field_epoch(ticks, frac, hsw, 10u, 27u);
    let on_to = f32(field_hash(hsw ^ (ew.index * 0x9e3779b9u)) >> 31u);
    let on_from = f32(field_hash(hsw ^ ((ew.index - 1u) * 0x9e3779b9u)) >> 31u);
    var sw = on_to;
    if (on_to != on_from) {
        sw = on_from + (on_to - on_from) * field_spring(ew.since, 7.14, 15.43, 0.4628);
    }
    let sw_on = clamp(sw, 0.0, 1.0);

    var glow = 0.0;
    var stain = 0.0;
    var tint = vec3<f32>(0.0);
    var kick = 0.0;
    let n_waves = counts & 0xffu;
    let centre = vec2<f32>(cell) + 0.5;
    for (var i: u32 = 0u; i < n_waves; i = i + 1u) {
        let wi = field_id + 1u + i;
        let w = insts[wi].radii;
        let lim = insts[wi].border.xy;
        let d = distance(centre, w.xy);
        let since = w.z - d / w.w;
        if (since <= 0.0 || d >= lim.x) { continue; }
        let fall = 1.0 - (d / lim.x) * (d / lim.x);
        let amp = fall * fall * lim.y * (1.0 - exp(-16.0 * since));
        glow = glow + amp * exp(-2.6 * since);
        let st = amp * exp(-0.45 * since);
        stain = stain + st;
        tint = tint + insts[wi].fill.rgb * st;
        kick = kick + amp * exp(-3.5 * since) * sin(12.0 * since);
    }
    glow = clamp(glow, 0.0, 1.0);
    value = clamp(value + 0.22 * kick, 0.0, 1.0);

    let surface = vec3<f32>(0.110, 0.118, 0.180);
    let raised = vec3<f32>(0.200, 0.212, 0.300);
    let ink = vec3<f32>(0.835, 0.867, 0.965);
    let ink_dim = vec3<f32>(0.470, 0.498, 0.620);
    var accent = mix(vec3<f32>(0.380, 0.520, 1.000), vec3<f32>(0.300, 0.760, 0.900), 0.6 * field_unit(field_hash(h + 3u)));
    accent = mix(accent, tint / max(stain, 1e-4), clamp(stain, 0.0, 1.0));
    let tile = mix(surface, accent, 0.09 + 0.17 * sw_on + 0.5 * glow);
    var fill_col = mix(mix(raised, accent, 0.35), accent, sw_on);
    fill_col = mix(fill_col, vec3<f32>(1.0), 0.3 * glow);
    let groove = mix(tile, vec3<f32>(0.035, 0.039, 0.070), 0.55);
    let sw_track = mix(vec3<f32>(0.275, 0.290, 0.380), accent, sw_on);
    let knob = vec3<f32>(0.965, 0.970, 0.985);
    let digit_col = mix(ink_dim, ink, sw_on);

    let span = 1.0 - 2.0 * m;
    let u = (local - m) / span;
    let upx = px / span;
    let card_px = span / px;
    let f_slider = smoothstep(5.0, 14.0, card_px);
    let f_switch = smoothstep(16.0, 40.0, card_px);
    let f_digits = smoothstep(26.0, 64.0, card_px);
    let f_edge = smoothstep(24.0, 60.0, card_px);

    var col = tile;

    let s_c = vec2<f32>(0.80, 0.50);
    let s_half = vec2<f32>(0.065, 0.39);
    let fill_h = 0.13 + 0.65 * value;
    let fill_part = fill_h / 0.78;
    col = mix(col, mix(groove, fill_col, fill_part), (1.0 - f_slider) * 0.098);
    if (f_slider > 0.0) {
        col = mix(col, groove, field_cover(field_box_sdf(u - s_c, s_half, s_half.x), upx) * f_slider);
        let bottom = s_c.y + s_half.y;
        let f_c = vec2<f32>(s_c.x, bottom - 0.5 * fill_h);
        let fd = field_box_sdf(u - f_c, vec2<f32>(s_half.x, 0.5 * fill_h), s_half.x);
        col = mix(col, fill_col, field_cover(fd, upx) * f_slider);
        let thumb_c = vec2<f32>(s_c.x, bottom - fill_h + s_half.x);
        col = mix(col, knob, field_cover(length(u - thumb_c) - 0.036, upx) * f_slider * f_switch);
    }

    let w_c = vec2<f32>(0.30, 0.235);
    let w_half = vec2<f32>(0.17, 0.095);
    col = mix(col, sw_track, (1.0 - f_switch) * 0.057);
    col = mix(col, knob, (1.0 - f_switch) * 0.0154);
    if (f_switch > 0.0) {
        col = mix(col, sw_track, field_cover(field_box_sdf(u - w_c, w_half, w_half.y), upx) * f_switch);
        let k_c = vec2<f32>(w_c.x - 0.075 + 0.15 * sw, w_c.y);
        col = mix(col, knob, field_cover(length(u - k_c) - 0.07, upx) * f_switch);
    }

    let n_digits = (counts >> 8u) & 0xffu;
    col = mix(col, digit_col, (1.0 - f_digits) * 0.035);
    if (f_digits > 0.0 && n_digits >= 10u) {
        let size = 0.30;
        let base = vec2<f32>(0.125, 0.865);
        let adv = time_uv.w;
        let em = vec2<f32>((u.x - base.x) / size, (base.y - u.y) / size);
        let em_px = upx / size;
        if (em.x > -em_px && em.x < 3.0 * adv + em_px && em.y > -0.3 && em.y < 1.1) {
            let number = u32(round(value * 999.0));
            let slot = min(u32(max(em.x, 0.0) / adv), 2u);
            var digit = number % 10u;
            if (slot == 0u) {
                digit = number / 100u;
            } else if (slot == 1u) {
                digit = (number / 10u) % 10u;
            }
            let gi = field_id + 1u + n_waves + digit;
            let gb = insts[gi].radii;
            let g_adv = insts[gi].border.x;
            let gp = vec2<f32>(em.x - f32(slot) * adv - 0.5 * (adv - g_adv), em.y);
            if (gp.x > gb.x - em_px && gp.x < gb.z + em_px && gp.y > gb.y - em_px && gp.y < gb.w + em_px) {
                let g_cov = eval_windfoil_coverage(insts[gi].aux.x, insts[gi].aux.y, gb.y, gb.w, gp, em_px);
                col = mix(col, digit_col, g_cov * f_digits);
            }
        }
    }

    if (f_edge > 0.0) {
        let ring = field_cover(card_d, px) - field_cover(card_d + 0.012, px);
        col = mix(col, tile + 0.07, max(ring, 0.0) * f_edge);
    }

    return vec4<f32>(col * cov, cov);
}

fn eval_card_field(field_id: u32, p: vec2<f32>) -> vec4<f32> {
    let inst = insts[field_id];
    let pitch = max(inst.radii.z, 1e-3);
    // A pixel is `px` cells wide: it lies across at most two cells on each axis.
    let px = min(1.0 / (pitch * max(g.scale_factor, 0.25)), 1.0);
    let pc = (p - inst.rect.xy) / pitch + inst.radii.xy;
    let lo = floor(pc - 0.5 * px);
    let hi = floor(pc + 0.5 * px);
    let origin = vec2<i32>(bitcast<i32>(inst.aux.x), bitcast<i32>(inst.aux.y));
    var acc = vec4<f32>(0.0);
    for (var j: i32 = 0; j < 2; j = j + 1) {
        if (j == 1 && hi.y == lo.y) { break; }
        for (var i: i32 = 0; i < 2; i = i + 1) {
            if (i == 1 && hi.x == lo.x) { break; }
            let c = lo + vec2<f32>(f32(i), f32(j));
            acc = acc + field_card(field_id, inst.uv, inst.aux.w, vec2<i32>(c), origin, pc - c, px);
        }
    }
    return acc * inst.fill.a;
}

// The premultiplied colour of the instance at p, before its clip.
fn shade(inst: Instance, inst_id: u32, p: vec2<f32>) -> vec4<f32> {
    let kind = inst.params.y;
    let border_w = bitcast<f32>(inst.params.x);
    let sigma = bitcast<f32>(inst.params.z);
    let half_sz = inst.rect.zw * 0.5;
    let center = inst.rect.xy + half_sz;

    if (kind == KIND_RECT) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        if (border_w > 0.0 && inst.border.a > 0.0) {
            let inner = clamp(0.5 - (d + border_w) * g.scale_factor, 0.0, 1.0);
            let ring = max(0.0, cov - inner);
            return inst.fill * inner + inst.border * ring;
        }
        return inst.fill * cov;
    } else if (kind == KIND_GRADIENT) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let t = clamp((p.y - inst.rect.y) / max(inst.rect.w, 1e-4), 0.0, 1.0);
        return mix(inst.fill, inst.border, t) * cov;
    } else if (kind == KIND_SHADOW) {
        return inst.fill * box_shadow(p, inst.uv.xy, inst.uv.zw, sigma, inst.radii);
    } else if (kind == KIND_INSET_SHADOW) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let inside = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        return inst.fill * (inside * (1.0 - box_shadow(p, inst.uv.xy, inst.uv.zw, sigma, inst.radii)));
    } else if (kind == KIND_DASHED) {
        let lp = p - center;
        let d = rounded_box_sdf(lp, half_sz, inst.radii);
        let outer = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let inner = clamp(0.5 - (d + border_w) * g.scale_factor, 0.0, 1.0);
        let ring = max(0.0, outer - inner);
        let dist_h = abs(half_sz.y - abs(lp.y));
        let dist_v = abs(half_sz.x - abs(lp.x));
        var arc: f32;
        if (dist_h <= dist_v) {
            if (lp.y < 0.0) {
                arc = lp.x + half_sz.x;
            } else {
                arc = (half_sz.x - lp.x) + inst.rect.z + inst.rect.w;
            }
        } else {
            if (lp.x >= 0.0) {
                arc = (lp.y + half_sz.y) + inst.rect.z;
            } else {
                arc = (half_sz.y - lp.y) + inst.rect.z * 2.0 + inst.rect.w;
            }
        }
        let dash = max(sigma, 1.0);
        let gap = max(inst.uv.x, 1.0);
        let period = dash + gap;
        let phase = arc - floor(arc / period) * period;
        let dash_cov = min(clamp(phase * g.scale_factor, 0.0, 1.0), clamp((dash - phase) * g.scale_factor, 0.0, 1.0));
        return inst.fill * (ring * dash_cov);
    } else if (kind == KIND_SEGMENT) {
        let pa = p - inst.uv.xy;
        let ba = inst.uv.zw - inst.uv.xy;
        let h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
        let d = length(pa - ba * h) - border_w;
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        return inst.fill * cov;
    } else if (kind == KIND_ARC) {
        let d = arc_sdf(p - center, inst.uv.x, inst.uv.y, inst.uv.z, border_w);
        return inst.fill * clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
    } else if (kind == KIND_IMAGE) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let t = (p - inst.rect.xy) / max(inst.rect.zw, vec2<f32>(1e-5));
        let uv = mix(inst.uv.xy, inst.uv.zw, t);
        let img_w = inst.aux.y & 0xFFFFu;
        let img_h = (inst.aux.y >> 16u) & 0xFFFFu;
        let tex = sample_image_bilinear(inst.aux.x, img_w, img_h, uv);
        // ImageStore pixels are already premultiplied, like the colours the pipeline blends.
        return tex * inst.fill * cov;
    } else if (kind == KIND_BACKDROP_BLUR) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let frost = clamp(sigma * 0.012, 0.0, 0.14) * cov;
        return vec4<f32>(vec3<f32>(0.85, 0.90, 1.0) * frost, frost);
    } else if (kind == KIND_CARD_FIELD) {
        return eval_card_field(inst_id, p);
    } else if (kind == KIND_GLYPH) {
        let t = (p - inst.rect.xy) / max(inst.rect.zw, vec2<f32>(1e-5));
        let em_pt = vec2<f32>(mix(inst.uv.x, inst.uv.z, t.x), mix(inst.uv.w, inst.uv.y, t.y));
        let cov = eval_windfoil_coverage(
            inst.aux.x,
            inst.aux.y,
            inst.border.x,
            inst.border.y,
            em_pt,
            sigma / max(g.scale_factor, 0.25),
        );
        return inst.fill * cov;
    }
    return vec4<f32>(0.0);
}

// Coverage of the instance's clip at p: 1 inside a square clip, and the rounded-box SDF of
// the clip rect with the corner radii packed in aux.z (see ui_core/scene.hirsel) otherwise.
fn clip_coverage(inst: Instance, p: vec2<f32>) -> f32 {
    let flags = inst.aux.z;
    if ((flags & 0xFFFFFFF0u) == 0u) { return 1.0; }
    let radii = vec4<f32>(
        f32((flags >> 4u) & 127u),
        f32((flags >> 11u) & 127u),
        f32((flags >> 18u) & 127u),
        f32((flags >> 25u) & 127u),
    ) * 0.5;
    let half_sz = (inst.clip.zw - inst.clip.xy) * 0.5;
    let d = rounded_box_sdf(p - inst.clip.xy - half_sz, half_sz, radii);
    return clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let inst = insts[in.inst_id];
    let p = in.local_pos;
    if (p.x < inst.clip.x || p.y < inst.clip.y || p.x > inst.clip.z || p.y > inst.clip.w) {
        discard;
    }
    if (g.opaque_pass != 0u) {
        return inst.fill;
    }
    let kind = inst.params.y;
    if (kind == KIND_LAYER || kind == KIND_LAYER_END || kind == KIND_FIELD_DATA) {
        discard;
    }
    return shade(inst, in.inst_id, p) * clip_coverage(inst, p);
}
