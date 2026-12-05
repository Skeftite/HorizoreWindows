#include "preview_view.h"

#include <d2d1.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "graphics.h"

using Microsoft::WRL::ComPtr;

namespace app {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct V3 {
    double x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }

/// Orbit camera with a mild perspective. Depth grows toward the viewer.
struct OrbitCamera {
    double yaw, pitch;
    float cx, cy;
    float scale;
    double distance = 4.5;

    /// View-space position: x right, y up, z toward the viewer (the camera sits at z = distance)
    V3 view(double x, double y, double z) const {
        const double x1 = x * std::cos(yaw) + z * std::sin(yaw);
        const double z1 = -x * std::sin(yaw) + z * std::cos(yaw);
        return {x1, y * std::cos(pitch) - z1 * std::sin(pitch), y * std::sin(pitch) + z1 * std::cos(pitch)};
    }
    D2D1_POINT_2F screen(V3 v) const {
        const double f = distance / (distance - v.z);
        return D2D1::Point2F(cx + static_cast<float>(v.x * f) * scale, cy - static_cast<float>(v.y * f) * scale);
    }
    struct Projected {
        D2D1_POINT_2F point;
        double depth;
    };
    Projected project(double x, double y, double z) const {
        V3 v = view(x, y, z);
        return {screen(v), v.z};
    }
    /// Height of the camera above the plane halfway between the sheets
    double height() const { return distance * std::sin(pitch); }
    /// Nearest depth that is still drawn
    double nearDepth() const { return distance - 0.25; }

    /// A flat polygon (world points) cut to the part in front of the camera, projected to the screen
    bool clippedPolygon(const std::vector<V3>& points, std::vector<D2D1_POINT_2F>& out) const {
        std::vector<V3> vs;
        for (const V3& p : points) vs.push_back(view(p.x, p.y, p.z));
        std::vector<V3> kept;
        for (size_t i = 0; i < vs.size(); i++) {
            const V3 a = vs[i], b = vs[(i + 1) % vs.size()];
            const bool aIn = a.z <= nearDepth(), bIn = b.z <= nearDepth();
            if (aIn) kept.push_back(a);
            if (aIn != bIn) {
                const double t = (nearDepth() - a.z) / (b.z - a.z);
                kept.push_back(a + (b - a) * t);
            }
        }
        if (kept.size() < 3) return false;
        out.clear();
        for (const V3& v : kept) out.push_back(screen(v));
        return true;
    }
    /// Perspective scale at a given depth (things nearer the viewer look bigger)
    float perspective(double depth) const { return static_cast<float>(distance / (distance - depth)); }
    /// Depth of the outward-facing horizontal normal at angle theta (positive = faces the viewer)
    double facing(double theta) const {
        const double nx = std::cos(theta), nz = std::sin(theta);
        const double z1 = -nx * std::sin(yaw) + nz * std::cos(yaw);
        return z1 * std::cos(pitch);
    }
};

struct Color {
    float r, g, b;
};

D2D1_COLOR_F toD2D(Color c, float a = 1.f) { return D2D1::ColorF(c.r, c.g, c.b, a); }

struct SheetStyle {
    Color base, spot;
    double spotRadius, spacing;
};

enum class Zone { Top, Tunnel, Bottom };

struct Placement {
    double x, y, z;
    Zone zone;
    std::array<double, 3> tangentA, tangentB, facing;
    double size;
};

struct SurfaceItem {
    Placement placement;
    int observer;  // 0 or 1 for the observers, -1 for an object marker
    bool selected;
};

constexpr Color kWormholeBlue{0.22f, 0.52f, 0.93f};
constexpr double kSheetHalf = 4.0;
constexpr double kFarOut = 0.9;

}  // namespace

// ---- State of the view -----------------------------------------------------------------------------

struct PreviewView::Impl {
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    UINT width = 0, height = 0;
    std::vector<double> lastKey;
    std::string lastSpaceColor;
    bool force = true;

