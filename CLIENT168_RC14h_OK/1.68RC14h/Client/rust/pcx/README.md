# Rust client graphics modules

The existing Win32 client links one Rust static library (`t5c_client_pcx.lib`).
The crate name/path stays unchanged to avoid changing the existing MSBuild integration.

- `src/lib.rs`: PCX decoding and DirectDraw RGB16 blit.
- `src/indexed.rs`: generic indexed-pixel conversion and bounds checks shared by
  PCX and the sprite database.

The sprite integration is in `CV2Database::LoadSprite_DD` and
`CV2Database::LoadSpriteUnpack_DD`. The latter receives the real decoded buffer
size from both its callers (NCK-to-surface and ZIP-to-surface).
C++ still chooses palettes, unpacks assets, sets color keys, and locks and unlocks
DirectDraw surfaces. The Rust function writes only visible pixels. Existing
packed sprite drawing paths and the network protocol are unchanged.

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
