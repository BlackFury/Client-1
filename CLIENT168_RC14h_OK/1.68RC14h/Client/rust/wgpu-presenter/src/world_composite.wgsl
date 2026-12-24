// The GPU-lit image remains resident. Only CPU modifications made AFTER
// historical lighting replace its pixels (text, effects, HUD, etc.).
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
@group(0) @binding(0) var lit_world: texture_2d<f32>;
@group(0) @binding(1) var cpu_reference: texture_2d<u32>;
@group(0) @binding(2) var cpu_final: texture_2d<u32>;

struct GeoDraw {
    offset_words:u32, x:u32, y:u32, width:u32, height:u32,
    format:u32, keyed:u32, low:u32, high:u32,
}
struct GeoLight {
    mode:u32, mask:u32, step:u32, sprite_count:u32,
    actor_tags:array<vec4<u32>,8>,
    common_active:vec4<u32>,
    crop:vec4<u32>,
}
@group(0) @binding(3) var geo_owners:texture_2d<u32>;
@group(0) @binding(4) var<storage,read> geo_draws:array<GeoDraw>;
@group(0) @binding(5) var<storage,read> geo_pixels:array<u32>;
@group(0) @binding(6) var<uniform> geo_light:GeoLight;
@group(0) @binding(7) var geo_lightmap:texture_2d<u32>;
@group(0) @binding(8) var geo_source:texture_2d<u32>;
@group(0) @binding(9) var<storage,read> hd_data:array<u32>;
@group(0) @binding(10) var geo_common_shadow:texture_2d<u32>;

fn unpack565(p: u32) -> vec3<f32> {
    let r = (p >> 11u) & 31u;
    let g = (p >> 5u) & 63u;
    let b = p & 31u;
    return vec3<f32>(vec3<u32>((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u)) / 255.0;
}
fn compose(in: VertexOut) -> vec3<f32> {
    let size = vec2<i32>(textureDimensions(cpu_final));
    let coord = clamp(vec2<i32>(in.uv * vec2<f32>(size)), vec2<i32>(0), size - vec2<i32>(1));
    let origin=geo_light.crop.xy;
    let extent=geo_light.crop.zw;
    // Match the native surface's integer nearest-neighbour stretch for the
    // CPU comparison. UI and text retain their original screen coordinates.
    let reference_coord=vec2<i32>(origin+vec2<u32>(coord)*extent/vec2<u32>(size));
    let final_pixel = textureLoad(cpu_final, coord, 0).r;
    let before_overlay = textureLoad(cpu_reference, reference_coord, 0).r;
    if final_pixel != before_overlay {
        return unpack565(final_pixel);
    }
    // Evaluate the GPU world continuously inside the exact legacy crop.
    let logical=vec2<f32>(origin)+in.uv*vec2<f32>(extent);
    let world_coord=clamp(vec2<i32>(logical),vec2<i32>(origin),vec2<i32>(origin+extent)-vec2<i32>(1));
    return hd_color(world_coord,fract(logical),textureLoad(lit_world, world_coord, 0).rgb);
}
fn srgb_to_linear(v: vec3<f32>) -> vec3<f32> {
    return select(pow((v + vec3<f32>(0.055)) / vec3<f32>(1.055), vec3<f32>(2.4)), v / vec3<f32>(12.92), v <= vec3<f32>(0.04045));
}
@fragment
fn fs_linear(in: VertexOut) -> @location(0) vec4<f32> {
    return vec4<f32>(compose(in), 1.0);
}
@fragment
fn fs_srgb(in: VertexOut) -> @location(0) vec4<f32> {
    return vec4<f32>(srgb_to_linear(compose(in)), 1.0);
}
