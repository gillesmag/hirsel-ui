#version 450
// Vulkan 1.3 fragment shader matching ui_core/scene.hirsel and ui_text/outline.hirsel.
// Shared identically by Linux (libvulkan.so.1) and Fuchsia (libvulkan.so) hosts!

const uint KIND_RECT         = 0u;
const uint KIND_SHADOW       = 1u;
const uint KIND_GLYPH        = 2u;
const uint KIND_INSET_SHADOW = 3u;
const uint KIND_GRADIENT     = 4u;
const uint KIND_SEGMENT      = 5u;
const uint KIND_TRIANGLE     = 6u;
const uint KIND_IMAGE        = 7u;
const uint KIND_LAYER        = 8u;
const uint KIND_LAYER_END    = 9u;
const uint KIND_DASHED       = 10u;
const uint KIND_BACKDROP_BLUR = 11u;
const uint KIND_ARC          = 14u;

layout(push_constant) uniform Globals {
    vec2  viewport_size;
    float scale_factor;
    float depth_scale;
    uint  opaque_pass;
} g;

struct Instance {
    vec4  rect;
    vec4  radii;
    vec4  fill;
    vec4  border;
    uvec4 params;
    vec4  uv;
    vec4  clip;
    uvec4 aux;
};

layout(std430, set = 0, binding = 0) readonly buffer Instances {
    Instance insts[];
};

layout(std430, set = 0, binding = 1) readonly buffer Outlines {
    uvec4 outlines[];
};

layout(std430, set = 0, binding = 2) readonly buffer Images {
    uint image_pixels[];
};

layout(location = 0) in vec2 v_local_pos;
layout(location = 1) flat in uint v_inst_id;
layout(location = 0) out vec4 out_color;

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

