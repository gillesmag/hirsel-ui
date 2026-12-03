#version 450
// Multi-pass post-processing fragment shader for real GPU frosted-glass BackdropBlur
// and offscreen KIND_LAYER group-opacity compositing.

layout(set = 0, binding = 0) uniform texture2D src_tex;
layout(set = 0, binding = 1) uniform sampler src_samp;

layout(push_constant) uniform PostParams {
    vec4  rect;        // logical rect (x, y, w, h)
    vec4  radii;       // signed corner radii (negative = Apple continuous squircle)
    vec2  viewport_sz; // logical viewport (w, h)
    float scale_factor;
    float sigma;       // blur radius in logical px (mode 0/1) OR opacity (mode 2)
    uint  mode;        // 0 = horizontal blur, 1 = vertical blur + SDF mask, 2 = layer composite
    uint  _pad0;
    uint  _pad1;
    uint  _pad2;
} p;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

float rounded_box_sdf(vec2 pt, vec2 half_sz, vec4 radii) {
    float raw_r = (pt.x < 0.0) ? ((pt.y < 0.0) ? radii.x : radii.w)
                               : ((pt.y < 0.0) ? radii.y : radii.z);
    bool squircle = raw_r < 0.0;
    float r = min(abs(raw_r), min(half_sz.x, half_sz.y));
    vec2 q = abs(pt) - half_sz + r;
    vec2 o = max(q, vec2(0.0));
    float outside = (squircle && r > 0.0)
        ? pow(o.x * o.x * o.x + o.y * o.y * o.y, 1.0 / 3.0)
        : length(o);
    float inside = min(max(q.x, q.y), 0.0);
    return outside + inside - r;
}

void main() {
    if (p.mode == 2u) {
        // Offscreen KIND_LAYER composite (src_tex holds premultiplied RGBA).
        vec4 layer = texture(sampler2D(src_tex, src_samp), v_uv);
        out_color = layer * clamp(p.sigma, 0.0, 1.0);
        return;
    }

    vec2 tex_sz = vec2(textureSize(sampler2D(src_tex, src_samp), 0));
    vec2 inv_tex = 1.0 / max(tex_sz, vec2(1.0));
    int rad = clamp(int(round(p.sigma * max(p.scale_factor, 0.25))), 1, 16);

    if (p.mode == 0u) {
        // Horizontal separable blur pass (writes blurred RGB into scratch target).
        vec3 acc = vec3(0.0);
        float wsum = 0.0;
        for (int i = -rad; i <= rad; ++i) {
            vec2 suv = clamp(v_uv + vec2(float(i) * inv_tex.x, 0.0), vec2(0.0), vec2(1.0));
            acc += texture(sampler2D(src_tex, src_samp), suv).rgb;
            wsum += 1.0;
        }
        out_color = vec4(acc / max(wsum, 1.0), 1.0);
        return;
    }

    // Mode 1: vertical separable blur masked by rounded-box SDF (blended onto active target).
    vec2 logical_pos = v_uv * p.viewport_sz;
    vec2 half_sz = p.rect.zw * 0.5;
    vec2 center = p.rect.xy + half_sz;
    float d = rounded_box_sdf(logical_pos - center, half_sz, p.radii);
    float cov = clamp(0.5 - d * max(p.scale_factor, 0.25), 0.0, 1.0);
    if (cov <= 1e-4) {
        discard;
    }
    vec3 acc = vec3(0.0);
    float wsum = 0.0;
    for (int i = -rad; i <= rad; ++i) {
        vec2 suv = clamp(v_uv + vec2(0.0, float(i) * inv_tex.y), vec2(0.0), vec2(1.0));
        acc += texture(sampler2D(src_tex, src_samp), suv).rgb;
        wsum += 1.0;
    }
    vec3 blurred = acc / max(wsum, 1.0);
    out_color = vec4(blurred * cov, cov);
}
