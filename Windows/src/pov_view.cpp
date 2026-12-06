#include "pov_view.h"

#include <d2d1.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "graphics.h"
#include "resource.h"

using Microsoft::WRL::ComPtr;

namespace app {

// ---- Shader (compiled once, shared by both views) --------------------------------------------------

namespace {

std::mutex gShaderMutex;
ComPtr<ID3DBlob> gVertexBlob;
ComPtr<ID3DBlob> gPixelBlob;
std::atomic<bool> gShadersReady{false};

std::string loadShaderSource() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_POV_SHADER), RT_RCDATA);
    if (!res) return "";
    HGLOBAL mem = LoadResource(nullptr, res);
    if (!mem) return "";
    return std::string(static_cast<const char*>(LockResource(mem)), SizeofResource(nullptr, res));
}

bool compileStage(const std::string& source, const char* entry, const char* target, ComPtr<ID3DBlob>& out,
                  std::string& error) {
    ComPtr<ID3DBlob> messages;
    HRESULT hr = D3DCompile(source.data(), source.size(), "pov.hlsl", nullptr, nullptr, entry, target,
                            D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &out, &messages);
    if (FAILED(hr)) {
        error = messages ? std::string(static_cast<const char*>(messages->GetBufferPointer()), messages->GetBufferSize())
                         : "shader compiler failed";
        return false;
    }
    return true;
}

}  // namespace

bool compilePovShaders(std::string& error) {
    std::lock_guard<std::mutex> lock(gShaderMutex);
    if (gShadersReady) return true;
    std::string source = loadShaderSource();
    if (source.empty()) {
        error = "The ray-tracing shader is missing from the program.";
        return false;
    }
    if (!compileStage(source, "povVertex", "vs_5_0", gVertexBlob, error)) return false;
    if (!compileStage(source, "povFragment", "ps_5_0", gPixelBlob, error)) return false;
    gShadersReady = true;
    return true;
}

bool povShadersReady() { return gShadersReady; }

// ---- Per-view Direct3D / Direct2D state ------------------------------------------------------------

struct PovView::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> uniformBuffer;
    ComPtr<ID3D11Buffer> objectBuffer;
    ComPtr<ID3D11RasterizerState> rasterizer;

    ComPtr<ID2D1RenderTarget> d2d;
    ComPtr<ID2D1SolidColorBrush> brush;

    UINT width = 0, height = 0;
    bool pipelineReady = false;
    std::vector<unsigned char> lastState;

    bool createDevice(HWND hwnd);
    bool createPipeline();
    bool resize(UINT w, UINT h);
    void releaseTargets() {
        // The swap chain can only be resized when nothing holds its buffers any more
        if (context) {
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->Flush();
        }
        d2d.Reset();
        brush.Reset();
        rtv.Reset();
    }
};

bool PovView::Impl::createDevice(HWND hwnd) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2, D3D11_SDK_VERSION,
                                   &device, &got, &context);
    if (FAILED(hr)) {
        // No suitable GPU: the software rasteriser is slow but draws the same picture
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 2, D3D11_SDK_VERSION, &device,
                               &got, &context);
        if (FAILED(hr)) return false;
    }
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 8;
    desc.Height = 8;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), hwnd, &desc, nullptr, nullptr, &swap))) return false;
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    return true;
}

bool PovView::Impl::createPipeline() {
    if (!povShadersReady()) return false;
    if (FAILED(device->CreateVertexShader(gVertexBlob->GetBufferPointer(), gVertexBlob->GetBufferSize(), nullptr, &vs)))
        return false;
    if (FAILED(device->CreatePixelShader(gPixelBlob->GetBufferPointer(), gPixelBlob->GetBufferSize(), nullptr, &ps)))
        return false;
    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.ByteWidth = sizeof(HZUniforms);
    if (FAILED(device->CreateBuffer(&bd, nullptr, &uniformBuffer))) return false;
    bd.ByteWidth = sizeof(HZGPUObject) * 8;
    if (FAILED(device->CreateBuffer(&bd, nullptr, &objectBuffer))) return false;
    // The full-screen triangle winds the other way round from Direct3D's default front face (Metal does
    // not cull by default), so culling must be off or nothing is drawn
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(device->CreateRasterizerState(&rd, &rasterizer))) return false;
    pipelineReady = true;
    return true;
}

