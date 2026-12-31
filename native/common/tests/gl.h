// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <GL/gl.h>

#include <stdexcept>
#include <string>

#include "gpu.h"

// OpenGL on a window nobody sees, on this PC's own graphics card: Windows' software one has no OpenGL to share from.
namespace uht::test {

namespace gl {
inline constexpr GLenum kFramebuffer = 0x8D40, kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9, kColour0 = 0x8CE0;
inline constexpr GLenum kReadBinding = 0x8CAA, kDrawBinding = 0x8CA6, kFramebufferSrgb = 0x8DB9, kActiveTexture = 0x84E0, kTexture0 = 0x84C0;
inline constexpr GLenum kSrgb8Alpha8 = 0x8C43, kRgba16F = 0x881A, kRgba8Ui = 0x8D7C, kRgbaInteger = 0x8D99, kTexture2DMultisample = 0x9100, kRasterizerDiscard = 0x8C89;
inline constexpr GLenum kPixelPackBuffer = 0x88EB, kPixelPackBinding = 0x88ED, kProgram = 0x8B8D, kVertexArrayBinding = 0x85B5;
}  // namespace gl

class GlContext {
public:
    enum class Kind { Card, Core, Generic };
    enum class Use { Draw, Probe };

    explicit GlContext(Kind kind = Kind::Card, Use use = Use::Draw) {
        window_ = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        dc_ = GetDC(window_);
        PIXELFORMATDESCRIPTOR want{};
        want.nSize = sizeof want;
        want.nVersion = 1;
        want.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        want.cColorBits = 32;
        want.cDepthBits = 24;
        int format = ChoosePixelFormat(dc_, &want);
        if (kind == Kind::Generic) {
            PIXELFORMATDESCRIPTOR is{};
            const int formats = DescribePixelFormat(dc_, 1, sizeof is, &is);
            for (format = 1; format <= formats; ++format) {
                DescribePixelFormat(dc_, format, sizeof is, &is);
                if (is.dwFlags & PFD_GENERIC_FORMAT && !(is.dwFlags & PFD_GENERIC_ACCELERATED) && is.dwFlags & PFD_SUPPORT_OPENGL && is.dwFlags & PFD_DRAW_TO_WINDOW && is.iPixelType == PFD_TYPE_RGBA) break;
            }
        }
        if (!SetPixelFormat(dc_, format, &want)) throw std::runtime_error("SetPixelFormat, error " + std::to_string(GetLastError()));
        context_ = wglCreateContext(dc_);
        if (!context_ || !wglMakeCurrent(dc_, context_)) throw std::runtime_error("wglCreateContext, error " + std::to_string(GetLastError()));
        if (kind == Kind::Core) {
            HGLRC(WINAPI * make)(HDC, HGLRC, const int*) = nullptr;
            Load(make, "wglCreateContextAttribsARB");
            // OpenGL 4.1 and the core profile.
            const int attributes[] = {0x2091, 4, 0x2092, 1, 0x9126, 1, 0};
            const HGLRC core = make(dc_, nullptr, attributes);
            if (!core) throw std::runtime_error("no OpenGL 4.1 core context");
            wglDeleteContext(context_);
            context_ = core;
            wglMakeCurrent(dc_, context_);
        }
        if (use == Use::Probe) return;
        Load(genFramebuffers, "glGenFramebuffers");
        Load(bindFramebuffer, "glBindFramebuffer");
        Load(framebufferTexture2D, "glFramebufferTexture2D");
        Load(deleteFramebuffers, "glDeleteFramebuffers");
        Load(activeTexture, "glActiveTexture");
        Load(texImage2DMultisample, "glTexImage2DMultisample");
        Load(genBuffers, "glGenBuffers");
        Load(bindBuffer, "glBindBuffer");
    }
    ~GlContext() {
        if (wglGetCurrentContext() == context_) wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(context_);
        ReleaseDC(window_, dc_);
        DestroyWindow(window_);
    }
    GlContext(const GlContext&) = delete;
    GlContext& operator=(const GlContext&) = delete;

    void Current() const { wglMakeCurrent(dc_, context_); }
    void Swap() const { SwapBuffers(dc_); }

    // The first row of `i` is the top one, as everywhere else in the tests, and the last that OpenGL has.
    static GLuint Texture(const Image& i, GLint format = GL_RGBA8, GLuint name = 0) {
        std::vector<std::array<std::uint8_t, 4>> rows;
        for (int y = i.h - 1; y >= 0; --y) {
            const auto* row = i.px.data() + Image::RowOffset(y, i.w);
            rows.insert(rows.end(), row, row + i.w);
        }
        if (!name) glGenTextures(1, &name);
        glBindTexture(GL_TEXTURE_2D, name);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, format, i.w, i.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        return name;
    }

    void(APIENTRY* genFramebuffers)(GLsizei, GLuint*) = nullptr;
    void(APIENTRY* bindFramebuffer)(GLenum, GLuint) = nullptr;
    void(APIENTRY* framebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
    void(APIENTRY* deleteFramebuffers)(GLsizei, const GLuint*) = nullptr;
    void(APIENTRY* activeTexture)(GLenum) = nullptr;
    void(APIENTRY* texImage2DMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean) = nullptr;
    void(APIENTRY* genBuffers)(GLsizei, GLuint*) = nullptr;
    void(APIENTRY* bindBuffer)(GLenum, GLuint) = nullptr;

private:
    template <class F>
    static void Load(F& f, const char* name) {
        f = reinterpret_cast<F>(reinterpret_cast<void*>(wglGetProcAddress(name)));
        if (!f) throw std::runtime_error(std::string("this OpenGL has no ") + name);
    }
    HWND window_ = nullptr;
    HDC dc_ = nullptr;
    HGLRC context_ = nullptr;
};

// What CTest takes for a test that was left out (SKIP_RETURN_CODE).
inline constexpr int kSkipped = 77;

// Why this PC's OpenGL cannot be shared with Direct3D 11, or empty: a build machine has only the one Windows itself draws with.
inline std::string NoSharedGl(GlContext::Kind kind = GlContext::Kind::Card) {
    const GlContext context(kind, GlContext::Use::Probe);
    const auto* const version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char*(WINAPI * extensions)(HDC) = nullptr;
    extensions = reinterpret_cast<decltype(extensions)>(reinterpret_cast<void*>(wglGetProcAddress("wglGetExtensionsStringARB")));
    const std::string has = extensions ? extensions(wglGetCurrentDC()) : "";
    if (has.find("WGL_NV_DX_interop2") != std::string::npos) return {};
    return std::string(reinterpret_cast<const char*>(glGetString(GL_RENDERER))) + ", OpenGL " + version;
}

// Direct3D 11 on the card that draws the desktop, for what is shared from there.
struct CardGpu : Gpu {
    CardGpu() {
        said.Reset();
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) throw std::runtime_error("no Direct3D 11 device");
    }
    Image Open(HANDLE shared) {
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(device->OpenSharedResource(shared, IID_PPV_ARGS(&picture)))) throw std::runtime_error("OpenSharedResource");
        return Read(picture.Get());
    }
};

}  // namespace uht::test