// Signed distance to a round-capped arc of radius `ra` around the origin, `hw` half thick,
// from `from` through `sweep` turns clockwise from 12 o'clock on a y-down screen.
float arc_sdf(vec2 lp, float ra, float from, float sweep, float hw) {
    if (sweep >= 1.0) return abs(length(lp) - ra) - hw;
    float mid = (from + sweep * 0.5) * 6.2831853;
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
        uvec4 hdr = outlines[band_base + b_idx];
        uint curve_start = hdr.x;
        uint curve_count = hdr.y;

        float winding = 0.0;
        for (uint ci = 0u; ci < curve_count; ++ci) {
            uvec4 t0 = outlines[curve_start + ci * 2u];
            uvec4 t1 = outlines[curve_start + ci * 2u + 1u];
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
    vec4 c00 = unpack_rgba8(image_pixels[base + y0 * w + x0]);
    vec4 c10 = unpack_rgba8(image_pixels[base + y0 * w + x1]);
    vec4 c01 = unpack_rgba8(image_pixels[base + y1 * w + x0]);
    vec4 c11 = unpack_rgba8(image_pixels[base + y1 * w + x1]);
    return mix(mix(c00, c10, t.x), mix(c01, c11, t.x), t.y);
}

// The premultiplied colour of the instance at p, before its clip.
vec4 shade(Instance inst, vec2 p) {
    uint kind = inst.params.y;
    float border_w = uintBitsToFloat(inst.params.x);
    float sigma = uintBitsToFloat(inst.params.z);
    vec2 half_sz = inst.rect.zw * 0.5;
    vec2 center = inst.rect.xy + half_sz;

    if (kind == KIND_RECT) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        if (border_w > 0.0 && inst.border.a > 0.0) {
            float inner = clamp(0.5 - (d + border_w) * g.scale_factor, 0.0, 1.0);
            float ring = max(0.0, cov - inner);
            return inst.fill * inner + inst.border * ring;
        }
        return inst.fill * cov;
    } else if (kind == KIND_GRADIENT) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        float t = clamp((p.y - inst.rect.y) / max(inst.rect.w, 1e-4), 0.0, 1.0);
        return mix(inst.fill, inst.border, t) * cov;
    } else if (kind == KIND_SHADOW) {
        return inst.fill * box_shadow(p, inst.uv.xy, inst.uv.zw, sigma, inst.radii);
    } else if (kind == KIND_INSET_SHADOW) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float inside = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        return inst.fill * (inside * (1.0 - box_shadow(p, inst.uv.xy, inst.uv.zw, sigma, inst.radii)));
    } else if (kind == KIND_DASHED) {
        vec2 lp = p - center;
        float d = rounded_box_sdf(lp, half_sz, inst.radii);
        float outer = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        float inner = clamp(0.5 - (d + border_w) * g.scale_factor, 0.0, 1.0);
        float ring = max(0.0, outer - inner);
        float dist_h = abs(half_sz.y - abs(lp.y));
        float dist_v = abs(half_sz.x - abs(lp.x));
        float arc = (dist_h <= dist_v)
            ? ((lp.y < 0.0) ? (lp.x + half_sz.x) : ((half_sz.x - lp.x) + inst.rect.z + inst.rect.w))
            : ((lp.x >= 0.0) ? ((lp.y + half_sz.y) + inst.rect.z) : ((half_sz.y - lp.y) + inst.rect.z * 2.0 + inst.rect.w));
        float dash = max(sigma, 1.0);
        float gap = max(inst.uv.x, 1.0);
        float period = dash + gap;
        float phase = arc - floor(arc / period) * period;
        float dash_cov = min(clamp(phase * g.scale_factor, 0.0, 1.0), clamp((dash - phase) * g.scale_factor, 0.0, 1.0));
        return inst.fill * (ring * dash_cov);
    } else if (kind == KIND_SEGMENT) {
        vec2 pa = p - inst.uv.xy;
        vec2 ba = inst.uv.zw - inst.uv.xy;
        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
        float d = length(pa - ba * h) - border_w;
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        return inst.fill * cov;
    } else if (kind == KIND_ARC) {
        float d = arc_sdf(p - center, inst.uv.x, inst.uv.y, inst.uv.z, border_w);
        return inst.fill * clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
    } else if (kind == KIND_IMAGE) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        vec2 t = (p - inst.rect.xy) / max(inst.rect.zw, vec2(1e-5));
        vec2 uv = mix(inst.uv.xy, inst.uv.zw, t);
        uint img_w = inst.aux.y & 0xFFFFu;
        uint img_h = (inst.aux.y >> 16u) & 0xFFFFu;
        vec4 tex = sample_image_bilinear(inst.aux.x, img_w, img_h, uv);
        // ImageStore pixels are already premultiplied, like the colours the pipeline blends.
        return tex * inst.fill * cov;
    } else if (kind == KIND_BACKDROP_BLUR) {
        // Frosted-glass single-pass fallback tint (multi-pass render targets handle full Gaussian blur).
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        float frost = clamp(sigma * 0.012, 0.0, 0.14) * cov;
        return vec4(vec3(0.85, 0.90, 1.0) * frost, frost);
    } else if (kind == KIND_GLYPH) {
        vec2 t = (p - inst.rect.xy) / max(inst.rect.zw, vec2(1e-5));
        vec2 em_pt = vec2(mix(inst.uv.x, inst.uv.z, t.x), mix(inst.uv.w, inst.uv.y, t.y));
        float cov = eval_windfoil_coverage(
            inst.aux.x, inst.aux.y, inst.border.x, inst.border.y, em_pt, sigma / max(g.scale_factor, 0.25)
        );
        return inst.fill * cov;
    }
    return vec4(0.0);
}

// Coverage of the instance's clip at p: 1 inside a square clip, and the rounded-box SDF of
// the clip rect with the corner radii packed in aux.z (see ui_core/scene.hirsel) otherwise.
float clip_coverage(Instance inst, vec2 p) {
    uint flags = inst.aux.z;
    if ((flags & 0xFFFFFFF0u) == 0u) return 1.0;
    vec4 radii = vec4(
        float((flags >> 4u) & 127u),
        float((flags >> 11u) & 127u),
        float((flags >> 18u) & 127u),
        float((flags >> 25u) & 127u)
    ) * 0.5;
    vec2 half_sz = (inst.clip.zw - inst.clip.xy) * 0.5;
    float d = rounded_box_sdf(p - inst.clip.xy - half_sz, half_sz, radii);
    return clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
}

void main() {
    Instance inst = insts[v_inst_id];
    vec2 p = v_local_pos;
    if (p.x < inst.clip.x || p.y < inst.clip.y || p.x > inst.clip.z || p.y > inst.clip.w) {
        discard;
    }
    if (g.opaque_pass != 0u) {
        out_color = inst.fill;
        return;
    }
    uint kind = inst.params.y;
    if (kind == KIND_LAYER || kind == KIND_LAYER_END) {
        discard;
    }
    out_color = shade(inst, p) * clip_coverage(inst, p);
}
