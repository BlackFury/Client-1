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
struct LightParams {
    mode: u32, mask: u32, step: u32, sprite_count: u32,
    // Small parallel table of 36 actor tags, padded as vec4 uniforms.
    actor_tags: array<vec4<u32>,264>,
    common_active: vec4<u32>,
}
@group(0) @binding(0) var source: texture_2d<u32>;
@group(0) @binding(1) var lightmap: texture_2d<u32>;
@group(0) @binding(2) var<uniform> light_params: LightParams;
struct SpriteDraw {
    offset_words: u32, x: u32, y: u32, width: u32, height: u32,
    format: u32, keyed: u32, low: u32, high: u32,
}
@group(0) @binding(3) var sprite_owners: texture_2d<u32>;
@group(0) @binding(4) var<storage, read> sprite_draws: array<SpriteDraw>;
@group(0) @binding(5) var<storage, read> sprite_pixels: array<u32>;

@group(0) @binding(6) var common_shadow: texture_2d<u32>;

fn prelight_pixel(pos: vec2<i32>) -> u32 {
    let base = textureLoad(source, pos, 0).r;
    if light_params.common_active.x!=0u {
        let sh=textureLoad(common_shadow,pos,0);
        // Prevalidated unshadowed background. One common coverage, never
        // repeated black blending, regardless of how many shadows overlap.
        if sh.b!=0u {return sh.r|(sh.g<<8u)|(sh.b<<16u);}
    }
    if light_params.sprite_count == 0u { return base; }
    let encoded = textureLoad(sprite_owners, pos, 0).r;
    let owner = encoded & 16383u;
    if encoded==65535u || owner == 0u || owner > light_params.sprite_count { return base; }
    let draw_index=owner-1u;
    let actor_tag=light_params.actor_tags[draw_index/4u][draw_index%4u];
    let d = sprite_draws[draw_index];
    let xy = vec2<u32>(pos);
    if xy.x < d.x || xy.y < d.y { return base; }
    let sprite_pos = xy - vec2<u32>(d.x,d.y);
    if sprite_pos.x >= d.width || sprite_pos.y >= d.height { return base; }
    let sprite_index = sprite_pos.y * d.width + sprite_pos.x;
    if d.format == 1u {
        // Original RAW RGB565: two consecutive 16-bit pixels per u32,
        // including clipped odd widths. Apply the original inclusive color key.
        let index = d.offset_words + sprite_index / 2u;
        if index >= arrayLength(&sprite_pixels) { return base; }
        let packed = (sprite_pixels[index] >> ((sprite_index & 1u) * 16u)) & 65535u;
        if d.keyed != 0u && packed >= d.low && packed <= d.high { return base; }
        return packed | (actor_tag << 24u);
    }
    if d.format==2u {
        let index=d.offset_words+sprite_index*2u;
        if index+1u>=arrayLength(&sprite_pixels) || (sprite_pixels[index+1u]&3u)==0u {return base;}
        // Retain the exact pre-light legacy result for the comparison and
        // fallback. HD and alpha compositing occur in the final shader.
        return (sprite_pixels[index]&65535u)|(actor_tag<<24u);
    }
    if d.format != 0u && d.format != 3u { return base; }
    let index = d.offset_words + sprite_index;
    if index >= arrayLength(&sprite_pixels) { return base; }
    let rgba = sprite_pixels[index];
    let coverage=rgba >> 24u;
    // 128/129 are both genuine full shadow coverage; the distinction is
    // only for checking the unchanged historical CPU checker reference.
    // Restore the exact captured background and flag a black 50% blend.
    if coverage == 128u || coverage == 129u {
        return (rgba & 65535u) | (128u<<16u);
    }
    if coverage != 255u { return base; }
    // CPU upload is deliberately zero at owned pixels: resolve the original
    // NCK mask color directly on the GPU, then shade with the normal lightmap.
    return (actor_tag << 24u) | (((rgba & 255u) >> 3u) << 11u) |
           ((((rgba >> 8u) & 255u) >> 2u) << 5u) |
           (((rgba >> 16u) & 255u) >> 3u);
}

fn unpack565(p: u32) -> vec3<f32> {
    let r = (p >> 11u) & 31u;
    let g = (p >> 5u) & 63u;
    let b = p & 31u;
    return vec3<f32>(vec3<u32>((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u)) / 255.0;
}
@fragment
fn fs_light(in: VertexOut) -> @location(0) vec4<f32> {
    let pos = vec2<i32>(in.position.xy);
    let packed_sample = prelight_pixel(pos);
    let p = packed_sample & 65535u;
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
    // Black alpha=0.5 over the lit RGB8 background, in the same display
    // color space as the legacy 50%-coverage black dither. No checker parity.
    let color=unpack565(shaded);
    let tag=packed_sample >> 24u;
    // The alpha byte of the internal lit texture is not output transparency:
    // final composition reads RGB only. 255 denotes untracked geometry.
    let identity=select(1.0,f32(tag)/255.0,tag>0u && tag<=128u);
    return vec4<f32>(color * (1.0-f32((packed_sample>>16u)&255u)/256.0), identity);
}
