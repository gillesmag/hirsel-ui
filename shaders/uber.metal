// Canonical Metal shader matching ui_core/scene.hirsel (128 B Instance, 32 x u32)
// and ui_text/outline.hirsel (Windfoil Rgba32Uint banded outline store).
// Compiled offline via `xcrun metal` -> `.metallib` for zero cold-start shader compilation.

#include <metal_stdlib>
using namespace metal;

constant uint KIND_RECT         = 0u;
constant uint KIND_SHADOW       = 1u;
constant uint KIND_GLYPH        = 2u;
constant uint KIND_INSET_SHADOW = 3u;
constant uint KIND_GRADIENT     = 4u;
constant uint KIND_SEGMENT       = 5u;
constant uint KIND_BACKDROP_BLUR = 11u; // ui_core.scene.KIND_BACKDROP_BLUR
constant uint KIND_IMAGE         = 7u;
constant uint KIND_LAYER         = 8u;
constant uint KIND_LAYER_END     = 9u;
constant uint KIND_DASHED        = 10u;
constant uint FLAG_OPAQUE       = 1u;

struct Globals {
    float2 viewport_size;
    float  scale_factor;
    float  depth_scale;
};

// Exact 128-byte (8 x vec4) ABI matching ui_core/scene.hirsel
struct Instance {
    float4 rect;
    float4 radii;
    float4 fill;
    float4 border;
    uint4  params; // [as_type<uint>(border_w), kind, as_type<uint>(sigma), order]
    float4 uv;
    float4 clip;
    uint4  aux;    // [band_base, band_count, flags, node_id]
};

struct VertexOut {
    float4 position [[position]];
    float2 local_pos;
    uint   inst_id [[flat]];
};

static float rounded_box_sdf(float2 p, float2 half_sz, float4 radii) {
    float raw_r = (p.x < 0.0f) ? ((p.y < 0.0f) ? radii.x : radii.w)
                               : ((p.y < 0.0f) ? radii.y : radii.z);
    bool squircle = raw_r < 0.0f;
    float r = min(abs(raw_r), min(half_sz.x, half_sz.y));
    float2 q = abs(p) - half_sz + r;
    float2 o = max(q, float2(0.0f));
    float outside = (squircle && r > 0.0f)
        ? pow(o.x * o.x * o.x + o.y * o.y * o.y, 1.0f / 3.0f)
        : length(o);
    float inside = min(max(q.x, q.y), 0.0f);
    return outside + inside - r;
}

static float approx_erf(float x) {
    float s = sign(x);
    float ax = abs(x);
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * exp(-ax * ax);
    return s * y;
}

static float eval_windfoil_coverage(
    device const uint4* outlines,
    uint band_base,
    uint band_count,
    float y_min,
    float y_max,
    float2 em_pt,
    float em_per_px
) {
    if (band_count == 0u || em_per_px <= 0.0f) return 0.0f;
    float y_span = y_max - y_min;
    if (y_span <= 1e-6f) return 0.0f;
    float inv_px = 1.0f / em_per_px;
    float total = 0.0f;

    for (int s = 0; s < 4; ++s) {
        float sy = em_pt.y + ((float(s) + 0.5f) * 0.25f - 0.5f) * em_per_px;
        if (sy < y_min || sy > y_max) continue;
        float norm = clamp((sy - y_min) / y_span, 0.0f, 0.9999f);
        uint b_idx = min(uint(floor(norm * float(band_count))), band_count - 1u);
        uint4 hdr = outlines[band_base + b_idx];
        uint curve_start = hdr.x;
        uint curve_count = hdr.y;

        float winding = 0.0f;
        for (uint ci = 0u; ci < curve_count; ++ci) {
            uint4 t0 = outlines[curve_start + ci * 2u];
            uint4 t1 = outlines[curve_start + ci * 2u + 1u];
            float2 p0 = float2(as_type<float>(t0.x), as_type<float>(t0.y));
            float2 p1 = float2(as_type<float>(t0.z), as_type<float>(t0.w));
            float2 p2 = float2(as_type<float>(t1.x), as_type<float>(t1.y));
            float y_lo = min(p0.y, p2.y);
            float y_hi = max(p0.y, p2.y);
            if (sy < y_lo || sy >= y_hi) continue;

            float a = p0.y - 2.0f * p1.y + p2.y;
            float b = p1.y - p0.y;
            float c = p0.y - sy;
            float t = 0.0f;
            if (abs(a) < 1e-6f) {
                if (abs(b) < 1e-7f) continue;
                t = clamp(-c / (2.0f * b), 0.0f, 1.0f);
            } else {
                float disc = max(b * b - a * c, 0.0f);
                float sr = sqrt(disc);
                float t1v = (-b + sr) / a;
                float t2v = (-b - sr) / a;
                t = (t1v >= -1e-4f && t1v <= 1.0001f) ? clamp(t1v, 0.0f, 1.0f) : clamp(t2v, 0.0f, 1.0f);
            }
            float u = 1.0f - t;
            float ix = u * u * p0.x + 2.0f * u * t * p1.x + t * t * p2.x;
            float cov = clamp((ix - em_pt.x) * inv_px + 0.5f, 0.0f, 1.0f);
            winding += (p0.y < p2.y) ? cov : -cov;
        }
        total += clamp(abs(winding), 0.0f, 1.0f);
    }
    return clamp(total * 0.25f, 0.0f, 1.0f);
}

