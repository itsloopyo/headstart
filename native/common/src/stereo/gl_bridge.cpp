// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gl_bridge.h"

#include <Windows.h>

#include <GL/gl.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "d3d11_state.h"
#include "wine_host.h"

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

constexpr GLenum kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9, kReadBinding = 0x8CAA, kDrawBinding = 0x8CA6;
constexpr GLenum kColour0 = 0x8CE0, kComplete = 0x8CD5, kFramebufferSrgb = 0x8DB9, kRasterizerDiscard = 0x8C89;
constexpr GLenum kAttached = 0x8CD1, kRenderbuffer = 0x8D41, kRenderbufferBinding = 0x8CA7, kRedType = 0x8C10, kInt = 0x1404, kUnsignedInt = 0x1405;
constexpr GLenum kPixelPackBuffer = 0x88EB, kPixelPackBinding = 0x88ED;
constexpr GLenum kPack[] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_PIXELS, GL_PACK_SKIP_ROWS};
constexpr GLenum kMarkAt = kColour0 + 7, kReadOnly = 0x0000, kWriteDiscard = 0x0002;

// opengl32.dll is the game's own: a backend that shares this code with games on Direct3D does not load it.
struct Gl {
    decltype(&::glGetIntegerv) getIntegerv;
    decltype(&::glGetString) getString;
    decltype(&::glGetError) getError;
    decltype(&::glIsTexture) isTexture;
    decltype(&::glIsEnabled) isEnabled;
    decltype(&::glEnable) enable;
    decltype(&::glDisable) disable;
    decltype(&::glGenTextures) genTextures;
    decltype(&::glDeleteTextures) deleteTextures;
    decltype(&::glBindTexture) bindTexture;
    decltype(&::glGetTexLevelParameteriv) getTexLevelParameteriv;
    decltype(&::wglGetCurrentContext) currentContext;
    decltype(&::wglGetCurrentDC) currentDc;

