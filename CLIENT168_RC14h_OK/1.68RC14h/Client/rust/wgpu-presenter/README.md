# T5C experimental presentation bridge

This Win32 DLL presents the completed native RGB565 CPU frame using Rust/wgpu
(DX12 or Vulkan). It is **not** yet a GPU sprite renderer. SDL3 wraps the existing
Win32 game window; SDL3 now provides gameplay mouse and keyboard state by default.
Win32 character input and virtual-key shortcuts remain unchanged.
The legacy logical game frame and original window coordinate mapping remain intact.

Build on Windows: `cargo test --release --target i686-pc-windows-msvc` and
`cargo build --release --target i686-pc-windows-msvc` in this directory.

Copy t5c_wgpu_presenter.dll alongside T4C.exe. Both wgpu launchers always use
windowed RGB565 work surfaces regardless of the legacy Windowed checkbox.
Run Lancer-T5C-wgpu-fenetre.cmd to test the bridge, or
Lancer-T5C-wgpu-plein-ecran.cmd for the experimental borderless mode, without
changing the desktop resolution. The borderless option only applies when the
render-frame and selected monitor share exactly the same aspect ratio. The
borderless launcher automatically selects a matching supported logical frame
(1280x720 for 16:9, 1280x800 for 16:10, 1024x768 for 4:3) on the primary
monitor. An unsupported ratio leaves the client windowed, without distortion.
Existing window placement determines the final monitor.
The GPU scales the legacy frame; the world is **not rendered at native resolution**
yet. Windowed mode otherwise preserves the existing client stretch/cursor mapping.

The regular executable now uses wgpu by default (windowed); the supplied
launchers select windowed or borderless explicitly. The frame, sprites, terrain,
temporary surfaces and cursor use Rust-owned RGB565 buffers through a local C++
compatibility surface interface. No DirectDraw device, SDK header or import library
is needed by the renderer. GDI text surfaces are lazily promoted to matching RGB565
DIBs; if the presenter fails, a GDI fallback uses those same native pixels.
Disable XP compatibility and reduced-color mode when testing. T5C-render.log records
startup, actual adapter backend, first presented frame and any fallback.
The C++ startup/bridge traces fall back to %TEMP%\T5C-render.log if the game
directory is not writable.
The legacy keyed sprite alpha blend now calls a Rust raster module shared by
both Sprite and CV2Sprite. Its first successful call is logged as
"Rust RGB565 alpha blend active". The keyed lightening and edge-glow routines now also use Rust and record
"Rust RGB16 sprite glow active". The NCK decoder and normal/mirrored packed
NCK drawing also use Rust. The native surface path is logged as
"native Rust RGB565 surfaces active; no DirectDraw backend". Individual GPU sprite drawing remains future work. No network, world data, character, or server changes.

The packaged SDL3 3.2.28 x86 DLL is loaded from the executable directory.
SDL3 is required: missing or incompatible DLLs are rejected before the launcher
connects. Both gameplay input modules use SDL3; legacy DirectInput code,
headers, import library and optional backends have been removed from the client.
The host attaches to the existing HWND on its owner thread independent of the
wgpu presenter, provides drawable size, and observes SDL3 resize/focus/close
and input events. Win32 text and virtual-key macro dispatch are deliberately
retained to preserve AZERTY, accents and existing shortcut semantics.
The existing gameplay action engine consumes synchronized mouse/keyboard
snapshots. NumLock is sampled from SDL modifiers. The log markers "SDL3 input
ready; no DirectInput backend", "SDL3 mouse worker active", "SDL3 keyboard
active" and "SDL3 pressed key state consumed" confirm selection and use.
The previous T5C_SDL3, T5C_SDL3_MOUSE and T5C_SDL3_KEYBOARD opt-outs have been
retired. Use the regular windowed or borderless launcher; old rescue/historical
launchers can be deleted. Automatic native GDI graphics fallback remains
available if wgpu fails, without disabling SDL3 input. There are no server changes.
The caption is T5C - Le Jugement Ultime.
Audio: the T3 sound manager now submits PCM to one SDL3 playback device.
The existing VSB and WAV sources are unchanged in format; the playback engine
does not depend on either container. SDL3 mixes independent effect voices and
resamples mono/stereo 8/16-bit PCM. Music uses a bounded half-second refill queue.
Volume retains the old decibel scale, zero stops playback, and a restarted loop
starts at its beginning. Lack of an audio device permits the existing muted
startup path. T5C-render.log records the selected SDL audio driver, first effect
and music submission, queue errors and ordered audio teardown. DirectSound no
longer ships in the client. The SDL and video/audio subsystem lifetimes are
independent; the audio worker is joined before the device is closed.
Ogg Vorbis is now a real optional PCM source, decoded in Rust (Lewton 0.10.2,
pinned Cargo.lock). When the game asks for a sound ID, it first tries
`gamefiles/audio/s-<lowercase sound id>.ogg` (spaces remain, unsafe bytes are
escaped as ~hh). Missing or invalid overrides use the existing VSB lookup.
PCM is signed 16-bit mono/stereo; the compressed file is limited to 32 MiB,
validated for Ogg page integrity and a single logical stream. Streaming tracks
decode by packet with exact restart at loop boundaries and a bounded SDL3 queue.
A decode error after selection stops the affected voice; the VSB remains usable
by removing the override and restarting the client. The original VSB and its
startup integrity check are still required. Logs identify selection and actual
PCM delivery (`Rust Ogg Vorbis source selected`, `Rust Ogg Vorbis PCM supplied`).

Optional conversion (Python 3.8+ and FFmpeg with libvorbis on PATH):
- Double-click `Convertir-musiques-T5C.cmd` from the client directory to convert
  the known stereo music tracks from the installed decompressed VSB. The converter
  handles the historical 4 KiB page XOR still applied by DecriptVSB,
  and recognizes unencrypted development archives as a fallback.
- Or run `py -3 Convertir-audio-T5C.py --id "Sadness Music"` for only that track.
- `--list` lists IDs; for other effects give the known channel count explicitly
  (`--id "..." --channels 1`). The VSB index lacks channel metadata.
- Supply `--ffmpeg C:\path\ffmpeg.exe` if needed. The tool verifies sample
  rate, channels and EOS frame count, never modifies the VSB and skips existing
  .ogg files. Delete only the generated override to revert to VSB.
  Conversion is lossy (Vorbis quality 5); keep original resources as masters.
  The decoder's open/read/loop/reject and SDL3 playback are exercised by
  generated sine-wave fixtures, not the game's copyrighted audio assets.
  Third-party audio crate license texts are in Rust-audio-licenses/.
The legacy optional CD/MCI path and the existing VSB decompression logic have
not been migrated. No changes to the server or protocol.

If the target logical height has no loading PCX or character-menu background,
the client tries alternative installed variants (including 800). Backgrounds are
center-cropped to cover the logical frame without stretching; the game UI and
input coordinates are unchanged. The selected asset is recorded in T5C-render.log.

The two PCX phases first search historical names (`ISP800.PCX` at startup,
`LOAD800.PCX` when entering the world), and then numeric-only custom names.
The selected filename and phase are logged separately.

The initial character-to-world transition presents the world loading artwork
before requesting entry, then uses the same pack-aware PNG/PCX resolver
during world setup. It retains the last loading frame until the game drawing
thread can produce its first world frame, with a minimum visibility budget of
one second from the first presentation (no artificial wait if no artwork could
be loaded). The ready signal from the server remains unchanged; no packet
handler is delayed to satisfy the visibility budget. The transition is logged
under `world-loading` in T5C-render.log. Subsequent map changes do not use
this initial-entry visibility budget.



## First GPU sprite layer

The game draw thread can now present eligible static cursor sprites as a
separate RGBA texture. The RGB565 scene and its lighting are still rendered
on the CPU; this final sprite layer is composed in the same wgpu render pass
after the scene texture, with its own shader and color-key alpha. It preserves
the logical sprite offset, clipping and nearest-neighbor frame scaling. The
GPU texture is reused while the pixels remain unchanged; no GPU readback is
needed. The layer is limited to one final raw sprite (up to 512x512), so it
does not yet accelerate terrain or world objects. Animated combat cursors,
custom/drag cursors, special glow/transparency modes and screenshots keep the
historical CPU drawing path. If the optional presenter ABI or device fails,
the retained exact clipped sprite is replayed on the CPU.

The new layer is on by default when supported. Set `T5C_GPU_SPRITES=0` before
launching to compare with CPU sprite composition while keeping wgpu for the
frame. The first successful GPU sprite draw is recorded in T5C-render.log as
"first static RGBA sprite composed by GPU (color-keyed final layer)".
A previous presenter DLL without the optional export is still accepted.

