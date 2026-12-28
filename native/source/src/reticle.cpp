// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <Windows.h>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "hud_panel.h"
#include "interfaces.h"
#include "method.h"
#include "view_hook.h"
#include "view_setup.h"

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;

// What the mark's trace is made with: set by whichever crosshair goes in.
const EngineTrace* g_trace = nullptr;
double g_distanceInches = 0;

void SetAim(const EngineTrace& trace, double distanceCm) {
    g_trace = &trace;
    g_distanceInches = distanceCm / kInchToCm;
}

// Off until every crosshair hook the backend asked for is in: the hooks that
// went in before one that failed leave the crosshair where the game puts it.
std::atomic<bool> g_live{false};

const std::optional<FrameViews>& PlacingFrame() {
    static const std::optional<FrameViews> kNone;
    return g_live.load(std::memory_order_acquire) ? LastFrame() : kNone;
}

// The last aim worked out: every crosshair draw of one view (GetDrawPosition
// and up to four Paints) asks for the same one, and each answer is a trace.
// Game thread only, as LastFrame is.
struct Aimed {
    bool valid = false;
    unsigned serial = 0;
    Rot offset;
    bool front = false;
    double x = 0, y = 0;
};
Aimed g_aimed;

// Where on the turned view the clean aim, turned by the weapon's own `offset`,
// hits; false when that point is behind the view.
bool AimOnScreen(const FrameViews& f, const Rot& offset, double& x, double& y) {
    if (f.inside) return false;
    const Aimed& last = g_aimed;
    if (last.valid && last.serial == f.serial && last.offset.pitch == offset.pitch && last.offset.yaw == offset.yaw &&
        last.offset.roll == offset.roll) {
        x = last.x;
        y = last.y;
        return last.front;
    }
    const Rot aim{f.cleanAngles.pitch + offset.pitch, f.cleanAngles.yaw + offset.yaw, f.cleanAngles.roll + offset.roll};
    const Vec3 way = Forward(aim);
    const Vec3 from = f.cleanOrigin;
    const Vec3 to{from.x + way.x * g_distanceInches, from.y + way.y * g_distanceInches, from.z + way.z * g_distanceInches};
    const EngineTrace::Hit hit = g_trace->Sweep(from, to, 0, EngineTrace::kShotMask, f.pass);
    const double t = hit.startSolid ? 1.0 : hit.fraction;
    const Vec3 point{from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t};
    const bool front = Project(point, f.posedOrigin, f.posedAngles, f.fov, f.width, f.height, x, y);
    g_aimed = {true, f.serial, offset, front, x, y};
    return front;
}

// The weapon's own crosshair offset is relative to the view angles; the game
// adds it to the turned view, and the mark belongs on the clean aim.
void MoveDrawPosition(float* x, float* y, bool* behind, const Rot& offset) {
    const std::optional<FrameViews>& f = PlacingFrame();
    if (!f || !x || !y) return;
    double px = 0, py = 0;
    const bool front = AimOnScreen(*f, offset, px, py);
    if (behind) *behind = !front;
    if (!front) return;
    *x = static_cast<float>(px);
    *y = static_cast<float>(py);
}

#ifdef _WIN64
// The QAngle offset, 12 bytes, goes by the address of the caller's copy.
using GetDrawPositionFn = void (*)(float* x, float* y, bool* behind, const float* offset);
GetDrawPositionFn g_getDrawPosition = nullptr;

void GetDrawPosition(float* x, float* y, bool* behind, const float* offset) {
    g_getDrawPosition(x, y, behind, offset);
    MoveDrawPosition(x, y, behind, {offset[0], offset[1], offset[2]});
}
#else
using GetDrawPositionFn = void(__cdecl*)(float* x, float* y, bool* behind, float offsetPitch, float offsetYaw, float offsetRoll);
GetDrawPositionFn g_getDrawPosition = nullptr;

void __cdecl GetDrawPosition(float* x, float* y, bool* behind, float offsetPitch, float offsetYaw, float offsetRoll) {
    g_getDrawPosition(x, y, behind, offsetPitch, offsetYaw, offsetRoll);
    MoveDrawPosition(x, y, behind, {offsetPitch, offsetYaw, offsetRoll});
}
#endif

