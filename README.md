# Horizore for Windows

The Windows version of [Horizore](https://github.com/Skeftite/horizoreMac), a simulator of a traversable
wormhole between two worlds (a forest and a desert): walk through it, push objects through it and watch
the light bend around it.

> **Status: the Windows app is written but has not been built on a PC yet.** The shared C++ core (779 passing
> tests) and the app in `Windows/` (Win32, Direct3D 11, Direct2D) are here. Switch on `ci/windows.yml` (see
> `ci/README.md`) to get `Horizore.exe` from GitHub Actions; the first run will show any compile errors.
> Not done yet: Supabase updates, the `.msi` installer, the Settings window.

The Mac and Windows apps use the same core and look exactly alike; only the buttons differ (liquid glass on
the Mac, Windows style here).

```
Core/        C++17 core shared with the Mac app (tunnel and pit, objects and the width rule, cameras and
             light-bending projection, .whsf project files, versions). Plain C interface: include/horizore/c_api.h
Windows/     the Windows app (plan in Windows/README.md)
Supabase/    the update server shared with the Mac app; releases_windows.sql adds a separate table for Windows releases
ci/          GitHub Actions workflow that builds and tests the core with MSVC (copy to .github/workflows to switch it on)
```

## Build and test the core

With CMake and a C++17 compiler (Visual Studio 2019 or later on Windows):

```sh
cmake -S Core -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

On macOS or Linux `Core/build.sh` does the same with the system compiler.

The tests include numbers printed by the original Swift app: the throat profile of every shape, the pit
at every Reach, objects pushed into a narrow tunnel, camera projection, walking, orbiting, version
comparison and the exact inputs of the ray-tracing shader for 24 wormhole settings.

## The core in one picture

| Core part | What it does |
|---|---|
| `wormhole` | throat profile r(l) of the four shapes, the pit in the ground, presets |
| `objects` | cubes, spheres, cylinders; an object only passes if no wider than the tunnel |
| `camera` | walking, orbiting, light-bending projection, picking, the move gizmo |
| `model` | the settings, how far the tunnel has grown (Reach), layout of the three views |
| `project` | `.whsf` project files (JSON) and "has anything changed since it was saved" |
| `version` | `major.minor.fix` comparison; release notes split into commits |
| `c_api` | all of it as plain C functions, including `hz_render_inputs`, the numbers every renderer feeds its shader |

## Windows app plan

- Win32 / Direct3D 11 window with the same three views, side panel, object inspector and Settings as the Mac app.
- The ray-tracing shader of the Mac app ported from Metal to HLSL; it is fed by `hz_render_inputs`, the same
  numbers the Mac shader gets, so both draw the same picture.
- Updates from the same Supabase project, from the `releases_windows` table (installer: `.msi`).
- Built and packaged on GitHub Actions.

## Credits

Idea and visual reference: TechHômNay on YouTube.
