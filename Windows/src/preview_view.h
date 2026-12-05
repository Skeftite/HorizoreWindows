// The Preview (middle view): the two universe sheets joined by the wormhole tunnel, seen from an orbit
// camera you can drag. Port of PreviewMinimapView.swift, drawn with Direct2D.
#pragma once

#include <string>
#include <vector>

#include "common.h"

namespace app {

class PreviewView {
public:
    static bool registerClass(HINSTANCE instance);
    static PreviewView* create(HWND parent, HINSTANCE instance, HZModel* model);
    ~PreviewView();

    HWND hwnd() const { return hwnd_; }

    /// Once per display frame: redraws only if something the picture shows has changed
    void render();

private:
    struct Impl;
    PreviewView() = default;
    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HZModel* model_ = nullptr;
    Impl* impl_ = nullptr;

    static constexpr double kDefaultYaw = 0.5;
    static constexpr double kDefaultPitch = 0.06;
    double yaw_ = kDefaultYaw;
    double pitch_ = kDefaultPitch;
    bool dragging_ = false;
    POINT dragStart_{};
    double baseYaw_ = 0, basePitch_ = 0;
};

}  // namespace app
