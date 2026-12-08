// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "script_state.h"

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <map>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>

#include "script.h"

namespace uht::asura::state {
namespace {

#ifdef _WIN64
using HandlerFn = bool (*)(bool describe);
using AnswerFn = void* (*)(const wchar_t* text, void* b, void* c, void* d);
#else
using HandlerFn = bool(__cdecl*)(bool describe);
// cdecl: the caller pops, so handing on more than it pushed only reads its frame.
using AnswerFn = void*(__cdecl*)(const wchar_t* text, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d,
                                 std::uintptr_t e, std::uintptr_t f, std::uintptr_t g);
#endif

thread_local bool tTaking = false;
thread_local bool tTook = false;
thread_local wchar_t tAnswer[32];

struct Hooked {
    AnswerFn original = nullptr;
};
std::map<Va, Hooked> g_answers;

void Take(const wchar_t* text) {
    tTook = true;
    tAnswer[0] = 0;
    if (text) wcsncpy_s(tAnswer, text, _TRUNCATE);
}

#ifdef _WIN64
// One detour serves every answering call this file hooks; each has its own
// original, and the detour cannot tell which it was reached through, so only
// one is hooked (PrepareAnswers refuses a second).
void* AnswerDetour(const wchar_t* text, void* b, void* c, void* d) {
    if (tTaking) {
        Take(text);
        return nullptr;
    }
    return g_answers.begin()->second.original(text, b, c, d);
}
#else
void* __cdecl AnswerDetour(const wchar_t* text, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e,
                           std::uintptr_t f, std::uintptr_t g) {
    if (tTaking) {
        Take(text);
        return nullptr;
    }
    return g_answers.begin()->second.original(text, a, b, c, d, e, f, g);
}
#endif

// The handler's first return, read straight on from its entry: a C2 (ret n)
// is a convention this backend does not call.
void CheckPlainReturn(const Image& image, Va handler) {
    Va at = handler;
    for (int n = 0; n < 64; ++n) {
        const code::Insn i = code::Decode(image, at);
        if (i.opcode == 0xC2) throw std::runtime_error("the script handler at " + source::Hex(handler) + " pops its argument on return");
        if (i.opcode == 0xC3) return;
        at = i.next;
    }
    throw std::runtime_error("the script handler at " + source::Hex(handler) + " does not return within 64 instructions");
}

}  // namespace

Source Resolve(const Image& image, const profile::Path& path) {
    Source s;
    s.path = path;
    if (path.kind == profile::Path::Kind::Var) {
        s.at = script::Variable(image, path.name);
        return s;
    }
    s.at = script::Function(image, path.name);
    // A handler can be a jmp on to a shared one (Sniper Elite V2 Remastered's
    // Frontend.InGame.MissionComplete.IsOpen); the backend calls where it goes.
    for (int hops = 0; hops < 4; ++hops) {
        const code::Insn i = code::Decode(image, s.at);
        if (!i.JmpRel()) break;
        s.at = i.target;
    }
    CheckPlainReturn(image, s.at);
    return s;
}

void PrepareAnswers(const Image& image, Va handler) {
    const Va setter = script::ResultSetter(image, handler);
    if (g_answers.count(setter)) return;
    if (!g_answers.empty())
        throw std::runtime_error("the script handler at " + source::Hex(handler) + " answers through " + source::Hex(setter) +
                                 ", not through " + source::Hex(g_answers.begin()->first) + " as the others do");
    Hooked& h = g_answers[setter];
    cameraunlock::hooks::InstallHookOrThrow(setter, &AnswerDetour, &h.original, ("the script answer call " + source::Hex(setter)).c_str());
}

std::optional<double> Read(const Source& s) {
    if (s.path.kind == profile::Path::Kind::Var) return Peek(s);
    tTaking = true;
    tTook = false;
    reinterpret_cast<HandlerFn>(s.at)(false);
    tTaking = false;
    if (!tTook) return std::nullopt;
    wchar_t* end = nullptr;
    const double v = std::wcstod(tAnswer, &end);
    if (end == tAnswer || *end != 0) return std::nullopt;
    return v;
}

double Peek(const Source& s) {
    switch (s.path.type) {
        case profile::Path::Type::U8: return *reinterpret_cast<const std::uint8_t*>(s.at);
        case profile::Path::Type::I32: return *reinterpret_cast<const std::int32_t*>(s.at);
        case profile::Path::Type::F32: return *reinterpret_cast<const float*>(s.at);
    }
    throw std::logic_error("unknown path type");
}

void Write(const Source& s, double value) {
    switch (s.path.type) {
        case profile::Path::Type::U8: *reinterpret_cast<std::uint8_t*>(s.at) = static_cast<std::uint8_t>(value); return;
        case profile::Path::Type::I32: *reinterpret_cast<std::int32_t*>(s.at) = static_cast<std::int32_t>(value); return;
        case profile::Path::Type::F32: *reinterpret_cast<float*>(s.at) = static_cast<float>(value); return;
    }
    throw std::logic_error("unknown path type");
}

}  // namespace uht::asura::state