// A Paint that centres its crosshair on half the screen size draws it `dx`,
// `dy` off centre when GetScreenSize answers 2*dx, 2*dy more, for the length
// of that Paint only: the rest of the HUD asks too.
using GetScreenSizeFn = void(__cdecl*)(int* wide, int* tall);
GetScreenSizeFn g_getScreenSize = nullptr;
// Armed for the thread running the Paint only: anything another thread draws
// or asks meanwhile is left alone.
bool g_armed = false;
DWORD g_armedThread = 0;
int g_dx = 0, g_dy = 0;

bool Armed() { return g_armed && GetCurrentThreadId() == g_armedThread; }

// Disarmed while a moved draw runs the game's own, so a draw built from
// other surface draws (an outlined rect from filled ones) is moved once.
struct Disarmed {
    Disarmed() { g_armed = false; }
    ~Disarmed() { g_armed = true; }
};

void __cdecl GetScreenSize(int* wide, int* tall) {
    g_getScreenSize(wide, tall);
    if (!Armed()) return;
    *wide += 2 * g_dx;
    *tall += 2 * g_dy;
}

// CHudCrosshair's Paint, then CHUDQuickInfo's, CHudPortalCrosshair's and CHudWeapon's where found.
constexpr std::size_t kMaxPaints = 4;
using PaintFn = void(__fastcall*)(UHT_THIS_TYPES);
PaintFn g_paints[kMaxPaints] = {};

// The backend's own mark, for a game that draws no crosshair: the surface and
// its DrawSetColor(int r, int g, int b, int a) and DrawFilledRect.
using SetColorFn = void(__fastcall*)(UHT_THIS_TYPES, int r, int g, int b, int a);
using FilledRectFn = void(__fastcall*)(UHT_THIS_TYPES, int x0, int y0, int x1, int y1);
void* g_markerSurface = nullptr;
// Which Paints draw it: only full-screen panels' (CHudCrosshair, CHudWeapon),
// whose coordinates are the screen's; never CHUDQuickInfo's.
bool g_markerPaint[kMaxPaints] = {};
SetColorFn g_markerColor = nullptr;
FilledRectFn g_markerRect = nullptr;

// The vgui panel each Paint draws on. vgui clips a Paint to its panel, and a
// panel the game sized short of the screen (Portal's HUDQuickInfo, 4/3 of the
// screen height wide) cut off what its Paint drew moved towards the shot. Each
// is grown to reach the screen's right and bottom edges.
// Each split-screen slot paints a panel of its own, so up to four per Paint.
constexpr std::size_t kPanelsPerPaint = 4;
struct PanelCover {
    std::vector<std::int32_t> fields;  // where its GetVPanel getters read
    struct Panel {
        const void* self = nullptr;
        HeldVPanel held;
    };
    Panel panels[kPanelsPerPaint];
    std::size_t next = 0;
    bool missLogged = false;
    bool grownLogged = false;
};
PanelCover g_covers[kMaxPaints];
std::string g_paintNames[kMaxPaints];
std::optional<VguiPanels> g_panels;

void CoverScreen(std::size_t n, const void* self) {
    PanelCover& c = g_covers[n];
    if (!g_panels || c.fields.empty()) return;
    PanelCover::Panel* p = nullptr;
    for (PanelCover::Panel& known : c.panels)
        if (known.self == self) p = &known;
    // `self` is live while its Paint runs, so the field reads; a panel freed
    // and another made at its address holds a VPanel of its own.
    const auto holds = [self](const HeldVPanel& h) {
        Va v = 0;
        std::memcpy(&v, static_cast<const std::uint8_t*>(self) + h.field, sizeof(v));
        return v == h.vpanel;
    };
    if (!p || (p->held.vpanel && !holds(p->held))) {
        if (!p) {
            p = &c.panels[c.next];
            c.next = (c.next + 1) % kPanelsPerPaint;
        }
        p->self = self;
        std::string why;
        p->held = VPanelOf(self, c.fields, g_panels->VPanelVtables(), why);
        if (!p->held.vpanel && !c.missLogged) {
            c.missLogged = true;
            log::Line("crosshair: %s's vgui panel was not found (%s), so its panel stays as the game sized it", g_paintNames[n].c_str(),
                      why.c_str());
        }
    }
    const Va vpanel = p->held.vpanel;
    if (!vpanel) return;
    int wide = 0, tall = 0;
    g_getScreenSize(&wide, &tall);
    const PanelRect was = g_panels->Bounds(vpanel);
    const std::optional<PanelRect> grown = GrownToScreen(was, wide, tall);
    if (!grown) return;
    g_panels->SetSize(vpanel, grown->wide, grown->tall);
    if (c.grownLogged) return;
    c.grownLogged = true;
    const PanelRect now = g_panels->Bounds(vpanel);
    log::Line("crosshair: %s's panel was %dx%d at %d,%d on a %dx%d screen and is now %dx%d", g_paintNames[n].c_str(), was.wide, was.tall,
              was.x, was.y, wide, tall, now.wide, now.tall);
}

