// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "remaster.h"

#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include <Windows.h>
#include <d3d9.h>

#include "ansi_path.h"
#include "borderless.h"
#include "d3d_check.h"
#include "discover.h"
#include "frame_limiter.h"
#include "remaster_files.h"
#include "remaster_math.h"
#include "remaster_post.h"
#ifdef UHT_DEV_INPUT
#include <fstream>
#include <thread>

#include "character.h"
#endif

namespace uht::obscure::remaster {
namespace {

namespace log = ::cameraunlock::logging;
using post::OnRenderThread;

// CZoeDisplayDX9's members are all __thiscall. Its Fill(x0, y0, x1, y1, argb)
// draws a flat 2D rectangle, what fades and flashes are. 2D quads add the 2D
// area's left edge to x. Its keep-4:3 flag is set by its constructor; fullscreen
// then draws everything in a centred 4:3 rect, and the exe's -forcewide clears it.
// Widescreen clears it, so the draw rect (and with it the 3D's viewport) is the
// whole screen, and puts the 4:3 column back as the 2D area each time UpdateRect
// sets it. The game reads that area to lay out menus, the HUD and messages
// outside its 2D draws as well as inside them (the menu helper 534210 is x / 640
// times the 2D width), so the column holds all the time. The cameras then get
// the vertical angle the game gives them at 4:3: CZoeWorld's SetScreen(width,
// height), which every caller passes the 2D size, and the cutscene camera's
// update both take y from x and that size. The level camera's horizontal angle
// is widened from that y to the whole screen (Hor+). The HUD's item world keeps
// its 4:3 camera and is drawn in the column, under its 2D labels.
// CZoeCamera::SetFov(x, y) stores x at +0xC and y at +0x10 and flags the
// projection to be rebuilt (590230).

// IDirect3DDevice9::SetSamplerState's slot in the device's vtable.
constexpr std::size_t kSetSamplerStateSlot = 69;
constexpr DWORD kSamplers = 8;

using DisplayFn = int(__fastcall*)(void* self, void* edx);
using SetScreenFn = int(__fastcall*)(void* world, void* edx, int width, int height);
using FillFn = int(__fastcall*)(void* self, void* edx, int x0, int y0, int x1, int y1, unsigned argb);
using SetFovFn = void(__fastcall*)(void* camera, void* edx, float x, float y);
using SetCameraFn = void(__fastcall*)(void* render, void* edx, int force, int time);
using SetSamplerStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* device, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value);

Settings g_settings;
DisplayFn g_present = nullptr;
DisplayFn g_begin2D = nullptr;
DisplayFn g_updateRect = nullptr;
SetScreenFn g_setScreen = nullptr;
FillFn g_fill = nullptr;
SetFovFn g_setFov = nullptr;
SetCameraFn g_setCamera = nullptr;
std::atomic<bool> g_atmosphere = false;
SetSamplerStateFn g_setSamplerState = nullptr;
IDirect3DDevice9* g_device = nullptr;
DWORD g_anisotropy = 0;
bool g_applied = false;
std::atomic<int> g_fpsLimit = 0;

using ItemDrawFn = void(__fastcall*)(void* render, void* edx);
using ScreenshotFn = int(__fastcall*)(void* self, void* edx, const char* file);
ItemDrawFn g_itemDraw = nullptr;
ScreenshotFn g_screenshot = nullptr;

// The whole screen and the 4:3 column given to the 2D, set each time UpdateRect runs.
std::atomic<bool> g_narrowed = false;
std::atomic<int> g_wholeLeft = 0, g_wholeWidth = 0, g_columnWidth = 0, g_height = 0;

std::mutex g_widenedLock;
Widened g_widened;

Limiter* g_limiter = nullptr;

const found::Core& C() { return found::Get().core; }
const found::Screen& S() { return *found::Get().screen.value; }
const found::Wide& W() { return *found::Get().wide.value; }
std::uintptr_t Member(std::uintptr_t slot) { return code::U32(S().vtable + slot); }

int& Int(std::uintptr_t base, std::uintptr_t offset) { return *reinterpret_cast<int*>(base + offset); }
float& Float(std::uintptr_t base, std::uintptr_t offset) { return *reinterpret_cast<float*>(base + offset); }

IDirect3DDevice9* DeviceOf(std::uintptr_t display) { return reinterpret_cast<IDirect3DDevice9*>(code::U32(display + S().device)); }

HRESULT STDMETHODCALLTYPE SetSamplerState(IDirect3DDevice9* device, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) {
    if (device == g_device && type == D3DSAMP_MINFILTER && value == D3DTEXF_LINEAR) {
        if (const HRESULT hr = g_setSamplerState(device, sampler, D3DSAMP_MAXANISOTROPY, g_anisotropy); FAILED(hr)) return hr;
        value = D3DTEXF_ANISOTROPIC;
    }
    return g_setSamplerState(device, sampler, type, value);
}

// The game may have set its filters once, before the backend came in or
// before a Reset put every sampler back to its defaults.
void FilterSamplers() {
    for (DWORD s = 0; s < kSamplers; ++s) {
        DWORD min = 0;
        Check(g_device->GetSamplerState(s, D3DSAMP_MINFILTER, &min), "GetSamplerState");
        if (min == D3DTEXF_LINEAR) SetSamplerState(g_device, s, D3DSAMP_MINFILTER, min);
    }
}

void StartAnisotropy(std::uintptr_t d) {
    g_device = DeviceOf(d);
    D3DCAPS9 caps{};
    Check(g_device->GetDeviceCaps(&caps), "GetDeviceCaps");
    if (!(caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC))
        throw std::runtime_error("the device has no anisotropic minification, so [remaster] anisotropy has to be 0");
    g_anisotropy = (std::min)(static_cast<DWORD>(g_settings.anisotropy), caps.MaxAnisotropy);
    void* target = (*reinterpret_cast<void***>(g_device))[kSetSamplerStateSlot];
    post::HookFromRenderThread(target, reinterpret_cast<void*>(&SetSamplerState), reinterpret_cast<void**>(&g_setSamplerState),
                               "IDirect3DDevice9::SetSamplerState");
    FilterSamplers();
    log::Line("remaster: %lux anisotropic filtering (the device allows %lux)", g_anisotropy, caps.MaxAnisotropy);
}

// After the game sets its draw rect in fullscreen: the rect stays the whole
// screen and the 2D area becomes its 4:3 column. A window keeps the shape it
// was made with, so its 2D area is left as the game set it.
int __fastcall UpdateRect(void* self, void* edx) {
    const auto d = reinterpret_cast<std::uintptr_t>(self);
    // Cleared here rather than once, so a window switched to fullscreen widens too.
    Int(d, W().keep43) = 0;
    const int r = g_updateRect(self, edx);
    if (Int(d, W().fullscreen) == 0) {
        g_narrowed = false;
        return r;
    }
    const Area whole{Int(d, W().left), Int(d, S().width), Int(d, S().height)};
    const Area column = Column43(whole);
    const bool changed = !g_narrowed || g_wholeLeft != whole.left || g_wholeWidth != whole.width || g_height != whole.height;
    g_wholeLeft = whole.left;
    g_wholeWidth = whole.width;
    g_columnWidth = column.width;
    g_height = whole.height;
    g_narrowed = true;
    Int(d, W().left) = column.left;
    Int(d, S().width) = column.width;
    if (changed)
        log::Line("remaster: widescreen, the 3D in %d x %d from x %d, the 2D in %d from x %d", whole.width, whole.height, whole.left,
                  column.width, column.left);
    return r;
}

void StartWidescreen(std::uintptr_t d) {
    if (Int(d, W().fullscreen) == 0) {
        log::Line("remaster: widescreen has nothing to do in a window; the game draws in %d x %d", Int(d, S().width),
                  Int(d, S().height));
        return;
    }
    UpdateRect(reinterpret_cast<void*>(d), nullptr);
}

// The camera the level is drawn through, or 0 with no game or level.
std::uintptr_t LevelCamera() {
    const std::uintptr_t game = code::U32(C().game);
    if (!game) return 0;
    const std::uintptr_t world = code::U32(game + C().levelWorld);
    return world ? code::U32(world + C().worldCamera) : 0;
}

double WholeOverColumn() { return static_cast<double>(g_wholeWidth.load()) / g_columnWidth.load(); }

// Sets the level camera to (its Hor+ x, y). `x` may be one widened before (a
// SetFov copying another camera's pair, or a new screen shape): the game's own
// x is found from it first, so a widened angle is never widened again.
// With `always` false, a camera already holding that pair is left alone.
void Widen(std::uintptr_t camera, void* edx, float x, float y, bool always) {
    float wide;
    {
        std::lock_guard<std::mutex> lock(g_widenedLock);
        const float game = g_widened.GameX(camera, x);
        wide = WideX(game, WholeOverColumn());
        if (!always && Widened::Same(wide, x)) return;
        g_widened.Note(camera, wide, game);
    }
    g_setFov(reinterpret_cast<void*>(camera), edx, wide, y);
}

// Every field of view the level camera is given keeps its y and widens its x.
void __fastcall SetFov(void* camera, void* edx, float x, float y) {
    const auto c = reinterpret_cast<std::uintptr_t>(camera);
    if (g_narrowed && c == LevelCamera()) {
        Widen(c, edx, x, y, true);
        return;
    }
    g_setFov(camera, edx, x, y);
}

// SetScreen reads its camera's x back to work out y: it is handed the x the
// game gave, not the widened one.
int __fastcall SetScreen(void* world, void* edx, int width, int height) {
    if (g_narrowed) {
        const std::uintptr_t camera = code::U32(reinterpret_cast<std::uintptr_t>(world) + C().worldCamera);
        float& x = Float(camera, C().camera.fovX);
        std::lock_guard<std::mutex> lock(g_widenedLock);
        x = g_widened.GameX(camera, x);
    }
    return g_setScreen(world, edx, width, height);
}

// The HUD's item world is drawn in the column, as at 4:3, so its models sit
// under their 2D labels; its camera keeps the game's 4:3 field of view.
void __fastcall ItemDraw(void* render, void* edx) {
    if (!g_narrowed || reinterpret_cast<std::uintptr_t>(_ReturnAddress()) != W().itemDrawReturn) return g_itemDraw(render, edx);
    OnRenderThread("the item world's draw", [render, edx] {
        const std::uintptr_t d = code::U32(C().display);
        IDirect3DDevice9* const device = DeviceOf(d);
        D3DVIEWPORT9 whole;
        Check(device->GetViewport(&whole), "GetViewport");
        D3DVIEWPORT9 column = whole;
        column.X = static_cast<DWORD>(Int(d, W().left));
        column.Width = static_cast<DWORD>(Int(d, S().width));
        Check(device->SetViewport(&column), "SetViewport");
        g_itemDraw(render, edx);
        Check(device->SetViewport(&whole), "SetViewport");
    });
}

// A screenshot is the size of the 2D area and copied from the screen's left
// edge, so it is taken with the whole screen as the 2D area.
int __fastcall Screenshot(void* self, void* edx, const char* file) {
    if (!g_narrowed) return g_screenshot(self, edx, file);
    const auto d = reinterpret_cast<std::uintptr_t>(self);
    const int left = Int(d, W().left), width = Int(d, S().width);
    Int(d, W().left) = g_wholeLeft;
    Int(d, S().width) = g_wholeWidth;
    const int r = g_screenshot(self, edx, file);
    Int(d, W().left) = left;
    Int(d, S().width) = width;
    return r;
}

// Runs on the render thread after each frame is shown, so the first one
// changes the display between two frames.
int __fastcall Present(void* self, void* edx) {
    if (g_atmosphere) OnRenderThread("Present", [] { post::FrameShown(); });
    if (g_limiter) OnRenderThread("the frame limiter", [] { g_limiter->Wait(g_fpsLimit.load()); });
    const std::optional<HRESULT> shown = borderless::Present();
    const int r = shown ? static_cast<int>(*shown) : g_present(self, edx);
    if (!g_applied) {
        g_applied = true;
        OnRenderThread("the first frame's setup", [self] {
            const auto d = reinterpret_cast<std::uintptr_t>(self);
            if (g_settings.widescreen) StartWidescreen(d);
            if (g_settings.anisotropy > 0) StartAnisotropy(d);
            if (g_settings.atmosphere) {
                post::Start(DeviceOf(d), {});
                g_atmosphere = true;
            }
            borderless::Start(DeviceOf(d), g_settings.atmosphere ? &post::BeforeReset : nullptr,
                              g_settings.anisotropy > 0 ? &FilterSamplers : nullptr);
        });
    }
    return r;
}

int __fastcall Begin2D(void* self, void* edx) {
    if (g_atmosphere) OnRenderThread("Begin2D", [] { post::LevelDone(); });
    return g_begin2D(self, edx);
}

void __fastcall SetCamera(void* render, void* edx, int force, int time) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == C().levelSetCameraReturn) {
        // Before the original, so a projection SetCamera sets is the level's.
        if (g_atmosphere) OnRenderThread("SetCamera", [] { post::LevelStarts(); });
        // A camera given its field of view before it became the level's is widened here.
        if (g_narrowed)
            if (const std::uintptr_t camera = LevelCamera()) {
                const float x = Float(camera, C().camera.fovX), y = Float(camera, C().camera.fovY);
                Widen(camera, edx, x, y, false);
            }
    }
    g_setCamera(render, edx, force, time);
}