## Resource archive reader (Rust)

The historical MemMapFile adapter now owns an opaque Rust file handle rather
than a C stdio handle. The Rust reader performs buffered read-only I/O, checks
64-bit logical ranges and exact reads, and preserves both archive conventions:
DDA graphics skip the four-byte prefix; VSB audio uses the original 4096-page
XOR key table at absolute offsets with a 16 MiB period. There is no C++ fallback.
The first successful nonempty read of each mode appears in T5C-render.log as
"Rust DDA archive reader active (4-byte header skipped)" or
"Rust VSB archive reader active (XOR)". Existing C++ ownership and game-resource
lookup/cache ownership and VSB creation remain unchanged. The original DDA archives remain
compatible; their decompression is now handled by the Rust module below.
The Win32 CI test compares every XOR page to the native C++ RandomTable and
checks DDA offsets, random/sequential reads, EOF rejection and file integrity.
No server or protocol change.


## Resource decompression (Rust)

All active zlib uncompress call sites in T4C.exe (launcher configuration reads,
zone/radar/GPS maps, DDA index, palettes, sprite outer/inner streams) now use
the pure Rust miniz_oxide 0.8.9 decoder. It verifies the RFC1950 Adler-32,
bounds output to the supplied capacity and preserves the exact decoded size,
including acceptance of trailing padding. No legacy zlib static objects are
linked into T4C.exe; CI checks its linker map. The original library remains
linked solely in the comparison test and the independently built legacy
T4CLauncher.dll. No resource format or protocol changes. Rust-resource-licenses/
contains the new dependency licenses.

Failed decoding is rejected before map/sprite copies; malformed launcher
configuration falls back to default settings (16 MiB per config buffer limit).
The first successful decode of each category is traced as
"Rust zlib decompression active: ..." in T5C-render.log. The Win32 test compares
against the original native library on generated data with all tested levels,
exact and larger output buffers, trailing padding, truncated/checksum-damaged
streams and insufficient capacity. Test in-game login, character selection,
maps/minimap, transitions, sprites/palettes and gameplay as usual.


## Resource index parsing (Rust)

The DID sprite index (332-byte records, XOR 0x99) and DPD palette index
(832-byte records, XOR 0x66) are parsed in Rust after existing compressed-file
checksum / MD5 checks. Rust decodes fixed fields using explicit little-endian
reads, preserves the original ACP identifier bytes and palette RGB data,
removes one trailing uppercase P from palette IDs, and retains record order.
Invalid fixed-layout records (unterminated names, invalid DDA file index,
empty palette ID) are skipped and counted; a truncated record layout is
rejected. The VSB index is read directly through the encrypted Rust archive
handle, validates the count and every payload range against the complete index
and physical file size, and preserves duplicate IDs and entry order. The
Rust index now retains a case-insensitive name lookup for the lifetime of the
database. DDA duplicates resolve to their last original record ordinal; VSB
duplicates resolve to their first (sound handles retain the original ordinal).
A byte-folding table from the native CRT preserves legacy identifier comparison
without Unicode conversion. Palette lookup preserves the reverse scan, strict
longest prefix, and numbered suffix rules, with the original default palette.
The duplicate C++ sprite and VSB metadata arrays and name maps are removed.
Sprite and VSB metadata remain in Rust indexes; Rust caches own opaque native
object addresses and reference counts at those same ordinals. The C++ native
objects and the native palette byte buffers remain in their original layouts. On lookup failure
the existing missing-resource behavior is retained.

T5C-render.log records "Rust DDA index parsed", "Rust palette index parsed",
and "Rust VSB index parsed" with entry counts; check for skipped or rejected
records on installed resources. CI exercises synthetic legacy C++ record
layouts and a VSB encoded with the original RandomTable over multiple 4KiB
pages, including duplicate IDs, exact RGB bytes, malformed inputs and PCM
reads. No format, resource files, server or network protocol changes.

CI compares the Rust lookup against historical C++ stricmp/strnicmp and
GetPal behavior, including duplicate names, reverse ties, numbered palettes,
missing names, case folding, and long VSB names. All three index log lines
now include "Rust lookup active".


## Software cursor ownership (SDL3 / Win32)

Once the game software cursor is initialized, SDL3 hides its native cursor
only while the pointer is over the visible foreground HWND client itself,
not the title bar, a native dialog/child, a covered window or another
monitor. The HWND owner handles HTCLIENT in either window mode and
reconciles SDL/native cursor visibility after polling events; no game
worker changes the Win32 cursor display counter. Focus loss and shutdown
restore the native cursor. T5C-render.log records "software cursor owns
game client" and "native cursor restored" when ownership changes. CI
exercises focus/edge/overlap policy, unexpected native-cursor restoration,
and real SDL3 hide/show state on the external Win32 HWND.

## Native sprite and VSB resource cache (Rust)

Rust owns stable ordinal slots, checked reference counts, cached native object
addresses, and the decision to release. C++ holds its existing database lock
through acquisition/decode/publication or release/eviction and remains solely
responsible for constructing and destroying native sprite and sound objects;
Rust never dereferences or deletes foreign addresses. A failed load cancels
only its own acquisition and never replaces an existing cached object.
The legacy sprite cache selects representations using the same palette rules
as before. Replaced representations remain alive until the last reference to
their resource ID, then all addresses are transferred once for native
destruction. Forced draining happens only during ordered shutdown; the
existing shutdown surface-release guard stays in place. VSB PCM chunk reads
keep the same encrypted archive handle and original sound ordinal. Ogg
overrides and the native audio playback buffer manager are unchanged.

The startup logs include "Rust sprite cache ready" and, if VSB is opened,
"Rust VSB cache ready"; shutdown statistics report references, publications,
cancellations and evictions before force-draining. CI tests Rust reference
counting, variant lifetime, rollback, invalid slots, overflow and shutdown;
a Win32 test publishes real C++ allocations, exercises concurrent sound
references, and checks exactly-once native destruction. Check repeated sprite
loading, equipment palettes, combat, zone changes, VSB-only sounds and exit.


## DDA sprite decoding (Rust)

The sprite loader decodes the 28-byte little-endian DDA header and its
historical field XOR constants in Rust. It converts the fixed-width metadata
to the existing native sprite header only after successful parsing. Signed
anchors, flags, palette indices, compression kinds and packed/unpacked
lengths retain their original semantics. The Rust archive reader also
decodes the outer payload directly into caller-owned storage for DD, NCK
and ZIP, keeping the exact 180-pixel raw/zlib threshold and 4-byte DDA
archive prefix. The nested ZIP indexed payload is decoded in Rust with
checked aligned row sizes and a bounded output; the NCK indexed expander
and direct drawing paths are unchanged. The compatibility renderer still
creates native surfaces, maps palettes and consumes the existing sprite
objects. No format, network or server changes.

CI compares synthetic DDA records against the original C++ XOR and zlib,
including signed offsets, raw/zlib threshold, NCK and nested ZIP pixels,
prefix, trailing capacity, malformed records and guarded output. The client
logs "Rust DDA sprite header decoder active", "Rust DDA sprite payload
decoder active" and, for expanded ZIP resources, "Rust ZIP indexed decoder
active". Check sprite alignment, animations, equipment, transparency, zone
changes and exit in-game.


## T5C resource packs (first visual and audio providers)

Native resources are ordinary files. The Rust resolver reads
`mods/enabled.txt` once per client process, with one pack directory ID per
line, first entry highest priority. Only explicitly enabled packs are
considered. IDs are ASCII letters/digits/hyphens/underscores (lowercase
directory names); blank/comment lines and invalid/duplicate IDs are ignored.
The manifest is bounded; missing manifest means no mods. Restart the client
after changing the load order.

Example:

```
mods/
  enabled.txt           # e.g. my-pack, then another-pack on next line
  my-pack/
    screens/startup.png
    screens/world.png
    audio/s-test effect.ogg
assets/
  screens/startup.png
  screens/world.png
  audio/s-test effect.ogg
gamefiles/audio/s-test effect.ogg  # previous converter output
```

Priority: every enabled pack in manifest order, then native `assets/`,
then the historical PCX loading screen or converted Ogg/VSB sound. Missing
or invalid PNG/Ogg candidates do not block fallback. The Ogg IDs follow the
existing converter's escaped naming convention. These are sound effects
using the VSB/Ogg source; other native music paths are not overridden yet.
No collision, world geometry, gameplay, network or server changes.

The PNG decoder uses the pinned standard Rust PNG crate, normalizing RGB,
RGBA, grayscale and indexed images to straight RGBA, including 16-bit
source normalization and palette alpha. The old 16-bit presentation path
receives a centered aspect-preserving crop composited against black. The
current Win32 implementation bounds decoded sides to 4096 (and encoded
files to 64 MiB); native RGBA textures and x64 are future steps, not required
for the initial pack provider. Animated PNGs are not yet supported.
The initial integration affects startup/world loading screens, not world
sprites or character selection artwork.