// Early-Z opaque pre-pass vertex shader (GPUI pattern; culls non-opaque instances).
vertex VertexOut vs_opaque(
    uint vid [[vertex_id]],
    uint iid [[instance_id]],
    constant Globals& g [[buffer(0)]],
    device const Instance* insts [[buffer(1)]]
) {
    VertexOut out;
    Instance inst = insts[iid];
    if ((inst.aux.z & FLAG_OPAQUE) == 0u) {
        out.position = float4(-2.0f, -2.0f, 0.0f, 1.0f);
        out.local_pos = float2(0.0f);
        out.inst_id = iid;
        return out;
    }
    float2 corner = float2(float(vid & 1u), float((vid >> 1u) & 1u));
    float2 pos = inst.rect.xy + corner * inst.rect.zw;
    float2 ndc = (pos / g.viewport_size) * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    // Strict painter's order: overlapping opaque rects of one draw order must not share a depth.
    float z = 1.0f - float(iid + 1u) * g.depth_scale;
    out.position = float4(ndc, z, 1.0f);
    out.local_pos = pos;
    out.inst_id = iid;
    return out;
}

fragment float4 fs_opaque(
    VertexOut in [[stage_in]],
    device const Instance* insts [[buffer(1)]]
) {
    Instance inst = insts[in.inst_id];
    if (in.local_pos.x < inst.clip.x || in.local_pos.y < inst.clip.y ||
        in.local_pos.x > inst.clip.z || in.local_pos.y > inst.clip.w) {
        discard_fragment();
    }
    return inst.fill;
}

// Main blended pass vertex shader (4-vertex TriangleStrip, zero vertex buffers).
vertex VertexOut vs_main(
    uint vid [[vertex_id]],
    uint iid [[instance_id]],
    constant Globals& g [[buffer(0)]],
    device const Instance* insts [[buffer(1)]]
) {
    VertexOut out;
    Instance inst = insts[iid];
    if ((inst.aux.z & FLAG_OPAQUE) != 0u) {
        out.position = float4(-2.0f, -2.0f, 0.0f, 1.0f);
        out.local_pos = float2(0.0f);
        out.inst_id = iid;
        return out;
    }
    float2 corner = float2(float(vid & 1u), float((vid >> 1u) & 1u));
    float2 pos = inst.rect.xy + corner * inst.rect.zw;
    float2 ndc = (pos / g.viewport_size) * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    // Strict painter's order: overlapping opaque rects of one draw order must not share a depth.
    float z = 1.0f - float(iid + 1u) * g.depth_scale;
    out.position = float4(ndc, z, 1.0f);
    out.local_pos = pos;
    out.inst_id = iid;
    return out;
}

static float4 unpack_rgba8(uint word) {
    return float4(
        float(word & 0xFFu),
        float((word >> 8u) & 0xFFu),
        float((word >> 16u) & 0xFFu),
        float((word >> 24u) & 0xFFu)
    ) * (1.0f / 255.0f);
}

