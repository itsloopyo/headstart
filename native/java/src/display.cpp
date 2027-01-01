// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "display.h"

#include <GL/gl.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <thread>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "stereo/stereo_frames.h"

namespace uht::java {
namespace {

constexpr char vertex[] = R"(#version 130
void main() { gl_Position = gl_Vertex; }
)";

constexpr char fragment[] = R"(#version 130
uniform sampler2D leftEye, rightEye, screen, pointerImage;
uniform vec4 pointerBox;
uniform int packing, swapped, world, squared;
uniform vec2 size;
uniform float hudShift;
uniform vec4 marks[2];

vec3 eye(int i, vec2 p) {
    if (swapped != 0) i = 1 - i;
    if (world == 0) return texture(screen, p).rgb;
    vec3 c = i == 0 ? texture(leftEye, p).rgb : texture(rightEye, p).rgb;
    vec4 m = marks[i];
    if (m.w > 0.0) {
        float d = length((p - m.xy) * size);
        float r = min(d, m.z > 0.0 ? abs(d - m.z) + 1.0 : d);
        c = mix(c, vec3(1.0 - smoothstep(1.5, 2.5, r)), m.w * (1.0 - smoothstep(2.5, 3.5, r)));
    }
    p.x += i == 0 ? hudShift : -hudShift;
    if (p.x < 0.0 || p.x > 1.0) return c;
    vec4 h = texture(screen, p);
    return h.rgb + c * (1.0 - (squared != 0 ? sqrt(h.a) : h.a));
}
vec3 linearLight(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}
void main() {
    vec2 p = gl_FragCoord.xy / size;
    int i = 0;
    if (packing == 1) { i = int(p.x >= 0.5); p.x = fract(p.x * 2.0); }
    if (packing == 2) { i = int(p.y < 0.5); p.y = fract(p.y * 2.0); }
    if (packing == 3) i = int(size.y - gl_FragCoord.y) % 2;
    vec3 c;
    if (packing == 4) {
        vec3 l = linearLight(eye(0,p)), r = linearLight(eye(1,p));
        c.r = dot(l,vec3(0.437,0.449,0.164)) + dot(r,vec3(-0.011,-0.032,-0.007));
        c.g = dot(l,vec3(-0.062,-0.062,-0.024)) + dot(r,vec3(0.377,0.761,0.009));
        c.b = dot(l,vec3(-0.048,-0.050,-0.017)) + dot(r,vec3(-0.026,-0.093,1.234));
        c = max(c, vec3(0.0));
        c = mix(c * 12.92, 1.055 * pow(c,vec3(1.0/2.4)) - 0.055, greaterThan(c,vec3(0.0031308)));
    } else c = eye(i,p);
    if (pointerBox.z > 0.0) {
        vec2 q = (vec2(p.x, 1.0 - p.y) - pointerBox.xy) / pointerBox.zw;
        if (all(greaterThanEqual(q, vec2(0))) && all(lessThan(q, vec2(1)))) {
            vec4 cursor = texture(pointerImage, q);
            c = cursor.rgb + (1.0 - cursor.a) * c;
        }
    }
    gl_FragColor = vec4(c,1.0);
}
)";

template<class T>
T* Load(const char* name) {
    auto fn = reinterpret_cast<T*>(reinterpret_cast<void*>(wglGetProcAddress(name)));
    if (!fn) throw std::runtime_error(std::string("3D display needs ") + name);
    return fn;
}

struct Gl {
    void (*use)(GLuint) = Load<void(GLuint)>("glUseProgram");
    void (*bind)(GLenum, GLuint) = Load<void(GLenum, GLuint)>("glBindFramebuffer");
    void (*active)(GLenum) = Load<void(GLenum)>("glActiveTexture");
    GLint (*location)(GLuint, const char*) = Load<GLint(GLuint, const char*)>("glGetUniformLocation");
    void (*integer)(GLint, GLint) = Load<void(GLint, GLint)>("glUniform1i");
    void (*one)(GLint, float) = Load<void(GLint, float)>("glUniform1f");
    void (*two)(GLint, float, float) = Load<void(GLint, float, float)>("glUniform2f");
    void (*four)(GLint, float, float, float, float) = Load<void(GLint, float, float, float, float)>("glUniform4f");
};