// A small white square with a dark edge at (x, y), sized to the screen's height.
void DrawMarker(int x, int y, int height) {
    const int half = (std::max)(1, height / 360);
    const int edge = (std::max)(1, height / 540);
    g_markerColor(UHT_ON(g_markerSurface), 0, 0, 0, 200);
    g_markerRect(UHT_ON(g_markerSurface), x - half - edge, y - half - edge, x + half + 1 + edge, y + half + 1 + edge);
    g_markerColor(UHT_ON(g_markerSurface), 255, 255, 255, 230);
    g_markerRect(UHT_ON(g_markerSurface), x - half, y - half, x + half + 1, y + half + 1);
}

std::function<bool(bool)> g_round;
std::atomic<bool> g_rounds{false};  // g_round is there
bool g_insidePaint[kMaxPaints] = {};

template <int N>
void __fastcall Paint(UHT_THIS) {
    if (g_live.load(std::memory_order_acquire)) CoverScreen(N, self);
    const std::optional<FrameViews>& f = PlacingFrame();
    if (!f) return g_paints[N](UHT_PASS);
    if (f->inside) {
        if (!g_insidePaint[N] || !g_rounds.load(std::memory_order_acquire) || !g_round(true)) return;
        g_paints[N](UHT_PASS);
        g_round(false);
        return;
    }
    double px = 0, py = 0;
    // A mark drawn anywhere for an aim point behind the view would lie about
    // where the shot goes.
    if (!AimOnScreen(*f, {}, px, py)) return;
    // Put back as found, should one Paint ever run inside another.
    const bool wasArmed = g_armed;
    const DWORD wasThread = g_armedThread;
    const int wasDx = g_dx, wasDy = g_dy;
    const PaintShift shift = ShiftTo(px, py, f->width, f->height);
    g_dx = shift.dx;
    g_dy = shift.dy;
#ifdef UHT_DEV_INPUT
    static int s_painted[N + 1][4] = {};
    if (const int slot = ActiveSplitScreenSlot(); slot >= 0 && slot < 4 && s_painted[N][slot]++ % 300 == 0)
        log::Line("dev: Paint %d for split-screen slot %d puts the crosshair %d, %d px off the centre of %dx%d", N, slot, g_dx, g_dy,
                  f->width, f->height);
#endif
    g_armed = true;
    g_armedThread = GetCurrentThreadId();
    g_paints[N](UHT_PASS);
    // At the centre the game's own view says what is aimed at; off it, the mark does.
    if (g_markerRect && g_markerPaint[N] && (g_dx != 0 || g_dy != 0)) {
        // Centred as the game centres its own: on its screen size, asked unmoved.
        int wide = 0, tall = 0;
        g_getScreenSize(&wide, &tall);
        const Disarmed drawing;
        DrawMarker(wide / 2 + g_dx, tall / 2 + g_dy, tall);
    }
    g_armed = wasArmed;
    g_armedThread = wasThread;
    g_dx = wasDx;
    g_dy = wasDy;
}

// Vampire: The Masquerade - Bloodlines: CTargeted::Paint centres its
// crosshair on two getters of the screen's size, which answer the size plus
// twice the mark's offset while that Paint runs. Which getter is the width is
// told by what each answers against the view's own size.
using SizeGetterFn = int(__cdecl*)();
SizeGetterFn g_sizeGetters[2] = {};
int g_sizeShift[2] = {};
PaintFn g_targetedPaint = nullptr;
bool g_targetedHolds = false;
bool g_sizeMismatchLogged = false;

template <int N>
int __cdecl MovedSize() {
    const int v = g_sizeGetters[N]();
    return Armed() ? v + g_sizeShift[N] : v;
}