    void(APIENTRY* genFramebuffers)(GLsizei, GLuint*);
    void(APIENTRY* deleteFramebuffers)(GLsizei, const GLuint*);
    void(APIENTRY* bindFramebuffer)(GLenum, GLuint);
    GLboolean(APIENTRY* isFramebuffer)(GLuint);
    void(APIENTRY* framebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum(APIENTRY* checkFramebufferStatus)(GLenum);
    void(APIENTRY* getAttachment)(GLenum, GLenum, GLenum, GLint*);
    void(APIENTRY* genRenderbuffers)(GLsizei, GLuint*);
    void(APIENTRY* deleteRenderbuffers)(GLsizei, const GLuint*);
    void(APIENTRY* bindRenderbuffer)(GLenum, GLuint);
    void(APIENTRY* framebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
    void(APIENTRY* blitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);

    decltype(&::glReadPixels) readPixels = nullptr;
    decltype(&::glPixelStorei) pixelStore = nullptr;
    void(APIENTRY* bindBuffer)(GLenum, GLuint) = nullptr;
    void(APIENTRY* renderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei) = nullptr;

    HANDLE(WINAPI* openDevice)(void*) = nullptr;
    BOOL(WINAPI* closeDevice)(HANDLE) = nullptr;
    HANDLE(WINAPI* registerObject)(HANDLE, void*, GLuint, GLenum, GLenum) = nullptr;
    BOOL(WINAPI* unregisterObject)(HANDLE, HANDLE) = nullptr;
    BOOL(WINAPI* lockObjects)(HANDLE, GLint, HANDLE*) = nullptr;
    BOOL(WINAPI* unlockObjects)(HANDLE, GLint, HANDLE*) = nullptr;

    Gl() {
        const HMODULE dll = GetModuleHandleW(L"opengl32.dll");
        if (!dll) throw NoGlPicture("no OpenGL context is current on this thread");
        const auto core = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::decay_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
            if (!f) throw std::runtime_error(std::string("opengl32.dll has no ") + name);
        };
        core(getIntegerv, "glGetIntegerv");
        core(getString, "glGetString");
        core(getError, "glGetError");
        core(isTexture, "glIsTexture");
        core(isEnabled, "glIsEnabled");
        core(enable, "glEnable");
        core(disable, "glDisable");
        core(genTextures, "glGenTextures");
        core(deleteTextures, "glDeleteTextures");
        core(bindTexture, "glBindTexture");
        core(getTexLevelParameteriv, "glGetTexLevelParameteriv");
        core(currentContext, "wglGetCurrentContext");
        core(currentDc, "wglGetCurrentDC");
        if (!currentContext()) throw NoGlPicture("no OpenGL context is current on this thread");

        const auto* const version = reinterpret_cast<const char*>(getString(GL_VERSION));
        if (!version || std::atoi(version) < 3)
            throw std::runtime_error("the game draws with OpenGL " + std::string(version ? version : "of no version") + ", and VR needs 3.0 or later");
        decltype(&::wglGetProcAddress) find;
        core(find, "wglGetProcAddress");
        const char*(WINAPI * extensions)(HDC) = nullptr;
        extensions = reinterpret_cast<decltype(extensions)>(reinterpret_cast<void*>(find("wglGetExtensionsStringARB")));
        const char* const has = extensions ? extensions(currentDc()) : nullptr;
        const std::string all = " " + std::string(has ? has : "") + " ";
        const auto added = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::decay_t<decltype(f)>>(reinterpret_cast<void*>(find(name)));
            if (!f) throw std::runtime_error(Driver() + " has no " + name);
        };
        added(genFramebuffers, "glGenFramebuffers");
        added(deleteFramebuffers, "glDeleteFramebuffers");
        added(bindFramebuffer, "glBindFramebuffer");
        added(isFramebuffer, "glIsFramebuffer");
        added(framebufferTexture2D, "glFramebufferTexture2D");
        added(checkFramebufferStatus, "glCheckFramebufferStatus");
        added(getAttachment, "glGetFramebufferAttachmentParameteriv");
        added(genRenderbuffers, "glGenRenderbuffers");
        added(deleteRenderbuffers, "glDeleteRenderbuffers");
        added(bindRenderbuffer, "glBindRenderbuffer");
        added(framebufferRenderbuffer, "glFramebufferRenderbuffer");
        added(blitFramebuffer, "glBlitFramebuffer");
        if (wine_host::HostSystem() == "Linux" && (all.find(" WGL_NV_DX_interop ") == std::string::npos || all.find(" WGL_NV_DX_interop2 ") == std::string::npos)) {
            core(readPixels, "glReadPixels");
            core(pixelStore, "glPixelStorei");
            added(bindBuffer, "glBindBuffer");
            added(renderbufferStorage, "glRenderbufferStorage");
            return;
        }
        // The second is the first for Direct3D 11.
        for (const char* wanted : {" WGL_NV_DX_interop ", " WGL_NV_DX_interop2 "})
            if (all.find(wanted) == std::string::npos) throw std::runtime_error(Driver() + " cannot share OpenGL pictures with Direct3D 11 (no" + std::string(wanted).substr(0, std::string_view(wanted).size() - 1) + "); a newer graphics driver may");
        added(openDevice, "wglDXOpenDeviceNV");
        added(closeDevice, "wglDXCloseDeviceNV");
        added(registerObject, "wglDXRegisterObjectNV");
        added(unregisterObject, "wglDXUnregisterObjectNV");
        added(lockObjects, "wglDXLockObjectsNV");
        added(unlockObjects, "wglDXUnlockObjectsNV");
    }

    // Answers whether there was one. A context that is lost has no end of them.
    bool TakeErrors() const {
        bool any = false;
        for (int i = 0; i < 32 && getError() != GL_NO_ERROR; ++i) any = true;
        return any;
    }

    std::string Driver() const {
        const auto text = [this](GLenum what) {
            const auto* const s = reinterpret_cast<const char*>(getString(what));
            return std::string(s ? s : "?");
        };
        return "the graphics driver (" + text(GL_RENDERER) + ", OpenGL " + text(GL_VERSION) + ")";
    }
};