bool PovView::Impl::resize(UINT w, UINT h) {
    releaseTargets();
    if (FAILED(swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) return false;
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    if (FAILED(device->CreateRenderTargetView(back.Get(), nullptr, &rtv))) return false;

    ComPtr<IDXGISurface> surface;
    if (FAILED(back.As(&surface))) return false;
    // Direct2D draws in pixels (96 dpi) so its coordinates match the shader's and the core's
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    if (FAILED(gfx::d2dFactory()->CreateDxgiSurfaceRenderTarget(surface.Get(), &props, &d2d))) return false;
    if (FAILED(d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &brush))) return false;
    width = w;
    height = h;
    return true;
}

// ---- The window ------------------------------------------------------------------------------------

bool PovView::registerClass(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_DBLCLKS | CS_OWNDC;
    wc.lpfnWndProc = &PovView::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"HorizorePOVView";
    return RegisterClassExW(&wc) != 0;
}

PovView* PovView::create(HWND parent, HINSTANCE instance, HZModel* model, int cam) {
    auto* view = new PovView();
    view->model_ = model;
    view->cam_ = cam;
    view->impl_ = new Impl();
    view->hwnd_ = CreateWindowExW(0, L"HorizorePOVView", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 100, 100,
                                  parent, nullptr, instance, view);
    if (!view->hwnd_ || !view->impl_->createDevice(view->hwnd_)) {
        if (view->hwnd_) DestroyWindow(view->hwnd_);
        delete view->impl_;
        delete view;
        return nullptr;
    }
    return view;
}

PovView::~PovView() { delete impl_; }

LRESULT CALLBACK PovView::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PovView* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<PovView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<PovView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle(msg, wp, lp);
}

namespace {
int keyFor(WPARAM vk) {
    switch (vk) {
        case 'W': return HZ_KEY_FORWARD;
        case 'S': return HZ_KEY_BACK;
        case 'A': return HZ_KEY_LEFT;
        case 'D': return HZ_KEY_RIGHT;
        case 'E': return HZ_KEY_UP;
        case 'Q': return HZ_KEY_DOWN;
        default: return -1;
    }
}
}  // namespace

LRESULT PovView::handle(UINT msg, WPARAM wp, LPARAM lp) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const double w = rc.right - rc.left, h = rc.bottom - rc.top;
    const float scale = dpiScale(hwnd_);
    auto point = [&]() { return POINT{static_cast<int>(static_cast<short>(LOWORD(lp))), static_cast<int>(static_cast<short>(HIWORD(lp)))}; };

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd_, &ps);
            EndPaint(hwnd_, &ps);
            forceRedraw_ = true;
            return 0;
        }
        case WM_SIZE:
            forceRedraw_ = true;
            return 0;
        case WM_MOUSEMOVE: {
            if (GetFocus() != hwnd_ && GetForegroundWindow() == GetAncestor(hwnd_, GA_ROOT)) SetFocus(hwnd_);
            if (onActivate) onActivate(this);
            POINT p = point();
            const double dx = (p.x - lastMouse_.x) / scale, dy = (p.y - lastMouse_.y) / scale;
            if (draggingGizmo_) {
                didDrag_ = true;
                hz_camera_gizmo_drag(model_, cam_, dx, dy, w, h);
                if (onModelChanged) onModelChanged();
            } else if (orbiting_) {
                didDrag_ = true;
                hz_camera_orbit(model_, cam_, dx, dy);
            } else if (looking_) {
                hz_camera_look(model_, cam_, dx, dy);
            }
            lastMouse_ = p;
            return 0;
        }
        case WM_LBUTTONDBLCLK:
            hz_camera_reset(model_, cam_);
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd_);
            SetCapture(hwnd_);
            POINT p = point();
            lastMouse_ = p;
            didDrag_ = false;
            orbiting_ = true;
            // Grabbing a gizmo arrow of the selected object moves it instead of orbiting
            if (hz_camera_gizmo_begin(model_, cam_, p.x, p.y, w, h)) {
                draggingGizmo_ = true;
                orbiting_ = false;
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (GetCapture() == hwnd_ && !looking_) ReleaseCapture();
            POINT p = point();
            const bool wasClick = orbiting_ && !didDrag_;
            if (draggingGizmo_) hz_camera_gizmo_end(model_, cam_);
            draggingGizmo_ = false;
            orbiting_ = false;
            if (wasClick) {
                // A plain click selects the object under the pointer (or clears the selection)
                hz_object_select(model_, hz_camera_pick(model_, cam_, p.x, p.y, w, h));
                if (onModelChanged) onModelChanged();
            }
            return 0;
        }
        case WM_RBUTTONDOWN:
            SetFocus(hwnd_);
            SetCapture(hwnd_);
            lastMouse_ = point();
            looking_ = true;
            return 0;
        case WM_RBUTTONUP:
            looking_ = false;
            if (GetCapture() == hwnd_ && !orbiting_ && !draggingGizmo_) ReleaseCapture();
            return 0;
        case WM_KEYDOWN:
        case WM_KEYUP: {
            int key = keyFor(wp);
            if (key < 0) break;
            hz_camera_key(model_, cam_, key, msg == WM_KEYDOWN ? 1 : 0);
            return 0;
        }
        case WM_KILLFOCUS:
            hz_camera_release_keys(model_, cam_);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

