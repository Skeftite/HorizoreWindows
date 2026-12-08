cmake_minimum_required(VERSION 3.16)
cmake_policy(SET CMP0091 NEW)
project(HorizoreWindows VERSION 2.1.2 LANGUAGES CXX)

# Horizore for Windows: Win32 + Direct3D 11 + Direct2D on top of the shared C++ core in ../Core.
#   cmake -S Windows -B build-win -A x64
#   cmake --build build-win --config Release
#   ctest --test-dir build-win -C Release        (core tests + the shader compiles)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# The program carries its runtime, so a PC without the Visual C++ redistributable can run it
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_subdirectory(../Core core)

add_executable(Horizore WIN32
  src/main.cpp
  src/pov_view.cpp
  src/preview_view.cpp
  src/graphics.cpp
  src/theme.cpp
  src/controls.cpp
  src/settings.cpp
  src/Horizore.rc)
target_link_libraries(Horizore PRIVATE horizore_core
  d3d11 d3dcompiler dxgi d2d1 dwrite comctl32 comdlg32 shell32 user32 gdi32
  dwmapi uxtheme gdiplus winhttp advapi32)
target_compile_definitions(Horizore PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
set_source_files_properties(src/Horizore.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pov.hlsl;${CMAKE_CURRENT_SOURCE_DIR}/src/Horizore.manifest;${CMAKE_CURRENT_SOURCE_DIR}/assets/Horizore.ico")
if(MSVC)
  target_compile_options(Horizore PRIVATE /W4 /utf-8)
  # Our own manifest (modern controls, DPI) is embedded by Horizore.rc: do not let the linker add a second one
  target_link_options(Horizore PRIVATE /MANIFEST:NO)
endif()

# The shader is the one thing that cannot be checked without a GPU compiler: this test compiles it
add_executable(shader_check tools/shader_check.cpp)
target_link_libraries(shader_check PRIVATE d3dcompiler)
target_compile_definitions(shader_check PRIVATE UNICODE _UNICODE)
enable_testing()
add_test(NAME shader_compiles COMMAND shader_check "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pov.hlsl")
