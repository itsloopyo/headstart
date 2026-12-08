// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <cstddef>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

#include "decima_math.h"

namespace uht::decima::found {
namespace {

std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "+0x%X", v);
    return b;
}

std::uint32_t Rel(const cameraunlock::memory::pe::Image& image, std::uint32_t operand) {
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(operand) + 4 + image.I32(operand));
}

// A vtable's slot as an RVA in the code, or throws.
std::uint32_t Slot(const cameraunlock::memory::pe::Image& image, std::uint32_t vtable, unsigned index, const char* what) {
    const std::optional<std::uint32_t> f = image.RvaOf(image.U64(vtable + index * 8));
    if (!f || !image.Text().Contains(*f)) throw std::runtime_error(std::string(what) + ": slot " + std::to_string(index) + " of its vtable is not code");
    return *f;
}

// The offset of the float field of `this` a getter only loads and returns, or throws.
std::uint32_t GetterOffset(const cameraunlock::memory::pe::Image& image, std::uint32_t f, const char* what) {
    static const cameraunlock::memory::pe::Pattern getter("C5 FA 10 81 ?? ?? ?? ?? C3");
    if (!getter.At(image.At(f))) throw std::runtime_error(std::string(what) + " is not a float getter of the shape read from Death Stranding");
    return image.U32(f + 4);
}