// ---- Drawing ---------------------------------------------------------------------------------------

void PovView::render() {
    if (!impl_ || !impl_->swap) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 0));
    const UINT h = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 0));
    if (w == 0 || h == 0 || !IsWindowVisible(hwnd_)) return;

    // The camera walks even while the shader is still being prepared
    const ULONGLONG now = GetTickCount64();
    const double dt = lastFrameTick_ ? std::min((now - lastFrameTick_) / 1000.0, 0.1) : 0.0;
    lastFrameTick_ = now;

    if (!impl_->pipelineReady && !impl_->createPipeline()) return;
    if (w != impl_->width || h != impl_->height) {
        if (!impl_->resize(w, h)) return;
        forceRedraw_ = true;
    }

    HZUniforms uniforms{};
    HZGPUObject objects[8];
    hz_render_inputs(model_, cam_, dt, static_cast<int>(w), static_cast<int>(h), &uniforms, objects);

    // Ray tracing the whole view is heavy, so skip frames that would look exactly like the last one
    std::vector<unsigned char> state(sizeof uniforms + sizeof objects);
    std::memcpy(state.data(), &uniforms, sizeof uniforms);
    std::memcpy(state.data() + sizeof uniforms, objects, sizeof objects);
    HZCameraState cs{};
    hz_camera_get(model_, cam_, &cs);
    if (!forceRedraw_ && state == impl_->lastState) return;
    impl_->lastState = std::move(state);
    forceRedraw_ = false;

    Impl& d = *impl_;
    d.context->UpdateSubresource(d.uniformBuffer.Get(), 0, nullptr, &uniforms, 0, 0);
    d.context->UpdateSubresource(d.objectBuffer.Get(), 0, nullptr, objects, 0, 0);

    D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
    d.context->RSSetViewports(1, &vp);
    d.context->RSSetState(d.rasterizer.Get());
    ID3D11RenderTargetView* targets[] = {d.rtv.Get()};
    d.context->OMSetRenderTargets(1, targets, nullptr);
    d.context->IASetInputLayout(nullptr);
    d.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    d.context->VSSetShader(d.vs.Get(), nullptr, 0);
    d.context->PSSetShader(d.ps.Get(), nullptr, 0);
    ID3D11Buffer* buffers[] = {d.uniformBuffer.Get(), d.objectBuffer.Get()};
    d.context->PSSetConstantBuffers(0, 2, buffers);
    d.context->Draw(3, 0);
    d.context->Flush();

    // The arrows and labels are drawn in the same frame with the same camera state as the picture, so
    // they never lag behind it
    ID2D1RenderTarget* rt = d.d2d.Get();
    rt->BeginDraw();
    gfx::drawPovOverlay(rt, d.brush.Get(), model_, cam_, cs, static_cast<float>(w), static_cast<float>(h));
    rt->EndDraw();

    d.swap->Present(0, 0);
}

}  // namespace app
