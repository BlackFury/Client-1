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
@group(0) @binding(1) var previous_world: texture_2d<f32>;
@group(0) @binding(2) var cpu_reference: texture_2d<u32>;
@group(0) @binding(3) var cpu_final: texture_2d<u32>;

@group(0) @binding(4) var motion_grid: texture_2d<u32>;
struct Params { phase: f32, dx: i32, dy: i32, unused: u32 }
@group(0) @binding(5) var<uniform> params: Params;
struct Candidate { color: vec3<f32>, error: f32 }
fn inside(p: vec2<i32>, size: vec2<i32>) -> bool {
    return all(p >= vec2<i32>(0)) && all(p < size);
}
fn color_error(a: vec3<f32>, b: vec3<f32>) -> f32 {
    let d = abs(a-b);
    return max(d.r,max(d.g,d.b));
}
// NCK run shadows write alternating opaque black pixels according to the
// physical screen address, not the sprite anchor. Reprojecting by an odd
// checkerboard phase swaps dark and lit pixels on the next refresh.
// Identify the actual 2x2 alternating pattern, not arbitrary dark scenery.
fn shadow_black(c: vec3<f32>) -> bool {
    return max(c.r,max(c.g,c.b)) <= 1.0/255.0;
}
fn shadow_lit(c: vec3<f32>) -> bool {
    return max(c.r,max(c.g,c.b)) >= 8.0/255.0;
}
fn shadow_checker(p: vec2<i32>, size: vec2<i32>, center: vec3<f32>) -> bool {
    if !shadow_black(center) && !shadow_lit(center) { return false; }
    // Try all four adjacent squares so partial blocks at shadow edges and
    // clipped screen edges are handled too. Called only on phase inversions.
    for (var y=-1; y<=1; y=y+2) {
        for (var x=-1; x<=1; x=x+2) {
            let px=p+vec2<i32>(x,0);
            let py=p+vec2<i32>(0,y);
            let pd=p+vec2<i32>(x,y);
            if inside(px,size) && inside(py,size) && inside(pd,size) {
                let a=textureLoad(lit_world,px,0).rgb;
                let b=textureLoad(lit_world,py,0).rgb;
                let d=textureLoad(lit_world,pd,0).rgb;
                if shadow_black(center) {
                    if shadow_lit(a) && shadow_lit(b) && shadow_black(d) { return true; }
                } else {
                    if shadow_black(a) && shadow_black(b) && shadow_lit(d) { return true; }
                }
            }
        }
    }
    return false;
}
fn candidate(q: vec2<i32>, v: vec2<i32>, size: vec2<i32>) -> Candidate {
    let old = q - vec2<i32>(round(vec2<f32>(v)*params.phase));
    let now = old+v;
    if !inside(old,size) || !inside(now,size) { return Candidate(vec3<f32>(0.0),2.0); }
    let color = textureLoad(lit_world,now,0).rgb;
    var error = color_error(textureLoad(previous_world,old,0).rgb,color);
    if error > 0.14 { return Candidate(color,2.0); }
    // Preserve the current screen-anchored shadow phase. Only reject a
    // candidate if it would flip a black/lit sample in a detected checker.
    // Even-parity shifts and normal scene pixels retain full interpolation.
    let shift = now-q;
    if (shift.x+shift.y)%2 != 0 {
        let exact=textureLoad(lit_world,q,0).rgb;
        if (shadow_black(color) && shadow_lit(exact)) || (shadow_lit(color) && shadow_black(exact)) {
            if shadow_checker(q,size,exact) || shadow_checker(now,size,color) {
                return Candidate(exact,2.0);
            }
        }
    }
    // Require neighboring agreement, reducing accidental matches around moving
    // silhouettes/occlusions; never average two different sprites into a ghost.
    for (var i=0; i<2; i=i+1) {
        let off = select(vec2<i32>(1,0),vec2<i32>(0,1),i==1);
        if inside(old+off,size) && inside(now+off,size) {
            error += 0.25*color_error(textureLoad(previous_world,old+off,0).rgb,textureLoad(lit_world,now+off,0).rgb);
        }
    }
    return Candidate(color,error);
}
fn unpack565(p: u32) -> vec3<f32> {
    let r = (p >> 11u) & 31u;
    let g = (p >> 5u) & 63u;
    let b = p & 31u;
    return vec3<f32>(vec3<u32>((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u)) / 255.0;
}
fn compose(in: VertexOut) -> vec3<f32> {
    let size = vec2<i32>(textureDimensions(cpu_final));
    let coord = clamp(vec2<i32>(in.uv * vec2<f32>(size)), vec2<i32>(0), size - vec2<i32>(1));
    let final_pixel = textureLoad(cpu_final, coord, 0).r;
    let before_overlay = textureLoad(cpu_reference, coord, 0).r;
    if final_pixel != before_overlay {
        return unpack565(final_pixel);
    }
    let current = textureLoad(lit_world,coord,0).rgb;
    if params.phase >= 1.0 { return current; }
    let cam = vec2<i32>(params.dx,params.dy);
    var best = candidate(coord,cam,size);
    let cell = textureLoad(motion_grid,coord/16,0);
    if cell.b == 1u {
        let actor = vec2<i32>(cell.rg)-vec2<i32>(128);
        if any(actor != cam) {
            let alternate = candidate(coord,actor,size);
            // Within a directly observed actor region, prefer its vector on
            // equal confidence rather than erasing a moving silhouette.
            if alternate.error <= 0.14 && alternate.error <= best.error + 0.001 { best = alternate; }
        }
    }
    if best.error <= 0.14 { return best.color; }
    // Newly exposed or changed pixels have no reliable correspondence.
    return current;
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