// The render copy's class, from its constructor to its vtable to the sync in
// slot 2, and the copy's fields from the sync's code.
Rep FindRep(const cameraunlock::memory::pe::Image& image, const rtti::Types& types, const rtti::Class& repClass, std::uint32_t entityTransform,
            std::uint32_t cameraFov) {
    Rep r;
    // The record's constructor: if (object) jump to the class's constructor with it.
    const std::uint32_t thunk = types.Constructor(repClass);
    static const cameraunlock::memory::pe::Pattern construct("48 85 D2 74 ?? 48 8B CA E9 ?? ?? ?? ??");
    if (!construct.At(image.At(thunk))) throw std::runtime_error("CameraEntityRep's record constructor is not a jump to its constructor");
    const std::uint32_t ctor = Rel(image, thunk + 9);
    // In the constructor, after the base's, the store of its vtable into the object.
    static const cameraunlock::memory::pe::Pattern store("48 8D 05 ?? ?? ?? ?? 48 89 03");
    const std::optional<std::uint32_t> at = cameraunlock::memory::pe::Find(image, ctor, 0x60, store);
    if (!at) throw std::runtime_error("CameraEntityRep's constructor stores no vtable where Death Stranding's does");
    r.vtable = Rel(image, *at + 3);
    const std::uint32_t getRtti = Slot(image, r.vtable, 0, "CameraEntityRep");
    if (rtti::RecordOfGetter(image.At(getRtti), getRtti) != repClass.rva)
        throw std::runtime_error("the vtable CameraEntityRep's constructor stores does not name CameraEntityRep in its first slot");
    r.sync = Slot(image, r.vtable, 2, "CameraEntityRep");

    // The sync opens by loading the copy's entity and its flags and adding
    // Entity::Orientation's offset to the entity.
    static const cameraunlock::memory::pe::Pattern head("48 89 5C 24 10 ?? ?? ?? ?? ?? 48 8B 99 ?? ?? ?? ?? ?? ?? ?? 8B 81 ?? ?? ?? ?? 48 81 C3 ?? ?? ?? ??");
    if (!head.At(image.At(r.sync))) throw std::runtime_error("CameraEntityRep's sync (" + Hex(r.sync) + ") does not open as Death Stranding's does");
    r.entity = image.U32(r.sync + 13);
    if (image.U32(r.sync + 29) != entityTransform)
        throw std::runtime_error("CameraEntityRep's sync reads the entity's transform at " + Hex(image.U32(r.sync + 29)) +
                                 ", not at Entity::Orientation " + Hex(entityTransform));
    constexpr std::uint32_t kSyncSpan = 0x140;
    // The copy of the transform's first 16 bytes, of the position, into the copy's.
    static const cameraunlock::memory::pe::Pattern copy("C5 F8 10 03 C5 F8 11 87 ?? ?? ?? ??");
    const std::optional<std::uint32_t> c = cameraunlock::memory::pe::Find(image, r.sync, kSyncSpan, copy);
    if (!c) throw std::runtime_error("CameraEntityRep's sync does not copy the entity's transform as Death Stranding's does");
    r.transform = image.U32(*c + 8);
    // Before it copies, the sync compares the copy's transform with the
    // entity's: three doubles one by one, then the floats in a loop that steps
    // four bytes at a time up to their count. The offsets and the count are
    // read off those compares. That is the layout the pose is written in, so
    // it has to be Transform's.
    static const cameraunlock::memory::pe::Pattern compare(
        "C5 FB 10 81 ?? ?? ?? ?? ?? ?? 2E 03 ?? ?? ?? ?? ?? ?? 10 81 ?? ?? ?? ?? ?? ?? 2E 43 ?? ?? ?? ?? ?? ?? ?? 10 81 ?? ?? ?? ?? ?? ?? 2E 43 ?? ?? "
        "?? ?? ?? ?? 8D 81 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 10 00 ?? ?? 2E 44 02 ?? ?? ?? ?? ?? ?? ?? ?? ?? 83 C0 04 ?? 83 F9 ??");
    const std::optional<std::uint32_t> cmp = cameraunlock::memory::pe::Find(image, r.sync, kSyncSpan, compare);
    constexpr std::uint32_t kDouble = sizeof(double), kColumns = static_cast<std::uint32_t>(offsetof(Transform, columns));
    constexpr std::uint32_t kFloats = sizeof(Transform::columns) / sizeof(float);
    if (!cmp || image.U32(*cmp + 4) != r.transform || image.U32(*cmp + 20) != r.transform + kDouble || *image.At(*cmp + 28) != kDouble ||
        image.U32(*cmp + 37) != r.transform + 2 * kDouble || *image.At(*cmp + 45) != 2 * kDouble || image.U32(*cmp + 53) != r.transform + kColumns ||
        *image.At(*cmp + 81) != kColumns || *image.At(*cmp + 96) != kFloats)
        throw std::runtime_error("CameraEntityRep's sync does not compare its transform with the entity's as three doubles and then nine floats where the "
                                 "backend writes them");
    // The view properties copied from the entity's block into the copy's: the
    // copy's block and the entity's block are both taken by address.
    static const cameraunlock::memory::pe::Pattern block("48 8D 8F ?? ?? ?? ?? 48 8B 9F ?? ?? ?? ?? 48 8B 01 48 8D 93 ?? ?? ?? ??");
    const std::optional<std::uint32_t> b = cameraunlock::memory::pe::Find(image, r.sync, kSyncSpan, block);
    if (!b || image.U32(*b + 10) != r.entity) throw std::runtime_error("CameraEntityRep's sync does not copy the camera's view properties as Death Stranding's does");
    const std::uint32_t repBlock = image.U32(*b + 3), entityBlock = image.U32(*b + 20);
    constexpr std::uint32_t kBlockSpan = 0x30;
    if (cameraFov < entityBlock || cameraFov >= entityBlock + kBlockSpan)
        throw std::runtime_error("CameraEntity::FOV " + Hex(cameraFov) + " is not in the view properties the sync copies from " + Hex(entityBlock));
    r.fov = repBlock + (cameraFov - entityBlock);
    // Slots 4 and 5 read the copy's FOV and the zoom just before it (CameraEntity's
    // frustum builder divides the FOV by the float before it).
    if (GetterOffset(image, Slot(image, r.vtable, 4, "CameraEntityRep"), "CameraEntityRep's slot 4") != r.fov)
        throw std::runtime_error("CameraEntityRep's slot 4 does not read the FOV the sync copies");
    r.zoom = GetterOffset(image, Slot(image, r.vtable, 5, "CameraEntityRep"), "CameraEntityRep's slot 5");
    if (r.zoom != r.fov - 4) throw std::runtime_error("CameraEntityRep's slot 5 does not read the zoom just before the FOV");

    // The per-frame update stamps the copy with the time stamp counter, makes a
    // call, then compares the copy's frame number with the frame's; once past
    // that it takes the address of the copy's transform.
    static const cameraunlock::memory::pe::Pattern update(
        "4C 8B DC 53 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
        "0F 31 48 C1 E2 20 48 0B C2 48 89 81 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 47 20 ?? ?? ?? 39 83 ?? ?? ?? ?? 0F 8D");
    const cameraunlock::memory::pe::Section& text = image.Text();
    const std::vector<std::uint32_t> updates = cameraunlock::memory::pe::FindAll(image, text.rva, text.size, update);
    if (updates.size() != 1)
        throw std::runtime_error("the render copies' per-frame update was found " + std::to_string(updates.size()) +
                                 " times, not once, by its opening, time stamp and frame compare");
    r.update = updates[0];
    r.frame = image.U32(r.update + 72);
    static const cameraunlock::memory::pe::Pattern takesTransform("48 8D B3 ?? ?? ?? ??");
    const std::optional<std::uint32_t> lea = cameraunlock::memory::pe::Find(image, r.update, 0x90, takesTransform);
    if (!lea || image.U32(*lea + 3) != r.transform)
        throw std::runtime_error("the render copies' per-frame update (" + Hex(r.update) + ") does not take the copy's transform at " + Hex(r.transform));
    return r;
}

