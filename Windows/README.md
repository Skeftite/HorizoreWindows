# Horizore for Windows

The Windows app of Horizore. It looks and behaves like the Mac app because what Horizore *does* is decided by
the same C++ core in [`../Core`](../Core) (tunnel and pit, objects, cameras and the light-bending projection,
`.whsf` files, version comparison). This app only draws that and passes input to it; the buttons are the
normal Windows ones.

```
Windows/
  src/
    main.cpp          main window: the three views, the panel, menus and shortcuts, .whsf Open/Save, dividers
    pov_view.cpp      POV1 / POV2: Direct3D 11 ray tracing + the move gizmo and labels drawn by Direct2D
    preview_view.cpp  the Preview (embedding diagram), Direct2D; port of PreviewMinimapView.swift
    graphics.cpp      Direct2D / DirectWrite helpers and the POV overlay
    Horizore.rc       resources: the shader, the manifest (modern controls, per-monitor DPI), version
  shaders/pov.hlsl    the ray-tracing shader, GENERATED from the Mac app's Metal shader (do not edit)
  tools/
    port_shader.py    Metal -> HLSL: python3 -I tools/port_shader.py ../Mac/Horizore/POVMinimap/POVMinimapView.swift shaders/pov.hlsl
    shader_check.cpp  compiles pov.hlsl like the app does (run by ctest)
  ci/windows.yml      GitHub Actions: build, test, zip (copy to .github/workflows/)
  CMakeLists.txt
```

## Build

Needs Windows 10 or later, Visual Studio 2022 (C++ desktop workload) and CMake 3.16+.

```bat
cmake -S Windows -B build-win -A x64
cmake --build build-win --config Release
ctest --test-dir build-win -C Release
build-win\Release\Horizore.exe
```

`ctest` runs the core's tests and `shader_check`, which compiles the HLSL with the same compiler the app uses.

## Look and settings

The window follows the Windows light / dark setting (and the accent colour) live; **File ▸ Settings…** (Ctrl+,) has
General, Appearance (System / Light / Dark, Space Colour), Updates & Version and Source Code. Buttons and sliders are
drawn by the app (`src/controls.cpp`, GDI+) with the colours from `src/theme.cpp`. Preferences are kept in
`HKEY_CURRENT_USER\Software\Horizore`.

Updates: when Horizore opens, and every 30 minutes, it reads the public Supabase table `releases_windows`
(`src/settings.cpp`); if a newer version is published it tells you once and the Download button opens the file for
this PC (x64 or arm64). It polls rather than listening for the instant "published" push the Mac app uses.

## Downloads

Two builds from the same source: `Horizore-<version>.exe` for Intel/AMD PCs (x64) and
`Horizore-<version>-arm64.exe` for Windows on ARM (Surface Pro, Copilot+ PCs). The x64 build also runs on ARM PCs
through Windows' emulation, only slower. To build for ARM yourself: `cmake -S Windows -B build-arm -A ARM64`.

## How it matches the Mac app

- **Same numbers into the shader.** Each frame the app calls `hz_render_inputs`, exactly like the Mac app, and
  hands the result to the shader. The shader is the Metal one translated mechanically by `tools/port_shader.py`
  (types, intrinsics, `inout`), so changing the algorithm means changing the Metal source and running the
  script again.
- **Gizmo and labels in the same frame.** They are drawn with Direct2D onto the same swap-chain surface right
  after the shader, with the same camera state, so the arrows never lag behind the picture.
- **Preview** redraws only when something it shows changed.
- **Layout:** Main + side, Side by side, Stacked; draggable dividers; drag a view's title bar onto another to
  swap; the same defaults as the Mac app.
- **Controls:** left-drag orbit, right-drag look, W/A/S/D walk, E/Q up/down, double-click resets, click selects,
  drag the arrows to move an object. Menus and shortcuts follow the Mac ones with Ctrl instead of ⌘.

## Status

| Part | State |
|---|---|
| Window, three views, panel, menus, shortcuts, `.whsf` Open/Save, quit prompt | written |
| Direct3D 11 renderer with the ported shader, Direct2D overlay and Preview | written |
| Compiled and run on a Windows PC | **not yet**: there is no Windows machine here, so the first CI run will show any compile errors |
| Update notification from the Supabase `releases_windows` table, Settings window, light/dark mode, icon | written (2.1.1), not run on a PC yet |
| `.msi` installer, instant (realtime) update push | not started |
