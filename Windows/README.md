# Horizore for Windows

**Not written yet.** This folder is where the Windows app goes. It will have the same look as the Mac
app and use the same C++ core from [`../Core`](../Core); only the buttons differ (Windows style instead of
liquid glass).

Plan:

- **Window and buttons:** Win32 / Direct3D 11, Windows-style controls, same layout as the Mac app
  (three views, side panel, object inspector, Settings with General / Appearance / Updates & Version / Source Code).
- **Drawing:** the ray-tracing shader of the Mac app ported from Metal to HLSL. It is fed by
  `hz_render_inputs` from the core, the same numbers the Mac app gives its shader, so both draw the same picture.
- **Everything else** (tunnel, objects, cameras, `.whsf` files, version checks) is the core: nothing to rewrite.
- **Updates:** the same Supabase project, in a separate table for Windows releases (so a Mac installer is never
  offered to a PC and the other way round); the installer will be an `.msi`.
- **Build:** CMake with the core, on GitHub Actions (there is no Windows machine to build on locally).

The core already builds and passes all its tests with MSVC on `windows-latest` (see `.github/workflows`).