GLuint Program() {
    const auto create = Load<GLuint(GLenum)>("glCreateShader");
    const auto source = Load<void(GLuint, GLsizei, const char* const*, const GLint*)>("glShaderSource");
    const auto compile = Load<void(GLuint)>("glCompileShader");
    const auto attach = Load<void(GLuint, GLuint)>("glAttachShader");
    const auto erase = Load<void(GLuint)>("glDeleteShader");
    const auto link = Load<void(GLuint)>("glLinkProgram");
    const auto status = Load<void(GLuint, GLenum, GLint*)>("glGetProgramiv");
    const auto info = Load<void(GLuint, GLsizei, GLsizei*, char*)>("glGetProgramInfoLog");
    const GLuint program = Load<GLuint()>("glCreateProgram")();
    for (auto type : {0x8B31u, 0x8B30u}) {
        const GLuint shader = create(type);
        const char* code = type == 0x8B31 ? vertex : fragment;
        source(shader, 1, &code, nullptr);
        compile(shader);
        attach(program, shader);
        erase(shader);
    }
    link(program);
    GLint ok = 0;
    status(program, 0x8B82, &ok);
    if (!ok) {
        char why[2048]{};
        info(program, sizeof why, nullptr, why);
        Load<void(GLuint)>("glDeleteProgram")(program);
        throw std::runtime_error(std::string("3D display shader: ") + why);
    }
    return program;
}

}  // namespace

int Display::Begin(const stereo::Settings& settings, std::uint64_t frame, HeadStartVrFrame& out) {
    using namespace std::chrono;
    std::unique_lock hold(lock_);
    settings_ = settings;
    if (!width_) return HEADSTART_VR_WAITING;
    // The mod measures the output rate with consecutive Begin calls and disables window vsync.
    const auto due = next_;
    hold.unlock();
    std::this_thread::sleep_until(due);
    hold.lock();
    if (!width_) return HEADSTART_VR_WAITING;
    next_ = std::max(due + period_, steady_clock::now());
    out.frame = frame;
    out.width = width_;
    out.height = height_;
    out.head_turn[3] = out.panel_turn[3] = 1;
    const float y = std::tan(35.0f * 3.14159265f / 180);
    const float x = y * width_ / height_;
    out.panel_distance = 1;
    out.panel_width = 2 * x;
    const stereo::Depth depth{settings.depth / 100, settings.popOut};
    for (int i = 0; i < 2; ++i) {
        auto& e = out.eyes[i];
        e.turn[3] = 1;
        e.at[0] = static_cast<float>(stereo::Separation(depth, 1 / x) * (i ? 0.5 : -0.5));
        const float shift = static_cast<float>(-e.at[0] / depth.screen);
        e.left = -x + shift;
        e.right = x + shift;
        e.up = y;
        e.down = -y;
    }
    last_ = out;
    return HEADSTART_VR_WORLD;
}

