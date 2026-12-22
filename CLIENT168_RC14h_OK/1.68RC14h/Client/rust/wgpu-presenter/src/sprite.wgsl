// A separate RGBA sprite texture layered over the already uploaded CPU frame.
// Same logical nearest-neighbor coordinate as frame.wgsl, including fractional
// window scaling. The render pass restricts rasterization with a sprite scissor.
struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}
@vertex
fn vs_main(@builtin(vertex_index) vertex: u32) -> VertexOut {
    var positions = array<vec2<f32>, 3>(vec2<f32>(-1.0,-1.0),vec2<f32>(3.0,-1.0),vec2<f32>(-1.0,3.0));
    let p=positions[vertex];
    var out: VertexOut;
    out.position=vec4<f32>(p,0.0,1.0);
    out.uv=vec2<f32>((p.x+1.0)*0.5,(1.0-p.y)*0.5);
    return out;
}
struct SpritePlacement {
    origin: vec2<i32>,
    frame_size: vec2<i32>,
    bounds: vec4<i32>,
}
@group(0) @binding(0) var sprite: texture_2d<f32>;
@group(0) @binding(1) var<uniform> placement: SpritePlacement;
@fragment
fn fs_main(in: VertexOut) -> @location(0) vec4<f32> {
    let p=clamp(vec2<i32>(in.uv * vec2<f32>(placement.frame_size)),vec2<i32>(0),placement.frame_size-vec2<i32>(1));
    if (any(p < placement.bounds.xy) || any(p >= placement.bounds.zw)) { discard; }
    let local=p-placement.origin;
    if (any(local < vec2<i32>(0)) || any(local >= vec2<i32>(textureDimensions(sprite)))) { discard; }
    let rgba=textureLoad(sprite,local,0);
    if (rgba.a == 0.0) { discard; }
    return rgba;
}
