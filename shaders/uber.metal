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
constant uint KIND_CARD_FIELD    = 12u; // ui_core.scene.KIND_CARD_FIELD
constant uint KIND_FIELD_DATA    = 13u; // ui_core.scene.KIND_FIELD_DATA
constant uint KIND_ARC           = 14u; // ui_core.scene.KIND_ARC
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

// Signed distance to a round-capped arc of radius `ra` around the origin, `hw` half thick,
// from `from` through `sweep` turns clockwise from 12 o'clock on a y-down screen.
static float arc_sdf(float2 lp, float ra, float from, float sweep, float hw) {
    if (sweep >= 1.0f) return abs(length(lp) - ra) - hw;
    float mid = (from + sweep * 0.5f) * 6.2831853f;
    float2 dir = float2(sin(mid), -cos(mid));
    float2 q = float2(abs(dir.y * lp.x - dir.x * lp.y), dot(lp, dir));
    float ha = sweep * 3.14159265f;
    float2 sc = float2(sin(ha), cos(ha));
    return ((sc.y * q.x > sc.x * q.y) ? length(q - sc * ra) : abs(length(q) - ra)) - hw;
}

float approx_erf(float x) {
    float s = sign(x);
    float ax = abs(x);
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * exp(-ax * ax);
    return s * y;
}

// The blur (std dev sigma) of the box lo..hi at p, its corners rounded by radii. A square
// box has the exact separable erf integral. A rounded one uses Evan Wallace's approximation:
// the exact blur across x of each row of the rounded box, summed over four Gaussian-weighted
// rows in y. Mirrors box_shadow in ui_test/raster.hirsel.
static float box_shadow(float2 p, float2 lo, float2 hi, float sigma, float4 radii) {
    float s = max(sigma, 0.5f);
    float inv_s = 1.0f / (s * 1.41421356f);
    float2 half_sz = (hi - lo) * 0.5f;
    float2 q = p - (lo + half_sz);
    float raw_r = (q.x < 0.0f) ? ((q.y < 0.0f) ? radii.x : radii.w)
                               : ((q.y < 0.0f) ? radii.y : radii.z);
    float corner = min(abs(raw_r), min(half_sz.x, half_sz.y));
    if (corner <= 0.0f) {
        float gx = 0.5f * (approx_erf((hi.x - p.x) * inv_s) - approx_erf((lo.x - p.x) * inv_s));
        float gy = 0.5f * (approx_erf((hi.y - p.y) * inv_s) - approx_erf((lo.y - p.y) * inv_s));
        return clamp(gx * gy, 0.0f, 1.0f);
    }
    float y0 = clamp(-3.0f * s, q.y - half_sz.y, q.y + half_sz.y);
    float y1 = clamp(3.0f * s, q.y - half_sz.y, q.y + half_sz.y);
    float step_y = (y1 - y0) * 0.25f;
    float norm = step_y / (s * 2.50662827f);
    float y = y0 + step_y * 0.5f;
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i) {
        float delta = min(half_sz.y - corner - abs(q.y - y), 0.0f);
        float curved = half_sz.x - corner + sqrt(max(0.0f, corner * corner - delta * delta));
        float across = 0.5f * (approx_erf((q.x + curved) * inv_s) - approx_erf((q.x - curved) * inv_s));
        sum += across * exp(-(y * y) / (2.0f * s * s)) * norm;
        y += step_y;
    }
    return clamp(sum, 0.0f, 1.0f);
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

