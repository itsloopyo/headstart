// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_world.h"

#if defined(_WIN64)

#include <optional>
#include <string>

namespace uht::idtech::world::hud {

SwfLayout SwfLayoutOf(const idt::TypeInfo& types, bool& drawContext, std::string& why) {
    SwfLayout l;
    drawContext = false;
    const auto field = [&types, &why](const char* cls, const char* name, const char* type, std::int32_t size) -> const idt::Field* {
        const idt::Field* f = types.FindField(cls, name);
        if (!f || f->type != type || !f->declarator.empty() || f->size != size) {
            if (why.empty()) why = std::string("the type tables give no ") + type + " " + cls + "." + name + " of " + std::to_string(size) + " bytes";
            return nullptr;
        }
        return f;
    };
    // A char* str at the start of the string type `type`.
    const auto stringAtStart = [&types](const std::string& type) {
        const idt::Field* str = types.FindField(type, "str");
        return str && str->offset == 0 && str->type == "char" && str->declarator == "*";
    };
    const idt::Field* name = types.FindField("idSWFSpriteInstance", "name");
    if (!name || !name->declarator.empty() || name->size != 8 || (name->type != "idDeduplicatedString" && name->type != "idAtomicString") ||
        !stringAtStart(name->type)) {
        why = "the type tables do not give idSWFSpriteInstance.name as an idDeduplicatedString or idAtomicString with a char* str at its start";
        return l;
    }
    if (types.FindField("idSWF", "filename")) {
        if (const idt::Field* filename = field("idSWF", "filename", "idAtomicString", 8)) l.swfName = filename->offset;
    } else {
        const idt::Field* resource = types.FindField("idSWF", "resourceSWF");
        if (!resource || resource->type != "idSWFResource" || resource->declarator != "*" || !types.DerivesFrom("idSWFResource", "idResource")) {
            why = "the type tables name neither idSWF.filename nor an idSWF.resourceSWF pointing at an idResource";
            return l;
        }
        if (const idt::Field* resourceName = field("idResource", "name", "idAtomicString", 8)) {
            l.swfResource = resource->offset;
            l.swfName = resourceName->offset;
        }
    }
    if (!why.empty()) return l;
    if (!stringAtStart("idAtomicString")) {
        why = "the type tables do not give idAtomicString as a char* str at its start";
        return l;
    }
    const idt::Field* matrix = field("swfRenderState_t", "matrix", "swfMatrix_t", 24);
    const idt::Field* tx = field("swfMatrix_t", "tx", "float", 4);
    const idt::Field* ty = field("swfMatrix_t", "ty", "float", 4);
    const idt::ClassInfo* state = types.Class("swfRenderState_t");
    if (!why.empty()) return l;
    if (!state) {
        why = "the type tables name no swfRenderState_t";
        return l;
    }
    l.spriteName = name->offset;
    l.stateSize = static_cast<std::int32_t>(state->size);
    l.stateTx = matrix->offset + tx->offset;
    l.stateTy = matrix->offset + ty->offset;
    if (types.FindField("idSWFSpriteInstance", "rootData")) {
        const idt::ClassInfo* entry = types.Class("swfDisplayEntry_t");
        const idt::ClassInfo* flatEntry = types.Class("idSWFSpriteInstance::swfFlatTransformEntry_t");
        const idt::Field* mainSprite = types.FindField("idSWF", "mainspriteInstance");
        const idt::Field* rootData = types.FindField("idSWFSpriteInstance", "rootData");
        const idt::Field* flatList = field("idSWFSpriteInstance::treeRootData", "flatTransformList",
                                           "idList < idSWFSpriteInstance::swfFlatTransformEntry_t , TAG_SWF , false >", 24);
        const idt::Field* global = field("idSWFSpriteInstance::swfFlatTransformEntry_t", "global", "swfMatrix_t", 24);
        const idt::Field* displayList = field("idSWFSpriteInstance", "displayList", "idList < swfDisplayEntry_t , TAG_SWF , false >", 24);
        const idt::Field* flatIndex = field("swfDisplayEntry_t", "flatIndex", "int", 4);
        const idt::Field* child = types.FindField("swfDisplayEntry_t", "spriteInstance");
        if (!why.empty()) return l;
        if (!entry || !flatEntry || !mainSprite || mainSprite->type != "idSWFSpriteInstance" || mainSprite->declarator != "*" ||
            rootData->type != "idSWFSpriteInstance::treeRootData" || rootData->declarator != "*" || !child ||
            child->type != "idSWFSpriteInstance" || child->declarator != "*") {
            why = "the type tables give idSWFSpriteInstance a rootData, but not the idSWF.mainspriteInstance, swfDisplayEntry_t.spriteInstance "
                  "and flat transform entry its shapes are drawn through";
            return l;
        }
        const std::optional<idt::ListLayout> list = idt::ListLayoutOf(types, why);
        if (!list) return l;
        l.flat = true;
        l.flatLayout = {mainSprite->offset,
                        rootData->offset,
                        flatList->offset,
                        static_cast<std::int32_t>(flatEntry->size),
                        global->offset + tx->offset,
                        global->offset + ty->offset,
                        displayList->offset,
                        static_cast<std::int32_t>(entry->size),
                        flatIndex->offset,
                        child->offset,
                        list->data,
                        list->num};
    }
    const idt::ClassInfo* gui = types.Class("idRenderModelGui");
    if (!gui || !types.FindField("idRenderModelGui", "viewport")) {
        drawContext = true;
        return l;
    }
    const idt::Field* viewport = field("idRenderModelGui", "viewport", "idScreenRect", 16);
    const idt::Field* x1 = field("idScreenRect", "x1", "int", 4);
    const idt::Field* y2 = field("idScreenRect", "y2", "int", 4);
    const idt::Field* vw = field("idRenderModelGui", "virtualWidthScale", "float", 4);
    const idt::Field* vh = field("idRenderModelGui", "virtualHeightScale", "float", 4);
    const idt::ClassInfo* parms = types.Class("idRenderModelParms");
    const idt::Field* placed = field("idRenderModel", "g", "idRenderModelParms", parms ? static_cast<std::int32_t>(parms->size) : -1);
    const idt::Field* scale = field("idRenderModelParms", "scale", "idVec3", 12);
    if (!why.empty()) return l;
    // The viewport is read whole as x1 y1 x2 y2, as idSWF::Render reads it.
    if (x1->offset != 0 || y2->offset != 12) {
        why = "the type tables do not give idScreenRect as four ints x1 y1 x2 y2";
        return l;
    }
    if (!types.DerivesFrom("idRenderModelGui", "idRenderModel")) {
        why = "the type tables do not derive idRenderModelGui from idRenderModel";
        return l;
    }
    const std::optional<idt::Bit> useVirtual = BitfieldBool(*gui, "useVirtualSize");
    if (!useVirtual) {
        why = "the type tables do not give idRenderModelGui.useVirtualSize as a one-bit bool";
        return l;
    }
    l.guiViewport = viewport->offset;
    l.guiUseVirtual = *useVirtual;
    l.guiVirtualWidth = vw->offset;
    l.guiVirtualHeight = vh->offset;
    l.guiScale = placed->offset + scale->offset;
    return l;
}

}  // namespace uht::idtech::world::hud

#endif