int Display::Show(const HeadStartVrPictures& p) {
    const std::lock_guard hold(lock_);
    if (!settings_.enabled || (p.frame && p.frame != last_.frame)) return HEADSTART_VR_BUSY;
    const HGLRC context = wglGetCurrentContext();
    if (!context || !p.screen_width || !p.screen_height || !glIsTexture(p.screen) ||
        (p.frame && (!glIsTexture(p.eyes[0]) || !glIsTexture(p.eyes[1])))) return HEADSTART_VR_BUSY;
    if (context != context_) {
        cameraunlock::hooks::InitializeHooksOrThrow();
        program_ = Program();
        pointer_.Forget();
        glGenTextures(1, &pointerTexture_);
        wideWidth_ = wideHeight_ = wideTexture_ = wideTarget_ = 0;
        context_ = context;
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof monitor;
        DEVMODEW mode{};
        mode.dmSize = sizeof mode;
        const HWND window = WindowFromDC(wglGetCurrentDC());
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) ||
            !EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) || mode.dmDisplayFrequency <= 1)
            throw std::runtime_error("3D display: cannot read the monitor refresh rate");
        period_ = std::chrono::nanoseconds(1000000000 / mode.dmDisplayFrequency);
        next_ = std::chrono::steady_clock::now();
    }
    width_ = p.screen_width;
    height_ = p.screen_height;
    const bool wide = settings_.output == stereo::Output::FullSideBySide;
    const auto packing = wide ? stereo::Packing::HalfSideBySide : stereo::WindowPacking(settings_);
    const bool split = stereo::SplitsPicture(packing);
    stereo::KeepPointerOff(split);
    stereo::KeepPointerIn(wide);
    if (!wide && bridge_) {
        window_.Close();
        bridge_.reset();
    }
    if (!p.frame && !split) return HEADSTART_VR_TAKEN;
    if (wide && (!bridge_ || !bridge_->Here())) bridge_ = std::make_unique<stereo::BridgeGl>();
    const unsigned columns = wide ? 2 * width_ : width_;
    float box[4]{};
    if (split) pointer_.Place(box, stereo::PointerOver(), [&](const stereo::PointerImage& cursor) {
        glPushAttrib(GL_TEXTURE_BIT);
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glBindTexture(GL_TEXTURE_2D, pointerTexture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cursor.width, cursor.height, 0, 0x80E1, GL_UNSIGNED_BYTE, cursor.bgra.data());
        glPopClientAttrib();
        glPopAttrib();
    });
    const Gl gl;
    const auto at = [&](const char* name) { return gl.location(program_, name); };
    GLint previous = 0, target = 0;
    glGetIntegerv(0x8B8D, &previous);
    glGetIntegerv(0x8CA6, &target);
    if (wide && (wideWidth_ != columns || wideHeight_ != height_)) {
        const auto gen = Load<void(GLsizei, GLuint*)>("glGenFramebuffers");
        const auto attach = Load<void(GLenum, GLenum, GLenum, GLuint, GLint)>("glFramebufferTexture2D");
        const auto status = Load<GLenum(GLenum)>("glCheckFramebufferStatus");
        if (!wideTexture_) glGenTextures(1, &wideTexture_);
        if (!wideTarget_) gen(1, &wideTarget_);
        glPushAttrib(GL_TEXTURE_BIT);
        glBindTexture(GL_TEXTURE_2D, wideTexture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, columns, height_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glPopAttrib();
        gl.bind(0x8CA9, wideTarget_);
        attach(0x8CA9, 0x8CE0, GL_TEXTURE_2D, wideTexture_, 0);
        const auto result = status(0x8CA9);
        gl.bind(0x8CA9, target);
        if (result != 0x8CD5) throw std::runtime_error("3D display framebuffer status " + std::to_string(result));
        wideWidth_ = columns;
        wideHeight_ = height_;
    }
    gl.bind(0x8CA9, wide ? wideTarget_ : 0);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glViewport(0, 0, columns, height_);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    for (GLenum cap : {GL_DEPTH_TEST, GL_STENCIL_TEST, GL_SCISSOR_TEST, GL_CULL_FACE, GL_ALPHA_TEST, GL_BLEND, 0x8DB9}) glDisable(cap);
    gl.use(program_);
    for (int i = 0; i < 3; ++i) {
        gl.active(0x84C0 + i);
        glBindTexture(GL_TEXTURE_2D, i < 2 && p.frame ? p.eyes[i] : p.screen);
    }
    gl.active(0x84C3);
    glBindTexture(GL_TEXTURE_2D, pointerTexture_);
    gl.integer(at("pointerImage"), 3);
    gl.four(at("pointerBox"), box[0], box[1], box[2], box[3]);
    gl.integer(at("leftEye"), 0);
    gl.integer(at("rightEye"), 1);
    gl.integer(at("screen"), 2);
    gl.integer(at("packing"), static_cast<int>(packing));
    gl.integer(at("swapped"), settings_.swapEyes);
    gl.integer(at("world"), p.frame != 0);
    gl.integer(at("squared"), (p.flags & HEADSTART_VR_HUD_ALPHA_SQUARED) != 0);
    gl.two(at("size"), static_cast<float>(columns), static_cast<float>(height_));
    gl.one(at("hudShift"), static_cast<float>(settings_.hudDepth / 200));
    for (int i = 0; i < 2; ++i) {
        const auto& e = last_.eyes[i];
        const GLint mark = at(i ? "marks[1]" : "marks[0]");
        const float z = -p.aim[2];
        if (p.frame && (p.flags & HEADSTART_VR_AIM) && z > 0.2f) {
            gl.four(mark, ((p.aim[0] - e.at[0]) / z - e.left) / (e.right - e.left),
                    (p.aim[1] / z - e.down) / (e.up - e.down), std::tan(p.aim_ring) * height_ / (e.up - e.down),
                    std::min(1.0f, (z - 0.2f) / 0.3f));
        } else gl.four(mark, 0, 0, 0, 0);
    }
    glRectf(-1, -1, 1, 1);
    gl.use(previous);
    glPopAttrib();
    gl.bind(0x8CA9, target);
    if (wide) {
        bridge_->Carry(nullptr, {wideTexture_, static_cast<int>(columns), static_cast<int>(height_)});
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate;
        bridge_->Device()->GetImmediateContext(&immediate);
        window_.Show(bridge_->Device(), immediate.Get(), bridge_->Screen(), columns, height_);
    }
    return HEADSTART_VR_TAKEN;
}

void Display::End() {
    const std::lock_guard hold(lock_);
    if (context_) {
        stereo::KeepPointerOff(false);
        stereo::KeepPointerIn(false);
        window_.Close();
        bridge_.reset();
        if (context_ == wglGetCurrentContext()) {
            Load<void(GLuint)>("glDeleteProgram")(program_);
            glDeleteTextures(1, &pointerTexture_);
            if (wideTarget_) Load<void(GLsizei, const GLuint*)>("glDeleteFramebuffers")(1, &wideTarget_);
            if (wideTexture_) glDeleteTextures(1, &wideTexture_);
        }
    }
    program_ = width_ = height_ = 0;
    context_ = nullptr;
    settings_ = {};
    last_ = {};
}

}  // namespace uht::java
