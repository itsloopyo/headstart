// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#include "discovery.h"
#include "camera_contract.h"
#include "x64/object_flow.h"

#include <tuple>

namespace uht::saber::gs {

using namespace x64;

namespace {

template<class T> T Unique(const std::set<T>& values, const char* reason) {
    Require(values.size() == 1, reason); return *values.begin();
}
bool Object(Provenance v, std::int64_t offset = 0) { return v.kind == Origin::Object && v.value == offset; }
bool Calls(const Image& image, unsigned root, unsigned target) {
    for (const auto& [at, i] : image.Code(root).code)
        if ((i.Call() || i.Jump()) && i.Target() == target) return true;
    return false;
}
// The vtables `root` stores into the object it is handed.
std::set<unsigned> StoredVtables(const Image& image, unsigned root) {
    const auto flow = ObjectFlow(image, root);
    std::set<unsigned> result;
    for (const auto& [at, i] : image.Code(root).code) {
        const auto& regs = flow.at(at);
        if (i.h.opcode != 0x89 || i.Width() != 8 || i.h.modrm_mod == 3 ||
            !Object(OperandAddress(i, regs))) continue;
        const auto source = regs[i.Reg()];
        if (source.kind != Origin::Address || !image.rdata.Contains(source.value, 8 * 3) || source.value % 8) continue;
        const auto table = static_cast<unsigned>(source.value);
        bool valid = true;
        for (unsigned n = 0; n < 3; ++n) valid &= image.text.Contains(image.Pointer(table + n * 8));
        if (valid) result.insert(table);
    }
    return result;
}
bool HasMethod(const Image& image, unsigned table, unsigned method) {
    for (unsigned n = 0; n < 256 && image.rdata.Contains(table + n * 8, 8); ++n) {
        const auto target = image.Pointer(table + n * 8);
        if (!image.text.Contains(target)) return false;
        if (target == method) return true;
    }
    return false;
}
std::set<std::pair<unsigned, unsigned>> Owners(const Image& image, unsigned method) {
    std::set<unsigned> roots;
    for (auto slot : image.Pointers(method)) {
        const auto lower = slot > 2048 ? std::max(image.rdata.begin, slot - 2048) : image.rdata.begin;
        const auto refs = image.ReferencingRange({lower, slot + 8});
        roots.insert(refs.begin(), refs.end());
    }
    std::set<std::pair<unsigned, unsigned>> result;
    for (auto root : roots) {
        if (!image.Code(root).complete) continue;
        for (auto table : StoredVtables(image, root)) if (HasMethod(image, table, method)) result.emplace(root, table);
    }
    return result;
}
unsigned AllocationSize(const Image& image, unsigned caller, unsigned constructor) {
    const auto flow = ObjectFlow(image, caller);
    std::set<unsigned> sizes;
    for (const auto& [at, i] : image.Code(caller).code) {
        const auto receiver = flow.at(at)[1];
        if (!i.Call() || i.Target() != constructor || receiver.kind != Origin::Result) continue;
        std::vector<Instruction> earlier;
        for (const auto& [pos, previous] : image.Code(caller).code)
            if (pos < at && at - pos <= 64 && previous.Call()) earlier.push_back(previous);
        if (earlier.empty() || earlier.back().Target() != receiver.value) continue;
        const auto size = flow.at(earlier.back().at)[1];
        if (size.kind == Origin::Constant && size.value >= 64 && size.value <= 0x100000)
            sizes.insert(static_cast<unsigned>(size.value));
    }
    return Unique(sizes, "missing or ambiguous object allocation size");
}
bool HasStore(const Image& image, unsigned root, unsigned field, unsigned width) {
    const auto flow = ObjectFlow(image, root);
    for (const auto& [at, i] : image.Code(root).code) {
        if (i.h.modrm_mod == 3 || !Object(OperandAddress(i, flow.at(at)), field)) continue;
        if ((i.h.opcode == 0x89 || i.h.opcode == 0xc7) && i.Width() == width) return true;
        if (i.h.opcode == 0x0f && i.h.opcode2 == 0x11 && i.h.p_rep == 0xf3 && width == 4) return true;
    }
    return false;
}
void RequireField(unsigned field, unsigned width, unsigned size) {
    Require(field >= 8 && field % width == 0 && size >= width && field <= size - width,
        "field width, alignment or containing object bound failed");
}

// Camera::SetTransform and the reciprocal pair of FOV setters, each the one
// function whose code keeps its contract.
struct Setters {
    unsigned transform = 0;
    TransformContract contract;
    unsigned horizontal = 0, vertical = 0;
    FovContract fov;  // the horizontal setter's
};

Setters FindSetters(const Image& image) {
    std::map<unsigned, TransformContract> transforms;
    std::map<unsigned, FovContract> fovs;
    for (const auto& [root, ranges] : image.Functions()) {
        unsigned size = 0; for (auto r : ranges) size += r.end - r.begin;
        if (size > 512) continue;
        TransformContract transform; FovContract fov;
        if (InspectTransform(image, root, transform)) transforms.emplace(root, transform);
        if (InspectFov(image, root, fov)) fovs.emplace(root, fov);
    }
    Require(transforms.size() == 1, "missing or ambiguous camera transform ABI");
    Setters found;
    found.transform = transforms.begin()->first;
    found.contract = transforms.begin()->second;
    std::set<std::pair<unsigned, unsigned>> pairs;
    for (const auto& [h, horizontal] : fovs) for (const auto& [v, vertical] : fovs) {
        if (horizontal.horizontal && !vertical.horizontal && horizontal.input == vertical.output &&
            horizontal.output == vertical.input && horizontal.aspect == vertical.aspect &&
            horizontal.update == vertical.update && horizontal.tangent == vertical.tangent &&
            horizontal.arctangent == vertical.arctangent) pairs.emplace(h, v);
    }
    std::tie(found.horizontal, found.vertical) = Unique(pairs, "missing or ambiguous reciprocal FOV setters");
    found.fov = fovs.at(found.horizontal);
    return found;
}

// The camera system's per-frame function: the one caller with exactly two
// calls into SetTransform, both on the camera one member of its object holds.
struct Presenter {
    unsigned function = 0;
    unsigned cameraMember = 0;
    std::vector<unsigned> returns;
};

Presenter FindPresenter(const Image& image, unsigned transform) {
    std::set<std::pair<unsigned, unsigned>> presenters;
    std::map<unsigned, std::vector<unsigned>> returns;
    for (auto root : image.Referencing(transform)) {
        if (!image.Code(root).complete) continue;
        const auto flow = ObjectFlow(image, root);
        std::set<unsigned> members;
        std::vector<unsigned> sites;
        bool valid = true;
        for (const auto& [at, i] : image.Code(root).code) if (i.Call() && i.Target() == transform) {
            const auto receiver = flow.at(at)[1];
            if (receiver.kind != Origin::Member || receiver.width != 8 || receiver.value < 8 || receiver.value % 8) { valid = false; break; }
            members.insert(static_cast<unsigned>(receiver.value)); sites.push_back(i.next);
        }
        if (valid && sites.size() == 2 && members.size() == 1) {
            presenters.emplace(root, *members.begin()); returns.emplace(root, std::move(sites));
        }
    }
    Presenter found;
    std::tie(found.function, found.cameraMember) = Unique(presenters, "missing or ambiguous presentation callers");
    found.returns = std::move(returns.at(found.function));
    return found;
}

// The method that calls both FOV setters, each on the presenter's camera member.
unsigned FindFovMethod(const Image& image, const Setters& setters, unsigned cameraMember) {
    std::set<unsigned> fovMethods;
    for (auto root : image.Referencing(setters.horizontal)) {
        if (!image.Code(root).complete || !Calls(image, root, setters.vertical)) continue;
        const auto flow = ObjectFlow(image, root);
        bool valid = true; unsigned count = 0;
        for (const auto& [at, i] : image.Code(root).code)
            if (i.Call() && (i.Target() == setters.horizontal || i.Target() == setters.vertical)) {
                const auto receiver = flow.at(at)[1];
                valid &= receiver.kind == Origin::Member && receiver.width == 8 && receiver.value == cameraMember;
                ++count;
            }
        if (valid && count == 2) fovMethods.insert(root);
    }
    return Unique(fovMethods, "FOV setters do not share the presentation camera owner");
}

// The camera component: the one constructor and vtable whose vtable holds the
// presenter, the FOV method and a setter the FOV diagnostic names, and whose
// constructor stores what the camera's own constructor returns into the camera
// member.
struct CameraOwner {
    unsigned constructor = 0;
    unsigned table = 0;
    unsigned cameraConstructor = 0;
};

CameraOwner FindCameraOwner(const Image& image, const Setters& setters, const Presenter& presenter, unsigned fovMethod) {
    const FovContract& fov = setters.fov;
    const auto namedSetters = image.Named("Invalid fov passed to camera: %.4f");
    std::set<std::pair<unsigned, unsigned>> constructors;
    std::map<unsigned, unsigned> cameraConstructors;
    for (const auto& [root, table] : Owners(image, presenter.function)) {
        if (!HasMethod(image, table, fovMethod)) continue;
        bool named = false;
        for (auto setter : namedSetters) named |= HasMethod(image, table, setter);
        if (!named) continue;
        const auto flow = ObjectFlow(image, root);
        for (const auto& [at, i] : image.Code(root).code) {
            if (i.h.opcode != 0x89 || i.Width() != 8 || i.h.modrm_mod == 3 ||
                !Object(OperandAddress(i, flow.at(at)), presenter.cameraMember)) continue;
            const auto source = flow.at(at)[i.Reg()];
            if (source.kind != Origin::Result || !image.text.Contains(source.value)) continue;
            const auto child = static_cast<unsigned>(source.value);
            if (!Calls(image, child, fov.update) || !Calls(image, child, setters.contract.update) ||
                !Calls(image, child, setters.contract.initialize) ||
                !HasStore(image, child, fov.input, 4) || !HasStore(image, child, fov.output, 4) ||
                !HasStore(image, child, fov.aspect, 4)) continue;
            constructors.emplace(root, table); cameraConstructors[root] = child;
        }
    }
    CameraOwner found;
    std::tie(found.constructor, found.table) = Unique(constructors, "camera allocation/vtable/FOV ownership did not converge");
    found.cameraConstructor = cameraConstructors.at(found.constructor);
    return found;
}

void FindCamera(const Image& image, DiscoveryResult& out) {
    const Setters setters = FindSetters(image);
    const Presenter presenter = FindPresenter(image, setters.transform);
    const unsigned fovMethod = FindFovMethod(image, setters, presenter.cameraMember);
    const CameraOwner owner = FindCameraOwner(image, setters, presenter, fovMethod);
    const FovContract& fov = setters.fov;
    out.camera_size = AllocationSize(image, owner.constructor, owner.cameraConstructor);
    out.camera_aspect = fov.aspect;
    out.camera_set_fov = setters.horizontal;
    RequireField(fov.input, 4, out.camera_size);
    RequireField(fov.output, 4, out.camera_size);
    RequireField(fov.aspect, 4, out.camera_size);
    out.camera_component_vtable = owner.table;
    out.camera_component_member = presenter.cameraMember;
    out.offsets.camera_set_transform_rva = setters.transform;
    out.offsets.camera_system_return_a_rva = presenter.returns[0];
    out.offsets.camera_system_return_b_rva = presenter.returns[1];
    out.offsets.camera_horizontal_fov = fov.input;
    out.offsets.camera_vertical_fov = fov.output;
}

void FindLoadingScreen(const Image& image, DiscoveryResult& out) {
    const auto destructor = Unique(image.Named("UI Loading Screen destructor was called without calling Terminate method first!"),
        "loading-screen destructor identity is ambiguous");
    const auto categories = image.Named("ui/system/loading_screen");
    Require(categories.count(destructor) != 0, "loading-screen diagnostic owner mismatch");
    const auto flow = ObjectFlow(image, destructor);
    std::set<unsigned> globals;
    for (const auto& [at, i] : image.Code(destructor).code) {
        if (i.h.opcode == 0x39 && i.Width() == 8 && i.Rip() && image.data.Contains(i.RipTarget(), 8) &&
            flow.at(at)[i.Reg()].kind == Origin::Object) globals.insert(static_cast<unsigned>(i.RipTarget()));
    }
    const auto global = Unique(globals, "loading-screen ownership comparison is missing or ambiguous");
    Require(global % 8 == 0, "unaligned loading-screen global");
    std::set<unsigned> install, clear;
    for (auto root : image.Referencing(global)) {
        if (!image.Code(root).complete) continue;
        const auto state = ObjectFlow(image, root);
        for (const auto& [at, i] : image.Code(root).code) {
            if (!i.Rip() || i.RipTarget() != global || i.Width() != 8) continue;
            if (i.h.opcode == 0x89 && Object(state.at(at)[i.Reg()])) install.insert(root);
            if (i.h.opcode == 0xc7 && i.Immediate() == 0) clear.insert(root);
        }
    }
    Unique(install, "loading-screen singleton installer is missing or ambiguous");
    Require(Calls(image, destructor, Unique(clear, "loading-screen singleton clear is missing or ambiguous")),
        "loading-screen destructor does not clear the owned singleton");
    std::set<unsigned> callbacks;
    for (auto root : image.Named("UiLoadingScreen")) {
        for (const auto& [at, i] : image.Code(root).code) {
            if (i.h.opcode != 0x8d || !i.Rip() || !image.text.Contains(i.RipTarget())) continue;
            const auto callback = static_cast<unsigned>(i.RipTarget());
            if (image.Root(callback) != callback || !image.Code(callback).complete) continue;
            for (const auto& [pos, ins] : image.Code(callback).code)
                if (ins.h.opcode == 0x8b && ins.Width() == 8 && ins.Rip() && ins.RipTarget() == global)
                    callbacks.insert(callback);
        }
    }
    Require(callbacks.size() == 2, "named loading-screen callbacks disagree with singleton ownership");
    out.offsets.loading_screen_global_rva = global;
}

}

bool DiscoverRuntime(ImageView view, DiscoveryResult& result) {
    result = {};
    try {
        Image image(view);
        DiscoveryResult resolved;
        FindCamera(image, resolved);
        FindLoadingScreen(image, resolved);
        result = std::move(resolved);
        return true;
    } catch (const Rejected& error) {
        result.error = error.what();
        return false;
    }
}

}