The distributed `mods/t5c-test/screens` directory contains two original
diagnostic PNGs, disabled by default. To test, copy `mods/enabled.example.txt`
to `mods/enabled.txt` (or append `t5c-test` to an existing list), restart,
and verify the blue startup screen and orange world screen. Remove the ID
to revert. Look for "PNG screen selected" in T5C-render.log. The normal
historical resource files remain necessary while conversion continues.
CI verifies real Rust PNG pixels in the native ImageTarget contract, mod
precedence, malformed fallback, native assets, and Ogg source selection
through the existing SDL3 playback test.

## Ordered GPU interface sprite tail

The final game-frame sprite layer now accepts up to eight independent raw
RGB565 sprites. The new additive `t5c_wgpu_queue_sprite` ABI copies each
source into a separate cached RGBA texture slot, with independent placement
and scissor. The renderer draws in submission order, after the base frame,
in one render pass. The original single-sprite ABI remains supported.

The game draw thread queues eligible DiskAccess, map-access and network
indicators, the existing code indicator, then the static cursor. Capture
requires a plain raw color-keyed/opaque blit. A CPU-only draw (including
the semi-transparent zone name or an animated/custom cursor) flushes earlier
commands back to the CPU before drawing, preserving original layer order.
Screenshots and rejected submissions also replay the full retained tail;
`T5C_GPU_SPRITES=0` still disables GPU sprite composition. Normal HUD
panels, font rendering, animated sprites, terrain and light remain in the
existing renderer. No server or network protocol changes.

Look for "first interface indicator composed by GPU" and "first ordered
GPU sprite batch presented" in T5C-render.log; these are emitted only after
a successful presentation that drew those commands. The indicators are
transient, and only eligible raw sprites trigger the new GPU diagnostics.
CI includes ordered CPU replay/capacity tests and a DX12 headless overlapping
two-sprite pixel test with keyed holes and fractional scaling.

## Native RGB565 frame textures

For the standard 16-bit RGB565 backbuffer, the presenter now uploads the
original little-endian 16-bit rows (including their real pitch) directly
to an R16Uint texture. The shader expands the channels using the same
integer rounding as the CPU reference, then handles the output format's
sRGB transfer function. Nearest-neighbor coordinates and the existing
ordered RGBA sprite pass remain unchanged. The visible frame requires
two bytes per source pixel instead of four; no full-frame RGBA conversion
is done on the CPU for this path.

If the adapter doesn't support the native integer texture/pipeline, the
input uses a different bit layout, or the row pitch is unusual, the existing
CPU RGBA converter remains active. Set `T5C_GPU_RGB565=0` before launch to
force that comparison path; this does not disable wgpu or GPU sprite layers.
No C ABI or server changes. The world, HUD and lighting still use the
legacy CPU renderer to generate the base RGB565 frame.

CI runs the same GPU upload and shader against all 65,536 RGB565 values
with padded rows, both linear and sRGB render targets, noninteger scaling
and a color-keyed GPU sprite above the native texture. In game, look for
"first native RGB565 frame decoded by GPU (no CPU RGBA expansion)" in
T5C-render.log. Check dark scenes, gradients, text, menus, screen loading,
and the cursor in fullscreen and windowed mode.

## Native RGBA8 cursor sprite (PNG resource packs)

The normal, unforced in-game cursor is the first sprite with an optional native
PNG replacement. Put a PNG in `mods/<pack-id>/sprites/cursor.png` (enable that
pack in `mods/enabled.txt`) or in `assets/sprites/cursor.png`. Priority is the
existing manifest order, then native assets, then the unchanged historical
cursor. Restart to reload. The file is decoded once into immutable Rust-owned
straight RGBA8 pixels; no RGB565 intermediate or background-flattening occurs.
The GPU composes it with the same ordered sprite pass, with full 8-bit alpha.
Use the top-left of the PNG as its logical hotspot; image size is unchanged.
Static PNGs up to 512x512 and 4 MiB are accepted; corrupt, oversized, animated
or completely transparent candidates are skipped. The limits bound memory,
not world or UI resolution. Attack, drag, custom and other cursors are not
overridden. Screenshots, CPU replay, unsupported GPU/ABI and rejected
commands deliberately use the historical cursor. `T5C_PNG_CURSOR=0` disables
only the replacement; `T5C_GPU_SPRITES=0` disables all GPU sprite composition.

The package contains a separate original turquoise diagnostic cursor at
`mods/t5c-cursor-test/sprites/cursor.png`, disabled by default. Append
`t5c-cursor-test` to `mods/enabled.txt` (preserving prior pack IDs), or copy
`mods/enabled-cursor.example.txt` to `mods/enabled.txt` if no list exists.
Remove that ID to undo. The existing screen test pack remains unchanged.

Diagnostics in T5C-render.log (once per process or first successful draw):
- `cursor-png: selected ... (WxH straight RGBA8; N rejected candidates)`
  or no valid PNG / explicitly disabled. Selection is distinct from rendering.
- `native RGBA8 sprite ABI available` or disabled/unavailable.
- `first native RGBA8 PNG sprite composed by GPU (straight alpha, no RGB565 intermediate)`.
- Native RGBA staging failure logs fallback and disables only the PNG path;
  the ordinary wgpu and historical sprite render paths remain usable.

CI covers pack precedence/invalid fallback, file limits, stable C ABI view,
exact PNG RGBA bytes including partial alpha, and headless GPU composition of
straight RGBA pixels over historical RGB565 sprites. The existing full-frame
RGB565 exhaustive parity test still runs. No protocol/server changes.

## Native RGB565 sprite textures

Eligible ordered tail sprites (cursor and raw interface status indicators)
now use two bytes per pixel in an R16Uint texture, without CPU RGBA expansion.
Rust copies only visible row bytes into the bounded slot cache; the shader
compares the original inclusive 32-bit color key before rounding RGB channels.
sRGB and linear targets are handled independently. The slot cache also tracks
texture format, so switching between a legacy sprite and a native PNG at the
same size cannot reuse an incompatible texture/bind group. Key changes update
the uniform even when the pixels are unchanged.

If the adapter doesn't support R16Uint, or its optional pipeline fails
validation, the existing RGBA conversion remains available. Set
`T5C_GPU_PACKED_SPRITES=0` to compare with the previous sprite path without
turning off wgpu, native framebuffer textures, or PNG alpha composition.
No change to the C ABI, gameplay, protocol, input, or asset formats.
This concerns the small ordered tail layer, not terrain, animated world sprites,
or HUD operations still rendered into the CPU framebuffer.

Diagnostics in T5C-render.log:
- `presenter build commit <SHA>` identifies the compiled presenter from this CI.
- `native RGB565 sprite pipeline ready (R16Uint; shader color key)` or fallback reason.
- `first native RGB565 sprite composed by GPU (R16Uint, shader color key, no CPU RGBA expansion)`
  is emitted after the first actual present using a packed sprite.
- The batch trace separates packed RGB565, native RGBA and CPU-expanded counts.

The headless test compares every RGB565 value as a frame and a sprite, on
linear and sRGB render targets, against the preserved CPU path, including
inclusive key ranges, inverted/out-of-range keys, padded rows, mixed PNG and
packed composition, fractional scaling, clipping, and slot format changes.

## World sprite migration groundwork (opt-in observation only)

The normal world update is split into distinct stages: terrain/water,
animated overlays, selection, shadows, ordered objects/body parts, overlap,
weather, legacy CPU lighting/zoom and post-light text/indicators. Draw order
must remain intact, particularly before the pre-light surface is transformed
into the final backbuffer. Appending all world sprites to the final layer
would be incorrect.

The new Rust value-only command capture samples the existing
`CV2Sprite::DrawSpriteN` and `DrawSpriteNSemiTrans` dispatchers during normal
`TileSet::UpdateView` only. It records actual draw-call order, phase, target
class, resource format, dimensions, origin/offsets, clipping/wrap, effects
and alpha. Animated and multipart characters that call these dispatchers are
observed at their actual selected frame/body-part draw, not re-simulated.
The CPU draw still executes unchanged. This is diagnostic intent metadata,
not pixel capture or a replayable GPU command buffer. Direct blits, GDI,
lighting and other operations outside those dispatchers are not included;
phase markers identify boundaries, not all intervening operations.

