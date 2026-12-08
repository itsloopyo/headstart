// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle_layout.h"

#include <cstring>
#include <initializer_list>

namespace uht::nms::reticle {
namespace {

// An element's name is 16 characters, two qwords the toolkit's child lookup
// reads together (discovery_ngui.cpp ChildrenOf).
constexpr std::size_t kNameChars = 16;
constexpr int kMaxDepth = 8;
// More children than any element has: a count past it is not a child list.
constexpr int kMaxChildren = 4096;
// How many of the RETICLE layer's groups Place looks at.
constexpr int kMaxGroups = 256;

template <class T>
T* Field(std::uintptr_t block, std::uint32_t at) {
    return reinterpret_cast<T*>(block + at);
}

class Walk {
public:
    Walk(const NGuiLayout& l, const Canvas& c) : l_(l), c_(c) {}

    std::uintptr_t Data(std::uintptr_t element) const { return *Field<std::uintptr_t>(element, l_.data); }
    std::uintptr_t Parent(std::uintptr_t element) const { return *Field<std::uintptr_t>(element, l_.parent); }
    char& Hidden(std::uintptr_t data) const { return *Field<char>(data, l_.hidden); }

    int Count(std::uintptr_t element) const { return *Field<int>(element, l_.childCount); }
    const std::uintptr_t* Children(std::uintptr_t element) const { return *Field<const std::uintptr_t*>(element, l_.children); }

    std::uintptr_t Child(std::uintptr_t element, const char* name) const {
        const int count = Count(element);
        const std::uintptr_t* children = Children(element);
        if (count < 0 || count > kMaxChildren || !children) return 0;
        for (int i = 0; i < count; ++i) {
            const std::uintptr_t data = Data(children[i]);
            if (data && std::strncmp(Field<char>(data, l_.name), name, kNameChars) == 0) return children[i];
        }
        return 0;
    }

    // An element's size in canvas pixels: a relative size is a share of its parent's.
    float SizeOf(std::uintptr_t element, bool horizontal, int depth) const {
        const float root = horizontal ? c_.width : c_.height;
        if (!element || depth >= kMaxDepth) return root;
        const std::uintptr_t data = Data(element);
        if (!data) return root;
        const float value = *Field<float>(data, horizontal ? l_.width : l_.height);
        if (*Field<char>(data, horizontal ? l_.widthRelative : l_.heightRelative) == 0) return value;
        const std::uintptr_t parent = Parent(element);
        return (parent ? SizeOf(parent, horizontal, depth + 1) : root) * value * 0.01f;
    }

    // Where an element's centre sits in the canvas, its ancestors carrying it.
    float ScreenPos(std::uintptr_t element, bool horizontal, int depth) const {
        const float canvas = horizontal ? c_.width : c_.height;
        if (!element || depth >= kMaxDepth) return 0.5f * canvas;
        const std::uintptr_t data = Data(element);
        if (!data) return 0.5f * canvas;
        const std::uintptr_t parent = Parent(element);
        const float parentSize = SizeOf(parent, horizontal, depth);
        const float origin = parent ? ScreenPos(parent, horizontal, depth + 1) - 0.5f * parentSize : 0.0f;
        const float pos = *Field<float>(data, horizontal ? l_.x : l_.y);
        if (*Field<char>(data, l_.positionRelative) == 0) return origin + pos;
        return origin + pos * parentSize * 0.01f;
    }

    // The group's first visible anchor, or 0.
    std::uintptr_t VisibleAnchor(std::uintptr_t group) const {
        for (const char* name : {"DOT", "NORMAL", "NOSHOOT"}) {
            const std::uintptr_t c = Child(group, name);
            if (c && Data(c) && Hidden(Data(c)) == 0) return c;
        }
        return 0;
    }

    const NGuiLayout& l_;
    const Canvas& c_;
};

}  // namespace

bool ReticleShown(const NGuiLayout& layout, std::uintptr_t gui, bool& hasLayer) {
    // Whether the layer shows reads no size.
    static constexpr Canvas kUnsized{};
    const Walk w(layout, kUnsized);
    const std::uintptr_t layer = w.Child(gui, "RETICLE");
    hasLayer = layer != 0;
    if (!layer) return false;
    const std::uintptr_t data = w.Data(layer);
    return data && !w.Hidden(data);
}

bool Place(const NGuiLayout& layout, std::uintptr_t gui, const Canvas& canvas, const Target& target, Saved* saved, int& n) {
    const Walk w(layout, canvas);
    const std::uintptr_t layer = w.Child(gui, "RETICLE");
    if (!layer) return false;
    const std::uintptr_t layerData = w.Data(layer);
    if (!layerData || w.Hidden(layerData)) return true;
    const float layerW = w.SizeOf(layer, true, 0), layerH = w.SizeOf(layer, false, 0);
    if (!(layerW > 0) || !(layerH > 0)) return true;
    const int count = w.Count(layer);
    const std::uintptr_t* groups = w.Children(layer);
    for (int i = 0; i < count && i < kMaxGroups && n < kMaxSaved; ++i) {
        const std::uintptr_t group = groups[i];
        const std::uintptr_t data = w.Data(group);
        if (!data || w.Hidden(data) || *Field<char>(data, layout.positionRelative) == 0) continue;
        const std::uintptr_t anchor = w.VisibleAnchor(group);
        if (!anchor) continue;
        const float anchorX = w.ScreenPos(anchor, true, 0), anchorY = w.ScreenPos(anchor, false, 0);
        const Ndc to = target(CanvasNdc(anchorX, anchorY, canvas));
        float* x = Field<float>(data, layout.x);
        float* y = Field<float>(data, layout.y);
        char* hidden = &w.Hidden(data);
        Saved& keep = saved[n++];
        keep = {x, y, *x, *y, hidden, *hidden, *x, *y, *hidden};
        // A place behind or beside the eye has no place on the frame: hidden.
        if (!to.valid) {
            *hidden = 1;
            keep.wroteHidden = 1;
            continue;
        }
        const ::cameraunlock::rendering::HudPoint at = CanvasPoint(to, canvas);
        *x += (static_cast<float>(at.x) - anchorX) * 100.0f / layerW;
        *y += (static_cast<float>(at.y) - anchorY) * 100.0f / layerH;
        keep.wroteX = *x;
        keep.wroteY = *y;
    }
    return true;
}

void Restore(const Saved* saved, int n) {
    for (int i = n - 1; i >= 0; --i) {
        if (*saved[i].x == saved[i].wroteX) *saved[i].x = saved[i].wasX;
        if (*saved[i].y == saved[i].wroteY) *saved[i].y = saved[i].wasY;
        if (*saved[i].hidden == saved[i].wroteHidden) *saved[i].hidden = saved[i].was;
    }
}

}  // namespace uht::nms::reticle