// What a copy changes, as the game had it.
class Saved {
public:
    explicit Saved(const Gl& gl) : gl_(gl), scissor_(gl.isEnabled(GL_SCISSOR_TEST)), srgb_(gl.isEnabled(kFramebufferSrgb)), discard_(gl.isEnabled(kRasterizerDiscard)) {
        gl.getIntegerv(kReadBinding, &read_);
        gl.getIntegerv(kDrawBinding, &draw_);
        if (gl.readPixels) {
            gl.getIntegerv(kPixelPackBinding, &buffer_);
            gl.bindBuffer(kPixelPackBuffer, 0);
            for (std::size_t i = 0; i < std::size(kPack); ++i) {
                gl.getIntegerv(kPack[i], &pack_[i]);
                gl.pixelStore(kPack[i], i == 0 ? 1 : 0);
            }
        }
        // Each changes what a copy writes. The last leaves nothing of it on NVIDIA.
        if (scissor_) gl.disable(GL_SCISSOR_TEST);
        if (srgb_) gl.disable(kFramebufferSrgb);
        if (discard_) gl.disable(kRasterizerDiscard);
    }
    ~Saved() {
        gl_.bindFramebuffer(kReadFramebuffer, static_cast<GLuint>(read_));
        gl_.bindFramebuffer(kDrawFramebuffer, static_cast<GLuint>(draw_));
        if (gl_.readPixels) {
            for (std::size_t i = 0; i < std::size(kPack); ++i) gl_.pixelStore(kPack[i], pack_[i]);
            gl_.bindBuffer(kPixelPackBuffer, static_cast<GLuint>(buffer_));
        }
        if (scissor_) gl_.enable(GL_SCISSOR_TEST);
        if (srgb_) gl_.enable(kFramebufferSrgb);
        if (discard_) gl_.enable(kRasterizerDiscard);
    }
    Saved(const Saved&) = delete;
    Saved& operator=(const Saved&) = delete;

private:
    const Gl& gl_;
    const GLboolean scissor_, srgb_, discard_;
    GLint buffer_ = 0, pack_[std::size(kPack)]{};
    GLint read_ = 0, draw_ = 0;
};

}  // namespace

struct BridgeGl::Parts {
    // The OpenGL name is a registered texture, or a renderbuffer for readback on Proton.
    struct Shared {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> view;
        GLuint name = 0;
        HANDLE object = nullptr;
        int width = 0, height = 0;
    };
    // OpenGL's while it lives, and Direct3D's else.
    class Locked {
    public:
        Locked(const Parts& parts, Shared& shared) : parts_(parts), shared_(shared) {
            if (shared.object && !parts.gl.lockObjects(parts.device, 1, &shared.object)) throw std::runtime_error("wglDXLockObjectsNV failed, error " + std::to_string(GetLastError()));
        }
        ~Locked() {
            // No framebuffer has it while it is Direct3D's.
            parts_.Detach();
            if (shared_.object) parts_.gl.unlockObjects(parts_.device, 1, &shared_.object);
        }
        Locked(const Locked&) = delete;
        Locked& operator=(const Locked&) = delete;

    private:
        const Parts& parts_;
        Shared& shared_;
    };

    Gl gl;
    const HGLRC context = gl.currentContext();
    ComPtr<ID3D11Device> device11;
    ComPtr<ID3D11DeviceContext> context11;
    HANDLE device = nullptr;
    GLuint framebuffers[3]{};  // read from, drawn into, and the one Here knows the context by
    GLuint mark = 0;
    Shared eyes, screen, magnified;
    // The four that were measured last.
    std::array<GlPicture, 4> measured{};

    Parts() {
        const Saved saved(gl);
        gl.TakeErrors();
        gl.genFramebuffers(3, framebuffers);
        GLint renderbuffer = 0;
        gl.getIntegerv(kRenderbufferBinding, &renderbuffer);
        gl.genRenderbuffers(1, &mark);
        gl.bindRenderbuffer(kRenderbuffer, mark);
        gl.bindRenderbuffer(kRenderbuffer, static_cast<GLuint>(renderbuffer));
        gl.bindFramebuffer(kReadFramebuffer, framebuffers[2]);
        gl.framebufferRenderbuffer(kReadFramebuffer, kMarkAt, kRenderbuffer, mark);
        gl.bindFramebuffer(kReadFramebuffer, framebuffers[0]);
        gl.bindFramebuffer(kDrawFramebuffer, framebuffers[1]);
        try {
            FindCard();
        } catch (...) {
            // Only what is OpenGL's own is left by now.
            Forget();
            gl.TakeErrors();
            throw;
        }
    }

