# T5C experimental presentation bridge

This Win32 DLL presents the existing completed DirectDraw frame using Rust/wgpu
(DX12 or Vulkan). It is **not** yet a GPU sprite renderer or SDL3 window/input port.
The legacy logical game frame and original window coordinate mapping remain intact.

Build on Windows: `cargo test --release --target i686-pc-windows-msvc` and
`cargo build --release --target i686-pc-windows-msvc` in this directory.

Copy t5c_wgpu_presenter.dll alongside T4C.exe. Enable Windowed in the launcher.
Run Lancer-T5C-wgpu-fenetre.cmd to test the bridge, or
Lancer-T5C-wgpu-plein-ecran.cmd for the experimental borderless mode, without
changing the desktop resolution. The borderless option only applies when the
render-frame and selected monitor share exactly the same aspect ratio; choose
1280x720 for a 16:9 monitor. Existing window placement determines the monitor.
The GPU scales the legacy frame; the world is **not rendered at native resolution**
yet. Windowed mode otherwise preserves the existing client stretch/cursor mapping.

The regular executable without T5C_RENDERER=wgpu continues using DirectDraw.
If the DLL is absent, a GPU is unavailable or upload/present fails, the client
uses its DirectDraw windowed path. T5C-render.log in the game directory records
the actual adapter backend, first presented frame, and any fallback.
No network, world data, character, or server changes.

Next integration stage: SDL3 window, event/focus and mouse management, then
native logical world dimensions and individual sprite drawing on wgpu.
