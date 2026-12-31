// GPU-resident RGBA8 cache, addressed by the historical ownership mask.
// The first 2048 words are per-draw records; remaining words are RGBA8 texels.
// HD cannot expand geometry, overwrite a later CPU operation or alter shadows.
fn hd_color(pos:vec2<i32>,sub:vec2<f32>,legacy:vec3<f32>)->vec3<f32> {
    if arrayLength(&hd_data)<=2048u || geo_light.sprite_count==0u {return legacy;}
    // An apparent opaque owner under a later certified shadow must not
    // replace its visible common-shadow result with an unshadowed HD pixel.
    
    let encoded=textureLoad(geo_owners,pos,0).r;
    let id=encoded&16383u;
    if encoded==65535u || id==0u || id>geo_light.sprite_count {return legacy;}
    let record=(id-1u)*8u;
    let offset=hd_data[record];
    if offset<2048u {return legacy;}
    let w=hd_data[record+1u];let h=hd_data[record+2u];let scale=hd_data[record+3u];
    let d=geo_draws[id-1u];
    var shadow_factor=1.0;
    if geo_light.common_active.x!=0u {
        let opacity=textureLoad(geo_common_shadow,pos,0).b;
        if opacity!=0u {
            if d.format!=3u {return legacy;}
            shadow_factor=1.0-f32(opacity)/256.0;
        }
    }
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
    if d.format==0u || d.format==3u {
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
    if opacity<1.0 && !explicit_backdrop && (encoded&16384u)==0u {return legacy;}
    var factor=vec3<f32>(1.0);
    if geo_light.mode==1u {
        factor=vec3<f32>(1.0/f32(1u<<geo_light.step));
    } else {
        let light=textureLoad(geo_lightmap,pos/2,0).r;
        factor=vec3<f32>(vec3<u32>((light>>10u)&31u,(light>>5u)&31u,light&31u))/32.0;
    }
    let rgb=rgba.rgb*factor*shadow_factor;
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
