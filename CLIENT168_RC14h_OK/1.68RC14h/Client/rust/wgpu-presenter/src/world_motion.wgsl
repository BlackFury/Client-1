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
struct Params {
    phase: f32, dx: i32, dy: i32, geometry: u32,
    actor_vectors: array<vec4<i32>,128>,
}
@group(0) @binding(5) var<uniform> params: Params;
// Original ordered geometry, not an extracted crop of the composed image.
struct GeoDraw {
    offset_words:u32, x:u32, y:u32, width:u32, height:u32,
    format:u32, keyed:u32, low:u32, high:u32,
}
struct GeoLight {
    mode:u32, mask:u32, step:u32, sprite_count:u32,
    actor_tags:array<vec4<u32>,264>,
    common_active:vec4<u32>,
}
@group(0) @binding(6) var geo_owners:texture_2d<u32>;
@group(0) @binding(7) var<storage,read> geo_draws:array<GeoDraw>;
@group(0) @binding(8) var<storage,read> geo_pixels:array<u32>;
@group(0) @binding(9) var<uniform> geo_light:GeoLight;
@group(0) @binding(10) var geo_lightmap:texture_2d<u32>;
@group(0) @binding(11) var geo_source:texture_2d<u32>;
@group(0) @binding(12) var<storage,read> hd_data:array<u32>;
@group(0) @binding(13) var geo_common_shadow:texture_2d<u32>;
fn geo_owner(pos:vec2<i32>)->u32 {
    let v=textureLoad(geo_owners,pos,0).r;
    return select(v&16383u,65535u,v==65535u);
}
fn clean_layer(pos:vec2<i32>)->bool {
    let v=textureLoad(geo_owners,pos,0).r;
    return v!=65535u && (v&49152u)==16384u && (v&16383u)<=geo_light.sprite_count;
}
fn clean_tag(pos:vec2<i32>)->u32 {
    let owner=geo_owner(pos);
    if !clean_layer(pos) || owner==0u || owner>geo_light.sprite_count {return 0u;}
    return geo_light.actor_tags[(owner-1u)/4u][(owner-1u)%4u];
}
fn clean_shadow(pos:vec2<i32>,tag:u32)->bool {
    if tag==0u || clean_tag(pos)!=tag {return false;}
    let owner=geo_owner(pos);
    let d=geo_draws[owner-1u];
    if d.format!=0u {return false;}
    let local=pos-vec2<i32>(i32(d.x),i32(d.y));
    if any(local<vec2<i32>(0)) || any(local>=vec2<i32>(i32(d.width),i32(d.height))) {return false;}
    let at=d.offset_words+u32(local.y)*d.width+u32(local.x);
    if at>=arrayLength(&geo_pixels) {return false;}
    let coverage=geo_pixels[at]>>24u;
    return coverage==128u || coverage==129u;
}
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
fn actor_tag(c: vec4<f32>) -> u32 {
    let v=u32(round(c.a*255.0));
    return select(0u,v,v>0u && v<=128u);
}
// Inverse rasterization of translated sprite rectangles: determine the exact
// ordered draw at the translated source, fetch original mask/palette color,
// reject transparent/alpha-shadow or unowned pixels, and shade on the GPU.
// The world image is only used for conservative visibility/history checks.
fn geometry_color(now:vec2<i32>,tag:u32) -> Candidate {
    let miss=Candidate(vec3<f32>(0.0),2.0);
    if params.geometry==0u || tag==0u {return miss;}
    let owner=geo_owner(now);
    if owner==0u || owner>geo_light.sprite_count {return miss;}
    let index=owner-1u;
    if geo_light.actor_tags[index/4u][index%4u]!=tag {return miss;}
    let d=geo_draws[index];
    let origin=vec2<i32>(i32(d.x),i32(d.y));
    let local=now-origin;
    if any(local<vec2<i32>(0)) || any(local>=vec2<i32>(i32(d.width),i32(d.height))) {return miss;}
    let i=u32(local.y)*d.width+u32(local.x);
    var packed=0u;
    if d.format==1u {
        let at=d.offset_words+i/2u;
        if at>=arrayLength(&geo_pixels) {return miss;}
        packed=(geo_pixels[at]>>((i&1u)*16u))&65535u;
        if d.keyed!=0u && packed>=d.low && packed<=d.high {return miss;}
    } else if d.format==2u {
        let at=d.offset_words+i*2u;
        if at+1u>=arrayLength(&geo_pixels) {return miss;}
        let flags=geo_pixels[at+1u];
        if (flags&3u)!=1u || ((flags>>16u)&255u)!=255u {return miss;}
        packed=geo_pixels[at]&65535u;
    } else if d.format==0u {
        let at=d.offset_words+i;
        if at>=arrayLength(&geo_pixels) {return miss;}
        let rgba=geo_pixels[at];
        if rgba>>24u!=255u {return miss;} // holes and shadows remain static/fallback
        packed=(((rgba&255u)>>3u)<<11u)|(((((rgba>>8u)&255u)>>2u))<<5u)|(((rgba>>16u)&255u)>>3u);
    } else {return miss;}
    return Candidate(shade_geometry(packed,now),0.0);
}
fn shade_geometry(packed:u32,now:vec2<i32>)->vec3<f32> {
    var shaded=0u;
    if geo_light.mode==1u {
        shaded=(packed>>geo_light.step)&geo_light.mask;
    } else {
        let l=textureLoad(geo_lightmap,now/2,0).r;
        let r=(((packed>>11u)&31u)*((l>>10u)&31u))>>5u;
        let g=(((packed>>5u)&63u)*((l>>5u)&31u))>>5u;
        let b=((packed&31u)*(l&31u))>>5u;
        shaded=(r<<11u)|(g<<5u)|b;
    }
    return unpack565(shaded);
}
fn geometry_candidate(q:vec2<i32>,tag:u32,cam:vec2<i32>,size:vec2<i32>,sub:vec2<f32>) -> Candidate {
    let miss=Candidate(vec3<f32>(0.0),2.0);
    if params.geometry==0u || tag==0u || tag>128u {return miss;}
    let v=params.actor_vectors[tag-1u];
    if v.z==0 {return miss;}
    let old=q-vec2<i32>(round(vec2<f32>(v.xy)*params.phase));
    let now=old+v.xy;
    if !inside(old,size) || !inside(now,size) {return miss;}
    var g=geometry_color(now,tag);
    if g.error!=0.0 || actor_tag(textureLoad(lit_world,now,0))!=tag {return miss;}
    g.color=hd_color(now,sub,g.color);
    // When both translated source and destination have a certified
    // backdrop, the actual mask can be rasterized independently of history.
    // Unknown or differently ordered actor destinations remain conservative.
    if clean_layer(now) && clean_layer(q) {
        let qtag=clean_tag(q);
        if geo_owner(q)==0u || qtag==tag || clean_shadow(q,qtag) {return g;}
        return miss;
    }
    let previous=actor_tag(textureLoad(previous_world,old,0));
    if previous==tag {return g;} // exact known visibility, including changed color
    if previous!=0u {return miss;}
    // New silhouettes need not have the same prior mask. Only allow them
    // over a known current actor or unchanged, unclaimed camera-aligned
    // background. Never overwrite another draw, shadow or CPU conflict.
    let exact=textureLoad(lit_world,q,0);
    let at=actor_tag(exact);
    let owner=geo_owner(q);
    if at!=tag && (at!=0u || owner!=0u) {return miss;}
    let back=q-vec2<i32>(round(vec2<f32>(cam)*params.phase));
    if !inside(back,size) {return miss;}
    let prior=textureLoad(previous_world,back,0);
    let prior_tag=actor_tag(prior);
    if prior_tag!=0u && prior_tag!=tag {return miss;}
    if at==0u && prior_tag==0u && color_error(prior.rgb,exact.rgb)>0.05 {return miss;}
    return g;
}
fn tagged_candidate(q:vec2<i32>,tag:u32,size:vec2<i32>,sub:vec2<f32>) -> Candidate {
    if tag==0u || tag>128u {return Candidate(vec3<f32>(0.0),2.0);}
    let v=params.actor_vectors[tag-1u];
    if v.z==0 {return Candidate(vec3<f32>(0.0),2.0);}
    let old=q-vec2<i32>(round(vec2<f32>(v.xy)*params.phase));
    let now=old+v.xy;
    if !inside(old,size) || !inside(now,size) {return Candidate(vec3<f32>(0.0),2.0);}
    let previous=textureLoad(previous_world,old,0);
    let current=textureLoad(lit_world,now,0);
    // Exact visible sprite identity in both frames permits a changing
    // animation or lighting color without confusing it with the background.
    if actor_tag(previous)!=tag || actor_tag(current)!=tag {
        return Candidate(vec3<f32>(0.0),2.0);
    }
    return Candidate(hd_color(now,sub,current.rgb),0.0);
}
// A current actor edge that shifted away from q can expose terrain that
// exists only in the prior image. Require that the current exact pixel itself
// has a matching previous actor pixel, and that its projected source and
// prior camera-aligned underlay are both untagged. Otherwise do not invent
// hidden scenery (e.g. animation changes or an intervening known actor).
fn vacated_edge(q:vec2<i32>,cam:vec2<i32>,size:vec2<i32>) -> Candidate {
    let c=textureLoad(lit_world,q,0);
    let tag=actor_tag(c);
    if tag==0u {return Candidate(c.rgb,2.0);}
    let record=params.actor_vectors[tag-1u];
    let v=record.xy;
    if record.z==0 || all(v==cam) {return Candidate(c.rgb,2.0);}
    let previous_actor=q-v;
    let projected_source=q-vec2<i32>(round(vec2<f32>(v)*params.phase))+v;
    let previous_background=q-vec2<i32>(round(vec2<f32>(cam)*params.phase));
    if !inside(previous_actor,size) || !inside(projected_source,size) || !inside(previous_background,size) {
        return Candidate(c.rgb,2.0);
    }
    let old_actor=actor_tag(textureLoad(previous_world,previous_actor,0));
    if actor_tag(textureLoad(lit_world,projected_source,0))!=0u {return Candidate(c.rgb,2.0);}
    let background=textureLoad(previous_world,previous_background,0);
    if actor_tag(background)!=0u {return Candidate(c.rgb,2.0);}
    if old_actor!=tag {
        // The current mask can have grown. Restore only measured prior
        // background and only if a nearby unclaimed projected sample agrees.
        if params.geometry==0u || old_actor!=0u || geometry_color(q,tag).error!=0.0 ||
            geo_owner(projected_source)!=0u ||
            color_error(background.rgb,textureLoad(lit_world,projected_source,0).rgb)>0.05 {
            return Candidate(c.rgb,2.0);
        }
    }
    return Candidate(background.rgb,0.0);
}
fn candidate(q: vec2<i32>, v: vec2<i32>, size: vec2<i32>,sub:vec2<f32>) -> Candidate {
    let old = q - vec2<i32>(round(vec2<f32>(v)*params.phase));
    let now = old+v;
    if !inside(old,size) || !inside(now,size) { return Candidate(vec3<f32>(0.0),2.0); }
    let current_pixel=textureLoad(lit_world,now,0);
    let previous_pixel=textureLoad(previous_world,old,0);
    let color = current_pixel.rgb;
    let current_tag=actor_tag(current_pixel);
    let previous_tag=actor_tag(previous_pixel);
    if current_tag!=0u || previous_tag!=0u {
        // Do not drag a known actor along with the camera or another actor.
        if current_tag!=previous_tag {return Candidate(color,2.0);}
        let expected=params.actor_vectors[current_tag-1u];
        if expected.z==0 || any(expected.xy!=v) {return Candidate(color,2.0);}
    }
    var error = color_error(previous_pixel.rgb,color);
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
    return Candidate(hd_color(now,sub,color),error);
}
fn unpack565(p: u32) -> vec3<f32> {
    let r = (p >> 11u) & 31u;
    let g = (p >> 5u) & 63u;
    let b = p & 31u;
    return vec3<f32>(vec3<u32>((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u)) / 255.0;
}
// Exact reconstructed background sampled at the current camera-aligned
// coordinate. Only certified bare backdrop or the saved original underlay
// may be read. In particular 0 (unobserved) and 255 (CPU conflict) are not clear.
fn layer_background(q:vec2<i32>,cam:vec2<i32>,size:vec2<i32>,projected_opacity:u32) -> Candidate {
    let miss=Candidate(vec3<f32>(0.0),2.0);
    if params.geometry==0u || !clean_layer(q) {return miss;}
    let now=q-vec2<i32>(round(vec2<f32>(cam)*params.phase))+cam;
    if !inside(now,size) || !clean_layer(now) {return miss;}
    let tag=clean_tag(q);
    if geo_owner(q)!=0u {
        if tag==0u || tag>128u {return miss;}
        let v=params.actor_vectors[tag-1u];
        if v.z==0 {return miss;}
        let shifted=q-vec2<i32>(round(vec2<f32>(v.xy)*params.phase))+v.xy;
        // A projected silhouette clipped by an unknown or ordered draw must
        // retain the established compositor, rather than erase its edge.
        if !inside(shifted,size) || !clean_layer(shifted) {return miss;}
        if geo_owner(shifted)!=0u && clean_tag(shifted)!=tag {return miss;}
    }
    var packed=textureLoad(geo_source,now,0).r;
    var opacity=projected_opacity;
    if geo_light.common_active.x!=0u {
        let sh=textureLoad(geo_common_shadow,now,0);
        if sh.b!=0u {
            packed=sh.r|(sh.g<<8u);
            // A tracked moving NCK shadow will be reprojected. Keep its
            // static/soft component, not a second copy of its old position.
            let st=clean_tag(now);
            var active_opacity=sh.b;
            if st>0u && st<=128u && clean_shadow(now,st) && params.actor_vectors[st-1u].z!=0 {
                active_opacity=sh.a;
            }
            opacity=max(opacity,active_opacity);
        }
    }
    return Candidate(shade_geometry(packed,now)*(1.0-f32(opacity)/256.0),0.0);
}
fn shadow_projected(q:vec2<i32>,tag:u32,size:vec2<i32>)->bool {
    if params.geometry==0u || tag==0u || tag>128u || !clean_layer(q) {return false;}
    let v=params.actor_vectors[tag-1u];
    if v.z==0 {return false;}
    let now=q-vec2<i32>(round(vec2<f32>(v.xy)*params.phase))+v.xy;
    if !inside(now,size) {return false;}
    return clean_shadow(now,tag);
}
fn compose(in: VertexOut) -> vec3<f32> {
    let size = vec2<i32>(textureDimensions(cpu_final));
    let coord = clamp(vec2<i32>(in.uv * vec2<f32>(size)), vec2<i32>(0), size - vec2<i32>(1));
    let final_pixel = textureLoad(cpu_final, coord, 0).r;
    let before_overlay = textureLoad(cpu_reference, coord, 0).r;
    if final_pixel != before_overlay {
        return unpack565(final_pixel);
    }
    let sub=fract(in.uv*vec2<f32>(size));
    let current = hd_color(coord,sub,textureLoad(lit_world,coord,0).rgb);
    if params.phase >= 1.0 { return current; }
    let cam = vec2<i32>(params.dx,params.dy);
    // Project exact actor silhouettes first, even where old coarse motion
    // cells overlap. If two projected actors claim a pixel, keep the current
    // ordered frame instead of guessing their depth at an intermediate time.
    let grid_half=i32(textureDimensions(motion_grid).y)/2;
    let list=textureLoad(motion_grid,coord/16+vec2<i32>(0,grid_half),0);
    if list.x!=0u && list.x!=255u {
        var count=0u;
        var shadow_coverage=false;
        var matched_color=vec3<f32>(0.0);
        for (var i=0u;i<4u;i=i+1u) {
            if list[i]==0u {break;}
            var hit=geometry_candidate(coord,list[i],cam,size,sub);
            if hit.error!=0.0 {hit=tagged_candidate(coord,list[i],size,sub);} // original fallback
            if hit.error==0.0 {count+=1u;matched_color=hit.color;}
            if shadow_projected(coord,list[i],size) {shadow_coverage=true;}
        }
        // Opaque actor coverage takes precedence. Shadows are a separate
        // black 50% coverage layer (union, never double-darkened).
        if count==1u {return matched_color;}
        if count>1u {return current;}
        if params.geometry!=0u {
            let base=layer_background(coord,cam,size,select(0u,128u,shadow_coverage));
            if base.error==0.0 {
                return base.color;
            }
        }
    }
    var best = candidate(coord,cam,size,sub);
    let cell = textureLoad(motion_grid,coord/16,0);
    if cell.b == 1u {
        let actor = vec2<i32>(cell.rg)-vec2<i32>(128);
        if any(actor != cam) {
            let alternate = candidate(coord,actor,size,sub);
            // Within a directly observed actor region, prefer its vector on
            // equal confidence rather than erasing a moving silhouette.
            if alternate.error <= 0.14 && alternate.error <= best.error + 0.001 { best = alternate; }
        }
    }
    if best.error <= 0.14 { return best.color; }
    if list.x!=0u && list.x!=255u {
        let revealed=vacated_edge(coord,cam,size);
        if revealed.error==0.0 {return revealed.color;}
    }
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