// A fill across the whole 2D area is a fade or a flash: it covers the
// screen, as it did when the screen was 4:3.
int __fastcall Fill(void* self, void* edx, int x0, int y0, int x1, int y1, unsigned argb) {
    const auto d = reinterpret_cast<std::uintptr_t>(self);
    if (!g_narrowed || !CoversArea(x0, x1, Int(d, S().width))) return g_fill(self, edx, x0, y0, x1, y1, argb);
    const int left = Int(d, W().left);
    Int(d, W().left) = g_wholeLeft;
    const int r = g_fill(self, edx, 0, y0, g_wholeWidth, y1, argb);
    Int(d, W().left) = left;
    return r;
}

}  // namespace

void LevelPass(const Rect& area) {
    if (g_atmosphere) OnRenderThread("a split level pass", [&area] { post::Pass(area); });
}

std::optional<Area> Whole() {
    if (!g_narrowed) return std::nullopt;
    return Area{g_wholeLeft.load(), g_wholeWidth.load(), g_height.load()};
}

void Install(const Settings& asked) {
    if (!found::Get().screen.value) {
        log::Line("remaster: off, the display's frame was not found: %s", found::Get().screen.why.c_str());
        log::Line("display: if ObsCure is set to fullscreen it stays in exclusive fullscreen, since the display's frame was not found");
        return;
    }
    Settings settings = asked;
    if (settings.widescreen && !found::Get().wide.value) {
        log::Line("remaster: no widescreen: %s", found::Get().wide.why.c_str());
        settings.widescreen = false;
    }
    if (settings.overrideFiles && !found::Get().files.value) {
        log::Line("remaster: no override files: %s", found::Get().files.why.c_str());
        settings.overrideFiles = false;
    }
    if (settings.anisotropy < 0 || settings.anisotropy > kMaxAnisotropy)
        throw std::invalid_argument("[remaster] anisotropy is " + std::to_string(settings.anisotropy) + "; it takes 0 to 16");
    if (settings.fpsLimit < 0)
        throw std::invalid_argument("[remaster] fps_limit is " + std::to_string(settings.fpsLimit) + "; 0 means no limit");
#ifdef UHT_DEV_INPUT
    // The dev watch can set a limit while the game runs.
    g_limiter = new Limiter();
#else
    if (settings.fpsLimit > 0) g_limiter = new Limiter();
#endif
    g_fpsLimit = settings.fpsLimit;
    g_settings = settings;
    std::string overrides;
    if (settings.overrideFiles) {
        const std::wstring game = cameraunlock::os::HostExeDirectory();
        if (game.empty()) throw std::runtime_error("the game's own folder could not be read");
        try {
            // The game opens files by ANSI path, so the folder has to be one.
            overrides = ansi::Path(game) + "\\remaster";
        } catch (const std::runtime_error& e) {
            log::Line("remaster: no override files: %s", e.what());
            settings.overrideFiles = false;
        }
    }
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (settings.overrideFiles) files::Install(overrides);
    if (settings.atmosphere) cameraunlock::hooks::InstallHookOrThrow(Member(S().begin2D), reinterpret_cast<void*>(&Begin2D), &g_begin2D, "CZoeDisplayDX9::Begin2D");
    if (settings.atmosphere || settings.widescreen)
        cameraunlock::hooks::InstallHookOrThrow(C().setCamera, reinterpret_cast<void*>(&SetCamera), &g_setCamera, "CZoeRender::SetCamera");
    if (settings.widescreen) {
        cameraunlock::hooks::InstallHookOrThrow(Member(S().fill), reinterpret_cast<void*>(&Fill), &g_fill, "CZoeDisplayDX9::Fill");
        cameraunlock::hooks::InstallHookOrThrow(C().setFov, reinterpret_cast<void*>(&SetFov), &g_setFov, "CZoeCamera::SetFov");
        cameraunlock::hooks::InstallHookOrThrow(W().worldSetScreen, reinterpret_cast<void*>(&SetScreen), &g_setScreen, "CZoeWorld::SetScreen");
        cameraunlock::hooks::InstallHookOrThrow(W().updateRect, reinterpret_cast<void*>(&UpdateRect), &g_updateRect, "CZoeDisplayDX9::UpdateRect");
        cameraunlock::hooks::InstallHookOrThrow(W().itemDraw, reinterpret_cast<void*>(&ItemDraw), &g_itemDraw, "the HUD item world's draw");
        cameraunlock::hooks::InstallHookOrThrow(W().screenshot, reinterpret_cast<void*>(&Screenshot), &g_screenshot, "CZoeDisplayDX9::Screenshot");
    }
    // Last: the game's next frame runs the first-frame setup from here.
    cameraunlock::hooks::InstallHookOrThrow(S().present, reinterpret_cast<void*>(&Present), &g_present, "CZoeDisplayDX9::Present");
    log::Line("remaster: widescreen %s, anisotropy %d, frame limit %d, atmosphere %s, override files %s",
              settings.widescreen ? "on" : "off", settings.anisotropy, settings.fpsLimit, settings.atmosphere ? "on" : "off",
              settings.overrideFiles ? "on" : "off");
}

