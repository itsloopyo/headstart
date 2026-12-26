// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player_hidden.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include "ue_engine.h"

namespace uht::first_person {
namespace {

constexpr std::size_t kWeakSize = 8;
// Objects that must have a serial number before its place is told.
constexpr std::size_t kMinSerials = 16;
constexpr std::uint64_t kSerialRetryMs = 5000;
// The items the serial number's place is read off: enough to see it, few
// enough that a look on the game thread is short.
constexpr std::int32_t kSerialSample = 65536;
// 127 spaces and the terminator: 256 bytes at least, room for 32 weak pointers.
constexpr std::int32_t kPadChars = 127;

std::int32_t IndexOf(std::uintptr_t object) { return *reinterpret_cast<const std::int32_t*>(object + cu::kUObjectIndex); }

// The serial number's place in an object item: the one dword clear of the
// object pointer whose nonzero values, over every item, are all positive and
// all different (FUObjectItem holds Object, Flags, ClusterRootIndex and
// SerialNumber; flags repeat, a cluster's members share their root's index and
// roots hold negative ones), seen on at least kMinSerials of the first
// kSerialSample objects.
std::optional<std::size_t> ItemSerial(const cu::Objects& o, std::string& why, bool& final) {
    const cu::ObjectArray& a = o.array;
    const std::size_t dwords = a.itemSize / 4;
    std::vector<std::unordered_set<std::int32_t>> values(dwords);
    std::vector<bool> fits(dwords);
    for (std::size_t d = 0; d < dwords; ++d) fits[d] = d * 4 + 4 <= a.itemObject || d * 4 >= a.itemObject + 8;
    std::vector<std::int32_t> item(dwords);
    const std::int32_t n = (std::min)(cu::ObjectCount(*o.mem, a), kSerialSample);
    for (std::int32_t i = 0; i < n; ++i) {
        const std::uintptr_t at = cu::ItemAt(*o.mem, a, i);
        if (!at || !o.mem->Read(at, item.data(), dwords * 4)) continue;
        for (std::size_t d = 0; d < dwords; ++d)
            if (fits[d] && item[d] != 0 && (item[d] < 0 || !values[d].insert(item[d]).second)) {
                fits[d] = false;
                values[d].clear();
            }
    }
    std::vector<std::size_t> found;
    for (std::size_t d = 0; d < dwords; ++d)
        if (fits[d] && values[d].size() >= kMinSerials) found.push_back(d * 4);
    if (found.size() == 1) return found[0];
    final = found.size() > 1;
    why = std::to_string(found.size()) + " dwords of the object items hold distinct positive numbers on " +
          std::to_string(kMinSerials) + " objects or more, so the serial number's place is not known";
    return std::nullopt;
}

}  // namespace

PlayerHidden::PlayerHidden(const ue::Discovery& discovery, const cu::Reflection& refl)
    : d_(discovery), leftPad_(refl, discovery.processEvent, "/Script/Engine.KismetStringLibrary:LeftPad") {
    if (discovery.objects.array.itemSize <= 8)
        throw std::runtime_error("this build's object items hold only the object, so a weak pointer has no serial "
                                 "number to read");
    const std::uintptr_t pc = discovery.objects.FindPath("/Script/Engine.PlayerController");
    const auto f = pc ? refl.Find(pc, "HiddenPrimitiveComponents") : std::nullopt;
    if (!f || f->type != "ArrayProperty" || refl.FieldType(ue::ArrayInner(refl, *f)) != "WeakObjectProperty")
        throw std::runtime_error("PlayerController has no HiddenPrimitiveComponents array of weak pointers");
    list_ = static_cast<std::size_t>(f->offset);
    stringLibrary_ = discovery.objects.FindPath("/Script/Engine.Default__KismetStringLibrary");
    if (!stringLibrary_) throw std::runtime_error("the KismetStringLibrary default object is not loaded");
    leftPad_.Param("SourceString", sizeof(Header));
    leftPad_.Param("ChCount", sizeof(std::int32_t));
    leftPad_.Param("ReturnValue", sizeof(Header));
}

bool PlayerHidden::GameBuffer(Header& out, std::string& why) {
    cu::ScriptFunction::Frame f(leftPad_);
    f.Set("ChCount", kPadChars);
    f.Call(stringLibrary_);
    Header s;
    std::memcpy(&s, f.Bytes("ReturnValue"), sizeof s);
    const auto room = static_cast<std::int32_t>(static_cast<std::size_t>(s.max) * sizeof(char16_t) / kWeakSize);
    if (!s.data || room < 1) {
        why = "the game's allocator gave no room for it";
        return false;
    }
    out = {s.data, 0, room};
    return true;
}

bool PlayerHidden::Hide(std::uintptr_t controller, std::uintptr_t component, std::string& why) {
    if (!serial_) {
        const std::uint64_t now = GetTickCount64();
        if (serialFinal_ || (serialTriedMs_ && now - serialTriedMs_ < kSerialRetryMs)) {
            why = serialWhy_;
            return false;
        }
        serialTriedMs_ = now;
        serial_ = ItemSerial(d_.objects, serialWhy_, serialFinal_);
        if (!serial_) {
            why = serialWhy_;
            return false;
        }
    }
    const std::int32_t index = IndexOf(component);
    const Weak weak{index, d_.objects.mem->Or0<std::int32_t>(cu::ItemAt(*d_.objects.mem, d_.objects.array, index) + *serial_)};
    if (weak.serial == 0) {
        why = "nothing in the game holds a weak pointer to it yet, so it has no serial number to name it by";
        return false;
    }
    auto* header = reinterpret_cast<Header*>(controller + list_);
    auto* entries = reinterpret_cast<Weak*>(header->data);
    for (std::int32_t i = 0; i < header->num; ++i)
        if (entries[i].index == weak.index && entries[i].serial == weak.serial) return true;
    if (header->num >= header->max) {
        if (header->data || header->max) {
            why = "the controller's list is full, and only the game can grow it";
            return false;
        }
        Header fresh;
        if (!GameBuffer(fresh, why)) return false;
        *header = fresh;
        entries = reinterpret_cast<Weak*>(header->data);
    }
    entries[header->num] = weak;
    ++header->num;
    return true;
}

bool PlayerHidden::Holds(std::uintptr_t controller, std::uintptr_t component) const {
    const std::int32_t index = IndexOf(component);
    const auto& header = *reinterpret_cast<const Header*>(controller + list_);
    const auto* entries = reinterpret_cast<const Weak*>(header.data);
    return std::any_of(entries, entries + header.num, [&](const Weak& w) { return w.index == index; });
}

void PlayerHidden::Show(std::uintptr_t controller, std::uintptr_t component) {
    const std::int32_t index = IndexOf(component);
    auto* header = reinterpret_cast<Header*>(controller + list_);
    auto* entries = reinterpret_cast<Weak*>(header->data);
    for (std::int32_t i = 0; i < header->num; ++i) {
        if (entries[i].index != index) continue;
        entries[i] = entries[header->num - 1];
        --header->num;
        return;
    }
}

}  // namespace uht::first_person
