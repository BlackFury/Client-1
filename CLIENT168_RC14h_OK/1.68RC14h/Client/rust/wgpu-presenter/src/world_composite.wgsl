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
    actor_tags:array<vec4<u32>,264>,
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
// Pilot V11: compose the real straight-alpha layers in legacy draw order,
// including artwork in cells outside the old mask. Only an independently
// certified backdrop (including an exact same-actor chain) can be exposed.
fn actor_hd_sample(index:u32,pos:vec2<i32>,sub:vec2<f32>)->vec4<f32> {
    let d=geo_draws[index];let rec=index*8u;
    let xy=pos-vec2<i32>(i32(d.x),i32(d.y));
    if any(xy<vec2<i32>(0)) || any(xy>=vec2<i32>(i32(d.width),i32(d.height))) {return vec4<f32>(0.0);}
    let offset=hd_data[rec];let w=hd_data[rec+1u];let h=hd_data[rec+2u];let scale=hd_data[rec+3u];
    if offset<8448u || scale!=4u || hd_data[rec+7u]==0u {return vec4<f32>(0.0);}
    let uv=(vec2<u32>(xy)+vec2<u32>(hd_data[rec+4u],hd_data[rec+5u]))*scale+
        min(vec2<u32>(sub*f32(scale)),vec2<u32>(scale-1u));
    if uv.x>=w || uv.y>=h {return vec4<f32>(0.0);}
    let x=select(uv.x,w-1u-uv.x,hd_data[rec+6u]!=0u);
    let at=offset+uv.y*w+x;
    if at>=arrayLength(&hd_data) {return vec4<f32>(0.0);}
    return unpack4x8unorm(hd_data[at]);
}
fn actor_legacy_writes(index:u32,pos:vec2<i32>)->bool {
    let d=geo_draws[index];let xy=pos-vec2<i32>(i32(d.x),i32(d.y));
    if any(xy<vec2<i32>(0)) || any(xy>=vec2<i32>(i32(d.width),i32(d.height))) {return false;}
    let i=u32(xy.y)*d.width+u32(xy.x);
    if d.format==1u {
        let at=d.offset_words+i/2u;
        if at>=arrayLength(&geo_pixels) {return true;}
        let value=(geo_pixels[at]>>((i&1u)*16u))&65535u;
        return d.keyed==0u || value<d.low || value>d.high;
    }
    if d.format==2u {
        let at=d.offset_words+i*2u+1u;
        return at>=arrayLength(&geo_pixels) || (geo_pixels[at]&255u)!=0u;
    }
    let at=d.offset_words+i;
    return at>=arrayLength(&geo_pixels) || geo_pixels[at]>>24u!=0u;
}
// V11 artwork has alpha padding (many files have no zero-alpha texel).
// Do not expose a rectangle. Permit only a subpixel feather immediately
// adjoining independently observed historical ink until a true silhouette
// pack is supplied. In particular shadows never seed the expansion.
fn actor_legacy_ink(index:u32,pos:vec2<i32>)->bool {
    let d=geo_draws[index];
    if d.format==1u {return actor_legacy_writes(index,pos);}
    if d.format!=0u {return false;}
    let xy=pos-vec2<i32>(i32(d.x),i32(d.y));
    if any(xy<vec2<i32>(0)) || any(xy>=vec2<i32>(i32(d.width),i32(d.height))) {return false;}
    let at=d.offset_words+u32(xy.y)*d.width+u32(xy.x);
    return at<arrayLength(&geo_pixels) && geo_pixels[at]>>24u==255u;
}
fn actor_edge_weight(index:u32,pos:vec2<i32>,sub:vec2<f32>)->f32 {
    if actor_legacy_ink(index,pos) {return 1.0;}
    var distance=2.0;
    for(var dy=-1;dy<=1;dy=dy+1) {
        for(var dx=-1;dx<=1;dx=dx+1) {
            if dx==0 && dy==0 {continue;}
            if !actor_legacy_ink(index,pos+vec2<i32>(dx,dy)) {continue;}
            let delta=vec2<f32>(f32(dx),f32(dy));
            let edge=max(max(delta-sub,sub-delta-vec2<f32>(1.0)),vec2<f32>(0.0));
            distance=min(distance,length(edge));
        }
    }
    return 1.0-smoothstep(0.0,0.65,distance);
}
fn actor_hd_composite(pos:vec2<i32>,sub:vec2<f32>,encoded:u32)->vec4<f32> {
    if geo_light.common_active.y==0u || encoded==65535u || (encoded&49152u)==0u {return vec4<f32>(0.0);}
    let owner=encoded&16383u;
    if owner>geo_light.sprite_count {return vec4<f32>(0.0);}
    var group=0u;
    if owner!=0u {
        group=hd_data[(owner-1u)*8u+7u];
        if group==0u || ((group&256u)!=0u && (encoded&32768u)!=0u) {return vec4<f32>(0.0);}
    }
    // Straight alpha over the exact RGB565 backdrop, light applied once.
    let packed=textureLoad(geo_source,pos,0).r;
    var background=0u;var factor=vec3<f32>(1.0);
    if geo_light.mode==1u {
        background=(packed>>geo_light.step)&geo_light.mask;
        factor=vec3<f32>(1.0/f32(1u<<geo_light.step));
    } else {
        let light=textureLoad(geo_lightmap,pos/2,0).r;
        let l=vec3<u32>((light>>10u)&31u,(light>>5u)&31u,light&31u);
        factor=vec3<f32>(l)/32.0;
        background=((((packed>>11u)&31u)*l.x>>5u)<<11u)|
            ((((packed>>5u)&63u)*l.y>>5u)<<5u)|((packed&31u)*l.z>>5u);
    }
    var color=unpack565(background);
    for(var i=geo_light.common_active.z;i<geo_light.sprite_count;i=i+1u) {
        let g=hd_data[i*8u+7u];
        // On a multilayer certified cell a missing/unstaged legacy piece
        // is not transparent: retain the original reconstruction.
        if (encoded&32768u)!=0u && i<owner && g!=group && actor_legacy_writes(i,pos) {return vec4<f32>(0.0);}
        if g==0u || (owner==0u && (g&256u)!=0u) {continue;}
        let rgba=actor_hd_sample(i,pos,sub);
        if rgba.a<=0.0 {continue;}
        let coverage=rgba.a*actor_edge_weight(i,pos,sub);
        if coverage<=0.0 {continue;}
        if group!=0u && g!=group {return vec4<f32>(0.0);}
        group=g;
        color=mix(color,rgba.rgb*factor,coverage);
    }
    // A real actor owner may disappear at a transparent HD edge. A bare
    // backdrop without any contributing artwork must stay on the old path.
    if group==0u {return vec4<f32>(0.0);}
    return vec4<f32>(color,1.0);
}

fn hd_scene_color(pos:vec2<i32>,sub:vec2<f32>,legacy:vec3<f32>)->vec3<f32> {
    if geo_light.common_active.y!=0u && arrayLength(&hd_data)>8448u &&
        (geo_light.common_active.x==0u || textureLoad(geo_common_shadow,pos,0).b==0u) {
        let encoded=textureLoad(geo_owners,pos,0).r;
        if (encoded&49152u)!=0u {
            let actor=actor_hd_composite(pos,sub,encoded);
            if actor.a>0.0 {return actor.rgb;}
        }
    }
    return hd_color(pos,sub,legacy);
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
    return hd_scene_color(world_coord,fract(logical),textureLoad(lit_world, world_coord, 0).rgb);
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