// Each function the game registers for its scripts, by the full name it
// registers it under ("Player_sExportedGetLocalPlayer"): the registration
// loads the function's address, then the full name and the short name (the
// full one's part after "Exported"), one register move apart.
std::map<std::string, std::uint32_t> Exported(const cameraunlock::memory::pe::Image& image, const std::vector<std::string>& names) {
    std::vector<std::string> wanted = names;
    for (const std::string& n : names) {
        const std::size_t e = n.find("Exported");
        if (e == std::string::npos) throw std::logic_error(n + " is not an exported name");
        wanted.push_back(n.substr(e + 8));
    }
    const std::map<std::uint32_t, std::string> strings = rtti::FindStrings(image, wanted);
    std::map<std::string, std::uint32_t> out;
    const cameraunlock::memory::pe::Section& text = image.Text();
    const std::uint8_t* code = image.At(text.rva);
    for (std::uint32_t i = 0x30; i + 7 + 12 <= text.size; ++i) {
        if (code[i] != 0x4C || code[i + 1] != 0x8D || code[i + 2] != 0x05) continue;
        const std::uint32_t at = text.rva + i;
        const auto full = strings.find(Rel(image, at + 3));
        if (full == strings.end() || full->second.find("Exported") == std::string::npos) continue;
        // mov rcx, reg (48 8B Cx), then lea rdx, [short name].
        if (code[i + 7] != 0x48 || code[i + 8] != 0x8B || code[i + 10] != 0x48 || code[i + 11] != 0x8D || code[i + 12] != 0x15) continue;
        const auto shortName = strings.find(Rel(image, at + 13));
        if (shortName == strings.end() || shortName->second != full->second.substr(full->second.find("Exported") + 8)) continue;
        // The nearest lea rax before it, within the registration call's set-up.
        std::optional<std::uint32_t> fn;
        for (std::uint32_t back = 7; back <= 0x30 && !fn; ++back)
            if (code[i - back] == 0x48 && code[i - back + 1] == 0x8D && code[i - back + 2] == 0x05) fn = Rel(image, at - back + 3);
        if (!fn || !text.Contains(*fn)) continue;
        if (const auto seen = out.find(full->second); seen != out.end() && seen->second != *fn)
            throw std::runtime_error(full->second + " is registered with two functions");
        out[full->second] = *fn;
    }
    for (const std::string& n : names)
        if (!out.count(n)) throw std::runtime_error("the game registers no function as " + n);
    return out;
}

// The member `name` of the record at `type`, refused unless it is at `offset`
// and of the type named `typeName`; its type's record.
std::uint32_t Expect(const rtti::Types& types, std::uint32_t type, const char* name, std::uint32_t offset, const char* typeName) {
    const rtti::Member m = types.MemberOf(type, name);
    if (m.offset != offset || types.TypeName(m.type) != typeName)
        throw std::runtime_error(types.TypeName(type) + "::" + name + " is a " + types.TypeName(m.type) + " at " + Hex(m.offset) + ", where the backend reads a " +
                                 typeName + " at " + Hex(offset));
    return m.type;
}

