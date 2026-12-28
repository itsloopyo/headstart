// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes_discovery.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <set>
#include <vector>

#include "x64/rtti.h"

namespace uht::saber::combine {
namespace {

using namespace x64;
using Code = std::map<unsigned, Instruction>;

constexpr unsigned kRcx = 1, kRsp = 4, kRbp = 5, kR8 = 8, kR9 = 9;

bool Loads(const Instruction& i) { return i.h.opcode == 0x8b && i.h.rex_w && i.h.modrm_mod != 3; }
bool Stores(const Instruction& i) { return i.h.opcode == 0x89 && i.h.rex_w && i.h.modrm_mod != 3; }

// lea rcx, [rip + x], and a call right after it.
bool PassesGlobal(const Code& code, Code::const_iterator at) {
    const Instruction& i = at->second;
    const auto next = std::next(at);
    return i.h.opcode == 0x8d && i.h.rex_w && i.Rip() && i.Reg() == kRcx && next != code.end() && next->second.Call();
}

// mov byte [rip + x], 1
bool Sets(const Instruction& i) { return i.h.opcode == 0xc6 && i.h.modrm_reg == 0 && i.Rip() && i.Immediate() == 1; }

bool Touches(const Function& f, int disp) {
    return std::any_of(f.code.begin(), f.code.end(), [&](const auto& c) { return c.second.Base() >= 0 && c.second.Disp() == disp; });
}

struct Pictures {
    unsigned made = 0, kept = 0, keptDepth = 0;
};

// What the call at `call` is given, from the members of one object that the code since `from` loads: a picture's view goes in
// r8 for the one made now, in r9 for the last frame's and in the ninth place for its depth.
Pictures Given(const Code& code, Code::const_iterator from, Code::const_iterator call) {
    constexpr int kNinth = 0x40;
    std::map<unsigned, unsigned> held;  // register -> member
    std::array<unsigned, 16> of{};
    unsigned ninth = 0;
    for (auto at = from; at != call && at != code.end(); ++at) {
        const Instruction& i = at->second;
        if (i.Call()) {
            held.clear();
        } else if (Loads(i)) {
            const int base = i.Base();
            unsigned member = 0;
            if (base >= 0 && i.Disp() == static_cast<int>(kPictureView) && held.contains(base)) member = held[base];
            else if (base >= 12 || base == 3 || base == 6 || base == 7) member = i.Disp() > 0x400 ? static_cast<unsigned>(i.Disp()) : 0;
            if (member) held[i.Reg()] = member;
            else held.erase(i.Reg());
        } else if (Stores(i) && i.Base() == static_cast<int>(kRsp) && i.Disp() == kNinth) {
            ninth = held.contains(i.Reg()) ? held[i.Reg()] : 0;
        }
    }
    const auto in = [&](unsigned reg) { return held.contains(reg) ? held[reg] : 0; };
    return {in(kR8), in(kR9), ninth};
}

// Whether the two members are written within `most` instructions, as they trade places.
bool Swapped(const Code& code, Code::const_iterator at, unsigned a, unsigned b, int most) {
    bool first = false, second = false;
    for (; at != code.end() && most-- > 0; ++at) {
        if (!Stores(at->second) || at->second.Base() < 0 || at->second.Base() == static_cast<int>(kRbp)) continue;
        first |= at->second.Disp() == static_cast<int>(a);
        second |= at->second.Disp() == static_cast<int>(b);
    }
    return first && second;
}

void FindHistory(const Image& image, const Function& scene, EyesCode& out) {
    constexpr int kFields[] = {0x20c, 0x210, 0x214, 0x21c};
    std::set<unsigned> blocks;
    for (const auto& [at, i] : scene.code)
        if (Sets(i)) blocks.insert(static_cast<unsigned>(i.RipTarget()));
    std::vector<EyesCode> found;
    for (const unsigned block : blocks) {
        bool counts = false;
        for (auto at = scene.code.begin(); at != scene.code.end(); ++at) {
            if (!PassesGlobal(scene.code, at) || static_cast<unsigned>(at->second.RipTarget()) != block) continue;
            const auto call = std::next(at);
            const unsigned callee = image.Root(static_cast<unsigned>(call->second.Target()));
            if (callee) counts |= std::ranges::all_of(kFields, [&](int field) { return Touches(image.Code(callee), field); });
            // The pass comes a little after the block is told that there is one.
            auto from = at;
            for (int back = 0; back < 64 && from != scene.code.begin() && !Sets(from->second); ++back) --from;
            if (!Sets(from->second) || static_cast<unsigned>(from->second.RipTarget()) != block) continue;
            const Pictures p = Given(scene.code, from, call);
            if (!p.made || !p.kept || !p.keptDepth || p.made == p.kept || !Swapped(scene.code, call, p.made, p.kept, 80)) continue;
            EyesCode e;
            e.history = block, e.kept = p.kept, e.keptDepth = p.keptDepth;
            found.push_back(e);
        }
        if (!counts) std::erase_if(found, [&](const EyesCode& e) { return e.history == block; });
    }
    if (found.size() != 1) {
        out.noHistory = std::to_string(found.size()) + " places in the scene look like the anti-aliasing pass";
        return;
    }
    out.history = found[0].history, out.kept = found[0].kept, out.keptDepth = found[0].keptDepth;
}

// Where `pattern` is in the code, with -1 for any byte.
std::vector<unsigned> Find(const Image& image, const std::vector<int>& pattern) {
    std::vector<unsigned> out;
    for (unsigned at = image.text.begin; image.text.Contains(at, pattern.size()); ++at) {
        std::size_t k = 0;
        while (k < pattern.size() && (pattern[k] < 0 || image.Read<std::uint8_t>(at + k) == pattern[k])) ++k;
        if (k == pattern.size()) out.push_back(at);
    }
    return out;
}

// The one function that calls `target`, or 0.
unsigned Caller(const Image& image, unsigned target) {
    const std::set<unsigned> all = image.Referencing(target);
    return all.size() == 1 ? *all.begin() : 0;
}

// The member that a function of exactly `mov eax, [rcx + x]; ret` or `movzx eax, byte [rcx + x]; ret` answers, or 0.
unsigned Answers(const Image& image, unsigned function, bool wide) {
    if (!image.text.Contains(function)) return 0;
    const Instruction read = image.Decode(function);
    const bool fits = wide ? read.h.opcode == 0x8b : read.h.opcode == 0x0f && read.h.opcode2 == 0xb6;
    if (!fits || read.Base() != static_cast<int>(kRcx) || read.Reg() != 0 || !image.text.Contains(read.next)) return 0;
    return image.Decode(read.next).h.opcode == 0xc3 && read.Disp() > 0 ? static_cast<unsigned>(read.Disp()) : 0;
}

// Where in the quality settings the one of that name is: the table has a name, what reads it and what writes it.
unsigned Setting(const Image& image, const std::string& name, bool wide) {
    const std::vector<unsigned> strings = image.Strings(name.c_str());
    Require(strings.size() == 1, "a quality setting is not named once");
    unsigned found = 0;
    for (unsigned at = (image.data.begin + 7) & ~7u; image.data.Contains(at, 24); at += 8) {
        if (image.Pointer(at) != strings[0]) continue;
        Require(!found, "a quality setting is in two tables");
        found = Answers(image, image.Pointer(at + 8), wide);
    }
    if (!found) throw Rejected("no quality setting " + name);
    return found;
}

// What loads the global that points at the quality settings, right before it compares the setting at `member` with something.
std::set<unsigned> Comparing(const Code& code, unsigned member) {
    std::set<unsigned> out;
    for (auto at = code.begin(); at != code.end() && std::next(at) != code.end(); ++at) {
        const Instruction& load = at->second;
        if (!Loads(load) || !load.Rip()) continue;
        auto next = std::next(at);
        for (int k = 0; k < 4 && next != code.end(); ++k, ++next) {
            const Instruction& i = next->second;
            const bool compares = i.h.opcode == 0x39 || i.h.opcode == 0x38 || ((i.h.opcode == 0x80 || i.h.opcode == 0x83) && i.h.modrm_reg == 7);
            if (compares && i.Base() == static_cast<int>(load.Reg()) && i.Disp() == static_cast<int>(member)) out.insert(static_cast<unsigned>(load.RipTarget()));
        }
    }
    return out;
}

// movss xmm, [r + member]; ...; ucomiss xmm, xmm; je; or eax, 1
unsigned Vignette(const Code& code) {
    unsigned member = 0, found = 0;
    for (auto at = code.begin(); at != code.end(); ++at) {
        const Instruction& i = at->second;
        if (i.h.opcode == 0x0f && i.h.opcode2 == 0x10 && i.h.p_rep == 0xf3 && i.Base() >= 0 && i.Disp() > 0x400) member = static_cast<unsigned>(i.Disp());
        if (i.h.opcode != 0x83 || i.h.modrm_mod != 3 || i.h.modrm_reg != 1 || i.Immediate() != 1 || at == code.begin()) continue;
        const auto jump = std::prev(at);
        if (jump->second.h.opcode != 0x74 || jump == code.begin()) continue;
        const Instruction& compare = std::prev(jump)->second;
        if (compare.h.opcode != 0x0f || compare.h.opcode2 != 0x2e) continue;
        Require(!found, "two things look like the vignette");
        found = member;
    }
    Require(found != 0, "nothing looks like the vignette");
    return found;
}

// What a function that this code calls with the global `of` answers, where 2 of it is enough for something.
unsigned FromTwo(const Image& image, const Code& code, unsigned of) {
    const auto given = [&](auto call) {
        for (int back = 0; back < 4 && call != code.begin(); ++back) {
            const Instruction& i = (--call)->second;
            if (i.Call()) return false;
            if (Loads(i) && i.Reg() == kRcx) return i.Rip() && static_cast<unsigned>(i.RipTarget()) == of;
        }
        return false;
    };
    std::set<unsigned> found;
    for (auto at = code.begin(); at != code.end() && std::next(at) != code.end(); ++at) {
        const Instruction& next = std::next(at)->second;
        if (!at->second.Call() || next.h.opcode != 0x83 || next.h.modrm_mod != 3 || next.h.modrm_reg != 7 || next.Rm() != 0 || next.Immediate() != 2 || !given(at)) continue;
        if (const unsigned member = Answers(image, static_cast<unsigned>(at->second.Target()), true)) found.insert(member);
    }
    Require(found.size() == 1, "how much the picture is worked on was not found");
    return *found.begin();
}

}  // namespace

bool FindEffectsCode(ImageView view, const EyesCode& eyes, EffectsCode& out, std::string& reason) {
    try {
        const Image image(view);
        EffectsCode found;
        found.motionBlur = Setting(image, "VideoQuality.MotionBlurQuality", true);
        found.depthOfField = Setting(image, "VideoQuality.UseDOF", false);
        found.filmGrain = Setting(image, "VideoQuality.UseFilmGrain", false);
        const Function& scene = image.Code(eyes.scene);
        const std::set<unsigned> held = Comparing(scene.code, found.motionBlur);
        Require(held.size() == 1, "where the game has its quality settings was not found");
        found.quality = *held.begin();
        std::set<unsigned> callees, compose;
        for (const auto& [at, i] : scene.code)
            if (i.Call() && image.text.Contains(i.Target()) && image.Root(static_cast<unsigned>(i.Target())) == static_cast<unsigned>(i.Target()))
                callees.insert(static_cast<unsigned>(i.Target()));
        for (const unsigned callee : callees)
            if (Comparing(image.Code(callee).code, found.filmGrain).contains(found.quality)) compose.insert(callee);
        Require(compose.size() == 1, "what puts the picture together was not found");
        const Code& code = image.Code(*compose.begin()).code;
        found.vignette = Vignette(code);
        found.post = FromTwo(image, code, found.quality);
        out = found;
        return true;
    } catch (const Rejected& e) {
        reason = e.what();
        return false;
    }
}

unsigned FindHudCamera(ImageView view, std::string& reason) {
    try {
        const Image image(view);
        std::vector<Vtable> tables = Vtables(image, ".?AVui3D_CAMERA_MR@@");
        std::erase_if(tables, [](const Vtable& v) { return v.offset != 0; });
        Require(tables.size() == 1, "the HUD's camera is not one class");
        constexpr unsigned kRenew = 1;
        const unsigned renew = image.Pointer(tables[0].at + 8 * kRenew);
        Require(image.Root(renew) == renew && renew, "the HUD's camera has no way to get the game's");
        std::set<unsigned> asked;
        for (const auto& [at, i] : image.Code(renew).code)
            if (i.Call()) asked.insert(static_cast<unsigned>(i.Target()));
        Require(asked.size() == 1, "the HUD's camera asks for more than the game's");
        Require(Caller(image, *asked.begin()) == renew, "the HUD's camera is not the only one that asks for the game's that way");
        return *asked.begin();
    } catch (const Rejected& e) {
        reason = e.what();
        return 0;
    }
}

bool FindSizeCode(ImageView view, SizeCode& out, std::string& reason) {
    try {
        const Image image(view);
        SizeCode found;
        std::map<unsigned, SizeCode> windows;  // the functions that could be sizing the window
        // mov dword [r + width], 1280; ...; mov dword [r + width + 4], 720
        for (const unsigned at : Find(image, {0xc7, -1, -1, 0x00, 0x05, 0x00, 0x00})) {
            const unsigned root = image.Root(at);
            if (!root) continue;
            const Code& code = image.Code(root).code;
            const auto first = code.find(at);
            if (first == code.end() || first->second.Base() < 0) continue;
            auto next = std::next(first);
            for (int k = 0; k < 4 && next != code.end(); ++k, ++next)
                if (next->second.h.opcode == 0xc7 && next->second.Base() >= 0 && next->second.Immediate() == 720 && next->second.Disp() == first->second.Disp() + 4) {
                    // It reads the mode first of all: mov r, [settings]; ...; cmp dword [r + mode], 0
                    for (auto a = code.begin(); a != code.end() && a != first; ++a) {
                        const Instruction& i = a->second;
                        if (i.h.opcode != 0x83 || i.h.modrm_reg != 7 || i.Immediate() != 0 || i.Base() < 0) continue;
                        for (auto b = a; b != code.begin();) {
                            --b;
                            if (!Loads(b->second) || static_cast<int>(b->second.Reg()) != i.Base()) continue;
                            if (b->second.Rip()) {
                                SizeCode w;
                                w.settings = static_cast<unsigned>(b->second.RipTarget());
                                w.mode = static_cast<unsigned>(i.Disp());
                                w.width = static_cast<unsigned>(first->second.Disp());
                                const SizeCode& other = windows.try_emplace(root, w).first->second;
                                Require(other.settings == w.settings && other.mode == w.mode && other.width == w.width, "what sizes the window has two sizes in it");
                            }
                            break;
                        }
                        break;
                    }
                }
        }
        // xor ecx, ecx; call [a]; (nop); xor r8d, r8d; xor edx, edx; mov rcx, [renderer]; call [b]
        std::vector<unsigned> remakes;
        int sizing = 0;
        for (const unsigned at : Find(image, {0x33, 0xc9, 0xff, 0x15, -1, -1, -1, -1, 0x45, 0x33, 0xc0, 0x33, 0xd2, 0x48, 0x8b, 0x0d, -1, -1, -1, -1, 0xff, 0x15})) {
            const unsigned root = image.Root(at);
            if (!root) continue;
            const Code& code = image.Code(root).code;
            const auto window = std::ranges::find_if(code, [&](const auto& c) { return c.second.Call() && windows.contains(static_cast<unsigned>(c.second.Target())); });
            if (window == code.end()) remakes.push_back(root);
            else ++sizing, found = windows.at(static_cast<unsigned>(window->second.Target()));
        }
        if (sizing != 1 || remakes.size() != 1) {
            reason = "what makes the game's pictures anew was not found (" + std::to_string(sizing) + ", " + std::to_string(remakes.size()) + ")";
            return false;
        }
        found.remake = remakes[0];
        found.apply = Caller(image, found.remake);
        if (!found.apply) {
            reason = "what takes new video settings up was not found";
            return false;
        }
        out = found;
        return true;
    } catch (const Rejected& e) {
        reason = e.what();
        return false;
    }
}

bool FindEyesCode(ImageView view, EyesCode& out, std::string& reason) {
    try {
        const Image image(view);
        const std::set<unsigned> blur = image.Named("PrintGUIBlur"), adapt = image.Named("LuminanceDownsample4XAndAdapt");
        std::vector<unsigned> both;
        std::ranges::set_intersection(blur, adapt, std::back_inserter(both));
        // The list of all shaders names each one twice, and what draws with it once.
        const unsigned name = image.Strings("PrintGUIBlur").front();
        std::erase_if(both, [&](unsigned root) {
            return std::ranges::count_if(image.Code(root).code, [&](const auto& c) { return c.second.Rip() && c.second.RipTarget() == name; }) != 1;
        });
        if (both.size() != 1) {
            reason = std::to_string(both.size()) + " functions look like the one that draws the world";
            return false;
        }
        EyesCode found;
        found.scene = both[0];
        const Function& scene = image.Code(found.scene);
        if (!scene.complete) {
            reason = "the function that draws the world could not be read";
            return false;
        }
        FindHistory(image, scene, found);
        out = found;
        return true;
    } catch (const Rejected& e) {
        reason = e.what();
        return false;
    }
}

}  // namespace uht::saber::combine
