# Native rendering migration

Target: Rust + wgpu for GPU rendering and SDL3 for native windows/input.
The Windows DirectDraw backend remains active during migration.

## Phase 1 - portable seams (this change)

* `RenderBackend.h` contains platform-independent frame and image contracts.
  No Windows headers, COM handles or DirectDraw types cross these interfaces.
* The existing `DXDFlip()` and `DXDClear()` compatibility entry points now route
  through a selected `FrameBackend`. DirectDraw registers after successful
  initialization and detaches before releasing its surfaces.
* `IDirectXPcx` is a portable loader: it decodes via the existing Rust FFI
  into owned pixels, then uploads through `ImageTarget`.
  `DirectDrawImageTarget.h` is the current implementation.
* The original DirectDraw presentation, windowed/fullscreen behavior,
  16-bit pixel masks, color keys and other sprite rendering remain unchanged.
  The clear compatibility wrapper preserves success/failure; its callers only
  test for DD_OK, not specific driver error codes.

The PCX loader still emits RGB16 in phase 1; the interface can describe 32-bit
formats but the loader will reject them until an actual RGBA8 decoder is added.
Surface creation and legacy GDI text rendering still use DirectDraw/Win32.

## Portable contract test

Run from the client directory on a machine with a C++14 compiler:

```sh
g++ -std=c++14 -Wall -Wextra -Werror -I "T4C Client" -x c++ \
    "T4C Client/IDirectXPcx.Cpp" tests/render_backend_test.cpp \
    -o /tmp/t5c-render-test
/tmp/t5c-render-test /tmp/t5c-render-test.pcx
```

The `-x c++` flag handles the historical uppercase-extension .Cpp file.
The test substitutes a
deterministic Rust FFI test double, checking routing, lifetimes, format handling,
upload and error propagation without any Windows/GPU requirement. The GitHub workflow runs this portable test on Ubuntu. The existing Cargo tests
cover the real decoder and indexed sprite conversion; the Windows job builds
and links the actual client.

## Next phases

1. Add an RGBA8 output path in the Rust image module and a Rust renderer FFI
   with opaque texture handles, explicit ownership, and presentation status.
2. Build an SDL3/wgpu smoke-test executable with a window, upload and present;
   then register a second backend in the client. Keep DirectDraw as the
   fallback until actual gameplay passes regression checks.
3. Move texture allocation and sprite blits (clipping, color key, palette,
   flip, scale) to the renderer. Replace the old CPU lighting/rasterizer and
   GDI text paths. Later replace the input/window loop with SDL3.
4. Remove DirectDraw and x86-specific code only after parity is verified, then
   validate x64 and Linux separately.

No network protocol, combat, collisions, server or persistent data changes.