    // What the Preview shows, read from the core each frame
    double sharpness = 0.5, length = 10, radius = 1.5, reach = 100, opening = 1;
    Color space{0.86f, 0.87f, 0.86f};
    int shape = 0;
    bool connected = true;
    double throat = 1.5, pitDrop = 0;
    HZCameraState explorer[2]{};
    std::vector<HZObject> objects;
    OrbitCamera cam{};
    double minR = 0.1, maxR = 0.2;

    // ---- geometry helpers
    double sheetY() const {
        return length >= 4 ? 0.2 + 0.03 * length : 0.005 + (0.32 - 0.005) * std::max(length, 0.0) / 4;
    }
    double tipT() const { return std::max(0.5 * std::min(std::max(reach, 0.0), 100.0) / 100, 0.004); }
    double wallRadius(double t) const {
        t = std::min(std::max(t, 0.0), 1.0);
        if (connected) return hz_wall_radius(std::fabs(2 * (t - 0.5)), minR, maxR, sharpness, shape);
        const double s = std::min((t < 0.5 ? t : 1 - t) / tipT(), 1.0);
        return 1.3 * maxR * std::pow(1 - s, 1.6 + 1.2 * sharpness);
    }
    std::vector<std::pair<double, double>> tunnelRanges() const {
        if (connected) return {{0, 1}};
        if (reach < 1) return {};
        return {{0, tipT()}, {1 - tipT(), 1}};
    }

    ComPtr<ID2D1PathGeometry> polygon(const std::vector<D2D1_POINT_2F>& pts, bool closed = true) const {
        ComPtr<ID2D1PathGeometry> g;
        gfx::d2dFactory()->CreatePathGeometry(&g);
        ComPtr<ID2D1GeometrySink> sink;
        g->Open(&sink);
        sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
        for (size_t i = 1; i < pts.size(); i++) sink->AddLine(pts[i]);
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        sink->Close();
        return g;
    }
    std::vector<D2D1_POINT_2F> circle(double y, double r, int segments = 48) const {
        std::vector<D2D1_POINT_2F> pts;
        for (int i = 0; i <= segments; i++) {
            const double a = static_cast<double>(i) / segments * 2 * kPi;
            pts.push_back(cam.project(r * std::cos(a), y, r * std::sin(a)).point);
        }
        return pts;
    }
    void fill(const std::vector<D2D1_POINT_2F>& pts, D2D1_COLOR_F color) {
        if (pts.size() < 3) return;
        brush->SetColor(color);
        rt->FillGeometry(polygon(pts).Get(), brush.Get());
    }

    void readState(HZModel* m);
    void draw(HZModel* m);
    void drawSheet(double y, const SheetStyle& style, double holeRadius);
    void drawTunnel(const std::vector<SurfaceItem>& items);
    void drawItem(const SurfaceItem& item);
    void drawMarker(const Placement& p, bool selected);
    void drawObserver(const Placement& p, int index);
    Placement placement(double l, double azimuth) const;
    std::vector<SurfaceItem> surfaceItems() const;
};

void PreviewView::Impl::readState(HZModel* m) {
    sharpness = hz_get_double(m, HZ_SHARPNESS);
    length = hz_get_double(m, HZ_LENGTH);
    radius = hz_get_double(m, HZ_RADIUS);
    reach = hz_peak_reach(m);
    opening = hz_tunnel_opening(m);
    shape = hz_get_shape(m);
    connected = reach >= 100;
    float r, g, b;
    parseHexColor(hz_get_space_color(m), r, g, b);
    space = {r, g, b};
    throat = hz_open_radius(m);
    double pit[5];
    hz_pit(m, pit);
    pitDrop = pit[4];
    hz_camera_get(m, 0, &explorer[0]);
    hz_camera_get(m, 1, &explorer[1]);
    objects.clear();
    const int n = hz_object_count(m);
    for (int i = 0; i < n; i++) {
        HZObject o{};
        if (hz_object_get(m, i, &o)) objects.push_back(o);
    }
}