void __fastcall TargetedPaint(UHT_THIS) {
    const std::optional<FrameViews>& f = PlacingFrame();
    if (!f) return g_targetedPaint(UHT_PASS);
    double px = 0, py = 0;
    if (!AimOnScreen(*f, {}, px, py)) return;
    const int dx = static_cast<int>(std::lround(px - f->width / 2.0));
    const int dy = static_cast<int>(std::lround(py - f->height / 2.0));
    const int first = g_sizeGetters[0](), second = g_sizeGetters[1]();
    int shift[2];
    if (first == f->width && second == f->height) {
        shift[0] = 2 * dx, shift[1] = 2 * dy;
    } else if (first == f->height && second == f->width) {
        shift[0] = 2 * dy, shift[1] = 2 * dx;
    } else {
        // Only a posed frame gets this far, so the hold is brief and asked again on the next.
        if (g_targetedHolds) {
            hold::HoldBriefly("crosshair", "the screen size getters answer " + std::to_string(first) + " and " + std::to_string(second) +
                                               ", which is not the view's " + std::to_string(f->width) + "x" + std::to_string(f->height));
        } else if (!g_sizeMismatchLogged) {
            g_sizeMismatchLogged = true;
            log::Line("crosshair: the screen size getters answer %d and %d, which is not the view's %dx%d, so the crosshair stays centred",
                      first, second, f->width, f->height);
        }
        return g_targetedPaint(UHT_PASS);
    }
    const bool wasArmed = g_armed;
    const DWORD wasThread = g_armedThread;
    const int wasShift[2] = {g_sizeShift[0], g_sizeShift[1]};
    g_sizeShift[0] = shift[0], g_sizeShift[1] = shift[1];
    g_armed = true;
    g_armedThread = GetCurrentThreadId();
    g_targetedPaint(UHT_PASS);
    g_armed = wasArmed;
    g_armedThread = wasThread;
    g_sizeShift[0] = wasShift[0], g_sizeShift[1] = wasShift[1];
}

// The surface's coordinate draws, moved by the mark's offset while an armed
// Paint runs (Black Mesa's weapons draw their crosshair through these).
using RectFn = void(__fastcall*)(UHT_THIS_TYPES, int x0, int y0, int x1, int y1);
using PolyLineFn = void(__fastcall*)(UHT_THIS_TYPES, int* px, int* py, int n);
using CircleFn = void(__fastcall*)(UHT_THIS_TYPES, int x, int y, int radius, int segments);
RectFn g_filledRect = nullptr, g_outlinedRect = nullptr, g_line = nullptr;
PolyLineFn g_polyLine = nullptr;
CircleFn g_circle = nullptr;

template <RectFn* Original>
void __fastcall MovedRect(UHT_THIS, int x0, int y0, int x1, int y1) {
    if (!Armed()) return (*Original)(UHT_PASS, x0, y0, x1, y1);
    const Disarmed inner;
    (*Original)(UHT_PASS, x0 + g_dx, y0 + g_dy, x1 + g_dx, y1 + g_dy);
}

void __fastcall MovedPolyLine(UHT_THIS, int* px, int* py, int n) {
    if (!Armed() || !px || !py || n <= 0) return g_polyLine(UHT_PASS, px, py, n);
    thread_local std::vector<int> x, y;
    x.resize(static_cast<std::size_t>(n));
    y.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) x[i] = px[i] + g_dx, y[i] = py[i] + g_dy;
    const Disarmed inner;
    g_polyLine(UHT_PASS, x.data(), y.data(), n);
}

void __fastcall MovedCircle(UHT_THIS, int x, int y, int radius, int segments) {
    if (!Armed()) return g_circle(UHT_PASS, x, y, radius, segments);
    const Disarmed inner;
    g_circle(UHT_PASS, x + g_dx, y + g_dy, radius, segments);
}

}  // namespace

void InstallCrosshair(Va getDrawPosition, const Image& client, const EngineTrace& trace, double distanceCm) {
    SetAim(trace, distanceCm);
    cameraunlock::hooks::InstallHookOrThrow(getDrawPosition, &GetDrawPosition, &g_getDrawPosition, "CHudCrosshair::GetDrawPosition");
    log::Line("crosshair: detoured CHudCrosshair::GetDrawPosition at RVA 0x%x; the mark goes where the clean aim hits, up to %.0f m",
              static_cast<unsigned>(getDrawPosition - client.Base()), distanceCm / 100.0);
}