#ifdef UHT_DEV_INPUT
namespace {

std::uintptr_t Display() { return code::U32(C().display); }

void DevWatch(std::wstring dir) {
    const std::wstring file = dir + L"\\CameraUnlockFps.txt";
    const std::wstring haze = dir + L"\\CameraUnlockHaze.txt";
    post::Atmosphere tuned;
    LARGE_INTEGER freq, then, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&then);
    for (;;) {
        Sleep(2000);
        if (std::ifstream in(file); in) {
            int fps = 0;
            if (in >> fps && fps != g_fpsLimit.load()) {
                g_fpsLimit = fps;
                log::Line("remaster: frame limit now %d", fps);
            }
        }
        if (std::ifstream in(haze); in && g_atmosphere) {
            post::Atmosphere a;
            int show = 0;
            if (in >> a.startCm >> a.densityPerMetre >> a.strength >> show &&
                (a.startCm != tuned.startCm || a.densityPerMetre != tuned.densityPerMetre || a.strength != tuned.strength ||
                 (show != 0) != tuned.showDistance)) {
                a.showDistance = show != 0;
                tuned = a;
                post::Tune(a);
                log::Line("remaster: haze now from %.0f cm at %.3f per metre, strength %.2f%s", a.startCm, a.densityPerMetre,
                          a.strength, a.showDistance ? ", drawing distance" : "");
            }
        }
        QueryPerformanceCounter(&now);
        const double wallMs = static_cast<double>(now.QuadPart - then.QuadPart) * 1000.0 / freq.QuadPart;
        then = now;
        const auto& dev = found::Get().dev.value;
        if (!dev) continue;
        const std::uintptr_t timer = code::U32(dev->timer);
        const std::uintptr_t d = Display();
        if (!timer || !d) continue;
        const unsigned frame = *reinterpret_cast<unsigned*>(timer + dev->frameMs);
        const float fps = *reinterpret_cast<float*>(d + dev->fps);
        const auto body = character::Of(0);
        if (body)
            log::Line("remaster: %.1f fps, last game frame %u ms, %.0f ms since the last line, head (%.1f %.1f %.1f)", fps, frame,
                      wallMs, body->head.x, body->head.y, body->head.z);
        else
            log::Line("remaster: %.1f fps, last game frame %u ms, %.0f ms since the last line", fps, frame, wallMs);
    }
}

