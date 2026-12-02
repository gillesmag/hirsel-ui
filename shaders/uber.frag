#version 450
// Vulkan 1.3 fragment shader matching ui_core/scene.hirsel and ui_text/outline.hirsel.
// Shared identically by Linux (libvulkan.so.1) and Fuchsia (libvulkan.so) hosts!

const uint KIND_RECT         = 0u;
const uint KIND_SHADOW       = 1u;
const uint KIND_GLYPH        = 2u;
const uint KIND_INSET_SHADOW = 3u;
const uint KIND_GRADIENT     = 4u;
const uint KIND_SEGMENT      = 5u;
const uint KIND_DASHED       = 10u;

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
            out_color = inst.fill * inner + inst.border * ring;
            return;
        }
        out_color = inst.fill * cov;
        return;
    } else if (kind == KIND_GRADIENT) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        float t = clamp((p.y - inst.rect.y) / max(inst.rect.w, 1e-4), 0.0, 1.0);
        out_color = mix(inst.fill, inst.border, t) * cov;
        return;
    } else if (kind == KIND_SHADOW) {
        float inv_s = 1.0 / (max(sigma, 0.5) * 1.41421356);
        float gx = 0.5 * (approx_erf((inst.uv.z - p.x) * inv_s) - approx_erf((inst.uv.x - p.x) * inv_s));
        float gy = 0.5 * (approx_erf((inst.uv.w - p.y) * inv_s) - approx_erf((inst.uv.y - p.y) * inv_s));
        out_color = inst.fill * clamp(gx * gy, 0.0, 1.0);
        return;
    } else if (kind == KIND_INSET_SHADOW) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float inside = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        float inv_s = 1.0 / (max(sigma, 0.5) * 1.41421356);
        float gx = 0.5 * (approx_erf((inst.uv.z - p.x) * inv_s) - approx_erf((inst.uv.x - p.x) * inv_s));
        float gy = 0.5 * (approx_erf((inst.uv.w - p.y) * inv_s) - approx_erf((inst.uv.y - p.y) * inv_s));
        out_color = inst.fill * (inside * (1.0 - clamp(gx * gy, 0.0, 1.0)));
        return;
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
        out_color = inst.fill * (ring * dash_cov);
        return;
    } else if (kind == KIND_SEGMENT) {
        vec2 pa = p - inst.uv.xy;
        vec2 ba = inst.uv.zw - inst.uv.xy;
        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
        float d = length(pa - ba * h) - border_w;
        float cov = clamp(0.5 - d * g.scale_factor, 0.0, 1.0);
        out_color = inst.fill * cov;
        return;
    } else if (kind == KIND_GLYPH) {
        vec2 t = (p - inst.rect.xy) / max(inst.rect.zw, vec2(1e-5));
        vec2 em_pt = vec2(mix(inst.uv.x, inst.uv.z, t.x), mix(inst.uv.w, inst.uv.y, t.y));
        float cov = eval_windfoil_coverage(
            inst.aux.x, inst.aux.y, inst.border.x, inst.border.y, em_pt, sigma / max(g.scale_factor, 0.25)
        );
        out_color = inst.fill * cov;
        return;
    }
    out_color = vec4(0.0);
}