static float4 sample_image_bilinear(device const uint* pixels, uint base, uint w, uint h, float2 uv) {
    if (w == 0u || h == 0u) return float4(0.0f);
    float2 f = clamp(uv * float2(float(w), float(h)) - 0.5f, float2(0.0f), max(float2(0.0f), float2(float(w) - 1.0f, float(h) - 1.0f)));
    uint x0 = min(uint(floor(f.x)), w - 1u);
    uint y0 = min(uint(floor(f.y)), h - 1u);
    uint x1 = min(x0 + 1u, w - 1u);
    uint y1 = min(y0 + 1u, h - 1u);
    float2 t = fract(f);
    float4 c00 = unpack_rgba8(pixels[base + y0 * w + x0]);
    float4 c10 = unpack_rgba8(pixels[base + y0 * w + x1]);
    float4 c01 = unpack_rgba8(pixels[base + y1 * w + x0]);
    float4 c11 = unpack_rgba8(pixels[base + y1 * w + x1]);
    return mix(mix(c00, c10, t.x), mix(c01, c11, t.x), t.y);
}

fragment float4 fs_main(
    VertexOut in [[stage_in]],
    constant Globals& g [[buffer(0)]],
    device const Instance* insts [[buffer(1)]],
    device const uint4* outlines [[buffer(2)]],
    device const uint* image_pixels [[buffer(3)]]
) {
    Instance inst = insts[in.inst_id];
    float2 p = in.local_pos;
    if (p.x < inst.clip.x || p.y < inst.clip.y || p.x > inst.clip.z || p.y > inst.clip.w) {
        discard_fragment();
    }
    uint kind = inst.params.y;
    float border_w = as_type<float>(inst.params.x);
    float sigma = as_type<float>(inst.params.z);
    float2 half_sz = inst.rect.zw * 0.5f;
    float2 center = inst.rect.xy + half_sz;

    if (kind == KIND_RECT) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        if (border_w > 0.0f && inst.border.a > 0.0f) {
            float inner = clamp(0.5f - (d + border_w) * g.scale_factor, 0.0f, 1.0f);
            float ring = max(0.0f, cov - inner);
            return inst.fill * inner + inst.border * ring;
        }
        return inst.fill * cov;
    } else if (kind == KIND_GRADIENT) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        float t = clamp((p.y - inst.rect.y) / max(inst.rect.w, 1e-4f), 0.0f, 1.0f);
        return mix(inst.fill, inst.border, t) * cov;
    } else if (kind == KIND_SHADOW) {
        float inv_s = 1.0f / (max(sigma, 0.5f) * 1.41421356f);
        float gx = 0.5f * (approx_erf((inst.uv.z - p.x) * inv_s) - approx_erf((inst.uv.x - p.x) * inv_s));
        float gy = 0.5f * (approx_erf((inst.uv.w - p.y) * inv_s) - approx_erf((inst.uv.y - p.y) * inv_s));
        return inst.fill * clamp(gx * gy, 0.0f, 1.0f);
    } else if (kind == KIND_INSET_SHADOW) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float inside = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        float inv_s = 1.0f / (max(sigma, 0.5f) * 1.41421356f);
        float gx = 0.5f * (approx_erf((inst.uv.z - p.x) * inv_s) - approx_erf((inst.uv.x - p.x) * inv_s));
        float gy = 0.5f * (approx_erf((inst.uv.w - p.y) * inv_s) - approx_erf((inst.uv.y - p.y) * inv_s));
        return inst.fill * (inside * (1.0f - clamp(gx * gy, 0.0f, 1.0f)));
    } else if (kind == KIND_DASHED) {
        float2 lp = p - center;
        float d = rounded_box_sdf(lp, half_sz, inst.radii);
        float outer = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        float inner = clamp(0.5f - (d + border_w) * g.scale_factor, 0.0f, 1.0f);
        float ring = max(0.0f, outer - inner);
        float dist_h = abs(half_sz.y - abs(lp.y));
        float dist_v = abs(half_sz.x - abs(lp.x));
        float arc = (dist_h <= dist_v)
            ? ((lp.y < 0.0f) ? (lp.x + half_sz.x) : ((half_sz.x - lp.x) + inst.rect.z + inst.rect.w))
            : ((lp.x >= 0.0f) ? ((lp.y + half_sz.y) + inst.rect.z) : ((half_sz.y - lp.y) + inst.rect.z * 2.0f + inst.rect.w));
        float dash = max(sigma, 1.0f);
        float gap = max(inst.uv.x, 1.0f);
        float period = dash + gap;
        float phase = arc - floor(arc / period) * period;
        float dash_cov = min(clamp(phase * g.scale_factor, 0.0f, 1.0f), clamp((dash - phase) * g.scale_factor, 0.0f, 1.0f));
        return inst.fill * (ring * dash_cov);
    } else if (kind == KIND_SEGMENT) {
        float2 pa = p - inst.uv.xy;
        float2 ba = inst.uv.zw - inst.uv.xy;
        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6f), 0.0f, 1.0f);
        float d = length(pa - ba * h) - border_w;
        float cov = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        return inst.fill * cov;
    } else if (kind == KIND_IMAGE) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        float2 t = (p - inst.rect.xy) / max(inst.rect.zw, float2(1e-5f));
        float2 uv = mix(inst.uv.xy, inst.uv.zw, t);
        uint img_w = inst.aux.y & 0xFFFFu;
        uint img_h = (inst.aux.y >> 16u) & 0xFFFFu;
        float4 tex = sample_image_bilinear(image_pixels, inst.aux.x, img_w, img_h, uv);
        // ImageStore pixels are straight alpha; the pipeline blends premultiplied colour.
        return float4(tex.rgb * tex.a, tex.a) * inst.fill * cov;
    } else if (kind == KIND_BACKDROP_BLUR) {
        // Drawn by the host's post passes (vs_post / fs_post), never as an uber quad.
        discard_fragment();
    } else if (kind == KIND_LAYER || kind == KIND_LAYER_END) {
        discard_fragment();
    } else if (kind == KIND_GLYPH) {
        float2 t = (p - inst.rect.xy) / max(inst.rect.zw, float2(1e-5f));
        float2 em_pt = float2(mix(inst.uv.x, inst.uv.z, t.x), mix(inst.uv.w, inst.uv.y, t.y));
        float cov = eval_windfoil_coverage(
            outlines, inst.aux.x, inst.aux.y, inst.border.x, inst.border.y, em_pt, sigma / max(g.scale_factor, 0.25f)
        );
        return inst.fill * cov;
    }
    return float4(0.0f);
}

