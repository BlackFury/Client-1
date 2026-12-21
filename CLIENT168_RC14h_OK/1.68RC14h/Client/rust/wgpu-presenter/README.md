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
Next format milestone: add an Ogg Vorbis PCM source (Rust decoder) and an offline
conversion/indexing tool, preserving sound IDs, metadata, looping and volume.
Do not convert or overwrite the VSB resources until a verified Ogg pack exists.
The legacy optional CD/MCI path and the existing VSB decompression logic have
not been migrated. No changes to the server or protocol.

If the target logical height has no loading PCX or character-menu background,
the client tries alternative installed variants (including 800). Backgrounds are
center-cropped to cover the logical frame without stretching; the game UI and
input coordinates are unchanged. The selected asset is recorded in T5C-render.log.

The two PCX phases first search historical names (`ISP800.PCX` at startup,
`LOAD800.PCX` when entering the world), and then numeric-only custom names.
The selected filename and phase are logged separately.