Placement PreviewView::Impl::placement(double l, double a) const {
    const double mouth = length / 2;  // the tunnel spans half the length on each side of the throat
    const double outer = mouth + 24.0;
    const double size = std::min(0.045, std::max(0.02, minR * 0.8));
    const std::array<double, 3> around{-std::sin(a), 0.0, std::cos(a)};
    const std::array<double, 3> radial{std::cos(a), 0.0, std::sin(a)};
    const double sy = sheetY();

    if (std::fabs(l) <= mouth) {
        // 0 at the top mouth (world B), 1 at the bottom mouth (world A)
        const double tp = tipT();
        const double t = connected ? 0.5 + l / (2 * mouth) : (l >= 0 ? 1 - tp * (1 - l / mouth) : tp * (1 + l / mouth));
        const double r = wallRadius(t);
        // Tangent along the wall (increasing t = going down), normalised
        const double dr = (wallRadius(t + 0.01) - wallRadius(t - 0.01)) / 0.02;
        const double dy = -2 * sy;
        const double norm = std::sqrt(dr * dr + dy * dy);
        const std::array<double, 3> along{dr * radial[0] / norm, dy / norm, dr * radial[2] / norm};
        const double sign = t < 0.5 ? 1.0 : -1.0;
        return Placement{r * radial[0], sy - 2 * sy * t, r * radial[2], Zone::Tunnel, around, along,
                         {along[0] * sign, along[1] * sign, along[2] * sign}, size};
    }
    const double f = std::min((std::fabs(l) - mouth) / (outer - mouth), 1.0);
    const double r = maxR + f * (kFarOut - maxR);
    const bool top = l < 0;  // world B is the upper sheet
    return Placement{r * radial[0], top ? sy : -sy, r * radial[2], top ? Zone::Top : Zone::Bottom, around, radial,
                     {-radial[0], 0, -radial[2]}, size};
}

std::vector<SurfaceItem> PreviewView::Impl::surfaceItems() const {
    std::vector<SurfaceItem> result;
    for (const HZObject& o : objects) {
        const double dx = o.x, dy = o.y + pitDrop, dz = o.z;
        const double r = std::sqrt(dx * dx + dy * dy + dz * dz);
        const double proper = std::sqrt(std::max(r * r - throat * throat, 0.0));
        const double signedDist = (o.inOtherWorld ? -1.0 : 1.0) * proper;
        Placement p = placement(signedDist, std::atan2(o.z, o.x));
        p.size *= 0.7;
        result.push_back({p, -1, o.selected != 0});
    }
    for (int i = 0; i < 2; i++) {
        Placement p = placement(explorer[i].signedDistance, explorer[i].azimuth);
        p.size *= 0.8;
        result.push_back({p, i, false});
    }
    return result;
}

