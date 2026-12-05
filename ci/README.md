# Continuous integration

`core-tests-windows.yml` builds the shared C++ core with MSVC and runs its tests on `windows-latest`.

To switch it on, copy it to `.github/workflows/core-tests-windows.yml`. It lives here because the access
token used to publish this repository could not create workflow files (GitHub only allows that with the
`workflow` scope). On GitHub you can do it in the browser: **Add file ▸ Create new file**, name it
`.github/workflows/core-tests-windows.yml`, paste the contents and commit. The first run answers the one
question that can't be tested on a Mac: does the core build and pass with the Microsoft compiler?