// ============================================================================
// Multi-pass BackdropBlur & KIND_LAYER compositing shaders (parity with post.{vert,frag})
// ============================================================================

struct PostParams {
    float4 rect;
    float4 radii;
    float2 viewport_sz;
    float  scale_factor;
    float  sigma;
    uint   mode;
    uint   _pad0;
    uint   _pad1;
    uint   _pad2;
};

struct PostVertexOut {
    float4 position [[position]];
    float2 uv;
};

vertex PostVertexOut vs_post(uint vid [[vertex_id]]) {
    PostVertexOut out;
    float2 uv = float2(float((vid << 1u) & 2u), float(vid & 2u));
    out.uv = uv;
    out.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    return out;
}

fragment float4 fs_post(
    PostVertexOut in [[stage_in]],
    constant PostParams& p [[buffer(0)]],
    texture2d<float> src_tex [[texture(0)]],
    sampler src_samp [[sampler(0)]]
) {
    if (p.mode == 2u) {
        float4 layer = src_tex.sample(src_samp, in.uv);
        return layer * clamp(p.sigma, 0.0f, 1.0f);
    }

    float2 tex_sz = float2(float(src_tex.get_width()), float(src_tex.get_height()));
    float2 inv_tex = 1.0f / max(tex_sz, float2(1.0f));
    int rad = clamp(int(round(p.sigma * max(p.scale_factor, 0.25f))), 1, 16);

    if (p.mode == 0u) {
        float3 acc = float3(0.0f);
        float wsum = 0.0f;
        for (int i = -rad; i <= rad; ++i) {
            float2 suv = clamp(in.uv + float2(float(i) * inv_tex.x, 0.0f), float2(0.0f), float2(1.0f));
            acc += src_tex.sample(src_samp, suv).rgb;
            wsum += 1.0f;
        }
        return float4(acc / max(wsum, 1.0f), 1.0f);
    }

    float2 logical_pos = in.uv * p.viewport_sz;
    float2 half_sz = p.rect.zw * 0.5f;
    float2 center = p.rect.xy + half_sz;
    float d = rounded_box_sdf(logical_pos - center, half_sz, p.radii);
    float cov = clamp(0.5f - d * max(p.scale_factor, 0.25f), 0.0f, 1.0f);
    if (cov <= 1e-4f) {
        discard_fragment();
    }
    float3 acc = float3(0.0f);
    float wsum = 0.0f;
    for (int i = -rad; i <= rad; ++i) {
        float2 suv = clamp(in.uv + float2(0.0f, float(i) * inv_tex.y), float2(0.0f), float2(1.0f));
        acc += src_tex.sample(src_samp, suv).rgb;
        wsum += 1.0f;
    }
    float3 blurred = acc / max(wsum, 1.0f);
    return float4(blurred * cov, cov);
}
