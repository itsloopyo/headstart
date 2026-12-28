// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "engine.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "eye_device.h"

namespace uht::prism3d {
namespace {

using cameraunlock::memory::Memory;
using cameraunlock::memory::ModuleMap;

// Bytes in hex, `?` for any one, and what is read out of them: `d` four bytes, `r` four that name an address from their own
// end, `b` one. Each is one of the values answered, in order.
struct Shape {
    std::vector<int> bytes;  // -1 for any
    struct Value {
        std::size_t at;
        char kind;
    };
    std::vector<Value> values;
};

Shape Parse(std::string_view text) {
    Shape shape;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == ' ') continue;
        if (c == '?') {
            shape.bytes.push_back(-1);
        } else if (c == 'd' || c == 'r' || c == 'b') {
            shape.values.push_back({shape.bytes.size(), c});
            shape.bytes.insert(shape.bytes.end(), c == 'b' ? 1 : 4, -1);
        } else {
            shape.bytes.push_back(std::stoi(std::string(text.substr(i, 2)), nullptr, 16));
            ++i;
        }
    }
    return shape;
}

class Finder {
public:
    Finder(const Memory& memory, const ModuleMap& module) : memory_(memory), module_(module) {
        for (const auto& range : module.code) {
            Code code{range.begin, std::vector<std::uint8_t>(range.end - range.begin)};
            if (!memory.Read(range.begin, code.bytes.data(), code.bytes.size())) throw std::runtime_error("the game's code cannot be read");
            code_.push_back(std::move(code));
        }
    }

    // The values of `text`, which has to be there, and to say the same wherever it is. The first is where it is, when it is
    // there once.
    std::vector<std::uintptr_t> Only(const char* what, std::string_view text) const {
        const Shape shape = Parse(text);
        std::vector<std::uintptr_t> found;
        for (const Code& code : code_) {
            const auto first = static_cast<std::uint8_t>(shape.bytes.front());
            const std::uint8_t* const begin = code.bytes.data();
            const std::uint8_t* const end = begin + code.bytes.size();
            for (const std::uint8_t* at = begin; static_cast<std::size_t>(end - at) >= shape.bytes.size(); ++at) {
                at = static_cast<const std::uint8_t*>(std::memchr(at, first, static_cast<std::size_t>(end - at) - shape.bytes.size() + 1));
                if (!at) break;
                if (!Fits(shape, at)) continue;
                std::vector<std::uintptr_t> values = Values(shape, at, code.at + static_cast<std::uintptr_t>(at - begin));
                if (found.empty()) {
                    found = std::move(values);
                } else {
                    found[0] = 0;
                    if (!std::equal(found.begin() + 1, found.end(), values.begin() + 1)) throw std::runtime_error(std::string(what) + " is there in two ways");
                }
            }
        }
        if (found.empty()) throw std::runtime_error(std::string(what) + " was not found");
        return found;
    }

    void Global(const char* what, std::uintptr_t at) const {
        if (!std::ranges::any_of(module_.writable, [&](const auto& range) { return range.Contains(at, sizeof(std::uintptr_t)); }))
            throw std::runtime_error(std::string(what) + " is not in the game's data");
    }

    void Function(const char* what, std::uintptr_t at) const {
        if (!module_.InCode(at)) throw std::runtime_error(std::string(what) + " is not in the game's code");
    }

    std::size_t Functions(std::uintptr_t table) const {
        std::size_t count = 0;
        while (module_.InCode(memory_.Ptr(table + count * sizeof(std::uintptr_t)))) ++count;
        return count;
    }

private:
    struct Code {
        std::uintptr_t at;
        std::vector<std::uint8_t> bytes;
    };

    static bool Fits(const Shape& shape, const std::uint8_t* at) {
        for (std::size_t i = 0; i < shape.bytes.size(); ++i)
            if (shape.bytes[i] >= 0 && shape.bytes[i] != at[i]) return false;
        return true;
    }

    static std::vector<std::uintptr_t> Values(const Shape& shape, const std::uint8_t* at, std::uintptr_t address) {
        std::vector<std::uintptr_t> values{address};
        for (const auto& value : shape.values) {
            if (value.kind == 'b') {
                values.push_back(at[value.at]);
                continue;
            }
            std::int32_t read;
            std::memcpy(&read, at + value.at, sizeof(read));
            values.push_back(value.kind == 'd' ? static_cast<std::uint32_t>(read)
                                               : address + value.at + sizeof(read) + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(read)));
        }
        return values;
    }

    const Memory& memory_;
    const ModuleMap& module_;
    std::vector<Code> code_;
};