void PreviewView::Impl::drawSheet(double y, const SheetStyle& style, double holeRadius) {
    const double s = kSheetHalf;
    std::vector<D2D1_POINT_2F> outline;
    if (!cam.clippedPolygon({{-s, y, -s}, {s, y, -s}, {s, y, s}, {-s, y, s}}, outline)) return;
    const std::vector<D2D1_POINT_2F> hole = circle(y, holeRadius);

    ComPtr<ID2D1PathGeometry> outlineGeo = polygon(outline);
    ComPtr<ID2D1Geometry> mask = outlineGeo;
    ComPtr<ID2D1GeometryGroup> group;
    ComPtr<ID2D1PathGeometry> holeGeo = polygon(hole);
    if (connected) {
        // The sheet only opens once the tunnel has reached the other world; until then it is solid
        // under its peak. Even-odd fill keeps the hole open.
        ID2D1Geometry* parts[] = {outlineGeo.Get(), holeGeo.Get()};
        gfx::d2dFactory()->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, parts, 2, &group);
        mask = group;
    }
    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), mask.Get()), nullptr);
    brush->SetColor(toD2D(style.base));
    rt->FillGeometry(outlineGeo.Get(), brush.Get());

    // Spots in staggered rows; skipped under the blue puddle and behind the camera
    const int count = static_cast<int>(2 * s / style.spacing);
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < count; j++) {
            const double cx = -s + style.spacing * (i + 0.5 + (j % 2 == 0 ? 0 : 0.5));
            const double cz = -s + style.spacing * (j + 0.5);
            if (std::sqrt(cx * cx + cz * cz) <= holeRadius * 2.2) continue;
            if (cam.view(cx, y, cz).z >= cam.nearDepth() - 0.3) continue;
            std::vector<D2D1_POINT_2F> spot;
            for (int k = 0; k <= 8; k++) {
                const double a = static_cast<double>(k) / 8 * 2 * kPi;
                spot.push_back(cam.project(cx + style.spotRadius * std::cos(a), y, cz + style.spotRadius * 0.8 * std::sin(a)).point);
            }
            fill(spot, toD2D(style.spot));
        }
    }
    // The wormhole's mouth spreads into the sheet as a blue puddle with a soft edge
    for (int k = 8; k >= 0; k--) {
        const double r = holeRadius * (1.25 + 0.22 * k);
        fill(circle(y, r), toD2D(kWormholeBlue, k <= 2 ? 0.85f : 0.18f));
    }
    rt->PopLayer();
    if (connected) {
        brush->SetColor(D2D1::ColorF(0.14f, 0.38f, 0.80f));
        rt->DrawGeometry(holeGeo.Get(), brush.Get(), 1.5f);
    }
}

void PreviewView::Impl::drawTunnel(const std::vector<SurfaceItem>& items) {
    const int segments = 32;
    const int around = 36;
    const double sy = sheetY();
    auto yAt = [&](double t) { return sy - 2 * sy * t; };

    struct Face {
        std::array<D2D1_POINT_2F, 4> pts;
        double depth;
        D2D1_COLOR_F color;
    };
    std::vector<Face> faces;

    const auto ranges = tunnelRanges();
    const int perRange = segments / std::max<int>(static_cast<int>(ranges.size()), 1);
    std::vector<std::pair<double, double>> bands;
    for (const auto& range : ranges) {
        const double span = range.second - range.first;
        for (int i = 0; i < perRange; i++)
            bands.push_back({range.first + span * i / perRange, range.first + span * (i + 1) / perRange});
    }
    const double tp = tipT();
    for (const auto& band : bands) {
        const double t0 = band.first, t1 = band.second, tm = (t0 + t1) / 2;
        const double r0 = wallRadius(t0), r1 = wallRadius(t1);
        for (int j = 0; j < around; j++) {
            const double a0 = static_cast<double>(j) / around * 2 * kPi;
            const double a1 = static_cast<double>(j + 1) / around * 2 * kPi;
            const auto p00 = cam.project(r0 * std::cos(a0), yAt(t0), r0 * std::sin(a0));
            const auto p01 = cam.project(r0 * std::cos(a1), yAt(t0), r0 * std::sin(a1));
            const auto p11 = cam.project(r1 * std::cos(a1), yAt(t1), r1 * std::sin(a1));
            const auto p10 = cam.project(r1 * std::cos(a0), yAt(t1), r1 * std::sin(a0));

            // Blue with darker wavy patches, shaded by how much the face turns toward the viewer
            const double am = (a0 + a1) / 2;
            double shade = 0.62 + 0.38 * std::min(std::max(cam.facing(am) * 0.5 + 0.5, 0.0), 1.0);
            if (!connected) {
                // A low peak is almost flat, so it is lit like the puddle rather than like a wall
                const double steepness = std::min(2 * sy * tp / std::max(1.3 * maxR, 1e-6), 1.0);
                shade = 1 - (1 - shade) * steepness;
            }
            const double wave = std::sin(3 * am + 9 * tm + 1.7 * std::sin(5 * tm + 2 * am));
            const double dark = std::min(std::max((wave - 0.15) / 0.4, 0.0), 1.0);
            const float cr = static_cast<float>((0.22 - 0.08 * dark) * shade);
            const float cg = static_cast<float>((0.52 - 0.14 * dark) * shade);
            const float cb = static_cast<float>((0.93 - 0.13 * dark) * shade);
            faces.push_back({{p00.point, p01.point, p11.point, p10.point},
                             p00.depth + p01.depth + p11.depth + p10.depth, D2D1::ColorF(cr, cg, cb)});
        }
    }

    // Painter's algorithm: far faces first. A robot crawling on the tunnel wall is slotted into the same
    // order, so the wall in front of it hides it when it is on the far side.
    struct Pending {
        const SurfaceItem* item;
        double depth;
    };
    std::vector<Pending> pending;
    for (const SurfaceItem& item : items) {
        pending.push_back({&item, 4 * cam.project(item.placement.x, item.placement.y, item.placement.z).depth + 0.2});
    }
    std::sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) { return a.depth < b.depth; });
    std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) { return a.depth < b.depth; });
    size_t next = 0;
    for (const Face& face : faces) {
        while (next < pending.size() && face.depth > pending[next].depth) drawItem(*pending[next++].item);
        std::vector<D2D1_POINT_2F> pts(face.pts.begin(), face.pts.end());
        ComPtr<ID2D1PathGeometry> g = polygon(pts);
        brush->SetColor(face.color);
        rt->FillGeometry(g.Get(), brush.Get());
        rt->DrawGeometry(g.Get(), brush.Get(), 0.6f);  // hides the seams
    }
    while (next < pending.size()) drawItem(*pending[next++].item);
}