// Entity::Orientation, whose layout the backend reads and writes as Transform.
void CheckTransform(const rtti::Types& types, std::uint32_t entity) {
    const std::uint32_t world = types.MemberOf(entity, "Orientation").type;
    if (types.TypeName(world) != "WorldTransform") throw std::runtime_error("Entity::Orientation is a " + types.TypeName(world) + ", not a WorldTransform");
    const std::uint32_t position = Expect(types, world, "Position", static_cast<std::uint32_t>(offsetof(Transform, position)), "WorldPosition");
    const char* const axes[3] = {"X", "Y", "Z"};
    for (std::uint32_t i = 0; i < 3; ++i) Expect(types, position, axes[i], static_cast<std::uint32_t>(i * sizeof(double)), "double");
    const std::uint32_t rotation = Expect(types, world, "Orientation", static_cast<std::uint32_t>(offsetof(Transform, columns)), "RotMatrix");
    const char* const columns[3] = {"Col0", "Col1", "Col2"};
    for (std::uint32_t c = 0; c < 3; ++c) {
        const std::uint32_t column = Expect(types, rotation, columns[c], static_cast<std::uint32_t>(c * 3 * sizeof(float)), "Vec3Pack");
        for (std::uint32_t i = 0; i < 3; ++i) Expect(types, column, axes[i], static_cast<std::uint32_t>(i * sizeof(float)), "float");
    }
}

// Photo mode's byte in the camera mode, its function that bars photo mode and the subjective camera's bar, from the
// code that uses them.
Photo FindPhoto(const cameraunlock::memory::pe::Image& image, const Subjective& subjective) {
    const cameraunlock::memory::pe::Section& text = image.Text();
    Photo p;
    // The camera mode's photo update: if not open and asked to open, open (a word write that also clears the ask).
    static const cameraunlock::memory::pe::Pattern update("80 B9 ?? ?? ?? ?? 00 75 ?? 80 B9 ?? ?? ?? ?? 00 74 ?? 66 C7 81 ?? ?? ?? ?? 01 00");
    const std::vector<std::uint32_t> updates = cameraunlock::memory::pe::FindAll(image, text.rva, text.size, update);
    if (updates.size() != 1)
        throw std::runtime_error("the camera mode's photo mode update was found " + std::to_string(updates.size()) +
                                 " times, not once, by its check of open and asked");
    p.open = image.U32(updates[0] + 2);
    if (image.U32(updates[0] + 11) != p.open + 1 || image.U32(updates[0] + 21) != p.open)
        throw std::runtime_error("the camera mode's photo mode update does not keep the ask in the byte after open");
    // The subjective camera coming on reads its force flag (mov rax, [rip + interface]; cmp [rax + flags], cl) and ends
    // by barring photo mode: rcx = the camera mode, edx = the id, then a tail jump to the function that puts a bar in,
    // which looks for the id in the list (r8 = items, esi = count) before it adds it.
    static const cameraunlock::memory::pe::Pattern reads("48 8B 05 ?? ?? ?? ?? 38 88 ?? ?? ?? ??");
    static const cameraunlock::memory::pe::Pattern bars("48 8B 4B 08 BA ?? ?? ?? ?? 48 83 C4 ?? 5B E9 ?? ?? ?? ??");
    static const cameraunlock::memory::pe::Pattern put("48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 30 4C 8B 81 ?? ?? ?? ?? 48 8B D9 48 63 B1 ?? ?? ?? ??");
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const std::uint32_t r : cameraunlock::memory::pe::FindAll(image, text.rva, text.size, reads)) {
        if (Rel(image, r + 3) != subjective.interface || image.U32(r + 9) != subjective.flags) continue;
        const std::optional<std::uint32_t> b = cameraunlock::memory::pe::Find(image, r, 0x100, bars);
        if (!b) continue;
        const std::uint32_t target = Rel(image, *b + 15);
        if (image.Text().Contains(target, put.Size()) && put.At(image.At(target))) found.emplace(target, image.U32(*b + 5));
    }
    if (found.size() != 1)
        throw std::runtime_error("the subjective camera's bar on photo mode was found " + std::to_string(found.size()) +
                                 " ways, not one, after a read of its force flag");
    p.bar = found.begin()->first;
    p.subjectiveId = found.begin()->second;
    return p;
}

}  // namespace

