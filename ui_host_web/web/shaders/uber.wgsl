// WebGPU (WGSL) uber-quad vertex + fragment shader matching ui_core/scene.hirsel
// (128 B Instance = 32 x u32) and ui_text/outline.hirsel (Windfoil Rgba32Uint bands).

const KIND_RECT: u32          = 0u;
const KIND_SHADOW: u32        = 1u;
const KIND_GLYPH: u32         = 2u;
const KIND_INSET_SHADOW: u32  = 3u;
const KIND_GRADIENT: u32      = 4u;
const KIND_SEGMENT: u32       = 5u;
const KIND_TRIANGLE: u32      = 6u;
const KIND_IMAGE: u32         = 7u;
const KIND_LAYER: u32         = 8u;
const KIND_LAYER_END: u32     = 9u;
const KIND_DASHED: u32        = 10u;
const KIND_BACKDROP_BLUR: u32 = 11u;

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

fn approx_erf(x: f32) -> f32 {
    let s = sign(x);
    let ax = abs(x);
    let t = 1.0 / (1.0 + 0.3275911 * ax);
    let y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-ax * ax);
    return s * y;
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
        let inv_s = 1.0 / (max(sigma, 0.5) * 1.41421356);
        let gx = 0.5 * (approx_erf((inst.uv.z - p.x) * inv_s) - approx_erf((inst.uv.x - p.x) * inv_s));
        let gy = 0.5 * (approx_erf((inst.uv.w - p.y) * inv_s) - approx_erf((inst.uv.y - p.y) * inv_s));
        return inst.fill * clamp(gx * gy, 0.0, 1.0);
    } else if (kind == KIND_INSET_SHADOW) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let inside = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let inv_s = 1.0 / (max(sigma, 0.5) * 1.41421356);
        let gx = 0.5 * (approx_erf((inst.uv.z - p.x) * inv_s) - approx_erf((inst.uv.x - p.x) * inv_s));
        let gy = 0.5 * (approx_erf((inst.uv.w - p.y) * inv_s) - approx_erf((inst.uv.y - p.y) * inv_s));
        return inst.fill * (inside * (1.0 - clamp(gx * gy, 0.0, 1.0)));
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
    } else if (kind == KIND_IMAGE) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let t = (p - inst.rect.xy) / max(inst.rect.zw, vec2<f32>(1e-5));
        let uv = mix(inst.uv.xy, inst.uv.zw, t);
        let img_w = inst.aux.y & 0xFFFFu;
        let img_h = (inst.aux.y >> 16u) & 0xFFFFu;
        let tex = sample_image_bilinear(inst.aux.x, img_w, img_h, uv);
        let premul = vec4<f32>(tex.rgb * tex.a, tex.a);
        return premul * inst.fill * cov;
    } else if (kind == KIND_BACKDROP_BLUR) {
        let d = rounded_box_sdf(p - center, half_sz, inst.radii);
        let cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        let frost = clamp(sigma * 0.012, 0.0, 0.14) * cov;
        return vec4<f32>(vec3<f32>(0.85, 0.90, 1.0) * frost, frost);
    } else if (kind == KIND_LAYER || kind == KIND_LAYER_END) {
        discard;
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