void PreviewView::Impl::drawItem(const SurfaceItem& item) {
    if (item.observer >= 0) drawObserver(item.placement, item.observer);
    else drawMarker(item.placement, item.selected);
}

// A plain disc lying on the surface: where an object is on the diagram
void PreviewView::Impl::drawMarker(const Placement& p, bool selected) {
    std::vector<D2D1_POINT_2F> pts;
    const int segments = 20;
    for (int i = 0; i <= segments; i++) {
        const double th = static_cast<double>(i) / segments * 2 * kPi;
        const double c = std::cos(th), s = std::sin(th);
        pts.push_back(cam.project(p.x + p.size * (c * p.tangentA[0] + s * p.tangentB[0]),
                                  p.y + p.size * (c * p.tangentA[1] + s * p.tangentB[1]),
                                  p.z + p.size * (c * p.tangentA[2] + s * p.tangentB[2])).point);
    }
    ComPtr<ID2D1PathGeometry> g = polygon(pts);
    brush->SetColor(D2D1::ColorF(0.80f, 0.80f, 0.82f));
    rt->FillGeometry(g.Get(), brush.Get());
    brush->SetColor(selected ? D2D1::ColorF(1.0f, 0.62f, 0.15f) : D2D1::ColorF(0, 0, 0, 0.45f));
    rt->DrawGeometry(g.Get(), brush.Get(), selected ? 2.f : 1.f);
}