// CZoeDisplayDX9::SetFog(desc), __thiscall; a null desc turns the fog off.
using SetFogFn = void(__fastcall*)(void* self, void* edx, const std::uint32_t* desc);
SetFogFn g_setFog = nullptr;
std::uint32_t g_lastFog[7] = {};
bool g_fogOff = false;

// Each fog the game asks for, once per change.
void __fastcall SetFogLogged(void* self, void* edx, const std::uint32_t* desc) {
    if (!desc) {
        if (!g_fogOff) log::Line("remaster: the game turns its fog off");
        g_fogOff = true;
    } else if (g_fogOff || std::memcmp(desc, g_lastFog, sizeof(g_lastFog)) != 0) {
        g_fogOff = false;
        std::memcpy(g_lastFog, desc, sizeof(g_lastFog));
        const float* f = reinterpret_cast<const float*>(desc);
        log::Line("remaster: the game's fog: colour %08X mode %u start %.1f end %.1f density %.5f range %u table %u", desc[0],
                  desc[1], f[2], f[3], f[4], desc[5], desc[6]);
    }
    g_setFog(self, edx, desc);
}

}  // namespace

void StartDevWatch(const std::wstring& dir) {
    if (const auto& dev = found::Get().dev.value)
        cameraunlock::hooks::InstallHookOrThrow(dev->setFog, reinterpret_cast<void*>(&SetFogLogged), &g_setFog, "CZoeDisplayDX9::SetFog");
    else
        log::Line("remaster: the dev watch has no frame timer, frame rate or fog: %s", found::Get().dev.why.c_str());
    std::thread(DevWatch, dir).detach();
}
#endif

}  // namespace uht::obscure::remaster