void InstallPaintedCrosshair(const PaintedCrosshair& found, const Image& client, const EngineTrace& trace, double distanceCm) {
    if (found.paints.empty() || found.paints.size() > kMaxPaints) throw std::logic_error("InstallPaintedCrosshair takes one to four Paints");
    SetAim(trace, distanceCm);
    try {
        g_panels.emplace();
    } catch (const std::exception& e) {
        log::Line("crosshair: the HUD panels the crosshair is drawn on stay as the game sized them, so what is moved past a panel's edge is "
                  "cut off: %s",
                  e.what());
    }
    for (std::size_t i = 0; g_panels && i < found.paints.size(); ++i) {
        const PaintedCrosshair::Paint& p = found.paints[i];
        g_paintNames[i] = p.what;
        if (p.vtable) g_covers[i].fields = FieldGetters(client, client.Methods(p.vtable, 600));
        if (g_covers[i].fields.empty())
            log::Line("crosshair: %s's class has no field getter that could be GetVPanel, so its panel stays as the game sized it",
                      p.what.c_str());
    }
    cameraunlock::hooks::InstallHookOrThrow(found.getScreenSize, &GetScreenSize, &g_getScreenSize, "GetScreenSize");
    const PaintFn detours[kMaxPaints] = {&Paint<0>, &Paint<1>, &Paint<2>, &Paint<3>};
    const bool portals = std::ranges::any_of(found.paints, [](const PaintedCrosshair::Paint& p) { return p.what == "CHudPortalCrosshair::Paint"; });
    for (std::size_t i = 0; i < found.paints.size(); ++i) {
        const PaintedCrosshair::Paint& p = found.paints[i];
        g_insidePaint[i] = portals && (p.what == "CHudPortalCrosshair::Paint" || p.what == "CHUDQuickInfo::Paint");
        cameraunlock::hooks::InstallHookOrThrow(p.method, detours[i], &g_paints[i], p.what.c_str());
        log::Line("crosshair: detoured %s at RVA 0x%x", p.what.c_str(), static_cast<unsigned>(p.method - client.Base()));
    }
    log::Line("crosshair: GetScreenSize at RVA 0x%x answers wider and taller for those Paints; the mark goes where the clean aim hits, "
              "up to %.0f m",
              static_cast<unsigned>(found.getScreenSize - client.Base()), distanceCm / 100.0);
}

void InstallTargetedCrosshair(const TargetedCrosshair& found, const Image& client, const EngineTrace& trace, double distanceCm, bool holds) {
    SetAim(trace, distanceCm);
    g_targetedHolds = holds;
    cameraunlock::hooks::InstallHookOrThrow(found.sizeGetters[0], SizeGetterFn{&MovedSize<0>}, &g_sizeGetters[0], "the first screen size getter");
    cameraunlock::hooks::InstallHookOrThrow(found.sizeGetters[1], SizeGetterFn{&MovedSize<1>}, &g_sizeGetters[1], "the second screen size getter");
    cameraunlock::hooks::InstallHookOrThrow(found.paint, PaintFn{&TargetedPaint}, &g_targetedPaint, "CTargeted::Paint");
    log::Line("crosshair: detoured CTargeted::Paint at RVA 0x%x and the screen size getters at RVA 0x%x and 0x%x, which answer wider "
              "and taller while it runs; the crosshair goes where the clean aim hits, up to %.0f m",
              static_cast<unsigned>(found.paint - client.Base()), static_cast<unsigned>(found.sizeGetters[0] - client.Base()),
              static_cast<unsigned>(found.sizeGetters[1] - client.Base()), distanceCm / 100.0);
}