// An observer, drawn like the camera in the reference video: an eyeball looking toward the throat with a
// short stick showing the way it faces. White for the first POV view, dark for the second.
void PreviewView::Impl::drawObserver(const Placement& p, int index) {
    const auto projected = cam.project(p.x, p.y, p.z);
    const D2D1_POINT_2F c = projected.point;
    const float r = static_cast<float>(p.size * 1.3) * cam.scale * cam.perspective(projected.depth);
    const auto tip = cam.project(p.x + p.facing[0] * p.size * 3, p.y + p.facing[1] * p.size * 3,
                                 p.z + p.facing[2] * p.size * 3).point;
    float dx = tip.x - c.x, dy = tip.y - c.y;
    const float len = std::max(std::hypot(dx, dy), 0.001f);
    dx /= len;
    dy /= len;

    const bool isFirst = index == 0;
    brush->SetColor(D2D1::ColorF(0.90f, 0.18f, 0.16f));
    rt->DrawLine(c, D2D1::Point2F(c.x + dx * r * 2.2f, c.y + dy * r * 2.2f), brush.Get(), std::max(r * 0.35f, 1.2f));

    const D2D1_COLOR_F light = isFirst ? D2D1::ColorF(1, 1, 1) : D2D1::ColorF(0.32f, 0.32f, 0.34f);
    const D2D1_COLOR_F dark = isFirst ? D2D1::ColorF(0.72f, 0.74f, 0.78f) : D2D1::ColorF(0.10f, 0.10f, 0.12f);
    D2D1_GRADIENT_STOP stops[2] = {{0.f, light}, {1.f, dark}};
    ComPtr<ID2D1GradientStopCollection> collection;
    rt->CreateGradientStopCollection(stops, 2, &collection);
    ComPtr<ID2D1RadialGradientBrush> gradient;
    if (collection) {
        rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(c.x - r * 0.35f, c.y - r * 0.35f), D2D1::Point2F(0, 0), r * 1.4f, r * 1.4f),
            collection.Get(), &gradient);
    }
    const D2D1_ELLIPSE ball = D2D1::Ellipse(c, r, r);
    if (gradient) rt->FillEllipse(ball, gradient.Get());
    brush->SetColor(D2D1::ColorF(0, 0, 0, 0.35f));
    rt->DrawEllipse(ball, brush.Get(), 0.6f);

    const D2D1_POINT_2F eye = D2D1::Point2F(c.x + dx * r * 0.45f, c.y + dy * r * 0.45f);
    brush->SetColor(D2D1::ColorF(0.25f, 0.55f, 0.95f));
    rt->FillEllipse(D2D1::Ellipse(eye, r * 0.45f, r * 0.45f), brush.Get());
    brush->SetColor(D2D1::ColorF(0, 0, 0));
    rt->FillEllipse(D2D1::Ellipse(eye, r * 0.22f, r * 0.22f), brush.Get());

    const wchar_t number[2] = {static_cast<wchar_t>(L'1' + index), 0};
    gfx::drawText(rt.Get(), brush.Get(), number, D2D1::RectF(c.x - 8, c.y - r - 15, c.x + 8, c.y - r - 1),
                  gfx::textFormat(11, true, DWRITE_TEXT_ALIGNMENT_CENTER), D2D1::ColorF(0, 0, 0, 0.75f));
}

