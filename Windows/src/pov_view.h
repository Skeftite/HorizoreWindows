// A POV view (Minimap 1 and 2): the ray-traced wormhole seen by a first-person camera, drawn with
// Direct3D 11, and the move gizmo and labels drawn on top with Direct2D in the same frame.
#pragma once

#include <functional>
#include <string>

#include "common.h"

namespace app {

/// Compiles the ray-tracing shader (HLSL ported from the Mac app's Metal shader). Takes a few seconds, so
/// call it from a worker thread; returns false and sets `error` if it fails.
bool compilePovShaders(std::string& error);
bool povShadersReady();

class PovView {
public:
    static bool registerClass(HINSTANCE instance);
    /// `cam` is 0 for POV1 and 1 for POV2
    static PovView* create(HWND parent, HINSTANCE instance, HZModel* model, int cam);
    ~PovView();

    HWND hwnd() const { return hwnd_; }
    int camera() const { return cam_; }

    /// Called once per display frame: walks the camera with the held keys and draws if anything changed
    void render();
    /// Draw again even if nothing seems to have changed (after a resize, a new Space Colour...)
    void invalidateFrame() { forceRedraw_ = true; }

    /// The pointer entered this view (menus and the toolbar act on it)
    std::function<void(PovView*)> onActivate;
    /// Selection, objects or the camera were changed by the user in this view
    std::function<void()> onModelChanged;

private:
    struct Impl;
    PovView() = default;
    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HZModel* model_ = nullptr;
    int cam_ = 0;
    bool forceRedraw_ = true;
    Impl* impl_ = nullptr;

    // Mouse state
    bool orbiting_ = false;
    bool draggingGizmo_ = false;
    bool looking_ = false;
    bool didDrag_ = false;
    POINT lastMouse_{};
    ULONGLONG lastFrameTick_ = 0;
};

}  // namespace app
