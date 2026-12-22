// Native R16Uint sprite. Color-key comparison precedes integer RGB565 decoding.
// Same logical nearest-neighbor coordinate as frame.wgsl, including fractional
// window scaling. The render pass restricts rasterization with a sprite scissor.
// Zero-alpha fragments preserve the destination under straight-alpha blending.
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
    key: vec4<u32>, // inclusive low, high, enabled, padding
}
@group(0) @binding(0) var sprite: texture_2d<u32>;
@group(0) @binding(1) var<uniform> placement: SpritePlacement;
fn sample_packed(in: VertexOut) -> vec4<f32> {
    let p=clamp(vec2<i32>(in.uv * vec2<f32>(placement.frame_size)),vec2<i32>(0),placement.frame_size-vec2<i32>(1));
    if (any(p < placement.bounds.xy) || any(p >= placement.bounds.zw)) { return vec4<f32>(0.0); }
    let local=p-placement.origin;
    if (any(local < vec2<i32>(0)) || any(local >= vec2<i32>(textureDimensions(sprite)))) { return vec4<f32>(0.0); }
    let packed=textureLoad(sprite,local,0).r;
    if (placement.key.z != 0u && packed >= placement.key.x && packed <= placement.key.y) { return vec4<f32>(0.0); }
    let r=(packed >> 11u) & 31u;
    let g=(packed >> 5u) & 63u;
    let b=packed & 31u;
    let rounded=vec3<u32>((r*255u+15u)/31u,(g*255u+31u)/63u,(b*255u+15u)/31u);
    return vec4<f32>(vec3<f32>(rounded)/255.0,1.0);
}


fn srgb_to_linear(v:vec3<f32>)->vec3<f32> {
    return select(pow((v+vec3<f32>(0.055))/vec3<f32>(1.055),vec3<f32>(2.4)),v/vec3<f32>(12.92),v<=vec3<f32>(0.04045));
}
@fragment
fn fs_linear(in:VertexOut)->@location(0) vec4<f32> {
    return sample_packed(in);
}
@fragment
fn fs_srgb(in:VertexOut)->@location(0) vec4<f32> {
    let rgba=sample_packed(in);
    return vec4<f32>(srgb_to_linear(rgba.rgb),rgba.a);
}