void PreviewView::Impl::draw(HZModel* m) {
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const double sy = sheetY();
    // `scale` shrinks longer tunnels to fit; the Mac view uses points, so convert from pixels
    cam.cx = w / 2;
    cam.cy = h / 2;
    cam.scale = std::min(w * 0.30f, static_cast<float>(h * 0.62 / (2 * sy)));
    (void)m;

    const double fullMinR = std::min(std::max(radius / 1.5, 0.4), 2.5) * 0.10;
    // Smooth throats open into a wide, gentle mouth; sharp ones stay narrow up to a corner
    maxR = std::min(fullMinR * (1.3 + 1.4 * (1 - sharpness)), 0.6);
    // Just after the peaks meet the neck is narrow, and it widens as the tunnel opens
    minR = connected ? fullMinR * (0.15 + 0.85 * std::min(std::max(opening, 0.0), 1.0)) : fullMinR;

    // The space behind everything, with soft sun rays from the vanishing point. The rays take on the space
    // colour: bright on a light space, only a faint pattern on a dark one.
    rt->Clear(toD2D(space));
    const double lum = 0.2126 * space.r + 0.7152 * space.g + 0.0722 * space.b;
    const float rayOpacity = static_cast<float>(0.05 + 0.30 * lum);
    const double reachPx = std::max(w, h);
    for (int k = 0; k < 24; k += 2) {
        const double a0 = static_cast<double>(k) / 24 * 2 * kPi, a1 = static_cast<double>(k + 1) / 24 * 2 * kPi;
        fill({D2D1::Point2F(cam.cx, cam.cy),
              D2D1::Point2F(cam.cx + static_cast<float>(std::cos(a0) * reachPx), cam.cy + static_cast<float>(std::sin(a0) * reachPx)),
              D2D1::Point2F(cam.cx + static_cast<float>(std::cos(a1) * reachPx), cam.cy + static_cast<float>(std::sin(a1) * reachPx))},
             D2D1::ColorF(1, 1, 1, rayOpacity));
    }

    const SheetStyle desert{{0.87f, 0.80f, 0.66f}, {0.80f, 0.72f, 0.57f}, 0.16, 0.55};
    const SheetStyle forest{{0.20f, 0.76f, 0.16f}, {0.33f, 0.86f, 0.28f}, 0.11, 0.40};

    // The robot and the objects are drawn right after the surface they sit on, so a nearer sheet can
    // still hide them
    const std::vector<SurfaceItem> items = surfaceItems();
    std::vector<SurfaceItem> sheetItems, tunnelItems;
    for (const SurfaceItem& it : items) (it.placement.zone == Zone::Tunnel ? tunnelItems : sheetItems).push_back(it);
    auto depthOf = [&](const SurfaceItem& it) { return cam.project(it.placement.x, it.placement.y, it.placement.z).depth; };

    if (std::fabs(cam.height()) < sy) {
        // Between the sheets: both sheets are behind the tunnel; objects on them in front of the tunnel's
        // axis go on top of it
        drawSheet(sy, desert, maxR);
        drawSheet(-sy, forest, maxR);
        for (const SurfaceItem& it : sheetItems) if (depthOf(it) < 0) drawItem(it);
        drawTunnel(tunnelItems);
        for (const SurfaceItem& it : sheetItems) if (depthOf(it) >= 0) drawItem(it);
    } else {
        // Above or below both sheets: the farther sheet, then the tunnel, then the nearer (opaque) sheet,
        // which hides what is behind it
        const bool topIsNearer = cam.height() > 0;
        auto onNearer = [&](const SurfaceItem& it) {
            return (it.placement.zone == Zone::Top && topIsNearer) || (it.placement.zone == Zone::Bottom && !topIsNearer);
        };
        if (topIsNearer) drawSheet(-sy, forest, maxR);
        else drawSheet(sy, desert, maxR);
        drawTunnel(tunnelItems);
        for (const SurfaceItem& it : sheetItems) if (!onNearer(it)) drawItem(it);
        if (topIsNearer) drawSheet(sy, desert, maxR);
        else drawSheet(-sy, forest, maxR);
        for (const SurfaceItem& it : sheetItems) if (onNearer(it)) drawItem(it);
    }

    // Labels
    const D2D1_COLOR_F brown = D2D1::ColorF(0.36f, 0.27f, 0.17f);
    auto centred = [&](const wchar_t* text, float x, float y, D2D1_COLOR_F color) {
        gfx::drawText(rt.Get(), brush.Get(), text, D2D1::RectF(x - 140, y - 9, x + 140, y + 9),
                      gfx::textFormat(11, true, DWRITE_TEXT_ALIGNMENT_CENTER), color);
    };
    centred(L"UNIVERSE B · DESERT (UPPER SHEET)", 120, 12, brown);
    centred(L"UNIVERSE A · FOREST (LOWER SHEET)", 120, h - 12, D2D1::ColorF(1, 1, 1, 0.9f));
    centred(L"Drag to orbit · double-click resets", w - 120, h - 12, D2D1::ColorF(1, 1, 1, 0.85f));
    const std::wstring name = widen(hz_shape_name(shape));
    wchar_t label[160];
    if (connected) {
        if (opening < 1) swprintf(label, 160, L"%ls · OPENING %d%%", name.c_str(), static_cast<int>(opening * 100));
        else swprintf(label, 160, L"%ls", name.c_str());
    } else {
        swprintf(label, 160, L"%ls · NOT CONNECTED (peaks %d%% grown)", name.c_str(), static_cast<int>(reach));
    }
    gfx::drawText(rt.Get(), brush.Get(), label, D2D1::RectF(w / 2, 3, w - 8, 21),
                  gfx::textFormat(11, true, DWRITE_TEXT_ALIGNMENT_TRAILING),
                  connected ? brown : D2D1::ColorF(0.75f, 0.18f, 0.12f));

    brush->SetColor(D2D1::ColorF(0.5f, 0.5f, 0.5f, 0.35f));
    rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), brush.Get(), 1.f);
}

