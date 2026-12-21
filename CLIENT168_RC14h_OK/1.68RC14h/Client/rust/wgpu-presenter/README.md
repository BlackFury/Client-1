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
The host attaches to the existing HWND on its owner thread, provides the initial
wgpu drawable size, and observes SDL3 resize/focus/close events. The original
Win32 message loop, fullscreen policy, keyboard/macro handling and
per-frame Win32 drawable-size check remain intact. The game mouse worker now
uses SDL3 button transitions, desktop cursor positions and vertical wheel input
by default when the SDL3 host is active. The owner thread alone polls SDL;
the existing movement, click, drag and UI logic consumes a synchronized queue.
The log markers "SDL3 mouse worker active" and "SDL3 snapshot consumed" confirm
that the mouse worker selected and read the new backend. If the DLL is absent,
or T5C_SDL3_MOUSE=0 is set, the original DirectInput mouse remains available.
Lancer-T5C-wgpu-souris-historique.cmd selects that fallback while retaining
the SDL3 window and wgpu borderless presentation. If SDL3 cannot start,
the client falls back to the same Win32 host; the rescue launcher
Lancer-T5C-wgpu-secours-Win32.cmd disables only SDL3.
The caption is now T5C - Le Jugement Ultime.
Gameplay keyboard polling, including movement, diagonal movement, Ctrl/Shift,
Insert/Delete automove and physical keypad keys, now reads a synchronized SDL3
scancode snapshot instead of creating a DirectInput keyboard. The NumLock bit
is sampled from SDL modifiers. Win32 WM_CHAR and virtual-key macro dispatch
are deliberately retained to preserve text, layout and legacy shortcut semantics.
The log markers "SDL3 keyboard active" and "SDL3 snapshot consumed" verify
selection and consumption. T5C_SDL3_KEYBOARD=0 (or the launcher
Lancer-T5C-wgpu-clavier-historique.cmd) keeps DirectInput keyboard polling while
leaving the SDL mouse and wgpu unchanged. DirectInput is still linked for both
independent fallbacks; no DirectInput device is needed when both SDL paths work.
Next: validate gameplay input, then retire DirectInput fallbacks.

If the target logical height has no loading PCX or character-menu background,
the client tries alternative installed variants (including 800). Backgrounds are
center-cropped to cover the logical frame without stretching; the game UI and
input coordinates are unchanged. The selected asset is recorded in T5C-render.log.

The two PCX phases first search historical names (`ISP800.PCX` at startup,
`LOAD800.PCX` when entering the world), and then numeric-only custom names.
The selected filename and phase are logged separately.