Start `Lancer-T5C-diagnostic-monde.cmd` for the opt-in sample, in windowed
mode; use `Lancer-T5C-diagnostic-monde.cmd plein-ecran` from CMD for borderless,
or set `T5C_WORLD_CAPTURE=1` before using the usual launchers. By default
capture is disabled. Normal rendering is unchanged both ways.
The first normal update and every ~5 seconds emit a bounded summary to
T5C-render.log. No resource names, addresses, pixels or persistent texture
identities leave this scope. An immutable copy of each command is kept in
Rust only until the sample ends, capped at 8192; overflow and incomplete
updates are explicit. The name tag and order digest are only diagnostic,
not texture cache keys or proof of pixel parity. Conservative raw/NCK counts
exclude mirrored/wrapped/special or otherwise unsupported geometry; the
counts identify candidates for future study, not GPU draws. Phase counts
describe captured dispatcher calls (not all operations or unique objects).

The world-capture log records logical resolution, sample number, completion,
retained/dropped commands, raw/NCK/other counts, prelight/backbuffer/other
targets, candidate counts, effects, per-phase distribution, invalid phase
transitions and order digest. No network/protocol changes.


### Offscreen pre-light GPU world sprite parity

The December 22 world capture observed 421 V2Sprite draws across 28 sampled
updates, 420 of them on the pre-light surface. 71 were conservative
RAW/NCK candidates. The next step is deliberately separate from final-layer
HUD and cursor sprites: compare one actual non-mirrored, unscaled, plain RAW
BltFast per sampled frame using the exact already-clipped source/destination
rectangles and surface color key. Copy the region before the CPU blit, its
source pixels and the same destination region afterward; all surface locks
are released before GPU work. After a complete update, the presenter composes
the base and RAW sprite into an independent temporary RGBA8Unorm offscreen
texture using native R16Uint upload and shader keying. A padded GPU readback
is compared pixel-for-pixel against the CPU RGB565 result expanded to RGBA8.
The existing CPU world, lighting, zoom, HUD, presentation and protocol remain
authoritative. No screenshot or raw pixel file is written.

Use the diagnostic launcher (explicit --t5c-world-diagnostic, overrides
stale environment variables), or opt in using T5C_WORLD_CAPTURE=1 with the
ordinary launcher. Avoid persistent setx values; the explicit mode wins.
Set T5C_WORLD_GPU_PROBE=0 for metadata-only capture, or T5C_WORLD_CAPTURE=0 to
disable both on the next launch. Normal launch defaults to no diagnostics.
The log contains world-gpu-probe lines: geometry, keyed/opaque mode, examined
pixels, actual CPU changes, transparent count, mismatches and PASS/FAIL.
Skipped frames and unavailable/rejected GPU paths are explicit. An unsupported
native packed path is not a pass; a probe ABI failure disables further GPU
probes in that process without disabling the normal presenter. A successful
probe verifies only its sampled region and operation, not the complete world.
The bounded GPU readback is diagnostic (up to 250 ms of polling, plus driver
and allocation time); it is not the eventual no-readback render path.


### Ordered pre-light RAW world batches (after single-sprite validation)

The previous build passed 15/15 real Vulkan region comparisons (23,212
compared pixels; zero mismatches). This build extends the diagnostic to a
full logical pre-light texture and up to eight actual RAW sprites in order.
Each sampled update examines at most 16 eligible BltFast calls; the exact
CPU call still executes once. CPU snapshots are tightly packed, bounded to
2048x2048 (each sprite <=512x512). Only extend a run when the entire visible
pre-light frame immediately before the next eligible draw equals the frame
after the last eligible draw, byte for byte. Intervening visible CPU writes,
including those outside the next sprite rectangle and not recorded by
V2Sprite, form a barrier. Capture failures also split the run. The longest
run is replayed (ties favor overlapping rectangles). Zero-length and
out-of-bounds inputs are rejected by both the C++ capture and Rust batch ABI.

At frame completion, upload one base RGB565 frame and the actual cropped
sprite payloads to separate packed GPU slots, compose in draw order into one
temporary RGBA8 intermediate texture, and compare the entire result with
the CPU frame captured after the final selected draw. The normal renderer
and the server protocol are unchanged. The diagnostic only, not the
production rendering path, reads back from the GPU. Extra CPU copies and
GPU readback can cause an occasional opt-in diagnostic pause.

The world-gpu-probe log now includes sprites (batch length), overlaps
(intersecting rectangle pairs, not necessarily opaque pixels), candidates,
captured, barriers, rejected, logical dimensions, pixels (all compared
logical frame pixels), sprite_pixels (sum of actual cropped sprite input
pixels), cpu_changed, transparent (sum over commands), mismatches, parity and
elapsed_ms. A singleton pass is not proof of multi-sprite parity; seek
sprites>=2, ideally overlaps>=1, and mismatches=0. The shader test also
compares overlapping draws and verifies that reversing their order produces
a detectable mismatch. The same opt-in environment and launcher apply.

### Mixed RAW + NCK pre-light GPU diagnostic

The validated ordered RAW probe now includes the real normal and mirrored
NCK call sites. The authoritative CPU draw still executes exactly once.
Rust replays the original packed runs and palette into a tight RGBA8 mask,
without reading CPU-result pixels. The two-pass run walker preserves
historical clipping, outlines (including writes beyond the nominal sprite),
invisible/overlap flags and shadow phase from the actual destination pitch
and base address. Alpha 0 means no write; opaque black is a real write.
Palette colors are expanded from the historical RGB565 values for exact
comparison, not a claim of higher color precision.

Up to 16 candidates per sample (at most eight RAW, reserving room for NCK),
eight commands per batch. Prefer a batch containing NCK, then longer batches
and overlaps. Continue to require exact full-frame continuity, with barriers
for unobserved writes. The mixed GPU path accepts native packed RGB565 and
RGBA8 coverage masks in order, compares the full pre-light frame, and rejects
GPU fallback or invalid formats. Existing single/RAW batch ABI exports remain
available. No production renderer, server or gameplay change.

Set T5C_WORLD_CAPTURE=1 with the usual wgpu launcher to enable sampling.
world-gpu-probe reports raw, nck, nck_normal, nck_mirror, nck_shadow_writes,
overlap count and full-frame parity. world-nck-probe separately reports
attempts, decoded masks, no-ops, and rejected candidates. A RAW-only pass
does not validate NCK. Walk near NPCs/players and change facing, ideally get a
mixed overlapping batch with both formats and zero mismatches. Diagnostic
readback/copies may cause short pauses. Unsupported operations remain CPU.

### First opt-in live NCK world patch

The last real-game Vulkan run passed all 31 full-frame comparisons
(31,744,000 pixels, 227 NCK sprite draws including 103 mirrored, 320
overlapping rectangle pairs and two mixed RAW/NCK batches). The 175
intervening CPU write barriers and the absence of sampled NCK shadow writes
mean it is not safe to defer entire world batches yet.

`Lancer-T5C-GPU-monde.cmd` passes --t5c-world-live explicitly (windowed; use
the argument plein-ecran for borderless). This overrides inherited
T5C_WORLD_CAPTURE=1 and survives the client restart. The diagnostic launcher
explicitly selects diagnostic mode. The world-launch log line reports the
effective mode, its source and the two environment flags independently. The normal launchers remain
unchanged. This is a true, conservative GPU replacement of at most one
eligible NCK draw per normal world frame, with at most two eligibility
attempts. It does NOT run the direct CPU NCK draw after successful publication.
The source is the original packed run stream and palette; only the clipped
sprite extent and its current RGB565 background are uploaded. Shadow-writing
NCK cases remain CPU until sampled in Vulkan gameplay. Other sprite types,
world effects, terrain, lighting and subsequent legacy drawing remain CPU.

The GPU composes into RGBA8 using the same tested pipelines as the parity
probe. The readback is verified exactly (including transparent preservation,
opaque black and lossless RGB565 expansion/repacking); output consists of
actual GPU bytes repacked to RGB565, not software-composited pixels.
The live surface is unlocked during GPU submit/poll. On relock all original
rows and the layout must still match before any byte is overwritten; row
padding is untouched. Rejected geometry, allocation failure, concurrent
change, or GPU timeout/error fall back synchronously to the original CPU draw.
The GPU live path is disabled for the draw thread after its first GPU failure;
normal wgpu presentation and the previous diagnostic remain independent.
Live mode now submits at most one asynchronous readback at a time.
It polls once on later draw calls and uses the existing CPU draw immediately
if no verified result exactly matches the current RGB565 background, RGBA
mask and dimensions. No polling loop or sleep in the live drawing path.
A bounded 16-entry, 8 MiB exact-content LRU cache retains verified GPU bytes;
a changed background, mask or geometry cannot reuse a stale patch.
A readback still incomplete after 2 seconds across frames disables live
patches safely, without waiting two seconds on the draw thread. GPU/driver
calls may still stall; this is a transitional hybrid path, not fully GPU
resident rendering. Diagnostic samples, if enabled simultaneously, use
the original CPU reference path instead of live draws. The asynchronous
ABI has a different export name to ensure an old DLL cannot publish pending
or uninitialized bytes. The old synchronous symbol remains for compatibility.

