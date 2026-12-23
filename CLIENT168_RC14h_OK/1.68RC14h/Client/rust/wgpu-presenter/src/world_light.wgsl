// The historical RGB565/RGB555 light calculation is integer-exact.
// Source is the pre-light world; the result stays in a GPU render texture.
struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}
@vertex
fn vs_main(@builtin(vertex_index) vertex: u32) -> VertexOut {
    var positions = array<vec2<f32>, 3>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(3.0, -1.0), vec2<f32>(-1.0, 3.0)
    );
    let p = positions[vertex];
    var out: VertexOut;
    out.position = vec4<f32>(p, 0.0, 1.0);
    out.uv = vec2<f32>((p.x + 1.0) * 0.5, (1.0 - p.y) * 0.5);
    return out;
}
struct LightParams { mode: u32, mask: u32, step: u32, pad: u32, }
@group(0) @binding(0) var source: texture_2d<u32>;
@group(0) @binding(1) var lightmap: texture_2d<u32>;
@group(0) @binding(2) var<uniform> light_params: LightParams;

fn unpack565(p: u32) -> vec3<f32> {
    let r = (p >> 11u) & 31u;
    let g = (p >> 5u) & 63u;
    let b = p & 31u;
    return vec3<f32>(vec3<u32>((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u)) / 255.0;
}
@fragment
fn fs_light(in: VertexOut) -> @location(0) vec4<f32> {
    let pos = vec2<i32>(in.position.xy);
    let p = textureLoad(source, pos, 0).r;
    var shaded: u32;
    if light_params.mode == 1u {
        shaded = (p >> light_params.step) & light_params.mask;
    } else {
        let l = textureLoad(lightmap, pos / 2, 0).r;
        let r = (((p >> 11u) & 31u) * ((l >> 10u) & 31u)) >> 5u;
        let g = (((p >> 5u) & 63u) * ((l >> 5u) & 31u)) >> 5u;
        let b = ((p & 31u) * (l & 31u)) >> 5u;
        shaded = (r << 11u) | (g << 5u) | b;
    }
    return vec4<f32>(unpack565(shaded), 1.0);
}