    // OpenGL does not say which card it draws on.
    void FindCard() {
        ComPtr<IDXGIFactory1> factory;
        d3d11::Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        std::string why;
        ComPtr<IDXGIAdapter1> card;
        for (UINT i = 0; factory->EnumAdapters1(i, &card) == S_OK; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            d3d11::Check(card->GetDesc1(&desc), "GetDesc1");
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            const std::string no = Try(card.Get());
            if (no.empty()) return;
            char name[256]{};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof name - 1, nullptr, nullptr);
            why += (why.empty() ? "" : ", and ") + no + " (" + name + ")";
            CloseCard();
        }
        throw std::runtime_error(gl.Driver() + " shares no OpenGL picture with Direct3D 11: " + (why.empty() ? "Direct3D has no graphics card" : why));
    }

    std::string Try(IDXGIAdapter1* card) {
        const HRESULT made = D3D11CreateDevice(card, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device11, nullptr, &context11);
        if (FAILED(made)) return "D3D11CreateDevice failed";
        if (gl.readPixels) {
            cameraunlock::logging::Line("vr: copying OpenGL frames through system memory on Wine");
            return {};
        }
        device = gl.openDevice(device11.Get());
        if (!device) return "wglDXOpenDeviceNV failed, error " + std::to_string(GetLastError());
        Shared from, to;
        std::string why;
        try {
            constexpr int kSide = 16;
            Make(from, kSide, kSide, kReadOnly);
            Make(to, kSide, kSide, kWriteDiscard);
            constexpr float kColour[4] = {1.0f, 0.6f, 0.2f, 0.8f};
            context11->ClearRenderTargetView(from.view.Get(), kColour);
            {
                const Locked a(*this, from), b(*this, to);
                gl.framebufferTexture2D(kReadFramebuffer, kColour0, GL_TEXTURE_2D, from.name, 0);
                gl.framebufferTexture2D(kDrawFramebuffer, kColour0, GL_TEXTURE_2D, to.name, 0);
                if (gl.checkFramebufferStatus(kReadFramebuffer) != kComplete || gl.checkFramebufferStatus(kDrawFramebuffer) != kComplete)
                    throw std::runtime_error("a shared picture cannot be drawn into");
                gl.blitFramebuffer(0, 0, kSide, kSide, 0, 0, kSide, kSide, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            }
            CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, kSide, kSide, 1, 1, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
            ComPtr<ID3D11Texture2D> read;
            d3d11::Check(device11->CreateTexture2D(&desc, nullptr, &read), "CreateTexture2D (to read back)");
            context11->CopyResource(read.Get(), to.texture.Get());
            D3D11_MAPPED_SUBRESOURCE at{};
            d3d11::Check(context11->Map(read.Get(), 0, D3D11_MAP_READ, 0, &at), "Map");
            const auto* const px = static_cast<const std::uint8_t*>(at.pData) + 7 * at.RowPitch + 9 * 4;
            bool same = true;
            for (int i = 0; i < 4; ++i) same &= std::abs(px[i] - static_cast<int>(kColour[i] * 255 + 0.5f)) <= 1;
            context11->Unmap(read.Get(), 0);
            if (!same) why = "a colour that is sent there and back comes out as another";
        } catch (const std::exception& e) {
            why = e.what();
        }
        Drop(from);
        Drop(to);
        return why;
    }

    void Detach() const {
        gl.framebufferTexture2D(kReadFramebuffer, kColour0, GL_TEXTURE_2D, 0, 0);
        gl.framebufferTexture2D(kDrawFramebuffer, kColour0, GL_TEXTURE_2D, 0, 0);
    }

    void Make(Shared& s, int width, int height, GLenum access) {
        if (s.texture && s.width == width && s.height == height) return;
        Drop(s);
        CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, static_cast<UINT>(width), static_cast<UINT>(height), 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        if (gl.readPixels) {
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d3d11::Check(device11->CreateTexture2D(&desc, nullptr, &s.texture), "CreateTexture2D (OpenGL upload)");
            GLint bound = 0;
            gl.getIntegerv(kRenderbufferBinding, &bound);
            gl.genRenderbuffers(1, &s.name);
            gl.bindRenderbuffer(kRenderbuffer, s.name);
            gl.renderbufferStorage(kRenderbuffer, GL_RGBA8, width, height);
            gl.bindRenderbuffer(kRenderbuffer, static_cast<GLuint>(bound));
            if (gl.TakeErrors()) {
                Drop(s);
                throw std::runtime_error("OpenGL could not allocate the frame for readback");
            }
            s.width = width;
            s.height = height;
            return;
        }
        // The interop does not ask for it. The programs it is known to work for on every card have it so.
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        d3d11::Check(device11->CreateTexture2D(&desc, nullptr, &s.texture), "CreateTexture2D (a picture shared with OpenGL)");
        d3d11::Check(device11->CreateRenderTargetView(s.texture.Get(), nullptr, &s.view), "CreateRenderTargetView (a picture shared with OpenGL)");
        gl.genTextures(1, &s.name);
        s.object = gl.registerObject(device, s.texture.Get(), s.name, GL_TEXTURE_2D, access);
        if (!s.object) {
            const DWORD error = GetLastError();
            Drop(s);
            throw std::runtime_error("wglDXRegisterObjectNV failed, error " + std::to_string(error));
        }
        s.width = width;
        s.height = height;
    }

    void Drop(Shared& s) {
        if (s.object) gl.unregisterObject(device, s.object);
        if (s.name && gl.readPixels) gl.deleteRenderbuffers(1, &s.name);
        else if (s.name) gl.deleteTextures(1, &s.name);
        s = {};
    }

    void CloseCard() {
        if (device) gl.closeDevice(std::exchange(device, nullptr));
        context11.Reset();
        device11.Reset();
    }

    // Windows may give a new context the handle of the last one, and OpenGL counts its names from 1 in each, so a
    // framebuffer of the game's can have the name of ours. Ours is told by a renderbuffer in a place nobody uses.
    bool Here() const {
        if (gl.currentContext() != context || !gl.isFramebuffer(framebuffers[2])) return false;
        GLint bound = 0, attached = 0;
        gl.getIntegerv(kReadBinding, &bound);
        gl.bindFramebuffer(kReadFramebuffer, framebuffers[2]);
        gl.getAttachment(kReadFramebuffer, kMarkAt, kAttached, &attached);
        gl.bindFramebuffer(kReadFramebuffer, static_cast<GLuint>(bound));
        const bool ours = attached != 0 && static_cast<GLuint>(attached) == mark;
        if (!ours) gl.TakeErrors();
        return ours;
    }

    [[noreturn]] static void Refuse(const GlPicture& p, const char* what, const std::string& why) {
        throw NoGlPicture(std::string(what) + " (texture " + std::to_string(p.name) + ", " + std::to_string(p.width) + " x " + std::to_string(p.height) + ") " + why);
    }

    static void Measure(const GlPicture& p, const char* what) {
        // What Direct3D 11 can make, with both eyes in one.
        constexpr int kLargest = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2;
        if (!p.name || p.width <= 0 || p.height <= 0 || p.width > kLargest || p.height > kLargest) Refuse(p, what, "is no texture of a size that can be shown");
    }

    // With our framebuffer bound to read from.
    void Read(const GlPicture& p, std::size_t which, const char* what) {
        const auto refuse = [&](const std::string& why) {
            measured[which] = {};
            gl.TakeErrors();
            Refuse(p, what, why);
        };
        constexpr const char* kNone = "is no 2D colour texture with one sample";
        GlPicture& was = measured[which];
        const bool seen = was.name == p.name && was.width == p.width && was.height == p.height;
        if (!seen) gl.TakeErrors();
        // Where a texture is refused, the one before it would stay, and pass for it.
        gl.framebufferTexture2D(kReadFramebuffer, kColour0, GL_TEXTURE_2D, 0, 0);
        if (!gl.isTexture(p.name)) refuse(kNone);
        gl.framebufferTexture2D(kReadFramebuffer, kColour0, GL_TEXTURE_2D, p.name, 0);
        if (gl.checkFramebufferStatus(kReadFramebuffer) != kComplete) refuse(kNone);
        if (seen) return;
        GLint bound = 0, width = 0, height = 0, type = 0;
        gl.getIntegerv(GL_TEXTURE_BINDING_2D, &bound);
        gl.bindTexture(GL_TEXTURE_2D, p.name);
        gl.getTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
        gl.getTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
        gl.getTexLevelParameteriv(GL_TEXTURE_2D, 0, kRedType, &type);
        gl.bindTexture(GL_TEXTURE_2D, static_cast<GLuint>(bound));
        if (gl.TakeErrors()) refuse(kNone);
        if (type == static_cast<GLint>(kInt) || type == static_cast<GLint>(kUnsignedInt)) refuse("is of an integer format");
        if (width != p.width || height != p.height) refuse("is " + std::to_string(width) + " x " + std::to_string(height));
        was = p;
    }

    // Texel for texel, and the other way up.
    void Copy(const GlPicture& p, int left) const {
        gl.blitFramebuffer(0, 0, p.width, p.height, left, p.height, left + p.width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    void Whole(Shared& to, const GlPicture& from, std::size_t which, const char* what) {
        Measure(from, what);
        Make(to, from.width, from.height, kWriteDiscard);
        const Locked locked(*this, to);
        Read(from, which, what);
        Into(to);
        Copy(from, 0);
        if (gl.readPixels) Upload(to);
    }
    void Into(const Shared& s) const {
        if (gl.readPixels) gl.framebufferRenderbuffer(kDrawFramebuffer, kColour0, kRenderbuffer, s.name);
        else gl.framebufferTexture2D(kDrawFramebuffer, kColour0, GL_TEXTURE_2D, s.name, 0);
        if (gl.checkFramebufferStatus(kDrawFramebuffer) != kComplete) throw std::runtime_error("a picture shared with OpenGL cannot be drawn into");
    }

    // Copy already flipped the image and joined the eyes. Read the whole result directly
    // into the mapped texture, including any padding Direct3D requires between rows.
    void Upload(const Shared& s) const {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        d3d11::Check(context11->Map(s.texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "Map (OpenGL upload)");
        gl.bindFramebuffer(kReadFramebuffer, framebuffers[1]);
        gl.pixelStore(GL_PACK_ROW_LENGTH, static_cast<GLint>(mapped.RowPitch / 4));
        gl.readPixels(0, 0, s.width, s.height, GL_RGBA, GL_UNSIGNED_BYTE, mapped.pData);
        gl.bindFramebuffer(kReadFramebuffer, framebuffers[0]);
        context11->Unmap(s.texture.Get(), 0);
        if (gl.TakeErrors()) throw std::runtime_error("OpenGL could not read the frame for Direct3D 11");
    }

    ~Parts() {
        if (gl.readPixels && !Here()) return;
        Drop(eyes);
        Drop(screen);
        Drop(magnified);
        Forget();
        CloseCard();
    }
    void Forget() {
        gl.deleteFramebuffers(3, framebuffers);
        gl.deleteRenderbuffers(1, &mark);
    }
};

BridgeGl::BridgeGl() : parts_(std::make_unique<Parts>()) {}

BridgeGl::~BridgeGl() {
    if (parts_->gl.readPixels || parts_->Here()) return;
    // What is OpenGL's went with its context, and the driver may still look at the Direct3D device it was opened on.
    (void)parts_.release();
    cameraunlock::logging::Line("vr: the game's OpenGL context has gone or changed, and what was shared with it is left as it was");
}

bool BridgeGl::Here() const { return parts_->Here(); }
ID3D11Texture2D* BridgeGl::Eyes() const { return parts_->eyes.texture.Get(); }
ID3D11Texture2D* BridgeGl::Screen() const { return parts_->screen.texture.Get(); }
ID3D11Texture2D* BridgeGl::Magnified() const { return parts_->magnified.texture.Get(); }
ID3D11Device* BridgeGl::Device() const { return parts_->device11.Get(); }

void BridgeGl::Carry(const GlPicture* eyes, const GlPicture& screen, const GlPicture* magnified) {
    Parts& p = *parts_;
    if (p.gl.readPixels) p.gl.TakeErrors();
    const Saved saved(p.gl);
    p.gl.bindFramebuffer(kReadFramebuffer, p.framebuffers[0]);
    p.gl.bindFramebuffer(kDrawFramebuffer, p.framebuffers[1]);
    if (eyes) {
        if (eyes[0].width != eyes[1].width || eyes[0].height != eyes[1].height) throw NoGlPicture("the eyes' textures are not of one size");
        p.Measure(eyes[0], "the left eye's picture");
        p.Make(p.eyes, eyes[0].width * 2, eyes[0].height, kWriteDiscard);
        const Parts::Locked locked(p, p.eyes);
        p.Read(eyes[0], 0, "the left eye's picture");
        p.Into(p.eyes);
        p.Copy(eyes[0], 0);
        p.Read(eyes[1], 1, "the right eye's picture");
        p.Copy(eyes[1], eyes[0].width);
        if (p.gl.readPixels) p.Upload(p.eyes);
    }
    p.Whole(p.screen, screen, 2, "the screen's picture");
    if (magnified) p.Whole(p.magnified, *magnified, 3, "the picture seen through glass");
}

}  // namespace uht::stereo