The world-gpu-live lines are cumulative for the draw thread: pending CPU fallbacks, high-resolution timing in total_us/max_us, frames, attempts,
applied (actual GPU patch writes), normal/mirror, committed_pixels, fallback,
rejected, shadows_deferred, gpu_failed, conflicts, lock_errors, elapsed
total/max milliseconds and disabled. A successful live test requires applied
greater than zero, both orientations where encountered, no GPU failure
or visual regressions, and normal shutdown. Pending CPU fallback is normal
on content changes; a high reuse ratio is not guaranteed. Later ordered GPU
batches and GPU-resident lighting will remove the hybrid readback entirely.


## Resident world lighting and final composition

The usual `Lancer-T5C-GPU-monde.cmd` now selects a GPU-resident lighting
pass and composition, not the synchronous or cached NCK readback path.
The CPU pre-light surface and the original RGB555 lightmap (or simplified
shift/mask mode) are uploaded once per eligible logical frame. wgpu writes
the lit world to a persistent RGBA8 texture, then composites actual
post-light CPU changes (text, effects, HUD) over that texture and renders
the existing GPU cursor/interface layer last. No live GPU readback occurs.
The CPU lighting calculation and complete CPU frame are still retained
as the compatibility reference for later CPU drawing and fallback.
The exact pixel selection uses the full CPU final pixel versus the CPU
lighting reference; if it changed, the CPU final pixel wins. The world
lighting comes from the actual GPU texture where it did not change.
Both historical light modes, linear/sRGB output, overlay priority and
a negative control proving real GPU output are covered by headless tests.
Nonzero camera offsets, zoom, unsupported dimensions and an older DLL
continue to use the full CPU path. The current sprite draws before lighting
remain CPU: the resident world target is the destination for subsequently
migrating ordered sprite drawing without a readback. A legacy explicit
T5C_WORLD_GPU_PATCH_LEGACY=1 opt-in can still exercise the previous hybrid
NCK proof path; it is not part of the normal resident renderer.
Logs: world-resident presented counts confirm actual resident frames
submitted to the swapchain (not just staged). No network changes.


### Resident NCK sprite ownership and GPU color reconstruction

The live world launcher now captures up to 16 ordinary normal/mirrored NCK
masks, at most 24 attempts and 4 MiB of mask data per logical frame. These
are decoded from the original NCK run stream and palette, not cropped from
the composited CPU world. With the full pre-light RGB565 CPU source copied
for presentation, a reverse-order ownership pass validates each opaque sprite
pixel against the actual source. A later unobserved write with a different
value stays CPU, transparent pixels remain untouched, and opaque black stays
a genuine write. The copied source is then deliberately cleared at validated
owned pixels. The R8Uint ownership map, compact ordered draw descriptors and
original RGBA mask data are uploaded without readback. The light shader must
resolve the NCK color at each owned pixel **from the sprite data**, not from
the CPU frame. The complete historical CPU frame is still maintained for
unported effects, CPU lighting reference and fallback; special/shadow/RAW
draws remain in that path. The GPU does not yet decode packed NCK runs or
replace the CPU visibility/order calculation.

The normal resident path without selected sprites is unchanged. Set
T5C_WORLD_GPU_NCK=0 before the launcher for a comparison with lighting-only
GPU rendering, or use the standard wgpu launcher to avoid resident mode.
The fallback never sends a source with holes to the older ABI. If the new
ABI rejects staging, the unmodified complete CPU final frame is displayed.
CPU allocation/geometry rejection preserves the original CPU draw.

Logs: bridge NCK staged frames/normal/mirror/owned pixels/CPU overrides,
overlaps/attempts/mask bytes and per-frame decode/prepare microseconds.
Rust world-resident-nck presented is the count of actual swapchain frames
containing GPU-owned sprite pixels, plus cumulative reconstructed pixel count.
The portable C++ test checks ordering, transparency, opaque black, later CPU
writes and reset; the headless GPU test checks both light modes, linear/sRGB,
CPU holes and a negative control without sprite reconstruction.

The historical logout protocol is untouched. Added logoff markers for the
confirmed quit, outgoing RQ_SafePlug (123), received status and countdown
decision/elapsed time. Status 1 is server-approved immediate logout; 0
cancels it. These messages are diagnostic only.

### Resident mixed RAW/NCK reconstruction

The same live world launcher now uses a single ordered stream of clipped
ordinary RAW blits and normal/mirrored NCK masks. RAW frames use the
original packed RGB565 bytes from the clipped source surface, two pixels
per u32 (odd last word zero-padded), and the original inclusive source
color-key range. No RGB565-to-RGBA conversion is performed on this path.
GPU resolves the packed RAW word or the original NCK mask color directly
before lighting. As before, only validated owned pixels in the pre-light
upload are cleared. The real CPU surface and final frame are preserved
for unported effects, reference lighting and fallback.

Separate budgets allow up to 16 RAW and 16 NCK draws; at most 24 attempts
of each, 1 MiB RAW and 4 MiB NCK source bytes per frame. A single mixed
reverse-order ownership pass retains later unobserved CPU writes. Owner
255 explicitly denotes a CPU conflict; it is not counted as a GPU hole.
This also avoids clearing the conflict markers in another full-frame scan.
Unsupported complex RAW geometry and special NCK effects remain CPU.

The new 36-byte mixed ABI has its own export; the old 20-byte NCK-only ABI
remains compatible through an adapter. A DLL lacking the new export
cannot receive a pre-light upload containing sprite holes: it receives
the already uploaded full CPU final frame as fallback instead.
T5C_WORLD_GPU_RAW=0 disables only resident RAW capture; T5C_WORLD_GPU_NCK=0
disables only NCK. Setting both reverts to resident lighting without sprite
reconstruction. The usual windowed/borderless GPU world launchers are
otherwise unchanged.

Logs: bridge mixed staged records separate captured RAW/keyed, normal/mirror,
actual raw_owned/nck_owned, attempts, bytes, CPU conflicts, decode/copy/prepare
microseconds. Rust world-resident-raw and world-resident-nck counts refer to
actual presented frames with nonzero GPU-owned pixels of the respective
format; world-resident-mixed requires both in the same frame.
The headless test reconstructs deliberately erased original packed RAW
and NCK pixels, odd-length padding, both ends of a color-key range,
opaque/transparent pixels, later CPU overrides, both light modes and
linear/sRGB output. The portable ownership test checks interleaving,
bounds, separate quotas and sealing.

### Fused resident NCK capture

Ordinary normal/mirrored resident draws now use one Rust traversal of the
original run stream for both the CPU reference and the GPU coverage mask,
instead of a direct CPU draw followed by two independent mask passes.
The initial mask rectangle is bounded by the physical surface and historical
clip, then compacted in place to the exact painted rectangle. Transparency,
opaque black, clipped pixels, original RGB565 conversion and aligned shadow
writes are preserved; masks with shadows are still excluded from GPU ownership.
The previous direct draw + independent mask remains a fallback on unsupported
capture geometry or insufficient scratch capacity. Malformed streams preserve
the old direct-draw error/partial-write semantics and publish no mask.
Set T5C_WORLD_GPU_NCK_FUSED=0 before the world launcher to compare with the
previous capture method; the resident GPU reconstruction remains enabled.
Logs record the first combined draw and per-frame nck_fused / nck_fallback
counts and nck_fused_us / nck_fallback_us (full lock, draw and mask staging). The older
nck_decode_us now measures only separate fallback mask decoding, so it must
not be compared directly to the combined timing. All CPU reference pixels
remain available for unported effects, lighting parity and GPU fallback.
The Rust parity tests compare normal/mirror, clipping, pitch, padding,
transparency, opaque black, shadow values, malformed streams and capacity
rejection with the prior direct and mask paths. No server changes.


### Opt-in lightweight debug HUD