// A solid fill can still have partially covered device pixels. Leave
// fractional edges to the blended SDF pass, including text underlines.
static bool opaque_quad(Instance inst, constant Globals& g) {
    if ((inst.aux.z & FLAG_OPAQUE) == 0u) return false;
    float4 edges = float4(inst.rect.xy, inst.rect.xy + inst.rect.zw) * g.scale_factor;
    return all(edges == round(edges));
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
    if (!opaque_quad(inst, g)) {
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
    // Opaque instances were drawn by the pre-pass; field data records are read, never drawn.
    if (opaque_quad(inst, g) || inst.params.y == KIND_FIELD_DATA) {
        out.position = float4(-2.0f, -2.0f, 0.0f, 1.0f);
        out.local_pos = float2(0.0f);
        out.inst_id = iid;
        return out;
    }
    float2 corner = float2(float(vid & 1u), float((vid >> 1u) & 1u));
    float2 pos = inst.rect.xy + corner * inst.rect.zw;
    if (inst.params.y == KIND_RECT) {
        float2 pixels = pos * g.scale_factor;
        pos = mix(floor(pixels), ceil(pixels), corner) / g.scale_factor;
    }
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

// ============================================================================
// KIND_CARD_FIELD: an endless grid of control cards, evaluated per pixel
// ============================================================================
//
// One instance covers its rect with a grid of square cells, one card per cell: a switch, a
// vertical slider and the slider's value as three digits. Nothing is stored per card. A
// card's state is a function of its cell and the time, so any number of cards costs the same
// per pixel, and a card that comes into view is already where it would have been.
//
// The field instance (see ui_core.scene.scene_push_card_field):
//   rect   the area covered, in points
//   radii  [off_x, off_y, pitch, _]: the cell position of rect's top-left corner relative to
//          the origin cell, and the size of a cell in points
//   uv     [ticks_hi, ticks_lo, tick_frac, digit_advance]: the time in quarter seconds as
//          ticks_hi * 4096 + ticks_lo + tick_frac, and the em advance of one digit slot
//   aux    [origin_x, origin_y, 0, n_waves | n_digits << 8]: the origin cell
// It is followed by n_waves + n_digits KIND_FIELD_DATA records:
//   wave   radii [x, y, age_s, speed], fill rgb, border [reach, strength, _, _]; x, y and
//          reach in cells relative to the origin cell, speed in cells per second
//   digit  radii [x_min, y_min, x_max, y_max] in em, border [advance, _, _, _],
//          aux [band_base, band_count, _, _]: the Windfoil outline of '0' + its index

constant float FIELD_TICK_S    = 0.25f;  // one tick of the field's clock, in seconds
constant float FIELD_MARGIN    = 0.07f;  // gap around a card, as a fraction of its cell
constant float FIELD_RADIUS    = 0.11f;  // card corner radius, in cells

static uint field_hash(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

static float field_unit(uint h) {
    return float(h >> 8u) * (1.0f / 16777216.0f);
}

// How far a spring released `t` seconds ago has come towards its target (0 at the start,
// settling on 1, overshooting on the way). `decay` is damping ratio * natural frequency,
// `freq` the damped frequency, `ratio` decay / freq.
static float field_spring(float t, float decay, float freq, float ratio) {
    return 1.0f - exp(-decay * t) * (cos(freq * t) + ratio * sin(freq * t));
}

struct FieldEpoch {
    uint  index;   // which of the card's moves this is
    float since;   // seconds since it began
};

// Each control of each card moves on its own period, a whole number of ticks between n_min
// and n_min + n_span - 1, shifted by its own phase. Kept in integers so the motion stays
// exact however long the field has run.
static FieldEpoch field_epoch(uint ticks, float frac, uint h, uint n_min, uint n_span) {
    uint n = n_min + (h & 0xffffu) % n_span;
    float s = frac + field_unit(field_hash(h ^ 0x68bc21ebu));
    uint whole = uint(s);
    uint i = ticks + (h >> 16u) % n + n + whole;
    FieldEpoch e;
    e.index = i / n;
    e.since = (float(i % n) + (s - float(whole))) * FIELD_TICK_S;
    return e;
}

static float field_box_sdf(float2 p, float2 half_sz, float r) {
    float2 q = abs(p) - half_sz + r;
    return length(max(q, float2(0.0f))) + min(max(q.x, q.y), 0.0f) - r;
}

static float field_cover(float d, float px) {
    return clamp(0.5f - d / px, 0.0f, 1.0f);
}

// Colour and coverage of the card in `cell` at `local` (cell units, the cell is 0..1), for
// a pixel `px` cells wide. Returns premultiplied colour.
static float4 field_card(
    device const Instance* insts,
    device const uint4* outlines,
    uint field_id,
    float4 time_uv,
    uint counts,
    int2 cell,
    int2 origin,
    float2 local,
    float px
) {
    // How much of the pixel the card covers: exact for the straight edges, so a card a few
    // pixels wide keeps its true weight; the round corners take over once they are visible.
    float m = FIELD_MARGIN;
    float hw = 0.5f * px;
    float2 ov = clamp((min(local + hw, float2(1.0f - m)) - max(local - hw, float2(m))) / px, 0.0f, 1.0f);
    float cov = ov.x * ov.y;
    if (cov <= 0.0f) return float4(0.0f);
    float card_d = field_box_sdf(local - 0.5f, float2(0.5f - m), FIELD_RADIUS);
    float2 cq = abs(local - 0.5f) - (0.5f - m) + FIELD_RADIUS;
    if (cq.x > 0.0f && cq.y > 0.0f) {
        float corner_w = 1.0f - smoothstep(0.4f * FIELD_RADIUS, 0.9f * FIELD_RADIUS, px);
        cov = mix(cov, field_cover(card_d, px), corner_w);
        if (cov <= 0.0f) return float4(0.0f);
    }

    uint ticks = uint(time_uv.x) * 4096u + uint(time_uv.y);
    float frac = time_uv.z;
    uint2 gc = uint2(cell + origin);
    uint h = field_hash(gc.x + field_hash(gc.y + 0x9e3779b9u));

    // The slider: every few seconds it springs to a new value.
    uint hs = field_hash(h + 1u);
    FieldEpoch es = field_epoch(ticks, frac, hs, 8u, 13u);
    float v_to = 0.06f + 0.9f * field_unit(field_hash(hs ^ (es.index * 0x9e3779b9u)));
    float v_from = 0.06f + 0.9f * field_unit(field_hash(hs ^ ((es.index - 1u) * 0x9e3779b9u)));
    float value = v_from + (v_to - v_from) * field_spring(es.since, 3.8f, 9.25f, 0.4108f);

    // The switch: every few seconds it may flip, and the knob springs across.
    uint hsw = field_hash(h + 2u);
    FieldEpoch ew = field_epoch(ticks, frac, hsw, 10u, 27u);
    float on_to = float(field_hash(hsw ^ (ew.index * 0x9e3779b9u)) >> 31u);
    float on_from = float(field_hash(hsw ^ ((ew.index - 1u) * 0x9e3779b9u)) >> 31u);
    float sw = on_to;
    if (on_to != on_from) {
        sw = on_from + (on_to - on_from) * field_spring(ew.since, 7.14f, 15.43f, 0.4628f);
    }
    float sw_on = clamp(sw, 0.0f, 1.0f);

    // Waves: a front crosses the field from each wave's origin. Where it passes, the card
    // flashes, takes the wave's colour for a while, and its slider is knocked and rings.
    float glow = 0.0f;
    float stain = 0.0f;
    float3 tint = float3(0.0f);
    float kick = 0.0f;
    uint n_waves = counts & 0xffu;
    float2 centre = float2(cell) + 0.5f;
    for (uint i = 0u; i < n_waves; ++i) {
        uint wi = field_id + 1u + i;
        float4 w = insts[wi].radii;
        float2 lim = insts[wi].border.xy;
        float d = distance(centre, w.xy);
        float since = w.z - d / w.w;
        if (since <= 0.0f || d >= lim.x) continue;
        float fall = 1.0f - (d / lim.x) * (d / lim.x);
        float amp = fall * fall * lim.y * (1.0f - exp(-16.0f * since));
        glow += amp * exp(-2.6f * since);
        float st = amp * exp(-0.45f * since);
        stain += st;
        tint += insts[wi].fill.rgb * st;
        kick += amp * exp(-3.5f * since) * sin(12.0f * since);
    }
    glow = clamp(glow, 0.0f, 1.0f);
    value = clamp(value + 0.22f * kick, 0.0f, 1.0f);

    // Palette.
    const float3 surface = float3(0.110f, 0.118f, 0.180f);
    const float3 raised = float3(0.200f, 0.212f, 0.300f);
    const float3 ink = float3(0.835f, 0.867f, 0.965f);
    const float3 ink_dim = float3(0.470f, 0.498f, 0.620f);
    float3 accent = mix(float3(0.380f, 0.520f, 1.000f), float3(0.300f, 0.760f, 0.900f), 0.6f * field_unit(field_hash(h + 3u)));
    accent = mix(accent, tint / max(stain, 1e-4f), clamp(stain, 0.0f, 1.0f));
    float3 tile = mix(surface, accent, 0.09f + 0.17f * sw_on + 0.5f * glow);
    float3 fill_col = mix(mix(raised, accent, 0.35f), accent, sw_on);
    fill_col = mix(fill_col, float3(1.0f), 0.3f * glow);
    float3 groove = mix(tile, float3(0.035f, 0.039f, 0.070f), 0.55f);
    float3 sw_track = mix(float3(0.275f, 0.290f, 0.380f), accent, sw_on);
    float3 knob = float3(0.965f, 0.970f, 0.985f);
    float3 digit_col = mix(ink_dim, ink, sw_on);

    // Card coordinates: 0..1 across the card. Each control fades into its own average
    // colour as it shrinks below what the pixels can show, so the card's overall colour
    // holds steady from full detail down to a single flat tile.
    float span = 1.0f - 2.0f * m;
    float2 u = (local - m) / span;
    float upx = px / span;
    float card_px = span / px;
    float f_slider = smoothstep(5.0f, 14.0f, card_px);
    float f_switch = smoothstep(16.0f, 40.0f, card_px);
    float f_digits = smoothstep(26.0f, 64.0f, card_px);
    float f_edge = smoothstep(24.0f, 60.0f, card_px);

    float3 col = tile;

    // Slider groove and fill, on the right.
    const float2 s_c = float2(0.80f, 0.50f);
    const float2 s_half = float2(0.065f, 0.39f);
    float fill_h = 0.13f + 0.65f * value;
    float fill_part = fill_h / 0.78f;
    col = mix(col, mix(groove, fill_col, fill_part), (1.0f - f_slider) * 0.098f);
    if (f_slider > 0.0f) {
        col = mix(col, groove, field_cover(field_box_sdf(u - s_c, s_half, s_half.x), upx) * f_slider);
        float bottom = s_c.y + s_half.y;
        float2 f_c = float2(s_c.x, bottom - 0.5f * fill_h);
        float fd = field_box_sdf(u - f_c, float2(s_half.x, 0.5f * fill_h), s_half.x);
        col = mix(col, fill_col, field_cover(fd, upx) * f_slider);
        float2 thumb_c = float2(s_c.x, bottom - fill_h + s_half.x);
        col = mix(col, knob, field_cover(length(u - thumb_c) - 0.036f, upx) * f_slider * f_switch);
    }

    // Switch, top left.
    const float2 w_c = float2(0.30f, 0.235f);
    const float2 w_half = float2(0.17f, 0.095f);
    col = mix(col, sw_track, (1.0f - f_switch) * 0.057f);
    col = mix(col, knob, (1.0f - f_switch) * 0.0154f);
    if (f_switch > 0.0f) {
        col = mix(col, sw_track, field_cover(field_box_sdf(u - w_c, w_half, w_half.y), upx) * f_switch);
        float2 k_c = float2(w_c.x - 0.075f + 0.15f * sw, w_c.y);
        col = mix(col, knob, field_cover(length(u - k_c) - 0.07f, upx) * f_switch);
    }

    // The slider's value, 000 to 999, bottom left.
    uint n_digits = (counts >> 8u) & 0xffu;
    col = mix(col, digit_col, (1.0f - f_digits) * 0.035f);
    if (f_digits > 0.0f && n_digits >= 10u) {
        const float size = 0.30f;        // em size in card units
        const float2 base = float2(0.125f, 0.865f);
        float adv = time_uv.w;
        float2 em = float2((u.x - base.x) / size, (base.y - u.y) / size);
        float em_px = upx / size;
        if (em.x > -em_px && em.x < 3.0f * adv + em_px && em.y > -0.3f && em.y < 1.1f) {
            uint number = uint(round(value * 999.0f));
            uint slot = min(uint(max(em.x, 0.0f) / adv), 2u);
            uint digit = (slot == 0u) ? number / 100u : ((slot == 1u) ? (number / 10u) % 10u : number % 10u);
            uint gi = field_id + 1u + n_waves + digit;
            float4 gb = insts[gi].radii;
            float g_adv = insts[gi].border.x;
            float2 gp = float2(em.x - float(slot) * adv - 0.5f * (adv - g_adv), em.y);
            if (gp.x > gb.x - em_px && gp.x < gb.z + em_px && gp.y > gb.y - em_px && gp.y < gb.w + em_px) {
                float gc_cov = eval_windfoil_coverage(outlines, insts[gi].aux.x, insts[gi].aux.y, gb.y, gb.w, gp, em_px);
                col = mix(col, digit_col, gc_cov * f_digits);
            }
        }
    }

    // A hairline just inside the card's edge.
    if (f_edge > 0.0f) {
        float ring = field_cover(card_d, px) - field_cover(card_d + 0.012f, px);
        col = mix(col, tile + 0.07f, max(ring, 0.0f) * f_edge);
    }

    return float4(col * cov, cov);
}

static float4 eval_card_field(
    Instance inst,
    uint field_id,
    device const Instance* insts,
    device const uint4* outlines,
    float2 p,
    float scale_factor
) {
    float pitch = max(inst.radii.z, 1e-3f);
    // A pixel is `px` cells wide. It can lie across two cells on each axis, never more: the
    // field is not drawn with cells smaller than a pixel.
    float px = min(1.0f / (pitch * max(scale_factor, 0.25f)), 1.0f);
    float2 pc = (p - inst.rect.xy) / pitch + inst.radii.xy;
    float2 lo = floor(pc - 0.5f * px);
    float2 hi = floor(pc + 0.5f * px);
    int2 origin = int2(int(inst.aux.x), int(inst.aux.y));
    float4 acc = float4(0.0f);
    for (int j = 0; j < 2; ++j) {
        if (j == 1 && hi.y == lo.y) break;
        for (int i = 0; i < 2; ++i) {
            if (i == 1 && hi.x == lo.x) break;
            float2 c = lo + float2(float(i), float(j));
            acc += field_card(insts, outlines, field_id, inst.uv, inst.aux.w, int2(c), origin, pc - c, px);
        }
    }
    return acc * inst.fill.a;
}

static float2 image_uv(Instance inst, float2 p) {
    float2 t = (p - inst.rect.xy) / max(inst.rect.zw, float2(1e-5f));
    return mix(inst.uv.xy, inst.uv.zw, t);
}

// The premultiplied colour of the instance at p, before its clip.
static float4 shade(
    Instance inst,
    uint inst_id,
    constant Globals& g,
    device const Instance* insts,
    device const uint4* outlines,
    device const uint* image_pixels,
    float2 p,
    bool has_frame,
    float4 frame
) {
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
        return inst.fill * box_shadow(p, inst.uv.xy, inst.uv.zw, sigma, inst.radii);
    } else if (kind == KIND_INSET_SHADOW) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float inside = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        return inst.fill * (inside * (1.0f - box_shadow(p, inst.uv.xy, inst.uv.zw, sigma, inst.radii)));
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
    } else if (kind == KIND_ARC) {
        float d = arc_sdf(p - center, inst.uv.x, inst.uv.y, inst.uv.z, border_w);
        return inst.fill * clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
    } else if (kind == KIND_IMAGE) {
        float d = rounded_box_sdf(p - center, half_sz, inst.radii);
        float cov = clamp(0.5f - d * g.scale_factor, 0.0f, 1.0f);
        uint img_w = inst.aux.y & 0xFFFFu;
        uint img_h = (inst.aux.y >> 16u) & 0xFFFFu;
        float4 tex = has_frame ? frame : sample_image_bilinear(image_pixels, inst.aux.x, img_w, img_h, image_uv(inst, p));
        // ImageStore pixels are already premultiplied, like the colours the pipeline blends.
        return tex * inst.fill * cov;
    } else if (kind == KIND_CARD_FIELD) {
        return eval_card_field(inst, inst_id, insts, outlines, p, g.scale_factor);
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

// Coverage of the instance's clip at p: 1 inside a square clip, and the rounded-box SDF of
// the clip rect with the corner radii packed in aux.z (see ui_core/scene.hirsel) otherwise.
static float clip_coverage(Instance inst, float2 p, float scale) {
    uint flags = inst.aux.z;
    if ((flags & 0xFFFFFFF0u) == 0u) return 1.0f;
    float4 radii = float4(
        float((flags >> 4u) & 127u),
        float((flags >> 11u) & 127u),
        float((flags >> 18u) & 127u),
        float((flags >> 25u) & 127u)
    ) * 0.5f;
    float2 half_sz = (inst.clip.zw - inst.clip.xy) * 0.5f;
    float d = rounded_box_sdf(p - inst.clip.xy - half_sz, half_sz, radii);
    return clamp(0.5f - d * scale, 0.0f, 1.0f);
}

static float4 shade_main(
    VertexOut in, constant Globals& g, device const Instance* insts,
    device const uint4* outlines, device const uint* image_pixels,
    bool has_frame, float4 frame
) {
    Instance inst = insts[in.inst_id];
    float2 p = in.local_pos;
    if (p.x < inst.clip.x || p.y < inst.clip.y || p.x > inst.clip.z || p.y > inst.clip.w) {
        discard_fragment();
    }
    uint kind = inst.params.y;
    // Backdrop blur is drawn by the host's post passes (vs_post / fs_post), never as an uber
    // quad; layer marks and field data records are never drawn.
    if (kind == KIND_BACKDROP_BLUR || kind == KIND_LAYER || kind == KIND_LAYER_END || kind == KIND_FIELD_DATA) {
        discard_fragment();
    }
    return shade(inst, in.inst_id, g, insts, outlines, image_pixels, p, has_frame, frame) * clip_coverage(inst, p, g.scale_factor);
}

fragment float4 fs_main(
    VertexOut in [[stage_in]],
    constant Globals& g [[buffer(0)]],
    device const Instance* insts [[buffer(1)]],
    device const uint4* outlines [[buffer(2)]],
    device const uint* image_pixels [[buffer(3)]]
) {
    return shade_main(in, g, insts, outlines, image_pixels, false, 0.0f);
}

// The two NV12 planes are normalized 8-bit textures. Video range uses
// 16...235 for luma and 16...240 for chroma. The neutral Cb/Cr code is 128.
static float4 nv12_color(float y, float2 cbcr, uint range, bool bt709) {
    cbcr -= 128.0f / 255.0f;
    if (range == 2) {
        y = (y * 255.0f - 16.0f) / 219.0f;
        cbcr *= 255.0f / 224.0f;
    }
    float3 cb = bt709 ? float3(0, -0.187324f, 1.8556f) : float3(0, -0.344136f, 1.772f);
    float3 cr = bt709 ? float3(1.5748f, -0.468124f, 0) : float3(1.402f, -0.714136f, 0);
    return float4(saturate(y + cbcr.x * cb + cbcr.y * cr), 1.0f);
}

// Only used when one or more posters have a live Core Video frame.
// The normal pipeline has no texture bindings and no per-pixel lookup.
fragment float4 fs_frames(
    VertexOut in [[stage_in]],
    constant Globals& g [[buffer(0)]],
    device const Instance* insts [[buffer(1)]],
    device const uint4* outlines [[buffer(2)]],
    device const uint* image_pixels [[buffer(3)]],
    constant uint4* posters [[buffer(4)]],
    array<texture2d<float>, 16> frames [[texture(0)]]
) {
    Instance inst = insts[in.inst_id];
    bool found = false;
    float4 frame = 0.0f;
    if (inst.params.y == KIND_IMAGE) {
        constexpr sampler linear(coord::normalized, address::clamp_to_edge, filter::linear);
        for (uint i = 0; i < 8 && posters[i].y != 0; ++i) {
            if (!all(inst.aux.xy == posters[i].xy)) continue;
            float2 uv = image_uv(inst, in.local_pos);
            frame = frames[i].sample(linear, uv, level(0.0f));
            if (posters[i].z != 0) {
                float2 cbcr = frames[i + 8].sample(linear, uv, level(0.0f)).rg;
                frame = nv12_color(frame.r, cbcr, posters[i].z, posters[i].w != 0);
            }
            found = true;
            break;
        }
    }
    return shade_main(in, g, insts, outlines, image_pixels, found, frame);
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