Found Discover(const cameraunlock::memory::pe::Image& image) {
    const rtti::Types types(image, {"Entity", "EntityComponentContainer", "CameraEntity", "CameraEntityRep", "SequenceCameraEntity",
                                    "DeathCameraEntity", "FlyoverCameraEntity", "DSThirdPersonPlayerCameraComponent",
                                    "ThirdPersonPlayerCameraComponent", "Humanoid", "DSCameraMode"});
    Found f;
    f.recordsRead = types.Count();
    const rtti::Class entity = types.Require("Entity"), camera = types.Require("CameraEntity");
    f.entityTransform = types.MemberOffset(entity, "Orientation");
    CheckTransform(types, entity.rva);
    const rtti::Member container = types.MemberOf(entity.rva, "Components");
    if (container.type != types.Require("EntityComponentContainer").rva) throw std::runtime_error("Entity::Components is not an EntityComponentContainer");
    const rtti::Member components = types.MemberOf(container.type, "Components");
    f.entityComponents = container.offset + components.offset;
    f.componentArray = types.ArrayOfPointers(components.type);
    f.classes.cameraEntity = camera.rva;
    f.classes.sequenceCamera = types.Require("SequenceCameraEntity").rva;
    f.classes.deathCamera = types.Require("DeathCameraEntity").rva;
    f.classes.flyoverCamera = types.Require("FlyoverCameraEntity").rva;
    const rtti::Class thirdPerson = types.Require("DSThirdPersonPlayerCameraComponent");
    f.classes.thirdPersonCamera = thirdPerson.rva;
    f.classes.thirdPersonCameraSize = thirdPerson.size;
    f.classes.cameraMode = types.Require("DSCameraMode").rva;
    f.classes.engineThirdPersonCamera = types.Require("ThirdPersonPlayerCameraComponent").rva;
    f.classes.humanoid = types.Require("Humanoid").rva;
    for (const std::uint32_t c : {f.classes.sequenceCamera, f.classes.deathCamera, f.classes.flyoverCamera})
        if (!types.DerivesFrom(c, camera.rva)) throw std::runtime_error("the class record " + types.NameAt(c) + " does not derive from CameraEntity");
    f.rep = FindRep(image, types, types.Require("CameraEntityRep"), f.entityTransform, types.MemberOffset(camera, "FOV"));

    const std::map<std::string, std::uint32_t> fn =
        Exported(image, {"Player_sExportedGetLocalPlayer", "Player_ExportedGetLastActivatedCamera", "Player_ExportedGetEntity",
                         "Entity_ExportedIsDead", "Humanoid_ExportedIsAiming", "DSCameraInterface_sExportedSetEnableForceSubjectiveCameraMode"});
    found::Script& s = f.script;
    s.getLocalPlayer = fn.at("Player_sExportedGetLocalPlayer");
    s.isAiming = fn.at("Humanoid_ExportedIsAiming");
    // Both are called every frame, so a registration read wrong after a patch must not hand over another function.
    // GetLocalPlayer jumps to its body; IsAiming answers false for no humanoid, else jumps to its body.
    static const cameraunlock::memory::pe::Pattern jumpOn("E9 ?? ?? ?? ??");
    if (!jumpOn.At(image.At(s.getLocalPlayer))) throw std::runtime_error("Player_sExportedGetLocalPlayer does not open as Death Stranding's does");
    static const cameraunlock::memory::pe::Pattern falseForNull("48 85 C9 75 03 32 C0 C3 E9");
    if (!falseForNull.At(image.At(s.isAiming))) throw std::runtime_error("Humanoid_ExportedIsAiming does not open as Death Stranding's does");

    s.lastActivatedCamera = fn.at("Player_ExportedGetLastActivatedCamera");
    // if (player) jump to the body, else return null.
    static const cameraunlock::memory::pe::Pattern nonNull("48 85 C9 0F 85 ?? ?? ?? ?? 33 C0 C3");
    if (!nonNull.At(image.At(s.lastActivatedCamera)))
        throw std::runtime_error("Player_ExportedGetLastActivatedCamera does not open as Death Stranding's does");
    // The body reads the camera stack's count and, when the stack is not
    // empty, its last entry through the entries pointer.
    static const cameraunlock::memory::pe::Pattern top(
        "48 63 87 ?? ?? ?? ?? 85 C0 ?? ?? ?? ?? ?? ?? 48 8D 0C ?? 48 8B 87 ?? ?? ?? ?? ?? ?? 48 8B 54 C8 ?? ?? ?? ?? 48 8D 4A ??");
    const std::optional<std::uint32_t> t = cameraunlock::memory::pe::Find(image, Rel(image, s.lastActivatedCamera + 5), 0x60, top);
    if (!t) throw std::runtime_error("Player_ExportedGetLastActivatedCamera does not read the camera stack as Death Stranding's does");
    s.stackCount = image.U32(*t + 3);
    s.stackEntries = image.U32(*t + 22);
    // rcx = count * (1 + scale), then [entries + rcx * 8 + disp]: the last
    // entry, `stride` bytes each, at the field the stride plus disp into it;
    // the camera entity is that field's pointer less the lea's negative disp.
    const std::uint8_t sib = *image.At(*t + 18);
    if ((sib & 0x3F) != 0x00) throw std::runtime_error("Player_ExportedGetLastActivatedCamera does not scale the count by itself");
    s.stackStride = (1u + (1u << (sib >> 6))) * 8;
    const auto disp8 = [&](std::uint32_t at) { return static_cast<std::int32_t>(static_cast<std::int8_t>(*image.At(at))); };
    const std::int32_t field = static_cast<std::int32_t>(s.stackStride) + disp8(*t + 32), toCamera = -disp8(*t + 39);
    if (field < 0 || field + 8 > static_cast<std::int32_t>(s.stackStride) || toCamera < 0)
        throw std::runtime_error("Player_ExportedGetLastActivatedCamera reads its top camera at a place the backend would read differently");
    s.stackField = static_cast<std::uint32_t>(field);
    s.stackCamera = static_cast<std::uint32_t>(toCamera);

    s.getEntity = fn.at("Player_ExportedGetEntity");
    // A null check, then a read of one pointer field; its offset is taken.
    static const cameraunlock::memory::pe::Pattern fieldRead("48 85 C9 74 05 48 8B 41 ?? C3 33 C0 C3");
    if (!fieldRead.At(image.At(s.getEntity))) throw std::runtime_error("Player_ExportedGetEntity is not a field read of the shape read from Death Stranding");
    s.playerEntity = *image.At(s.getEntity + 8);

    s.isDead = fn.at("Entity_ExportedIsDead");
    // A null check, then a read of the bit of a flags field that is dead; its offset and bit are taken.
    static const cameraunlock::memory::pe::Pattern dead("48 85 C9 74 0D 48 8B 81 ?? ?? ?? ?? C0 E8 ?? 24 01 C3 B0 01 C3");
    if (!dead.At(image.At(s.isDead))) throw std::runtime_error("Entity_ExportedIsDead is not a flag read of the shape read from Death Stranding");
    s.deadFlags = image.U32(s.isDead + 8);
    s.deadBit = *image.At(s.isDead + 14);
    if (s.deadBit > 7) throw std::runtime_error("Entity_ExportedIsDead shifts its flag byte by more than a byte holds");

    Subjective& j = f.subjective;
    // flags = (flags & ~(1 << bit)) | on << bit in the interface the global points to, then the seconds stored.
    const std::uint32_t force = fn.at("DSCameraInterface_sExportedSetEnableForceSubjectiveCameraMode");
    static const cameraunlock::memory::pe::Pattern setForce("48 8B 05 ?? ?? ?? ?? C0 E1 ?? 80 A0 ?? ?? ?? ?? ?? 08 88 ?? ?? ?? ?? C5 FA 11 88 ?? ?? ?? ?? C3");
    const std::uint8_t bit = *image.At(force + 9);
    if (!setForce.At(image.At(force)) || image.U32(force + 12) != image.U32(force + 19) || bit > 7 ||
        *image.At(force + 16) != static_cast<std::uint8_t>(~(1u << bit)))
        throw std::runtime_error("DSCameraInterface_sExportedSetEnableForceSubjectiveCameraMode does not set a flag of the shape read from Death Stranding");
    j.interface = Rel(image, force + 3);
    j.flags = image.U32(force + 12);
    j.mask = static_cast<std::uint8_t>(1u << bit);
    j.seconds = image.U32(force + 27);
    f.photo = FindPhoto(image, j);
    return f;
}

}  // namespace uht::decima::found