void Same(const char* what, std::uintptr_t a, std::uintptr_t b) {
    if (a != b) throw std::runtime_error(std::string(what) + " is there in two ways");
}

}  // namespace

Engine FindEngine(const Memory& memory, const ModuleMap& module) {
    const Finder find(memory, module);
    Engine e;
    const auto offset = [](std::uintptr_t value) { return static_cast<std::uint32_t>(value); };

    // The setting that has the menus drawn for each eye too, told to the game.
    const auto menus = find.Only("the game", "85 C0 48 8B 05 r 0F 95 C1 38 88 d 74 ? 88 88 d C6 80 ? ? ? ? 01");
    Same("the game", menus[2], menus[3]);
    e.game = menus[1], e.menus = offset(menus[2]);
    find.Global("the game", e.game);

    const auto old = find.Only("the game's word that the part is old",
                               "80 B9 d 00 48 8B F9 C6 81 d 00 75 09 80 B9 ? ? ? ? 00 74 15");
    e.driving = offset(old[1]), e.partIsOld = offset(old[2]);
    const auto world = find.Only("the game's world", "83 B9 d 00 77 ? 48 8B 81 d 48 85 C0 74 ? 48 8B 15");
    e.screens = offset(world[1]), e.world = offset(world[2]);
    const auto part = find.Only("the part of the picture the world is drawn on",
                                "0F 10 45 ? 0F 10 4D ? 0F 11 87 ? ? ? ? 0F 10 45 ? 0F 11 8F d 0F 10 4D ? 0F 11 87 ? ? ? ? 0F 10 45 ? 0F 11 8F ? ? ? ? 0F 10 4D");
    e.part = offset(part[1]);

    // Whether each eye is drawn by itself.
    const auto eyes = find.Only("the renderer", "48 8B 05 r 83 B8 d 01 75 04 B0 01 EB 02 32 C0");
    e.renderer = eyes[1], e.eyes = offset(eyes[2]);
    find.Global("the renderer", e.renderer);

    const auto resize = find.Only("the making of the game's pictures", "83 F9 01 75 ? 49 8B 04 24 49 8B CC 41 89 B4 24 d FF 50 b");
    e.resizeIn = offset(resize[1]), e.resizeSlot = offset(resize[2]);

    // The device lets go of its pictures.
    e.gameDevice = offset(find.Only("the game's headset", "48 8B 89 d 48 85 C9 74 ? 48 8B 01 FF 90 A8 00 00 00 48 8B 93 ? ? ? ?")[1]);

    // A new renderer is told of the device.
    const auto told = find.Only("the renderer's headset", "48 8B 1D r 48 8B CF E8 r 48 8B 87 d 48 89 9F d 48 85 C0 74 04 48 89 58 b");
    e.device = told[1], e.settle = told[2], e.context = offset(told[3]), e.rendererDevice = offset(told[4]), e.contextDevice = offset(told[5]);
    find.Global("the headset", e.device);
    find.Function("the wait for the drawing thread", e.settle);

    const auto current = find.Only("the game's cameras", "48 8B 3D r 8B 57 b 83 FA ? 74 ? 48 8B CF E8 r");
    e.cameras = current[1], e.current = offset(current[2]), e.cameraAt = current[3];
    find.Global("the game's cameras", e.cameras);
    find.Function("the game's cameras", e.cameraAt);
    // The world is drawn from one that is borrowed, where there is one.
    const auto drawn = find.Only("the camera that is drawn from", "4C 39 60 b 75 ? 8B 50 b 48 8B C8 E8 r EB ? 48 8B 48 b 48 8B 40 b 48 8B 44 C8 F8");
    Same("the camera that is drawn from", drawn[1], drawn[4]);
    Same("the camera that is drawn from", drawn[2], e.current);
    Same("the camera that is drawn from", drawn[3], e.cameraAt);
    e.borrowedCount = offset(drawn[1]), e.borrowed = offset(drawn[5]);
    const auto lookup = find.Only("a camera by its number", "4C 63 C2 4C 3B 41 b 72 ? 33 C0 48 83 C4 ? C3 48 83 C1 ?");
    e.count = offset(lookup[1]);

    // A camera takes its field of view from the device.
    const auto hold = find.Only("a camera's field of view",
                                "48 85 D2 74 ? 48 89 5C 24 08 57 48 83 EC 20 C6 81 d 01 48 8B F9 48 8B 02 48 8B CA 48 8B DA FF 90 C0 00 00 00 F3 0F 11 47 b "
                                "48 8B CB 48 8B 03 FF 90 C8 00 00 00 48 8B 5C 24 ? F3 0F 11 47 b");
    e.held = offset(hold[1]), e.across = offset(hold[2]), e.up = offset(hold[3]);
    const auto own = find.Only("a camera's own field of view", "F3 0F 10 5B b 0F 57 C9 0F 2F D9 76 07 F3 0F 11 5B b EB 05 F3 0F 10 5B b "
                                                               "F3 0F 10 43 b 0F 2F C1 76 07 F3 0F 11 43 b EB 05 F3 0F 10 43 b");
    Same("a camera's own field of view", own[1], e.across);
    Same("a camera's own field of view", own[2], own[3]);
    Same("a camera's own field of view", own[4], e.up);
    Same("a camera's own field of view", own[5], own[6]);
    e.ownAcross = offset(own[2]), e.ownUp = offset(own[5]);
    const auto give = find.Only("the giving of a camera's field of view", "45 33 C0 48 8B 15 r FF 90 d");
    Same("the headset", give[1], e.device);
    e.holdSlot = offset(give[2]);
    const auto let = find.Only("the taking of a camera's field of view", "EB ? 48 8B 89 ? ? ? ? 48 85 C9 74 ? 48 8B 01 FF 90 d 48 8B 8B ? ? ? ? 48 85 C9 74 ? 48 8B 01 FF 90 d");
    Same("the taking of a camera's field of view", let[1], let[2]);
    e.letSlot = offset(let[1]);

    e.wrapSlot = offset(find.Only("the engine's use of a picture of ours",
                                  "41 B9 03 02 00 00 88 44 24 ? 48 8B 06 0F 11 45 ? 48 C7 45 ? 01 00 00 00 4C 8B 11 48 89 44 24 20 41 FF 92 d")[1]);
    e.d3dSlot = offset(find.Only("the engine's Direct3D device", "78 33 9B 3B 48 8B 01 FF 90 d")[1]);
    e.assign = find.Only("the engine's hold of a picture", "48 89 5C 24 18 57 48 83 EC 20 0F B7 DA 48 8B F9 66 3B 11 0F 84")[0];
    if (!e.assign) throw std::runtime_error("the engine's hold of a picture is there in two ways");

    const auto panel = find.Only("the panel of the UI", "FF 50 38 83 F8 01 0F 94 C3 75 ? 48 8D 0D r EB ? 40 84 FF 74 ? 48 8D 0D ? ? ? ? E8 r");
    e.panel = panel[1], e.variable = panel[2];
    find.Global("the panel of the UI", e.panel);
    find.Function("the reading of a setting", e.variable);

    const auto shape = find.Only("the size of the UI", "8B 1D r 48 8D 0D ? ? ? ? 8B 3D r E8 ? ? ? ? 0F 57 C9");
    e.uiWidth = shape[1], e.uiHeight = shape[2];
    find.Global("the size of the UI", e.uiWidth);
    find.Global("the size of the UI", e.uiHeight);

    try {
        e.adviser = find.Only("the route adviser", "40 55 41 56 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 81 ? ? ? ? 4C 8B F1 48 85 C0 74 0E 8B 40 08 C1 E8 1F 84 C0 74 04 "
                                                    "32 C0 EB 02 B0 01 84 C0 0F 85 ? ? ? ? 48 8B 81 ? ? ? ? 48 8B 48 20")[0];
    } catch (const std::runtime_error&) {
        // It is laid out for a headset then, which is said when 3D or VR is first turned on.
    }

    // The one the engine has to try itself with. A device with more to do than it had would be called for what ours has not.
    const auto test = find.Only("the engine's own test headset", "B9 50 00 00 00 E8 ? ? ? ? 48 8D 0D r 48 8D 50 40 48 89 08 48 89 50 28");
    if (const std::size_t has = find.Functions(test[1]); has != kDeviceFunctions)
        throw std::runtime_error("the engine's headsets have " + std::to_string(has) + " functions, not " + std::to_string(kDeviceFunctions));
    return e;
}

}  // namespace uht::prism3d
