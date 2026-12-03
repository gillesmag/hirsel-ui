// WebGPU (WGSL) multi-pass post-processing shader for BackdropBlur and KIND_LAYER opacity.

struct PostParams {
    rect: vec4<f32>,
    radii: vec4<f32>,
    viewport_sz: vec2<f32>,
    scale_factor: f32,
    sigma: f32,
    mode: u32,
    _pad0: u32,
    _pad1: u32,
    _pad2: u32,
}

@group(0) @binding(0) var src_tex: texture_2d<f32>;
@group(0) @binding(1) var src_samp: sampler;
@group(0) @binding(2) var<uniform> p: PostParams;

struct VsOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs_main(@builtin(vertex_index) vid: u32) -> VsOut {
    let x = f32((vid << 1u) & 2u);
    let y = f32(vid & 2u);
    var out: VsOut;
    out.uv = vec2<f32>(x, y);
    out.pos = vec4<f32>(x * 2.0 - 1.0, 1.0 - y * 2.0, 0.0, 1.0);
    return out;
}

fn rounded_box_sdf(pt: vec2<f32>, half_sz: vec2<f32>, radii: vec4<f32>) -> f32 {
    var raw_r: f32;
    if (pt.x < 0.0) {
        if (pt.y < 0.0) { raw_r = radii.x; } else { raw_r = radii.w; }
    } else {
        if (pt.y < 0.0) { raw_r = radii.y; } else { raw_r = radii.z; }
    }
    let squircle = raw_r < 0.0;
    let r = min(abs(raw_r), min(half_sz.x, half_sz.y));
    let q = abs(pt) - half_sz + r;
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

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    if (p.mode == 2u) {
        let layer = textureSampleLevel(src_tex, src_samp, in.uv, 0.0);
        return layer * clamp(p.sigma, 0.0, 1.0);
    }

    let dims = vec2<f32>(textureDimensions(src_tex, 0));
    let inv_tex = 1.0 / max(dims, vec2<f32>(1.0));
    let rad = clamp(i32(round(p.sigma * max(p.scale_factor, 0.25))), 1, 16);

    if (p.mode == 0u) {
        var acc = vec3<f32>(0.0);
        var wsum = 0.0;
        for (var i: i32 = -rad; i <= rad; i = i + 1) {
            let suv = clamp(in.uv + vec2<f32>(f32(i) * inv_tex.x, 0.0), vec2<f32>(0.0), vec2<f32>(1.0));
            acc = acc + textureSampleLevel(src_tex, src_samp, suv, 0.0).rgb;
            wsum = wsum + 1.0;
        }
        return vec4<f32>(acc / max(wsum, 1.0), 1.0);
    }

    let logical_pos = in.uv * p.viewport_sz;
    let half_sz = p.rect.zw * 0.5;
    let center = p.rect.xy + half_sz;
    let d = rounded_box_sdf(logical_pos - center, half_sz, p.radii);
    let cov = clamp(0.5 - d * max(p.scale_factor, 0.25), 0.0, 1.0);
    if (cov <= 1e-4) {
        discard;
    }
    var acc = vec3<f32>(0.0);
    var wsum = 0.0;
    for (var i: i32 = -rad; i <= rad; i = i + 1) {
        let suv = clamp(in.uv + vec2<f32>(0.0, f32(i) * inv_tex.y), vec2<f32>(0.0), vec2<f32>(1.0));
        acc = acc + textureSampleLevel(src_tex, src_samp, suv, 0.0).rgb;
        wsum = wsum + 1.0;
    }
    let blurred = acc / max(wsum, 1.0);
    return vec4<f32>(blurred * cov, cov);
}
