# Rust client graphics modules

The existing Win32 client links one Rust static library (`t5c_client_pcx.lib`).
The crate name/path stays unchanged to avoid changing the existing MSBuild integration.

- `src/lib.rs`: PCX decoding and DirectDraw RGB16 blit.
- `src/indexed.rs`: generic indexed-pixel conversion and bounds checks shared by
  PCX and the sprite database.
- `src/nck.rs`: bounded NCK chunk decoding into aligned indexed sprite rows.
- `src/nck_draw.rs`: normal and mirrored packed NCK drawing on borrowed RGB16 buffers.
- `src/surface.rs`: owned CPU RGB565 buffers, clipped color fills and opaque/keyed/mirrored/scaled blits, including overlap-safe self copies.
- `src/sprite_blend.rs`: keyed RGB565 alpha blending with independent surface pitches.
- `src/sprite_glow.rs`: keyed lightening, edge glow and overlap modes with pitch-aware neighboring pixels.

The sprite integration is in `CV2Database::LoadSprite_DD` and
`CV2Database::LoadSpriteUnpack_DD`. The latter receives the real decoded buffer
size from both its callers (NCK-to-surface and ZIP-to-surface).
`CV2Database::LoadSprite_NCK` now calls the Rust NCK decoder for sprites expanded
into cached RGB16 surfaces. Rust preserves legacy row alignment, transparent
indices and the alternating shadow pattern; malformed streams are rejected before
writing. C++ still handles the outer zlib decompression, chooses palettes, sets
color keys, and locks and unlocks DirectDraw surfaces. The first successful call
is logged as `Rust NCK indexed decoder active`; invalid assets use the existing
missing-sprite fallback. `CV2Sprite::DrawNCKNormalSprite` and
`CV2Sprite::DrawNCKMirrorSprite` now call the shared Rust packed-run renderer
through `RustNckDraw.h`. C++ retains legacy sprite correction, clip/wrap setup,
and surface locks; Rust handles bounded chunk parsing, palette conversion,
normal/mirror pixels, shadow parity, overlap and outline behavior. Physical
surface bounds are checked even if legacy clip geometry extends outside it.
The first calls with actual pixel writes are logged as `Rust NCK normal draw active`
and `Rust NCK mirror draw active`. The two previous C++ TransAlphaImproved implementations (Sprite and CV2Sprite)
now call Rust through RustSpriteBlend.h. The adapter validates clipped bounds and
uses paired surface locks; tests compare the old unsigned packed-pixel
calculation across all alpha values and cover single-pixel widths and pitch.
The first successful client call is recorded as `Rust RGB565 alpha blend active`
in T5C-render.log. The glow path (CV2Sprite::TransAlphaGlow) now also calls Rust through
RustSpriteGlow.h. It preserves the legacy RGB16 color masks, shifts and
diagonal-neighbor test, but respects the locked source pitch and clips
neighborhoods safely. The first call is logged as `Rust RGB16 sprite glow active`.
Other rendering paths and the network protocol are unchanged.

Run the unit tests with:

```
cargo test --locked --manifest-path rust/pcx/Cargo.toml
```

The Windows workflow also builds the Win32 client and publishes the executable.
In-game regression checks: login screen and PCX loading, game interface/cursors,
character creation, entering the world, colored/mirrored sprites, movement,
and melee damage. The transparent color and RGB16 conversion should look the
same as the last working build. Watch the debugger output for
`T5C: indexed sprite conversion failed.` if assets fail to display.

Loading screens can also use `t5c_pcx_fit_rgb16`, which preserves aspect ratio
with a centered crop and fills the logical frame from the native PCX dimensions.
The original `t5c_pcx_blit_rgb16` API retains its clipping behavior.

The wgpu launch path now provides `NativeRgb565Surface` in place of a DirectDraw device. The compatibility interface (Lock/Unlock, Blt/BltFast, color key, GDI DC and lifetime) keeps existing C++ callers unchanged while Rust owns and copies RGB565 pixels. A surface needing text is promoted lazily to a matching top-down 16-bit GDI DIB. The legacy DirectDraw device remains available through the classic launch or `--t5c-dd-surfaces`; `T5C_RENDERER=wgpu` uses native surfaces by default. The native path logs `native Rust RGB565 surfaces active; DirectDrawCreate skipped`.