void InstallPaintMarker(const PaintedCrosshair& found, void* surfaceSelf, const SurfaceFill& draws, const Image& surface) {
    if (!g_getScreenSize) throw std::logic_error("InstallPaintMarker before InstallPaintedCrosshair");
    bool any = false;
    for (std::size_t i = 0; i < found.paints.size() && i < kMaxPaints; ++i)
        if (found.paints[i].what == "CHudCrosshair::Paint" || found.paints[i].what == "CHudWeapon::Paint") g_markerPaint[i] = any = true;
    if (!any) throw std::runtime_error("no full-screen panel's Paint (CHudCrosshair's or CHudWeapon's) was found to draw the mark from");
    const std::vector<Va> methods = surface.Methods(*static_cast<const Va*>(surfaceSelf), 256);
    if (draws.setColor < 0 || draws.filledRect < 0 || static_cast<std::size_t>((std::max)(draws.setColor, draws.filledRect)) >= methods.size())
        throw std::runtime_error("the surface has no DrawSetColor(int r, int g, int b, int a) or DrawFilledRect where found");
    g_markerSurface = surfaceSelf;
    g_markerColor = reinterpret_cast<SetColorFn>(static_cast<std::uintptr_t>(methods[static_cast<std::size_t>(draws.setColor)]));
    g_markerRect = reinterpret_cast<FilledRectFn>(static_cast<std::uintptr_t>(methods[static_cast<std::size_t>(draws.filledRect)]));
    log::Line("crosshair: the game draws none, so a mark is drawn through ISurface::DrawFilledRect (slot %d, vguimatsurface RVA 0x%x) "
              "where the clean aim lands whenever the head has turned the view off it",
              draws.filledRect, static_cast<unsigned>(methods[static_cast<std::size_t>(draws.filledRect)] - surface.Base()));
}

void InstallSurfaceCrosshair(Va paint, const SurfaceDraws& draws, void* surfaceSelf, const Image& surface, const Image& client,
                             const EngineTrace& trace, double distanceCm) {
    if (g_paints[0]) throw std::logic_error("InstallSurfaceCrosshair after another crosshair took the first Paint");
    SetAim(trace, distanceCm);
    const std::vector<Va> methods = surface.Methods(*static_cast<const Va*>(surfaceSelf), 256);
    const struct {
        int slot;
        void* detour;
        void** original;
        const char* what;
    } hooks[] = {
        {draws.filledRect, reinterpret_cast<void*>(&MovedRect<&g_filledRect>), reinterpret_cast<void**>(&g_filledRect), "DrawFilledRect"},
        {draws.outlinedRect, reinterpret_cast<void*>(&MovedRect<&g_outlinedRect>), reinterpret_cast<void**>(&g_outlinedRect),
         "DrawOutlinedRect"},
        {draws.line, reinterpret_cast<void*>(&MovedRect<&g_line>), reinterpret_cast<void**>(&g_line), "DrawLine"},
        {draws.polyLine, reinterpret_cast<void*>(&MovedPolyLine), reinterpret_cast<void**>(&g_polyLine), "DrawPolyLine"},
        {draws.outlinedCircle, reinterpret_cast<void*>(&MovedCircle), reinterpret_cast<void**>(&g_circle), "DrawOutlinedCircle"},
    };
    std::set<Va> taken;
    for (const auto& h : hooks) {
        if (h.slot < 0 || static_cast<std::size_t>(h.slot) >= methods.size())
            throw std::runtime_error(std::string("the surface has no ") + h.what + " in slot " + std::to_string(h.slot));
        const Va at = methods[static_cast<std::size_t>(h.slot)];
        if (!taken.insert(at).second)
            throw std::runtime_error(std::string("the surface's ") + h.what + " in slot " + std::to_string(h.slot) +
                                     " is a method another draw already has");
        cameraunlock::hooks::InstallHookOrThrow(at, h.detour, h.original, (std::string("ISurface::") + h.what).c_str());
        log::Line("crosshair: detoured ISurface::%s (slot %d, vguimatsurface RVA 0x%x)", h.what, h.slot, static_cast<unsigned>(at - surface.Base()));
    }
    cameraunlock::hooks::InstallHookOrThrow(paint, PaintFn{&Paint<0>}, &g_paints[0], "CHudCrosshair::Paint");
    log::Line("crosshair: detoured CHudCrosshair::Paint at RVA 0x%x; while it runs the weapon's crosshair is drawn where the clean aim "
              "hits, up to %.0f m",
              static_cast<unsigned>(paint - client.Base()), distanceCm / 100.0);
}

void InsideReticle(std::function<bool(bool begins)> round) {
    g_round = std::move(round);
    g_rounds.store(true, std::memory_order_release);
}

void CrosshairsLive() { g_live.store(true, std::memory_order_release); }

}  // namespace uht::source
