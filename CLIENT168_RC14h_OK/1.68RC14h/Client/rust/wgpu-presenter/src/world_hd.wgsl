// GPU-resident RGBA8 cache, addressed by the historical ownership mask.
// The first 256 words are per-draw records; remaining words are RGBA8 texels.
// HD cannot expand geometry, overwrite a later CPU operation or alter shadows.
// Pilot V11: compose the real straight-alpha layers in legacy draw order,
// including artwork in cells outside the old mask. Only an independently
// certified backdrop (including an exact same-actor chain) can be exposed.
fn actor_hd_sample(index:u32,pos:vec2<i32>,sub:vec2<f32>)->vec4<f32> {
    let d=geo_draws[index];let rec=index*8u;
    let xy=pos-vec2<i32>(i32(d.x),i32(d.y));
    if any(xy<vec2<i32>(0)) || any(xy>=vec2<i32>(i32(d.width),i32(d.height))) {return vec4<f32>(0.0);}
    let offset=hd_data[rec];let w=hd_data[rec+1u];let h=hd_data[rec+2u];let scale=hd_data[rec+3u];
    if offset<256u || scale!=4u || hd_data[rec+7u]==0u {return vec4<f32>(0.0);}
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
fn actor_hd_composite(pos:vec2<i32>,sub:vec2<f32>,encoded:u32)->vec4<f32> {
    if geo_light.common_active.y==0u || encoded==255u || (encoded&192u)==0u {return vec4<f32>(0.0);}
    let owner=encoded&63u;
    if owner>geo_light.sprite_count {return vec4<f32>(0.0);}
    var group=0u;
    if owner!=0u {
        group=hd_data[(owner-1u)*8u+7u];
        if group==0u || ((group&256u)!=0u && (encoded&128u)!=0u) {return vec4<f32>(0.0);}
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
    for(var i=0u;i<geo_light.sprite_count;i=i+1u) {
        let g=hd_data[i*8u+7u];
        // On a multilayer certified cell a missing/unstaged legacy piece
        // is not transparent: retain the original reconstruction.
        if (encoded&128u)!=0u && i<owner && g!=group && actor_legacy_writes(i,pos) {return vec4<f32>(0.0);}
        if g==0u || (owner==0u && (g&256u)!=0u) {continue;}
        let rgba=actor_hd_sample(i,pos,sub);
        if rgba.a<=0.0 {continue;}
        if group!=0u && g!=group {return vec4<f32>(0.0);}
        group=g;
        color=mix(color,rgba.rgb*factor,rgba.a);
    }
    // A real actor owner may disappear at a transparent HD edge. A bare
    // backdrop without any contributing artwork must stay on the old path.
    if group==0u {return vec4<f32>(0.0);}
    return vec4<f32>(color,1.0);
}

fn hd_color(pos:vec2<i32>,sub:vec2<f32>,legacy:vec3<f32>)->vec3<f32> {
    if arrayLength(&hd_data)<=256u || geo_light.sprite_count==0u {return legacy;}
    // An apparent opaque owner under a later certified shadow must not
    // replace its visible common-shadow result with an unshadowed HD pixel.
    if geo_light.common_active.x!=0u && textureLoad(geo_common_shadow,pos,0).b!=0u {return legacy;}
    let encoded=textureLoad(geo_owners,pos,0).r;
    if geo_light.common_active.y!=0u && (encoded&192u)!=0u {
        let actor=actor_hd_composite(pos,sub,encoded);
        if actor.a>0.0 {return actor.rgb;}
    }
    let id=encoded&63u;
    if encoded==255u || id==0u || id>geo_light.sprite_count {return legacy;}
    let record=(id-1u)*8u;
    let offset=hd_data[record];
    if offset<256u {return legacy;}
    let w=hd_data[record+1u];let h=hd_data[record+2u];let scale=hd_data[record+3u];
    let d=geo_draws[id-1u];
    let xy=pos-vec2<i32>(i32(d.x),i32(d.y));
    if any(xy<vec2<i32>(0)) || any(xy>=vec2<i32>(i32(d.width),i32(d.height))) {return legacy;}
    var explicit_backdrop=false;
    var effect_opacity=1.0;
    var effect_background=0u;
    if d.format==2u {
        let i=d.offset_words+(u32(xy.y)*d.width+u32(xy.x))*2u;
        if i+1u>=arrayLength(&geo_pixels) {return legacy;}
        let flags=geo_pixels[i+1u];
        if (flags&3u)!=1u {return legacy;} // legacy selection contour
        explicit_backdrop=true;
        effect_background=geo_pixels[i]>>16u;
        effect_opacity=f32((flags>>16u)&255u)/255.0;
    }
    if d.format==0u {
        let i=d.offset_words+u32(xy.y)*d.width+u32(xy.x);
        if i>=arrayLength(&geo_pixels) || geo_pixels[i]>>24u!=255u {return legacy;}
    }
    let texel=(vec2<u32>(xy)+vec2<u32>(hd_data[record+4u],hd_data[record+5u]))*scale+
        min(vec2<u32>(sub*f32(scale)),vec2<u32>(scale-1u));
    if texel.x>=w || texel.y>=h {return legacy;}
    let x=select(texel.x,w-1u-texel.x,hd_data[record+6u]!=0u);
    let at=offset+texel.y*w+x;
    if at>=arrayLength(&hd_data) {return legacy;}
    let rgba=unpack4x8unorm(hd_data[at]);
    // Straight alpha over verified original backdrop; otherwise stay exact.
    let opacity=rgba.a*effect_opacity;
    if opacity<1.0 && !explicit_backdrop && (encoded&64u)==0u {return legacy;}
    var factor=vec3<f32>(1.0);
    if geo_light.mode==1u {
        factor=vec3<f32>(1.0/f32(1u<<geo_light.step));
    } else {
        let light=textureLoad(geo_lightmap,pos/2,0).r;
        factor=vec3<f32>(vec3<u32>((light>>10u)&31u,(light>>5u)&31u,light&31u))/32.0;
    }
    let rgb=rgba.rgb*factor;
    if opacity>=1.0 {return rgb;}
    let packed=select(textureLoad(geo_source,pos,0).r,effect_background,explicit_backdrop);
    var background=0u;
    if geo_light.mode==1u {
        background=(packed>>geo_light.step)&geo_light.mask;
    } else {
        let light=textureLoad(geo_lightmap,pos/2,0).r;
        let r=(((packed>>11u)&31u)*((light>>10u)&31u))>>5u;
        let g=(((packed>>5u)&63u)*((light>>5u)&31u))>>5u;
        let b=((packed&31u)*(light&31u))>>5u;
        background=(r<<11u)|(g<<5u)|b;
    }
    return mix(unpack565(background),rgb,opacity);
}
