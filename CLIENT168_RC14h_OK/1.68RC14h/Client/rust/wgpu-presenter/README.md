# T5C experimental presentation bridge

This Win32 DLL presents the completed native RGB565 CPU frame using Rust/wgpu
(DX12 or Vulkan). It is **not** yet a GPU sprite renderer or SDL3 window/input port.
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

The regular executable without --t5c-wgpu / --t5c-wgpu-borderless or
T5C_RENDERER=wgpu continues using DirectDraw. The supplied launchers pass an
explicit command-line switch as well as environment selection; renderer intent
is preserved on the historical client restart.
In wgpu mode the frame, sprites, terrain, temporary surfaces and cursor now use
Rust-owned RGB565 buffers through a compatibility surface interface. DirectDrawCreate
is skipped completely on this path. Surfaces used for GDI text are lazily promoted
to matching top-down RGB565 DIBs. If the presenter fails, a GDI RGB565 fallback
uses the native frame without creating a DirectDraw device. For diagnostic fallback
run Lancer-T5C-wgpu-secours-DirectDraw.cmd (or add --t5c-dd-surfaces) to use the
previous DirectDraw-backed RGB565 surfaces with the same wgpu presentation.
Disable XP compatibility and the reduced-color setting when testing the new
path. If RGB565 allocation is rejected, the client logs the HRESULT instead
of handing a 32-bit surface to the historical rasterizer. The classic launch
mode still uses its original surface policy. T5C-render.log in the game directory records the launcher and startup
selection, actual adapter backend, first presented frame, and any fallback.
The C++ startup/bridge traces fall back to %TEMP%\T5C-render.log if the game
directory is not writable.
The legacy keyed sprite alpha blend now calls a Rust raster module shared by
both Sprite and CV2Sprite. Its first successful call is logged as
"Rust RGB565 alpha blend active". The keyed lightening and edge-glow routines now also use Rust and record
"Rust RGB16 sprite glow active". The NCK decoder and normal/mirrored packed
NCK drawing also use Rust. The native surface path is logged as
"native Rust RGB565 surfaces active; DirectDrawCreate skipped". The classic fallback
still links and can call DirectDraw; SDL3 and individual GPU sprite drawing remain future work. No network, world data, character, or server changes.

Next integration stage: SDL3 window, event/focus and mouse management, then
native logical world dimensions and individual sprite drawing on wgpu.

If the target logical height has no loading PCX or character-menu background,
the client tries alternative installed variants (including 800). Backgrounds are
center-cropped to cover the logical frame without stretching; the game UI and
input coordinates are unchanged. The selected asset is recorded in T5C-render.log.

The two PCX phases first search historical names (`ISP800.PCX` at startup,
`LOAD800.PCX` when entering the world), and then numeric-only custom names.
The selected filename and phase are logged separately.