// ---- The window ------------------------------------------------------------------------------------

bool PreviewView::registerClass(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &PreviewView::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"HorizorePreviewView";
    return RegisterClassExW(&wc) != 0;
}

PreviewView* PreviewView::create(HWND parent, HINSTANCE instance, HZModel* model) {
    auto* view = new PreviewView();
    view->model_ = model;
    view->impl_ = new Impl();
    view->hwnd_ = CreateWindowExW(0, L"HorizorePreviewView", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 100, 100,
                                  parent, nullptr, instance, view);
    if (!view->hwnd_) {
        delete view->impl_;
        delete view;
        return nullptr;
    }
    return view;
}

PreviewView::~PreviewView() { delete impl_; }

LRESULT CALLBACK PreviewView::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PreviewView* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<PreviewView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<PreviewView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle(msg, wp, lp);
}

LRESULT PreviewView::handle(UINT msg, WPARAM wp, LPARAM lp) {
    const float scale = dpiScale(hwnd_);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd_, &ps);
            EndPaint(hwnd_, &ps);
            impl_->force = true;
            return 0;
        }
        case WM_SIZE:
            impl_->force = true;
            return 0;
        case WM_LBUTTONDBLCLK:
            yaw_ = kDefaultYaw;
            pitch_ = kDefaultPitch;
            return 0;
        case WM_LBUTTONDOWN:
            SetCapture(hwnd_);
            dragging_ = true;
            dragStart_ = POINT{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            baseYaw_ = yaw_;
            basePitch_ = pitch_;
            return 0;
        case WM_MOUSEMOVE:
            if (dragging_) {
                const double dx = (static_cast<short>(LOWORD(lp)) - dragStart_.x) / scale;
                const double dy = (static_cast<short>(HIWORD(lp)) - dragStart_.y) / scale;
                yaw_ = baseYaw_ + dx * 0.01;
                pitch_ = std::min(std::max(basePitch_ + dy * 0.01, -1.3), 1.3);
            }
            return 0;
        case WM_LBUTTONUP:
            dragging_ = false;
            if (GetCapture() == hwnd_) ReleaseCapture();
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void PreviewView::render() {
    Impl& d = *impl_;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 0));
    const UINT h = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 0));
    if (w == 0 || h == 0 || !IsWindowVisible(hwnd_)) return;

    if (!d.rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.f, 96.f);
        if (FAILED(gfx::d2dFactory()->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(w, h)), &d.rt)))
            return;
        d.rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &d.brush);
        d.width = w;
        d.height = h;
        d.force = true;
    }
    if (w != d.width || h != d.height) {
        d.rt->Resize(D2D1::SizeU(w, h));
        d.width = w;
        d.height = h;
        d.force = true;
    }

    d.readState(model_);
    // Redraw only when something the picture shows has changed (it used to keep a CPU core busy)
    std::vector<double> key{yaw_, pitch_, static_cast<double>(w), static_cast<double>(h), d.sharpness, d.length, d.radius,
                            d.reach, d.opening, d.throat, d.pitDrop, d.space.r, d.space.g, d.space.b,
                            static_cast<double>(d.shape)};
    for (const auto& e : d.explorer) {
        key.push_back(e.signedDistance);
        key.push_back(e.azimuth);
    }
    for (const HZObject& o : d.objects) {
        for (double v : {o.x, o.y, o.z, o.size, static_cast<double>(o.kind), static_cast<double>(o.inOtherWorld),
                         static_cast<double>(o.selected)}) key.push_back(v);
    }
    if (!d.force && key == d.lastKey) return;
    d.lastKey = std::move(key);
    d.force = false;

    d.cam.yaw = yaw_;
    d.cam.pitch = pitch_;
    d.rt->BeginDraw();
    d.rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    d.draw(model_);
    if (d.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        d.rt.Reset();
        d.brush.Reset();
    }
}

}  // namespace app
