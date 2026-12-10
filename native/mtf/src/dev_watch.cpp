// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_watch.h"

#include <Windows.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#ifndef _WIN64
#include "draw_view.h"
#endif
#include "props.h"
#include "state.h"

namespace uht::mtf::dev {
namespace {

namespace log = ::cameraunlock::logging;

struct Watch {
    std::wstring file;
    std::wstring pokeFile;
    std::wstring drawViewOff;
    const image::Image* img = nullptr;
    const dti::Registry* reg = nullptr;
};
Watch* g_watch = nullptr;

// Every number field of `cls` and the classes above it.
std::map<std::string, props::Field> FieldsOf(const dti::Class& cls) {
    std::map<std::string, props::Field> out;
    for (const dti::Class* c = &cls; c; c = c->parent && c->parent != c->dti ? g_watch->reg->At(c->parent) : nullptr)
        for (std::uintptr_t vt : c->vtables) {
            const dti::PropertySchema& schema = g_watch->reg->Properties();
            std::uintptr_t fn = 0;
            if (!g_watch->img->Ptr(dti::Slot(vt, schema.slot), fn)) continue;
            for (const auto& [name, f] : props::Read(*g_watch->img, fn, schema))
                if (!(f.code & ~props::kTypeCode) && f.type != props::Type::Other && f.type != props::Type::Rect && f.type != props::Type::Vector3)
                    out.emplace(name, f);
        }
    return out;
}

// Writes `value` into the field as its type stores it; false when the memory is not writable.
bool Poke(std::uintptr_t object, const props::Field& f, double value) {
    __try {
        void* at = reinterpret_cast<void*>(object + f.offset);
        using props::Type;
        switch (f.type) {
            case Type::Bool: case Type::U8: case Type::S8: CU_SEH_STORE(static_cast<std::uint8_t*>(at), static_cast<std::uint8_t>(value)); break;
            case Type::U16: case Type::S16: CU_SEH_STORE(static_cast<std::uint16_t*>(at), static_cast<std::uint16_t>(value)); break;
            case Type::F32: CU_SEH_STORE(static_cast<float*>(at), static_cast<float>(value)); break;
            case Type::U32: case Type::S32: CU_SEH_STORE(static_cast<std::int32_t*>(at), static_cast<std::int32_t>(value)); break;
            default: return false;
        }
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

DWORD WINAPI Loop(void*) {
    state::Singletons singletons(*g_watch->img, *g_watch->reg);
    std::map<std::string, std::map<std::string, props::Field>> fields;
    std::map<std::string, double> last;
    std::map<std::string, std::uintptr_t> lastObject;
    for (;;) {
        Sleep(250);
#ifndef _WIN64
        // drawview.off beside the DLL: the renderer gets the game's own view while it is there.
        draw_view::DevHold(GetFileAttributesW(g_watch->drawViewOff.c_str()) != INVALID_FILE_ATTRIBUTES);
#endif
        // poke.txt: "<class>.<field>=<number>" a line, written every tick (a rig's switch, such as
        // sApp.mBackgroundMove=1 so the game keeps drawing in the background).
        if (std::ifstream pk(g_watch->pokeFile); pk) {
            for (std::string line; std::getline(pk, line);) {
                const auto dot = line.find('.'), eq = line.find('=');
                if (dot == std::string::npos || eq == std::string::npos || eq < dot) continue;
                const std::string cn = line.substr(0, dot), fn = line.substr(dot + 1, eq - dot - 1);
                const dti::Class* cls = g_watch->reg->Named(cn);
                if (!cls) continue;
                if (!fields.count("poke:" + cn)) fields["poke:" + cn] = FieldsOf(*cls);
                const auto& fs = fields["poke:" + cn];
                const auto it = fs.find(fn);
                const std::uintptr_t object = singletons.Of(*cls);
                if (it == fs.end() || !object) continue;
                const double value = std::atof(line.c_str() + eq + 1);
                const bool ok = Poke(object, it->second, value);
                if (!lastObject.count("poke:" + line)) {
                    lastObject["poke:" + line] = 1;
                    log::Line("watch: poke %s %s", line.c_str(), ok ? "written" : "NOT written");
                }
            }
        }
        std::ifstream in(g_watch->file);
        if (!in) continue;
        std::vector<std::string> names;
        for (std::string line; std::getline(in, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) names.push_back(line);
        }
        for (const std::string& name : names) {
            const dti::Class* cls = g_watch->reg->Named(name);
            if (!cls) {
                if (!fields.count(name)) log::Line("watch: no class %s", name.c_str());
                fields[name];
                continue;
            }
            if (!fields.count(name)) {
                fields[name] = FieldsOf(*cls);
                log::Line("watch: %s has %zu number fields", name.c_str(), fields[name].size());
            }
            const std::uintptr_t object = singletons.Of(*cls);
            if (object != lastObject[name]) {
                lastObject[name] = object;
                log::Line("watch: %s's object %p (static pointer at %s)", name.c_str(), reinterpret_cast<void*>(object),
                          g_watch->img->Name(singletons.SlotOf(*cls)).c_str());
            }
            if (!object) continue;
            for (const auto& [field, f] : fields[name]) {
                const auto v = state::ReadField(object, f);
                if (!v) continue;
                const std::string key = name + "." + field;
                const auto it = last.find(key);
                // A NaN that stays NaN is no change.
                if (it == last.end() || (it->second != *v && !(std::isnan(it->second) && std::isnan(*v)))) {
                    if (it != last.end()) log::Line("watch: %s %g -> %g", key.c_str(), it->second, *v);
                    else log::Line("watch: %s = %g (+0x%X type 0x%X)", key.c_str(), *v, f.offset, f.code);
                    last[key] = *v;
                }
            }
        }
    }
}

}  // namespace

void WriteClasses(const std::wstring& dir, const image::Image& img, const dti::Registry& reg) {
    std::ofstream out(dir + L"\\registry.txt");
    if (!out) throw std::runtime_error("dev: cannot write registry.txt");
    for (const auto& [d, c] : reg.All()) {
        const dti::Class* parent = reg.At(c.parent);
        out << img.Name(d) << ' ' << c.name << " parent=" << (parent ? parent->name : std::string("-")) << " size=0x" << std::hex << c.size;
        for (std::uintptr_t vt : c.vtables) out << " vt=" << img.Name(vt);
        if (!c.vtables.empty())
            for (int i = 0; i < 12; ++i) {
                std::uintptr_t f = 0;
                out << ' ' << (img.Ptr(dti::Slot(c.vtables[0], i), f) ? img.Name(f) : std::string("?"));
            }
        out << std::dec << '\n';
    }
    log::Line("dev: %zu classes written to registry.txt", reg.Count());
}

void StartWatch(const std::wstring& dir, const image::Image& img, const dti::Registry& reg) {
    g_watch = new Watch{dir + L"\\watch.txt", dir + L"\\poke.txt", dir + L"\\drawview.off", &img, &reg};
    if (HANDLE t = CreateThread(nullptr, 0, Loop, nullptr, 0, nullptr)) CloseHandle(t);
}

}  // namespace uht::mtf::dev
