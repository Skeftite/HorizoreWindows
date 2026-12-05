# Continuous integration

`core-tests-windows.yml` builds the shared C++ core with MSVC and runs its tests on `windows-latest`.

To switch it on, copy it to `.github/workflows/core-tests-windows.yml`. It lives here because the access
token used to publish this repository could not create workflow files (GitHub only allows that with the
`workflow` scope). On GitHub you can do it in the browser: **Add file ▸ Create new file**, name it
`.github/workflows/core-tests-windows.yml`, paste the contents and commit. The first run answers the one
question that can't be tested on a Mac: does the core build and pass with the Microsoft compiler?

## `windows.yml`

Builds the Windows app (`Windows/`) with MSVC, runs the core tests and a test that compiles the HLSL shader,
and uploads `Horizore-Windows.zip` (containing `Horizore.exe`) as an artifact. Copy it to
`.github/workflows/windows.yml` the same way. After a run, open it in the **Actions** tab and download the
artifact at the bottom of the page. Windows SmartScreen will warn about the unsigned file: **More info ▸ Run anyway**.