Use Lancer-T5C-debug.cmd (or Lancer-T5C-GPU-monde.cmd debug). Append
plein-ecran for borderless. The normal launcher stays unchanged; restart
preserves the explicit --t5c-debug-overlay flag. The HUD is drawn at the upper
left in the logical game frame and does not interact with input or game state.
It displays successful wgpu presents per second and mean frame interval,
T4C.exe CPU usage normalized over logical processors, working-set RAM, the
busiest Windows GPU Engine counter matching the process PID, and application
UDP received/sent KiB per second (successful socket datagram lengths, including
the game's own packet headers/retries, excluding IP/UDP link overhead).
GPU unavailable/unsupported is N/A, not a guessed utilization value. GPU
engine time is not GPU memory bandwidth or VRAM. All system counter calls and
GDI rasterization happen on a separate sampling worker at approximately 1 Hz.
One small persistent RGBA texture is updated only on a new sample or logical
resize. It has its own layer, independent from the regular GPU cursor/UI tail;
a failure disables only telemetry. No GPU readback, no network protocol
changes, no new redistributable DLL. The worker is not created when disabled;
normal frames only increment a successful-present counter and the UDP hook
checks the enabled flag. Optional per-sample telemetry is written to
T5C-render.log once initially then every 30 samples; -1 denotes unavailable
CPU/GPU/RAM counters. Actual GPU counter availability depends on the Windows
driver and OS. The Win32 test exercises bitmap output, counters, resize, start
and stop without requiring GPU telemetry availability, and the portable test
covers rate calculations including 32-bit wrap and CPU normalization.


### Independent GPU presentation clock (first stage)
The historical world update cadence (including its 16/32 FPS game option,
movement steps per tile, attack frames, weather, water and UI counters)
is unchanged. After a successful world frame with a deferred static cursor,
the drawing loop can submit additional GPU refreshes in idle time, using
the already calculated resident lighting, final frame texture, and ordered
sprite tail. Only the cursor placement uniform is updated; no new CPU world
render, sprite decode, light pass, texture upload or network action occurs.
The original FIFO/VSync policy remains. Extra presents are opportunistic:
the scheduler reserves time before the next world update, increases the
reserve when the driver blocks, and skips during transitions, screenshots,
resize, minimization, unavailable GPU/static cursor paths or failed presents.
T5C_HIGH_REFRESH=0 restores the previous behavior for comparison.
The debug HUD reports actual presented FPS separately from world Hz; logs
also report refresh_hz and the first successful retained-world refresh.
This is not yet interpolated world motion: the historical scene and animated
sprites still update at their original cadence. Further migration will
separate scene animation/state from rendering and interpolate coordinates.


### Motion-compensated high-frequency presentation
The unzoomed GPU-resident world mode uses consecutive exact logical-pixel
camera origins and observed Sprite3D object anchors, without advancing any
animation, simulation, network or input timer. A small motion grid describes
distinct actor motion; the prior GPU-lit image stays on the GPU. The shader
reprojects matching pixels at the intermediate phase (initially half a world
tick behind), then the retained refresh catches up to the exact latest image.
CPU post-light overlays, native cursor, and debug overlay keep their existing
composition and positions. Changed/occluded pixels, ambiguous overlapping
actors, unsupported draws, teleports/map changes and discontinuous frames
fall back to the exact current frame; this is conservative reprojection, not
yet independent geometry interpolation for every sprite. No runtime readback.
Set `T5C_WORLD_INTERPOLATION=0` before the usual launcher to disable this
experiment while retaining high-frequency refresh. `T5C_HIGH_REFRESH=0`
also disables it. The `world-motion: presented=...` log counts real
interpolated presents independently of gameplay cadence.


### Screen-anchored NCK shadow phase
Historical NCK shadows use alternating black pixels in the destination
framebuffer. A one-pixel reprojection (for example during vertical movement
with a two-pixel world tick) would invert the checkerboard and cause flicker.
The motion shader now detects alternating black/lit 2x2 blocks only when
the proposed displacement would flip their parity. It retains the exact
current shadow pixel in that case, preserving camera and actor interpolation
elsewhere. This is a conservative presentation-only fix, not a new shadow
renderer; exact current-frame pixels and gameplay timing stay unchanged.
The headless GPU regression covers odd midpoint camera offsets, stable NCK
checkerboard parity, separate actor motion and fixed interface overlays.

### Resident NCK alpha shadows (first modern transparency pass)

Eligible ordinary NCK shadow runs now capture every covered pixel's exact
RGB565 underlay from the initialized pre-light surface. Their original CPU
checker writes stay identical, including clipping, alignment and fallback.
The GPU resolves that underlay using the normal lighting calculation and
composites black at 50% opacity (uniform display-space alpha, not a blurred
checker). Transparent holes and opaque black remain distinct. Ordered
ownership preserves later opaque writes, attempts to collapse overlapping
captured shadows to a single layer, and checks the final CPU pixel before
claiming it. Post-light overlays still take precedence. No runtime readback,
new ABI exports, game-timing or server changes.
Set `T5C_WORLD_GPU_SHADOWS=0` before the normal GPU world/debug launcher for
A/B comparison with the historical stable checker. The modern path requires
fused NCK capture, a successful full-surface terrain blit, and an eligible
draw within existing capture budgets. Unsupported effects, nonresident
passes, mirrors (which historically omit NCK shadows), and rejected captures
keep the previous renderer. Logs report `shadow_draws` and `shadow_owned`
in mixed staged messages. As in the previous ownership algorithm, unknown
writes matching the same exact CPU pixel value are indistinguishable.

### Exact actor identities in GPU motion (first geometry-aware step)

The optional additive `t5c_wgpu_world_motion_tagged` export associates
resident RAW/NCK draw records with the actual Sprite3D actor ID and kind.
Only verified, visible opaque GPU-owned pixels receive an identity; shadows,
transparent holes, CPU conflicts, static terrain and unsupported captures
remain untracked. The internal RGBA8 lit texture carries a stable actor slot
in its otherwise unused alpha byte; display composition still uses RGB and
outputs opaque alpha. No full-size new texture, GPU readback, or new gameplay
step is required. Slots persist across reordered draws; a departed slot is
not reused for a newcomer during the immediately following frame.

The GPU motion plan now holds up to four exact slot candidates per 16x16 cell.
The shader verifies matching actor identity at the projected old/current
pixels, even if animation colors changed or two vectors share a coarse cell.
It rejects multiple valid projected actors rather than guessing intermediate
depth. At a proven vacated actor edge it may recover the prior camera-aligned
untagged background rather than duplicate the current silhouette. Otherwise
existing color-based conservative reprojection remains for untagged geometry. This is not yet a full independent geometry renderer: changed
silhouettes, unsupported/missing ownership, occlusion and crowded cells
still fall back. The previous shadow phase guard, lighting, post-light UI,
camera interpolation, CPU reference and server behavior are unchanged.
`T5C_WORLD_GPU_ACTOR_IDS=0` restores the previous motion metadata path.
Logs report `tagged_draws` in the `world-motion` line. The tests cover
stable slot assignment, overlap overflow, RAW and NCK ownership, alpha
shadow exclusion, changed animation colors, opposing vectors, and fixed UI.

### Independent GPU actor geometry (first conservative pass)

The motion compositor can now inverse-rasterize the original ordered RAW/NCK
sprite rectangles directly from the resident GPU draw records, masks, verified
ownership texture and lighting uniforms. It does not derive actor colors from
the already-composed image. Each known actor's own interpolated position
selects a translated source texel; transparent/keyed pixels and alpha shadows
are excluded and lighting is resolved from the resident lightmap. No
additional ABI, CPU sprite upload, simulation step or runtime readback.

A geometry pixel may be drawn even when the prior animation silhouette did
not contain that opaque pixel, if the destination belongs to the same actor
or the camera-aligned background is safe to use. Ambiguous overlapping
claims, unknown geometry, unmatched IDs, post-light changes and unsupported
draws retain the conservative compositor. Vacated edges use measured
camera-aligned history, not fabricated hidden terrain. This is not yet a full
ordered sprite scene renderer: hidden underlay and unobserved occluders still
limit motion; shadows remain on the existing path. The exact current frame
remains unchanged at phase 1. Set `T5C_WORLD_GPU_ACTOR_GEOMETRY=0` for A/B with
the previous identity/motion algorithm. `geometry_draws` is the number of
tagged draw records available to the geometry path, not a pixel coverage
measurement. The GPU test verifies independent RAW and NCK masks, an expanded
animation silhouette absent in either exact frame at its projected position,
opposing motion, vacated terrain and a fixed post-light overlay.

### Verified separate scene layers and independent NCK shadows

Before the shadow/object passes the client copies the initialized pre-light
backdrop (after terrain, water, animation and selection). RAW and fused NCK
capture original before-draw RGB565 within each bounded actor rectangle;
the NCK capture can append compact underlay to its mask without an additional
locked pass. Alpha shadow runs already carry their original underlay. The
backdrop is accepted only when these original bytes match exactly and the
observed final write still owns the pixel. Overlapping recorded objects
after the backdrop invalidate their clean layer; unknown writes and CPU
conflicts keep the existing ordered reconstruction. Confirmed bare backdrop
is marked only near tagged draw rectangles. Same-color unknown writes still
cannot be identified solely by pixel equality.

The existing resident ownership byte reserves bit 6 for certified clean
backdrop/underlay (the low six bits remain the existing draw index, zero
denotes bare backdrop; 255 remains conflict). Those source pixels retain
actual background instead of the previous hole. Exact lighting composition
ignores the flag and still resolves the same original draw; a mixed package
with an older DLL that rejects the extended ownership byte retains complete
CPU fallback. No new full-frame GPU upload or runtime readback is introduced;
there is an additional initialized CPU backdrop copy per world tick.

At intermediate phases the independent compositor uses the camera-aligned
current source backdrop and translates eligible opaque body masks and NCK
alpha shadow runs by their actor's own vector. Opaque actor coverage wins;
eligible shadow coverage is composited once at 50% black opacity on the clean
lit base. Changed/occluded/untagged pixels, clipped bounds, unsupported
shadow effects and ambiguous overlapping actors retain the previous path.
The exact world tick, post-light UI, gameplay and server are unchanged.
This is a partial separation, not yet a complete ordered renderer for every
object or shadow type. Set `T5C_WORLD_GPU_LAYERS=0` for A/B comparison with
the previous geometry implementation. `scene-layers:` reports certified
actor/shadow pixels and cumulative successful staged totals, not the actual
number of pixels selected by the intermediate shader.


### Experimental native world artwork (opt-in)

The retained GPU world can use original, separately authored PNG replacements
without changing logical sprite dimensions, anchors, collision, draw order or
simulation cadence. Enable with `set T5C_WORLD_HD=1` before launching.
To collect observed resource IDs, also set `T5C_WORLD_HD_INVENTORY=1`.
The client writes `T5C-world-assets.tsv` (stem, logical width, logical height,
display name; append-only, duplicates possible across sessions). The stem is
`s-<lowercase hex of exact legacy name bytes>-<logical W>x<logical H>`.
For a synthetic ID "A /" with logical 32 x 16: `s-41202f-32x16-4x.png`
is 128 x 64. Use RGBA8 PNG, straight alpha, sRGB, no built-in ground
shadow, same full logical canvas/anchor. Prefer 4x master, then 2x or 1x.
Paths: `mods/<enabled-pack>/world/<stem>-4x.png` or `assets/world/<stem>-4x.png`.
Each enabled pack is checked in manifest order, 4x then 2x then 1x, then
the base assets. Invalid sizes/PNG fall through. Restart to reload.
The decoded artwork cache is bounded at 64 MiB (plus transient decode
buffers), GPU cache at 32 MiB; both evict least-recently-used entries. A
native RAII lease pins decoded bytes during access. A unique monotonic
asset generation, not a recycled address, identifies GPU texture data.
The active world stage pins every staged GPU range until the next complete
stage, including retained presentations. If one scene exceeds its available
ranges or mixed-sprite draw budget, the remaining art stays historical. Only captured
eligible RAW/NCK legacy coverage is replaced; no expansion into old
transparent pixels, no new geometry, no replacement of historical shadow
runs or CPU overlays. Partial alpha uses certified backdrop only; otherwise
the historical pixel remains. Palette variants with the same name and
logical canvas share a replacement in this initial version. Floor tile
and effect coverage is not comprehensive. Inventory is observed draws,
not a complete offline catalog.


### Common shadow layer (default)

The normal GPU world path now tracks the explicit PlayerShadow semitransparent
pass and normal NCK shadow runs, including NCK draws outside the mixed sprite
budget. The legacy CPU reference and checker stay unchanged. A validated
prelight shadow cell stores its exact original RGB565 background, expected
CPU value, maximum opacity and static coverage; recognized opaque writes
occlude it and unexplained final pixel changes leave the legacy path intact.
A separate RGBA8Uint GPU texture retains these cells. The lighting pass blends
black once using max opacity, not stacked multiplication; motion composition
also uses max for known projected shadows. Old mirror/overlap shadow
suppression and post-light overlays are preserved. Gray soft artwork uses
measured attenuation, non-darkening effects fall back. The player's soft
shadow uses current-world/camera alignment rather than new actor-specific
motion tracking. This is not a full scene-wide lighting/shadow engine yet:
baked terrain shadows, unsupported effects and ambiguous pixels keep the
historical result. Disable independently with T5C_WORLD_GPU_COMMON_SHADOWS=0
for A/B. Log `common-shadows:` reports committed frames, visible pixels,
soft shadow samples, NCK pixels, overlap chains and conflict rejection.

## Lighthaven pilot: fixed-target reference diagnostic (opt-in)

The default client is unchanged. For the single `RockDoor1` resource
(`s-526f636b446f6f7231-40x99` and **only** 40x99 logical pixels), run
from CMD in the installed client folder:

```bat
set T5C_REFERENCE_ROCKDOOR1=1
set T5C_WORLD_HD=0
set T5C_WORLD_HD_INVENTORY=1
Lancer-T5C-debug.cmd
```

Rename any existing `T5C-reference` directory before a new test so old
diagnostics cannot be mistaken for new ones. The archive is never modified.
The fixed target is exported during the original resource load, **before**
NCK expansion into a RAW surface and before lighting, clipping or mirroring.
The original parser is reused for NCK; RAW/ZIP data uses the original decoded
indices and active palette. The output folder contains:

- `s-526f636b446f6f7231-40x99-source.png`: complete source canvas,
  straight RGBA8 sRGB, no intentional NCK shadow runs.
- `...-source-coverage.png`: binary color and NCK shadow run coverage.
- `...-shadow-coverage.png`: binary coverage of separate NCK shadow runs,
  zero for RAW/ZIP. Do not interpret zero as proof that no shadows were
  baked into a RAW/ZIP source; these cannot be separated automatically.
- `...-palette.rgb`: original active 768 palette bytes.
- `...-runtime-coverage.png`: actual decoded RAW RGB565 color-key mask,
  when the target is actually used as an ordinary RAW sprite, including
  any color-key collisions or already-expanded checker shadow samples.
- `RockDoor1-metadata.txt`: exact name, mode, geometry, signed offsets,
  transparency, palette identity/hash, source orientation and export status.

Check `T5C-render.log` for `sprite-reference` lines: decoded runtime mode,
source status, geometry and crop, mirror, phase, logical viewport and camera.
In NCK mirror mode crop coordinates are in drawing order from the right.
RAW logs record the exact clipped rectangle before its draw (unwrapped only).
These are candidate placements, not a proof of visibility. Stand still near
the door, then capture the **presented** game (Win+Shift+S; use no resizing),
and retain the matching log. Multiple occurrences may be drawn; the temple
door cannot be identified without the in-game screenshot and log.

`terrain-inventory requested=Chairs 1` records the actual decoded bench
name, dimensions and map-assembly surface separately, including the original
inverted orientation's -1/-13 adjustment. A target other than
`lpPreLightSurface` is excluded from resident RAW/NCK capture. This does not
introduce a terrain HD replacement path. No new archive or map is required.

For the future replacement put the 160x396 PNG at
`mods/t5c-visual-pilot/world/s-526f636b446f6f7231-40x99-4x.png`,
enable the pack via `mods/enabled.txt`, then repeat with
`set T5C_WORLD_HD=1`. The targeted `found`, `gpu_staged` and
`owned_pixels` trace distinguishes successful lookup, successful GPU stage
and retained ownership, but only a Windows capture proves visible presentation.
No log line for the stem is not proof of absence: the retained draw may have
failed the original eligibility or capacity filters. Do not alter those filters
for this diagnostic. Disable the experiment and restart by closing CMD or setting
`T5C_REFERENCE_ROCKDOOR1=0`, `T5C_WORLD_HD=0` and
`T5C_WORLD_HD_INVENTORY=0`.


### Compact pilot logging

Reference tracing is now sampled independently of gameplay: up to eight
distinct door placements per five-second window and up to four HD staging
samples per five-second window. Ownership is counted only for sampled HD
draws. Bench map-assembly eligibility is logged once per distinct
surface/name/dimensions/mirror/wrap combination per thread (bounded to 32).
Startup source export and runtime coverage results remain unchanged.
The historical T5C-render.log still appends across launches; rename the old
file before starting a fresh diagnostic session to keep its history.


### HD world: mirrored RAW sprites, zoom, and screenshots

The already-mirrored RAW source is captured once with its clipped coordinates
in draw order. Only the original RGBA8 cache is mirrored in the shader;
legacy offsets and transparent ownership remain unchanged.

World crop is transmitted from the actual successful RGB565 stretch. The
compositor uses integer nearest-neighbour coordinates for the CPU reference
comparison and continuous cropped logical coordinates for GPU lighting/HD.
UI, text and cursor stay in screen space. Retained motion interpolation
remains disabled at positive zoom; normal world updates are still GPU-composed.
The crop resets on every world stage.

The normal in-game screenshot now saves the final GPU composition to
`ScreenShot/imgNNN.bmp` at the output surface size, including queued UI and
cursor. If direct swapchain copying is unavailable, the identical draw pass is
replayed on a same-format offscreen target only for that capture.
`T5C_SCREENSHOT_CPU=1` selects the historical logical RGB565 diagnostic BMP.
GPU export errors are logged and fall back to the CPU diagnostic BMP. No GPU
readback or extra pass on ordinary frames.

Visual acceptance: use the same RockDoor1 PNG and fixed camera at zoom 0, 1,
10, then 0. Check each orientation, clipping, overlap and text/click alignment,
compare the Windows capture with the in-game BMP, and move closer for zoom 14.
Look for `world-crop`, `sprite-reference` (when enabled), and
`screenshot: GPU final` in the compact render log.


### RAW HD focus and actor visibility

Registered native HD RAW sprites retain the exact clipped pre-draw RGB565
backdrop and the historical post-draw result in bounded ordered records.
The compositor keeps the legacy selection contour and replaces the actual
ink underneath with the native texture. Explicit legacy blending and native
PNG alpha are evaluated over the retained real backdrop, not a cleared hole.
When a static HD object covers a verified immediately preceding character
pixel, only that pixel uses 140/255 object opacity. Other foreground pixels
stay opaque; unmatched, intervening and later CPU writes retain their
historical ordering. Motion interpolation is suspended during these
active effects, while normal resident GPU presentation and cursor refresh
continue. Diagnostic samples: `world-hd-effects` (outline or alpha count,
verified actor reveal pixels).


### Larger HD packs and separate terrain inventory

With `T5C_WORLD_HD=1`, previously cached textures can be recycled when new
artwork is encountered; returning to an earlier area loads evicted textures
again. The pack manifest is still loaded once per launch, and changing PNG
files requires a restart. GPU replacement draw records retain the old 32
mixed-draw, 16-per-kind and byte budgets; eviction is not a promise that
every object in a dense scene can be upgraded yet. The world HD V2 export
uses the decoded asset generation and is required for this client; keep
the EXE and presenter DLL from the same package.

Set `T5C_WORLD_HD_INVENTORY=1` and launch the debug client. The
existing `T5C-world-assets.tsv` is unchanged. The new
`T5C-terrain-assets.tsv` records observed V2Sprite submissions inside
the actual map assembly surface (`lpFractalSurface`), including wrapped
scroll updates. This is diagnostic only; it does not mark those draws
as renderable HD or replace the terrain blits. The columns, without a
header for compatibility with the main TSV, are:

```text
stem | logical width | logical height | display name | compression code |
transparency code | offset X1 | offset Y1 | offset X2 | offset Y2 |
mirrored (0/1) | wrapped (0/1) | map-assembly-only
```

Fields are tab-separated. Compression and transparency are the raw
runtime header codes. Entries are deduplicated per session including
geometry and mirror/wrap variants, and append across restarts. The
inventory only includes named sprites with valid logical dimensions
(1–512); each file is bounded to 65,536 distinct entries per session.
No per-draw render-log spam or historical archive changes. For a fresh
relevé, rename old TSV files, restart and explore the desired area.
The terrain list is submitted-draw evidence, not proof of final visible
pixels. Compare bench, ground, wall and vegetation names against the
in-game location and the existing world TSV before producing new art.

### Armory sign: seventeen frame reference collection

Run `T5C-Releve-Armurerie.cmd` from the installed Windows client directory
(the companion PS1 must be alongside it). The launcher activates
`T5C_REFERENCE_ARMORSHOPSIGN=1` and disables HD replacement for this
child process only, leaving pack activation and existing inventories intact.
The independent RockDoor1 diagnostic is off for that session. New files go
into `T5C-reference-armurerie/session-<unique-id>/`, not the original
RockDoor1 folder. Keep all client binaries from the same package.

Connect, walk to the armory, keep the target sign fully on-screen at
zoom 0, and stand still with a fixed camera until you see it move.
The historical code divides Faces by 2 * GetFPSFRAMING(), draws with
a horizontal -10 adjustment and optionally mirrors the sprite. It
can stay on frame a after reaching its animation limit, with a random
restart. The collector does not change the rate, random state, positions
or the number of frames. A short session may not observe all frames.
Use the normal in-game screenshot at zoom 0; then exit normally. The
launcher includes the newest in-game BMP created during that session
if available, and writes `T5C-ArmorShopSign-reference.zip` inside the
session directory with a 17-row `manifest.tsv`, `bilan.txt`, original
decoded source files and distinct logs. If a Windows capture is used
instead, attach it separately.

The source export filters the requested ID, exact index-resolved
archive ID and logical canvas (60 by the per-frame 47–53 px height).
A mismatch is never exported as the expected ID. Source is straight
RGBA8 sRGB, at original orientation and logical size; NCK shadow runs
have separate coverage. RAW/ZIP baked shadows cannot be identified.
Each primary source and actual RAW RGB565 color-key mask is saved at
most once per session; palette changes are reported without overwriting
the primary. The runtime palette pointer hash is not proof of the
actual RAW palette (see the source palette field). Original archive
data and missing frames are not reconstructed.

`resolution.tsv`, `source.tsv` and `runtime.tsv` distinguish exact
lookup, actual decodes and runtime formats/coverage. `submissions.tsv`
records bounded distinct renderer submissions; `placements.tsv` records
nonempty clipped geometry, camera, original submitted anchor, mirror,
pass and HD path prerequisites. NCK mirror crop is in draw order.
`capture.tsv` only marks a successful retained sprite/asset record,
not actual on-screen HD replacement, which is deliberately off.
The compact `animation.tsv` tracks one sign per continuous fixed-camera
segment, writes transitions and two-second hold samples, and starts a
new segment after camera changes or an observation gap. Durations are
observed elapsed milliseconds, not a reconstruction of missed frames.
Placement samples are limited to 512 and timing events to 2048 per
session/thread. If the motion cannot be observed, the source files remain
usable and the missing observations are indicated in the manifest.

If collection is interrupted before the ZIP is created, run from
PowerShell:
```powershell
.\T5C-Releve-Armurerie.ps1 -CollectOnly -SessionId "<session-id>"
```
Use the suffix after `session-` in the folder name. No previous archive
is overwritten. No diagnostic is enabled in a normal launch.

### Generic static terrain HD (mixed ownership ABI v2)

With the existing HD launcher, the native terrain assembly hooks resolve the
historical name bytes and full logical dimensions through enabled world packs.
Use `mods/t5c-visual-pilot/world/s-<lowercase hex name>-<w>x<h>-4x.png`
(or `-2x.png` / `-1x.png`); restart after adding/removing a file. Pack order
is unchanged. Terrain requires straight RGBA8 PNG, sRGB or untagged (assumed
sRGB); invalid files continue down the normal resolver priority. Neither TSV
inventory nor test fixtures are runtime dependencies.

RAW RGB565 uses the actual inclusive source color key and NCK uses the actual
palette and decoded clipped runs. Physical circular fragments retain full
identity, origin and mirror; later writes invalidate covered ownership even
without replacement art. Unknown effects, shadow runs in terrain assembly,
unverified coverage, capacity overflow and missing art keep the CPU reference.
Separate common shadow opacity is applied to certified terrain HD pixels.
Special floor fills, water and effects outside these assembly hooks remain
legacy. Native foreground/actor selection and lighting still own the final
pixel. Moving actors can expose native underlay where the motion layer cannot
certify HD reconstruction.

Limits: two assembly caches, each <=32 MiB logical masks / 1024 fragments;
224 visible terrain draw records / 16 MiB mask bytes; existing 32 dynamic
records / 5 MiB dynamic data unchanged. R16Uint ownership uses 14 index bits,
0x4000 clean, 0x8000 actor chain, 0xffff conflict. Win32 C++ calls
`t5c_wgpu_resident_world_mixed_v2` with a uint16_t element count; the prior
exports remain compatible, but old DLLs are not used with v2 ownership.
Artwork cache remains 64 MiB decoded CPU / 32 MiB GPU; dynamic textures stage
before terrain. Logical dimensions remain <=512 and maximum HD dimension 2048.
No live game frame rate is asserted by the offline tests.

The C++ fixture validates the supplied parvis coverage for 16 placements in
progressive activation, precise SD-only occlusion, mirror, circular fragment
copies, and independent dynamic budgets. The Rust suite includes resolver
priority, invalid size/path, add/remove and GPU ownership/header checks.
