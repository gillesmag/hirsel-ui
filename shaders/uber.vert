#version 450
// Vulkan 1.3 vertex shader matching ui_core/scene.hirsel (128 B Instance, 32 x u32).
// Compiled offline to SPIR-V (`glslangValidator -V`).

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

layout(location = 0) out vec2 v_local_pos;
layout(location = 1) flat out uint v_inst_id;

void main() {
    uint iid = uint(gl_InstanceIndex);
    Instance inst = insts[iid];
    bool is_opaque = (inst.aux.z & 1u) != 0u;
    if ((g.opaque_pass != 0u) != is_opaque) {
        gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
        v_local_pos = vec2(0.0);
        v_inst_id = iid;
        return;
    }
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    vec2 pos = inst.rect.xy + corner * inst.rect.zw;
    // Vulkan NDC: y increases downward, z in [0, 1]. Strict painter's-order depth via iid.
    vec2 ndc = (pos / g.viewport_size) * 2.0 - 1.0;
    float z = 1.0 - float(iid + 1u) * g.depth_scale;
    gl_Position = vec4(ndc, z, 1.0);
    v_local_pos = pos;
    v_inst_id = iid;
}
