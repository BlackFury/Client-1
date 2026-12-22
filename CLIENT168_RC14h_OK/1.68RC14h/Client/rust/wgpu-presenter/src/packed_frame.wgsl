// Direct RGB565 texture sampling. Match the CPU reference's rounded 8-bit
// channels exactly, not bit replication or unrounded normalized 5/6-bit values.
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
@group(0) @binding(0) var frame_texture: texture_2d<u32>;

fn sample_rgb565(in: VertexOut) -> vec3<f32> {
    let size = vec2<i32>(textureDimensions(frame_texture));
    let coord = clamp(vec2<i32>(in.uv * vec2<f32>(size)), vec2<i32>(0), size - vec2<i32>(1));
    let packed = textureLoad(frame_texture, coord, 0).r;
    let r = ((packed >> 11u) & 31u);
    let g = ((packed >> 5u) & 63u);
    let b = packed & 31u;
    let rounded = vec3<u32>((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u);
    return vec3<f32>(rounded) / 255.0;
}

// The original Rgba8UnormSrgb texture performed this decoding automatically.
// Integer textures don't do so; decode here only for sRGB render targets,
// whose output conversion re-encodes the same RGB bytes.
fn srgb_to_linear(v: vec3<f32>) -> vec3<f32> {
    return select(pow((v + vec3<f32>(0.055)) / vec3<f32>(1.055), vec3<f32>(2.4)), v / vec3<f32>(12.92), v <= vec3<f32>(0.04045));
}

@fragment
fn fs_linear(in: VertexOut) -> @location(0) vec4<f32> {
    return vec4<f32>(sample_rgb565(in), 1.0);
}

@fragment
fn fs_srgb(in: VertexOut) -> @location(0) vec4<f32> {
    return vec4<f32>(srgb_to_linear(sample_rgb565(in)), 1.0);
}
