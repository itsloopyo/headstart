// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// After wreckfest-2-headtracking tests/discovery_fixture.h, without the network
// singletons. Builds a small synthetic x64 PE image, mapped as the loader would map it,
// carrying the structure runtime discovery looks for: MSVC RTTI for the camera
// controllers and singletons, unwind data, and hand-assembled functions in the
// shapes the resolver recognises. Every instruction is written out below from
// its encoding; none of it is copied from the game. A Layout picks the
// addresses and offsets, so the same structure can be laid out differently to
// prove the resolver follows it, and Faults break one piece of it at a time.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "discovery.h"
#include "profile.h"

namespace bb_fixture {

enum Reg { RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7, R8 = 8, R9 = 9, R14 = 14 };

struct Layout {
    std::uint32_t pad = 0;  // bytes of filler between functions, to move every RVA
    std::uint32_t rdata_pad = 0;  // bytes ahead of the first RTTI record, to move every vtable
    bool reverse_order = false;

    std::uint32_t image_size = 0x1F000;

    // A view manager that allocates its cameras and controllers and holds
    // them by pointer: five cameras at a stride of 8 from render_camera,
    // controllers at controller_base + 8 * i, and an update that calls the view
    // matrix derivation, a leaf with no unwind data ending
    // `lea rdx, [rcx+transform] ; add rcx, view ; jmp`, on render_camera's.
    // Off, the view manager builds them all in place and its update tail-jumps
    // into a derivation with unwind data.
    bool held = false;
    std::uint32_t vm_size = 0x400;  // held: the view manager's allocation

    std::uint32_t camera_near = 0x78;  // far and fov follow at +4 and +8
    std::uint32_t render_camera = 0x1350;
    std::uint32_t camera_stride = 0x300;
    std::uint32_t transform = 0x10;
    std::uint32_t view_matrix = 0xA0;
    std::uint32_t active_controller = 0x28;
    std::uint32_t controller_base = 0x400;  // controllers at base + i * 0x100

    std::uint32_t gameplay_size = 0x15D8;
    std::uint32_t race_phase = 0x15D0;
    std::uint32_t countdown = 0x1574;
    std::uint32_t phase_countdown = 2;

    std::uint8_t pause_object = 0x70;
    std::uint8_t pause_flag = 0x59;

    std::uint32_t context_slot = 0x6F0;
    std::uint32_t started_slot = 0x6F8;

    // The driver rig.
    std::uint32_t driver_rig = 0x14E8;
    std::uint32_t driver_node = 0xCC8;
    std::uint32_t node_matrix = 0xB0;
    std::uint32_t rig_bones = 0x178;
    std::uint32_t rig_binds = 0x1B8;
    std::uint32_t rig_count = 0x1A8;
    std::uint8_t bone_model = 0x30;
    std::uint8_t bone_shift = 5;  // the bone stride is 5 << shift
    std::uint32_t rig_neck = 0xC4;
    std::uint32_t rig_head = 0xC8;

    // Statics, as offsets into .data.
    std::uint32_t vm_static = 0x408;
    std::uint32_t gameplay_static = 0x418;
    std::uint32_t pause_static = 0x0C8;
    std::uint32_t race_flag = 0x068;
    std::uint32_t context_static = 0x0D0;
    std::uint32_t car_count_static = 0x0E0;
    std::uint32_t front_end_flag = 0x0F0;
    std::uint32_t started_flag = 0x070;
    std::uint32_t session_flag = 0x071;
    std::uint32_t machine_context = 0x200;

    std::uint8_t machine_state = 0x0C;  // the state field the dispatch passes
};

struct Faults {
    bool no_pause_strings = false;
    // Embedded: the update calling the derivation and going on, as the build
    // of 2026-12-10 does, with the derivation called and tail-jumped to on
    // the viewports' cameras too. How it hands the render camera on: "call"
    // `lea rcx, [vm+camera] ; call`, "copy" `lea r12, [vm+camera] ; mov rcx,
    // r12 ; call`, "copy_out" `lea rcx, [vm+camera] ; mov r12, rcx ; call`;
    // and shapes that do not: "copy_backwards" `lea r12, [vm+camera] ; mov
    // r12, rcx ; call`, "copy_32" `lea r12, [vm+camera] ; mov ecx, r12d ;
    // call`, and "elsewhere", the derivation called on the next camera, so
    // only the constructor's `lea rcx, [vm+camera] ; call ctor` names it.
    std::string update_handoff;
    // With update_handoff, a branch from the update's entry, rcx still the
    // view manager, landing on the call.
    bool handoff_joined = false;
    // With the update's tail jump, the viewports' calls and tail jump into
    // the derivation as well.
    bool viewport_callers = false;
    // Embedded: a second update handing the render camera on, by a tail jump.
    bool second_tail_jump = false;
    bool invert_after_leaf = false;         // held: the inversion placed after the leaf that tail-jumps to it
    // held: "ahead" or "back", the leaf branching into the middle of a
    // function placed after it, or of the inversion placed before it.
    std::string leaf_branch;
    // "cameras" or "controllers": in the embedded layout, a lea of another
    // field into rcx joins each of their constructor calls on another path.
    std::string merged_rcx;
    bool second_update_caller = false;
    bool three_cameras = false;
    bool no_photo_mode_rtti = false;
    bool no_gameplay_reader = false;
    bool undersized_gameplay_state = false;
    bool second_gameplay_static = false;

    // Each a second copy of one structure a step requires to be unique.
    bool duplicate_vtable = false;          // CarCamera's RTTI and vtable twice
    bool second_camera_ctor = false;
    bool second_countdown_tick = false;
    // The tick of the build of 2026-12-10, which passes the countdown to a
    // call and tests the sign of what it returns after the phase, with two
    // spills between the phase's cmp and its jne: "corrected" as the build
    // has it; "static_first", the static loaded ahead of the countdown;
    // "no_cl", without `mov cl, 1`; and shapes that are not it: "unsigned",
    // tested with jae instead of js; "joined", a branch from the entry
    // landing between the countdown's load and the call; "short_js", the js
    // landing on the phase write.
    std::string countdown_call;
    bool second_pause_function = false;
    bool second_handoff = false;            // held: a second camera handed to the view matrix derivation
    bool second_vmx_caller = false;         // held: another call to the view matrix derivation
    bool held_stride_16 = false;            // held: the cameras held at a stride of 16
    bool misaligned_copies = false;         // held: controller copies only inside other instructions' bytes
    bool second_active_field = false;       // a second field pointed at every controller
    bool controller_twice = false;          // one controller constructed at two offsets
    // A second call to the view manager update placed after an EVEX
    // instruction, where the decode of its function stops.
    bool hidden_update_caller = false;

    // Code put where a step follows a register, each an instruction that may
    // or may not write it.
    std::vector<std::uint8_t> camera_result_clobber;  // held: between each camera constructor's call and its store (rax)
    std::vector<std::uint8_t> held_rcx_clobber;       // held: ahead of the derivation's inversion (rcx)
    std::vector<std::uint8_t> entry_rcx_clobber;      // in the function the inversion or handoff is in, ahead of its copy of rcx
    std::vector<std::uint8_t> self_clobber;           // there, between that copy and the inversion or handoff
    std::vector<std::uint8_t> pause_owner_clobber;    // between handing the owner to rcx and calling the state getter
    std::vector<std::uint8_t> context_clobber;        // between the lea of the car count getter and its store (rcx)
    // Paths around that copy and its use: early_return (a return between
    // them on another path); loop_back and loop_back_kept (a jump back from
    // after the use to just past the copy, overwriting rbx on its way, or
    // reading it); switch_between and switch_clobber (a jump table between
    // them, one case reading rbx, or overwriting it); switch_bytes (as
    // switch_between, through a byte table of indexes); switch_after (rbx
    // overwritten after the use, then a jump table); switch_other_register
    // (as switch_after, jumping through rcx where the table was read into
    // rax); switch_reloaded (as switch_after, with rax loaded again between
    // the table read and the jump); switch_and_address (as switch_after, then a jump through rax to
    // just past the copy, its address taken with a lea); mid_branch (a branch between them into the
    // middle of an instruction); evex_path (after the use, a branch back to
    // the epilogue that falls through into an EVEX instruction, where the
    // decode stops, followed by code that overwrites rbx and jumps back to
    // the use); xbegin (an xbegin after the use).
    std::string self_flow;

    // Shapes that resolve, but that a looser match would get wrong.
    bool r9d_before_ctor = false;           // mov r9d, imm between the allocation and the ctor
    bool pause_rax_reused = false;          // rax reloaded in SetPaused and another byte compared through it
    bool resume_named_elsewhere = false;    // another function names the resume event alone
    bool pause_state_spilled = false;       // the state getter spills rcx, as an unoptimised build does

    bool no_car_count_assert = false;
    bool second_car_count_getter = false;   // another static getter stored into the same context slot
    bool no_front_end_case = false;         // the event is sent, and no handler has a case for it
    bool second_front_end_case = false;     // a second handler sets another static from the same event
    // One piece of the state machine's registration or dispatch, broken: name_lea,
    // name_store, fn_lea, fn_store, state_load, event_lea, machine_move,
    // context_lea, call (in every dispatch call); name_tail (the name only inside
    // a longer one), second_fn, fn_outside_text, second_field, context_rdata,
    // no_state (a named state missing from .rdata), rsp (the dispatch through rsp),
    // machine_r8 and machine_r9 (the machine in r8, which the event pointer's
    // lea overwrites, or in r9, which the state load does),
    // field_zero, field_high; registration_byte and dispatch_byte set the byte at
    // machine_byte of the registration, or of every dispatch call, to
    // machine_byte_value.
    std::string machine_break;
    int machine_byte = -1;
    std::uint8_t machine_byte_value = 0;

    bool no_driver_rtti = false;
    bool second_skin_slot = false;          // another driver vtable slot that builds the skin
    bool skin_rig_mismatch = false;         // the wrapper hands the plain skin build another field
    bool no_neck_name = false;              // the bone setup compares no neck name

    // The race session byte the teardown clears beside the started flag.
    bool started_u32 = false;               // the started getter returns a dword
    bool second_started_clear = false;      // another function clears the started flag
    bool second_session_setter = false;     // another function sets the session byte
    bool session_stored_from_reg = false;   // another function stores a register into the session byte
    bool session_cleared_in_leaf = false;   // a leaf with no unwind data clears the session byte
    bool started_cleared_in_leaf = false;   // only a leaf with no unwind data clears the started flag
    bool teardown_past_decode = false;      // the teardown clears the session byte after an EVEX instruction,
                                            // and another byte one function sets before it
    bool session_read_past_decode = false;  // a read of the session byte after an EVEX instruction
    bool second_session = false;            // a second byte the teardown clears and one function sets
};

class Fixture {
public:
    static constexpr std::uint32_t kText = 0x1000, kTextSize = 0x10000;
    static constexpr std::uint32_t kRdata = 0x11000, kRdataSize = 0x8000;
    static constexpr std::uint32_t kData = 0x19000, kDataSize = 0x4000;
    static constexpr std::uint32_t kPdata = 0x1D000, kPdataSize = 0x2000;

    std::vector<std::uint8_t> image;
    uht::bugbear::profile::Pipeline expected{};
    std::map<std::string, std::uint32_t> vtables;  // class -> vtable RVA
    uht::bugbear::profile::Chain paused{}, raceRunning{}, carCount{}, frontEnd{}, flowState{}, raceSession{};
    static constexpr std::uint32_t kFrontEndEvent = 0x082B3A63;
    static constexpr const char* kFlowMachine = "data/machine/gameflow.mchc";
    // The states the recipe asks for, and the FNV-1a hashes the engine knows them by.
    static constexpr const char* kFlowStates[2] = {"POSTRACE_STATE", "RESULTS_STATE"};
    static constexpr std::uint32_t kFlowHashes[2] = {0xB4CB0560, 0x24A78DA3};
    uht::bugbear::DriverRig driverRig{};

    // `in_place` lays the absolute pointers out against the buffer's own address,
    // as the loader leaves them in a running module; otherwise against the
    // header's ImageBase, as they sit in the file.
    Fixture(const Layout& l, const Faults& f, bool in_place) : L(l), F(f) {
        image.assign(l.image_size, 0);
        pointer_base_ = in_place ? reinterpret_cast<std::uintptr_t>(image.data()) : kImageBase;
        Headers();
        Build();
    }

    static constexpr std::uint64_t kImageBase = 0x140000000ull;
    std::uint64_t PointerBase() const { return pointer_base_; }
    std::uint32_t Label(const std::string& name) const { return labels_.at(name); }

private:
    Layout L;
    Faults F;
    std::uint64_t pointer_base_ = 0;
    std::uint32_t text_at_ = kText, rdata_at_ = kRdata, data_name_at_ = 0x2000, pdata_at_ = kPdata;
    std::map<std::string, std::uint32_t> labels_;
    struct Fixup { std::uint32_t at; std::string label; int kind; };  // kind 4 = rel32 at `at`
    std::vector<Fixup> fixups_;
    std::vector<std::uint8_t> code_;
    std::uint32_t fn_start_ = 0;

    // ---- raw writes ---------------------------------------------------
    void W8(std::uint32_t at, std::uint8_t v) { image[at] = v; }
    void W16(std::uint32_t at, std::uint16_t v) { std::memcpy(&image[at], &v, 2); }
    void W32(std::uint32_t at, std::uint32_t v) { std::memcpy(&image[at], &v, 4); }
    void W64(std::uint32_t at, std::uint64_t v) { std::memcpy(&image[at], &v, 8); }

    void Headers() {
        W16(0, 0x5A4D);
        W32(0x3C, 0x80);
        W32(0x80, 0x00004550);
        W16(0x84, 0x8664);
        W16(0x86, 4);                // sections
        W16(0x94, 0xF0);             // optional header size
        const std::uint32_t opt = 0x98;
        W16(opt, 0x20B);
        W64(opt + 0x18, kImageBase);
        W32(opt + 0x38, L.image_size);
        W32(opt + 0x3C, 0x400);
        W32(opt + 0x6C, 16);         // NumberOfRvaAndSizes
        const std::uint32_t sec = opt + 0xF0;
        struct S { const char* n; std::uint32_t rva, size; } secs[] = {
            { ".text", kText, kTextSize }, { ".rdata", kRdata, kRdataSize },
            { ".data", kData, kDataSize }, { ".pdata", kPdata, kPdataSize } };
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t s = sec + i * 40;
            std::memcpy(&image[s], secs[i].n, std::strlen(secs[i].n));
            W32(s + 8, secs[i].size);
            W32(s + 12, secs[i].rva);
        }
    }

    // ---- code emission --------------------------------------------------
    void B(std::initializer_list<std::uint8_t> bytes) { for (auto b : bytes) code_.push_back(b); }
    void Bytes(const std::vector<std::uint8_t>& bytes) { code_.insert(code_.end(), bytes.begin(), bytes.end()); }
    void D32(std::uint32_t v) { for (int i = 0; i < 4; ++i) code_.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
    std::uint32_t Here() const { return text_at_ + static_cast<std::uint32_t>(code_.size()); }
    void Rel32To(const std::string& label) { fixups_.push_back({ Here(), label, 4 }); D32(0); }
    void RipTo(std::uint32_t target, std::uint32_t insn_end_extra) {
        // disp32 is relative to the end of the instruction: here + 4 + bytes after the disp
        D32(target - (Here() + 4 + insn_end_extra));
    }
    static std::uint8_t Rex(bool w, int reg, int base) {
        return static_cast<std::uint8_t>(0x40 | (w ? 8 : 0) | (reg >= 8 ? 4 : 0) | (base >= 8 ? 1 : 0));
    }

    void LeaMem(int dst, int base, std::uint32_t disp) { B({ Rex(true, dst, base), 0x8D, static_cast<std::uint8_t>(0x80 | ((dst & 7) << 3) | (base & 7)) }); D32(disp); }
    void MovMemReg(int base, std::uint32_t disp, int src) { B({ Rex(true, src, base), 0x89, static_cast<std::uint8_t>(0x80 | ((src & 7) << 3) | (base & 7)) }); D32(disp); }
    void MovRegMem(int dst, int base, std::uint32_t disp) { B({ Rex(true, dst, base), 0x8B, static_cast<std::uint8_t>(0x80 | ((dst & 7) << 3) | (base & 7)) }); D32(disp); }
    void MovRegRip(int dst, std::uint32_t target) { B({ Rex(true, dst, 0), 0x8B, static_cast<std::uint8_t>(0x05 | ((dst & 7) << 3)) }); RipTo(target, 0); }
    void MovRipRax(std::uint32_t target) { B({ 0x48, 0x89, 0x05 }); RipTo(target, 0); }
    void MovByteRip(std::uint32_t target, std::uint8_t v) { B({ 0xC6, 0x05 }); RipTo(target, 1); B({ v }); }
    void LeaRip(int dst, std::uint32_t target) { B({ Rex(true, dst, 0), 0x8D, static_cast<std::uint8_t>(0x05 | ((dst & 7) << 3)) }); RipTo(target, 0); }
    void MovDwordImm(int base, std::uint32_t disp, std::uint32_t imm) { B({ 0xC7, static_cast<std::uint8_t>(0x80 | (base & 7)) }); D32(disp); D32(imm); }
    void CmpDwordImm8(int base, std::uint32_t disp, std::uint8_t imm) { B({ 0x83, static_cast<std::uint8_t>(0x80 | (7 << 3) | (base & 7)) }); D32(disp); B({ imm }); }
    void MovRegReg(int dst, int src) { B({ Rex(true, dst, src), 0x8B, static_cast<std::uint8_t>(0xC0 | ((dst & 7) << 3) | (src & 7)) }); }
    void Call(const std::string& l) { B({ 0xE8 }); Rel32To(l); }
    void Jmp(const std::string& l) { B({ 0xE9 }); Rel32To(l); }
    void Push(int r) { B({ static_cast<std::uint8_t>(0x50 + r) }); }
    void Pop(int r) { B({ static_cast<std::uint8_t>(0x58 + r) }); }
    void SubRsp(std::uint8_t n) { B({ 0x48, 0x83, 0xEC, n }); }
    void AddRsp(std::uint8_t n) { B({ 0x48, 0x83, 0xC4, n }); }
    void Ret() { B({ 0xC3 }); }

    // A function with unwind data. `chain_split` > 0 splits it into a primary
    // chunk and a chained one at that byte offset.
    void Begin(const std::string& name) {
        for (std::uint32_t i = 0; i < L.pad; ++i) code_.push_back(0xCC);
        labels_[name] = Here();
        fn_start_ = Here();
    }
    void End(std::uint32_t chain_split = 0) {
        const std::uint32_t end = Here();
        if (chain_split == 0) {
            Pdata(fn_start_, end, Unwind(false, 0, 0, 0));
        } else {
            const std::uint32_t mid = fn_start_ + chain_split;
            const std::uint32_t primary_unwind = Unwind(false, 0, 0, 0);
            Pdata(fn_start_, mid, primary_unwind);
            Pdata(mid, end, Unwind(true, fn_start_, mid, primary_unwind));
        }
    }
    void BeginLeaf(const std::string& name) {
        for (std::uint32_t i = 0; i < L.pad; ++i) code_.push_back(0xCC);
        labels_[name] = Here();
    }

    std::uint32_t Unwind(bool chained, std::uint32_t b, std::uint32_t e, std::uint32_t u) {
        const std::uint32_t at = rdata_at_;
        W8(at, static_cast<std::uint8_t>(chained ? 0x21 : 0x01));
        W8(at + 2, 0);
        rdata_at_ += 4;
        if (chained) {
            W32(rdata_at_, b);
            W32(rdata_at_ + 4, e);
            W32(rdata_at_ + 8, u);
            rdata_at_ += 12;
        }
        return at;
    }
    std::vector<std::array<std::uint32_t, 3>> pdata_;
    void Pdata(std::uint32_t b, std::uint32_t e, std::uint32_t u) { pdata_.push_back({ b, e, u }); }

    // ---- RTTI and data --------------------------------------------------
    std::uint32_t RttiVtable(const std::string& cls, const std::string& ns = "romu", std::uint32_t slots = 4) {
        const std::string name = ".?AV" + cls + "@" + ns + "@@";
        const std::uint32_t td = kData + data_name_at_;
        std::memcpy(&image[td + 16], name.c_str(), name.size() + 1);
        data_name_at_ += static_cast<std::uint32_t>((16 + name.size() + 1 + 15) & ~15u);
        rdata_at_ = (rdata_at_ + 7) & ~7u;
        const std::uint32_t col = rdata_at_;
        W32(col, 1);
        W32(col + 4, 0);
        W32(col + 12, td);
        W32(col + 20, col);
        rdata_at_ += 24;
        rdata_at_ = (rdata_at_ + 7) & ~7u;
        W64(rdata_at_, pointer_base_ + col);
        const std::uint32_t vtable = rdata_at_ + 8;
        rdata_at_ += 8 + 8 * slots;
        return vtable;
    }
    std::uint32_t RdataString(const char* s) {
        const std::uint32_t at = rdata_at_;
        std::memcpy(&image[at], s, std::strlen(s) + 1);
        rdata_at_ += static_cast<std::uint32_t>((std::strlen(s) + 1 + 7) & ~7u);
        return at;
    }

    void Build();
};

inline void Fixture::Build() {
    const char* controllers[] = { "GarageCamera", "CarPaintCamera", "CarCamera", "FreeCamera",
                                  "TrackSideCamera", "AnimatedCamera", "PhotoModeCamera" };
    std::uint32_t vt[7] = {};
    rdata_at_ += L.rdata_pad;
    for (int i = 0; i < 7; ++i) {
        if (i == 6 && F.no_photo_mode_rtti) continue;
        vt[i] = RttiVtable(controllers[i]);
    }
    if (F.duplicate_vtable) RttiVtable(controllers[2]);
    const std::uint32_t gs_vt = RttiVtable("GameplayState");
    // Room for one slot past the last filled, which stays null and ends the vtable.
    const std::uint32_t driver_vt = F.no_driver_rtti ? 0 : RttiVtable("Driver", "BGAME", 5);
    const std::uint32_t neck_str = RdataString(F.no_neck_name ? "bone_spine" : "bone_neck");
    const std::uint32_t head_str = RdataString("bone_head");
    std::uint32_t enter_str = 0, exit_str = 0;
    if (!F.no_pause_strings) {
        enter_str = RdataString("GameState_PauseEnter");
        exit_str = RdataString("GameState_PauseExit");
    } else {
        enter_str = RdataString("GameState_Unrelated1");
        exit_str = RdataString("GameState_Unrelated2");
    }

    const std::uint32_t vm_static = kData + L.vm_static, gs_static = kData + L.gameplay_static;
    const std::uint32_t pause_static = kData + L.pause_static, race_flag = kData + L.race_flag;
    const std::uint32_t context_static = kData + L.context_static, car_count_static = kData + L.car_count_static;
    const std::uint32_t front_end_flag = kData + L.front_end_flag;
    const std::uint32_t car_count_str = RdataString(F.no_car_count_assert ? "c->bgLapCount() == 1" : "c->bgCarCount() == 1");
    const std::uint32_t started_str = RdataString("c->bgIsRaceStarted()");
    const std::uint32_t started = kData + L.started_flag, session = kData + L.session_flag;
    const std::uint32_t cleared_twice = kData + L.session_flag + 1, never_set = kData + L.session_flag + 2;
    const std::uint32_t session_twin = kData + L.session_flag + 3;
    const std::string& mb = F.machine_break;
    const std::uint32_t machine_str = RdataString(mb == "name_tail" ? "old_data/machine/gameflow.mchc" : kFlowMachine);
    const std::uint32_t decoy_machine_str = RdataString("old_data/machine/gameflow.mchc");
    RdataString(kFlowStates[0]);
    RdataString(mb == "no_state" ? "RESULTS_STATE_OLD" : kFlowStates[1]);
    const std::uint32_t machine_context = mb == "context_rdata" ? rdata_at_ + 0x100 : kData + L.machine_context;

    // Faults::self_flow, put around the copy of `this` in rbx and its use.
    const std::string& sf = F.self_flow;
    std::vector<std::uint32_t> switch_cases;
    std::size_t switch_disp = 0, switch_index_disp = 0;
    bool switch_indexes = false;
    // An MSVC switch on eax, whose table of case RVAs, and with `indexes` a
    // byte table of indexes into it, `table` puts after the function's ret.
    const auto jump_table = [&](const std::vector<std::uint8_t>& second_case, bool indexes = false, int via = RAX,
                                const std::vector<std::uint8_t>& reload = {}) {
        B({ 0x83, 0xF8, 0x01 });                          // cmp eax, 1
        B({ 0x0F, 0x87 }); Rel32To("self_join");          // ja join
        B({ 0x48, 0x8D, 0x15 }); RipTo(0, 0);             // lea rdx, [rip+__ImageBase]
        switch_indexes = indexes;
        if (indexes) {
            B({ 0x0F, 0xB6, 0x84, 0x02 });                // movzx eax, byte [rdx+rax+indexes]
            switch_index_disp = code_.size();
            D32(0);
        }
        B({ 0x8B, 0x84, 0x82 });                          // mov eax, [rdx+rax*4+table]
        switch_disp = code_.size();
        D32(0);
        Bytes(reload);
        B({ 0x48, 0x03, 0xC2 });                          // add rax, rdx
        B({ 0xFF, static_cast<std::uint8_t>(0xE0 | via) });  // jmp via
        switch_cases = { Here() };
        B({ 0x48, 0x85, 0xDB });                          // test rbx, rbx
        Jmp("self_join");
        switch_cases.push_back(Here());
        Bytes(second_case);
        labels_["self_join"] = Here();
    };
    const std::vector<std::uint8_t> load_rbx = { 0x48, 0x8B, 0x5B, 0x08 };  // mov rbx, [rbx+8]
    const std::vector<std::uint8_t> read_rbx = { 0x48, 0x8B, 0x43, 0x08 };  // mov rax, [rbx+8]
    const auto before_use = [&] {
        Bytes(F.self_clobber);
        labels_["self_back"] = Here();
        if (sf == "early_return") {
            B({ 0x48, 0x85, 0xC9 });                      // test rcx, rcx
            B({ 0x75, 0x06 });                            // jnz past the return
            AddRsp(0x20);
            Pop(RBX);
            Ret();
        }
        if (sf == "switch_between") jump_table(read_rbx);
        if (sf == "switch_bytes") jump_table(read_rbx, true);
        if (sf == "mid_branch") {
            B({ 0x74, 0x01 });                            // jz into the next instruction's second byte
            Bytes(read_rbx);
        }
        if (sf == "evex_path") {
            Jmp("self_start");
            labels_["self_epi"] = Here();
            AddRsp(0x20);
            Pop(RBX);
            Ret();
            labels_["self_start"] = Here();
            labels_["self_back"] = Here();
        }
        if (sf == "switch_clobber") jump_table(load_rbx);
    };
    const auto after_use = [&] {
        if (sf == "loop_back" || sf == "loop_back_kept") {
            B({ 0x85, 0xC0 });                            // test eax, eax
            B({ 0x74, 0x09 });                            // jz past the loop
            Bytes(sf == "loop_back" ? load_rbx : read_rbx);
            Jmp("self_back");
        }
        if (sf == "switch_after") {
            Bytes(load_rbx);
            jump_table(read_rbx);
        }
        if (sf == "switch_reloaded") {
            Bytes(load_rbx);
            jump_table(read_rbx, false, RAX, read_rbx);
        }
        if (sf == "switch_other_register") {
            Bytes(load_rbx);
            jump_table(read_rbx, false, RCX);
        }
        if (sf == "switch_and_address") {
            Bytes(load_rbx);
            jump_table(read_rbx);
            LeaRip(RAX, labels_.at("self_back"));
            B({ 0xFF, 0xE0 });                            // jmp rax
        }
        if (sf == "xbegin") B({ 0xC7, 0xF8, 0x00, 0x00, 0x00, 0x00 });  // xbegin +0
        if (sf == "evex_path") {
            B({ 0x85, 0xC0 });                                   // test eax, eax
            B({ 0x0F, 0x84 }); Rel32To("self_epi");              // jz epilogue
            B({ 0x62, 0xF1, 0xFD, 0x48, 0x40, 0xC1 });           // vpmullq zmm0, zmm0, zmm1 (EVEX)
            Bytes(load_rbx);
            Jmp("self_back");
        }
    };
    const auto table = [&] {
        if (switch_cases.empty()) return;
        const auto patch = [&](std::size_t at, std::uint32_t v) {
            for (int i = 0; i < 4; ++i) code_[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
        };
        patch(switch_disp, Here());
        for (std::uint32_t c : switch_cases) D32(c);
        if (switch_indexes) {
            patch(switch_index_disp, Here());
            B({ 0x00, 0x01 });  // index table data, not code
        }
    };

    // The functions, in an order the layout can reverse.
    std::vector<std::function<void()>> emit;
    std::vector<std::uint32_t> patches;

    emit.push_back([&] {
        for (int copy = 0; copy < (F.second_camera_ctor ? 2 : 1); ++copy) {
            Begin(copy == 0 ? "camera_ctor" : "camera_ctor_twin");
            MovDwordImm(RCX, L.camera_near, 0x3DCCCCCD);
            MovDwordImm(RCX, L.camera_near + 4, 0x447A0000);
            MovDwordImm(RCX, L.camera_near + 8, 0x3F832BF5);
            Ret();
            End();
        }
        // A decoy: the same field of view seeded without the clip planes.
        Begin("decoy_fov");
        MovDwordImm(RCX, 0x200, 0x3F832BF5);
        Ret();
        End();
    });
    for (int i = 0; i < 7; ++i) {
        emit.push_back([&, i] {
            if (vt[i] == 0) return;
            Begin("ctl_ctor_" + std::to_string(i));
            LeaRip(RAX, vt[i]);
            MovMemReg(RCX, 0, RAX);
            Ret();
            End();
        });
    }
    const auto held_camera = [&](int k) { return L.render_camera + (F.held_stride_16 ? 16 : 8) * k; };
    if (L.held) {
        emit.push_back([&] {
            Begin("vm_ctor");
            Push(RBX);
            SubRsp(0x20);
            MovRegReg(RBX, RCX);
            const auto allocate = [&](std::uint32_t size, const std::string& ctor) {
                B({ 0xB9 }); D32(size);                    // mov ecx, size
                Call("alloc");
                MovRegReg(RCX, RAX);
                Call(ctor);
            };
            for (int i = 0; i < 7; ++i) {
                if (vt[i] == 0) continue;
                allocate(0x100, "ctl_ctor_" + std::to_string(i));
                MovMemReg(RBX, L.controller_base + 8 * i, RAX);
            }
            if (F.controller_twice) {
                allocate(0x100, "ctl_ctor_0");
                MovMemReg(RBX, L.controller_base + 8 * 7, RAX);
            }
            for (int k = 0; k < (F.three_cameras ? 3 : 5); ++k) {
                allocate(0x200, "camera_ctor");
                Bytes(F.camera_result_clobber);
                if (k == 0) {
                    B({ 0xEB, 0x03 });                     // jmp over the null path
                    B({ 0x49, 0x8B, 0xC6 });               // mov rax, r14
                }
                MovMemReg(RBX, held_camera(k), RAX);
            }
            AddRsp(0x20);
            Pop(RBX);
            Ret();
            End();
            Begin("vm_factory");
            SubRsp(0x28);
            B({ 0xB9 }); D32(L.vm_size);                   // mov ecx, size
            Call("alloc");
            MovRegReg(RCX, RAX);
            Call("vm_ctor");
            B({ 0xEB, 0x03 });                             // jmp over the null path
            B({ 0x49, 0x8B, 0xC6 });                       // mov rax, r14
            MovRipRax(vm_static);
            AddRsp(0x28);
            Ret();
            End();
        });
        // mov rax, [rdi+controller] ; jmp store ... store: mov [rdi+field], rax
        emit.push_back([&] {
            Begin("set_camera_type");
            std::vector<int> held_controllers;
            for (int i = 0; i < 7; ++i)
                if (vt[i] != 0) held_controllers.push_back(i);
            const int n = static_cast<int>(held_controllers.size());
            for (int c = 0; c < n; ++c) {
                MovRegMem(RAX, RDI, L.controller_base + 8 * held_controllers[c]);
                B({ 0xEB, static_cast<std::uint8_t>((n - c - 1) * 9) });  // jmp past the other loads
            }
            MovMemReg(RDI, L.active_controller, RAX);
            if (F.second_active_field) {
                for (int i : held_controllers) {
                    MovRegMem(RAX, RDI, L.controller_base + 8 * i);
                    MovMemReg(RDI, L.active_controller + 8, RAX);
                }
            }
            Ret();
            // mov eax, imm32 swallowing each copy's first bytes, so the
            // function's decode never starts an instruction at the load.
            if (F.misaligned_copies) {
                for (int i : held_controllers) {
                    B({ 0xB8 });  // mov eax, imm32 opcode alone
                    MovRegMem(RAX, RDI, L.controller_base + 8 * i);
                    MovMemReg(RDI, L.active_controller + 16, RAX);
                }
            }
            End();
        });
    }
    if (!L.held) emit.push_back([&] {
        Begin("vm_ctor");
        Push(RBX);
        SubRsp(0x20);
        MovRegReg(RBX, RCX);
        const auto construct = [&](std::uint32_t field, const std::string& ctor, bool merged) {
            if (merged) {
                B({ 0x85, 0xC0 });                         // test eax, eax
                B({ 0x74, 0x09 });                         // jz to the lea of `field`
                LeaMem(RCX, RBX, 0x8);
                B({ 0xEB, 0x07 });                         // jmp to the call
            }
            LeaMem(RCX, RBX, field);
            Call(ctor);
        };
        for (int i = 0; i < 7; ++i) {
            if (vt[i] == 0) continue;
            construct(L.controller_base + i * 0x100, "ctl_ctor_" + std::to_string(i), F.merged_rcx == "controllers");
        }
        if (F.controller_twice) construct(L.controller_base + 7 * 0x100, "ctl_ctor_0", false);
        for (int k = 0; k < (F.three_cameras ? 3 : 4); ++k)
            construct(L.render_camera + k * L.camera_stride, "camera_ctor", F.merged_rcx == "cameras");
        AddRsp(0x20);
        Pop(RBX);
        Ret();
        End();
    });
    if (!L.held) emit.push_back([&] {
        Begin("set_camera_type");
        for (int i = 0; i < 7; ++i) {
            if (vt[i] == 0) continue;
            LeaMem(RAX, RDI, L.controller_base + i * 0x100);
            MovMemReg(RDI, L.active_controller, RAX);
            if (F.second_active_field) {
                LeaMem(RAX, RDI, L.controller_base + i * 0x100);
                MovMemReg(RDI, L.active_controller + 8, RAX);
            }
        }
        Ret();
        End();
    });
    if (L.held) emit.push_back([&] {
        if (!F.invert_after_leaf) {
            Begin("invert");
            if (F.leaf_branch == "back") {
                B({ 0x90 });                               // nop
                labels_["invert_mid"] = Here();
            }
            Ret();
            End();
        }
        BeginLeaf("update_view_matrix");
        B({ 0xB8, 0x07, 0x00, 0x00, 0x00 });              // mov eax, 7
        if (!F.leaf_branch.empty()) {
            B({ 0x85, 0xC0 });                             // test eax, eax
            B({ 0x0F, 0x84 });                             // jz
            Rel32To(F.leaf_branch == "back" ? "invert_mid" : "self_back");
        }
        Bytes(F.held_rcx_clobber);
        B({ 0x48, 0x8D, 0x91 }); D32(L.transform);         // lea rdx, [rcx+transform]
        B({ 0x48, 0x81, 0xC1 }); D32(L.view_matrix);       // add rcx, view
        Jmp("invert");
        if (F.invert_after_leaf) {
            Begin("invert");
            Ret();
            End();
        }
        if (F.second_vmx_caller) {
            Begin("vmx_twin_caller");
            SubRsp(0x28);
            Call("update_view_matrix");
            AddRsp(0x28);
            Ret();
            End();
        }
    });
    if (!L.held) emit.push_back([&] {
        Begin("invert");
        Ret();
        End();
        Begin("update_view_matrix");
        Push(RBX);
        SubRsp(0x20);
        Bytes(F.entry_rcx_clobber);
        MovRegReg(RBX, RCX);
        before_use();
        LeaMem(RDX, RBX, L.transform);
        LeaMem(RCX, RBX, L.view_matrix);
        Call("invert");
        after_use();
        AddRsp(0x20);
        Pop(RBX);
        Ret();
        table();
        End();
    });
    auto update_body = [&](const char* name, const char* target) {
        Begin(name);
        Push(RDI);
        SubRsp(0x50);
        MovRegReg(RBP, RCX);
        LeaMem(RCX, RBP, L.render_camera);
        B({ 0x48, 0x8B, 0x5C, 0x24, 0x68 });              // mov rbx, [rsp+0x68]
        B({ 0xC5, 0xF8, 0x28, 0x74, 0x24, 0x40 });        // vmovaps xmm6, [rsp+0x40]
        AddRsp(0x50);
        Pop(RDI);
        Jmp(target);
        End();
    };
    // The viewports past the render camera's, each a camera of its own at
    // `viewport` + 0x50 that the derivation runs on, by a call in a loop over
    // them and by a tail jump from their blend.
    const std::uint32_t viewport = L.render_camera + 8 * L.camera_stride;
    auto calling_update = [&] {
        Begin("vm_update");
        Push(RDI);
        B({ 0x41, 0x54 });                                 // push r12
        SubRsp(0x48);
        MovRegReg(RBP, RCX);
        if (F.handoff_joined) {
            B({ 0x85, 0xD2 });                             // test edx, edx
            B({ 0x0F, 0x84 }); Rel32To("vm_update_handoff");  // jz the call
        }
        const std::string& h = F.update_handoff;
        if (h == "copy" || h == "copy_backwards" || h == "copy_32") {
            LeaMem(12, RBP, L.render_camera);
            if (h == "copy") MovRegReg(RCX, 12);
            else if (h == "copy_backwards") MovRegReg(12, RCX);
            else B({ 0x41, 0x8B, 0xCC });                  // mov ecx, r12d
        } else if (h == "elsewhere") {
            LeaMem(RCX, RBP, L.render_camera + L.camera_stride);
        } else {
            LeaMem(RCX, RBP, L.render_camera);
            if (h == "copy_out") MovRegReg(12, RCX);
        }
        labels_["vm_update_handoff"] = Here();
        Call("update_view_matrix");
        B({ 0x49, 0x8B, 0xD4 });                           // mov rdx, r12
        LeaMem(RCX, RBP, viewport);
        Call("viewport_cameras");
        LeaMem(RCX, RBP, viewport);
        Call("viewport_blend");
        AddRsp(0x48);
        B({ 0x41, 0x5C });                                 // pop r12
        Pop(RDI);
        Ret();
        End();
    };
    auto viewports = [&] {
        Begin("viewport_cameras");
        Push(RBX);
        SubRsp(0x20);
        LeaMem(RBX, RCX, 0x50);
        MovRegReg(RCX, RBX);
        Call("update_view_matrix");
        AddRsp(0x20);
        Pop(RBX);
        Ret();
        End();
        Begin("viewport_blend");
        Push(RDI);
        SubRsp(0x20);
        MovRegReg(RBP, RCX);
        LeaMem(RCX, RBP, 0x50);
        AddRsp(0x20);
        Pop(RDI);
        Jmp("update_view_matrix");
        End();
    };
    if (!L.held) emit.push_back([&] {
        if (F.update_handoff.empty()) update_body("vm_update", "update_view_matrix");
        else calling_update();
        if (!F.update_handoff.empty() || F.viewport_callers) viewports();
        if (F.second_tail_jump) update_body("vm_update_twin", "update_view_matrix");
    });
    // Each a function called on the view manager straight from its static,
    // handing a held camera on: to something that does not derive the view
    // matrix, and to what does.
    if (L.held) emit.push_back([&] {
        Begin("camera_noop");
        Ret();
        End();
        Begin("vm_other");
        Push(RBX);
        SubRsp(0x20);
        MovRegReg(RBX, RCX);
        MovRegMem(RCX, RBX, held_camera(1));
        Call("camera_noop");
        AddRsp(0x20);
        Pop(RBX);
        Ret();
        End();
        Begin("vm_update");
        Push(RBX);
        SubRsp(0x20);
        Bytes(F.entry_rcx_clobber);
        MovRegReg(RBX, RCX);
        MovRegMem(RCX, RBX, held_camera(2));
        Call("camera_noop");
        before_use();
        MovRegMem(RCX, RBX, L.render_camera);
        Call("update_view_matrix");
        if (F.second_handoff) {
            MovRegMem(RCX, RBX, held_camera(3));
            Call("update_view_matrix");
        }
        after_use();
        AddRsp(0x20);
        Pop(RBX);
        Ret();
        table();
        End();
    });
    emit.push_back([&] {
        Begin("frame");
        SubRsp(0x28);
        MovRegRip(RCX, vm_static);
        MovRegReg(RDX, RBX);
        Call("vm_update");
        if (L.held) {
            MovRegRip(RCX, vm_static);
            Call("vm_other");
        }
        if (F.second_update_caller) {
            MovRegRip(RCX, vm_static);
            Call("vm_update");
        }
        if (F.hidden_update_caller) {
            B({ 0x62, 0xF1, 0xFD, 0x48, 0x40, 0xC1 });     // vpmullq zmm0, zmm0, zmm1 (EVEX)
            MovRegRip(RCX, vm_static);
            Call("vm_update");
        }
        AddRsp(0x28);
        Ret();
        End();
    });
    auto singleton = [&](const std::string& n, std::uint32_t vtable, std::uint32_t st, std::uint32_t size) {
        Begin(n + "_ctor");
        LeaRip(RAX, vtable);
        MovMemReg(RCX, 0, RAX);
        Ret();
        End();
        Begin(n + "_factory");
        SubRsp(0x28);
        B({ 0xB9 }); D32(size);                            // mov ecx, size
        Call("alloc");
        MovRegReg(RCX, RAX);
        if (F.r9d_before_ctor) { B({ 0x41, 0xB9 }); D32(0x10); }  // mov r9d, 0x10
        Call(n + "_ctor");
        B({ 0xEB, 0x03 });                                 // jmp over the null path
        B({ 0x49, 0x8B, 0xC6 });                           // mov rax, r14
        MovRipRax(st);
        AddRsp(0x28);
        Ret();
        End();
    };
    emit.push_back([&] {
        Begin("alloc");
        Ret();
        End();
        const std::uint32_t gs_size = F.undersized_gameplay_state ? L.race_phase : L.gameplay_size;
        singleton("gameplay", gs_vt, gs_static, gs_size);
        if (F.second_gameplay_static) {
            Begin("gameplay_factory2");
            SubRsp(0x28);
            B({ 0xB9 }); D32(gs_size);  // mov ecx, gs_size
            Call("alloc");
            MovRegReg(RCX, RAX);
            Call("gameplay_ctor");
            MovRipRax(gs_static + 0x100);
            AddRsp(0x28);
            Ret();
            End();
        }
    });
    emit.push_back([&] {
        BeginLeaf("race_started");
        B({ 0x88, 0x0D }); RipTo(race_flag, 0);            // mov [rip+flag], cl
        Ret();
        if (!F.countdown_call.empty()) {
            Begin("network_countdown");
            B({ 0x8B, 0xC2 });                              // mov eax, edx
            Ret();
            End();
            Begin("countdown_tick_corrected");
            const std::string& t = F.countdown_call;
            Push(RSI);
            SubRsp(0x20);
            MovRegReg(RSI, RCX);
            if (t == "joined") {
                B({ 0x85, 0xC9 });                          // test ecx, ecx
                B({ 0x0F, 0x84 }); Rel32To("tick_static");  // jz past the countdown's load
            }
            CmpDwordImm8(RSI, L.race_phase, static_cast<std::uint8_t>(L.phase_countdown));
            B({ 0x48, 0x89, 0x6C, 0x24, 0x48 });            // mov [rsp+0x48], rbp
            B({ 0x48, 0x89, 0x74, 0x24, 0x50 });            // mov [rsp+0x50], rsi
            B({ 0x0F, 0x85 }); Rel32To("tick_done");        // jne done
            if (t == "static_first") MovRegRip(RCX, gs_static);
            B({ 0x8B, 0x96 }); D32(L.countdown);            // mov edx, [rsi+countdown]
            labels_["tick_static"] = Here();
            if (t != "static_first") MovRegRip(RCX, gs_static);
            Call("network_countdown");
            B({ 0x85, 0xC0 });                              // test eax, eax
            B({ 0x0F, static_cast<std::uint8_t>(t == "unsigned" ? 0x83 : 0x88) });  // js / jae
            Rel32To(t == "short_js" ? "tick_write" : "tick_done");
            if (t != "no_cl") B({ 0xB1, 0x01 });            // mov cl, 1
            labels_["tick_write"] = Here();
            MovDwordImm(RSI, L.race_phase, L.phase_countdown + 1);
            Call("race_started");
            labels_["tick_done"] = Here();
            AddRsp(0x20);
            Pop(RSI);
            Ret();
            End();
        }
        for (int copy = 0; copy < (F.countdown_call.empty() ? 1 : 0) + (F.second_countdown_tick ? 1 : 0); ++copy) {
            Begin(copy == 0 ? "countdown_tick" : "countdown_tick_twin");
            Push(RSI);
            SubRsp(0x20);
            MovRegReg(RSI, RCX);
            CmpDwordImm8(RSI, L.countdown + copy * 8, 0);
            B({ 0x0F, 0x8C }); D32(26);                     // jl done
            CmpDwordImm8(RSI, L.race_phase, static_cast<std::uint8_t>(L.phase_countdown));
            const std::uint32_t split = Here() - fn_start_;
            B({ 0x75, 0x11 });                              // jne done
            B({ 0xB1, 0x01 });                              // mov cl, 1
            MovDwordImm(RSI, L.race_phase, L.phase_countdown + 1);
            Call("race_started");
            AddRsp(0x20);
            Pop(RSI);
            Ret();
            End(split);
        }
        if (!F.no_gameplay_reader) {
            Begin("read_phase");
            MovRegRip(RAX, gs_static);
            B({ 0x8B, 0x80 }); D32(L.race_phase);           // mov eax, [rax+phase]
            Ret();
            End();
        }
    });
    emit.push_back([&] {
        BeginLeaf("pause_owner");
        MovRegRip(RAX, pause_static);
        Ret();
        BeginLeaf("pause_state");
        if (F.pause_state_spilled) {
            B({ 0x48, 0x89, 0x4C, 0x24, 0x08 });           // mov [rsp+8], rcx
            B({ 0x48, 0x8B, 0x44, 0x24, 0x08 });           // mov rax, [rsp+8]
            B({ 0x48, 0x8B, 0x40, L.pause_object });       // mov rax, [rax+obj]
        } else {
            B({ 0x48, 0x8B, 0x41, L.pause_object });       // mov rax, [rcx+obj]
        }
        Ret();
        Begin("set_paused");
        Push(RBX);
        Push(RDI);
        SubRsp(0x20);
        B({ 0x40, 0x0F, 0xB6, 0xF9 });                     // movzx edi, cl
        Call("pause_owner");
        MovRegReg(RCX, RAX);
        MovRegReg(RBX, RAX);
        Bytes(F.pause_owner_clobber);
        labels_["pause_state_call"] = Here();
        Call("pause_state");
        B({ 0x40, 0x38, 0x78, L.pause_flag });             // cmp [rax+flag], dil
        MovRegReg(RCX, RBX);
        Call("pause_state");
        B({ 0x40, 0x88, 0x78, L.pause_flag });             // mov [rax+flag], dil
        if (F.pause_rax_reused) {
            MovRegRip(RAX, pause_static);
            B({ 0x40, 0x38, 0x78, static_cast<std::uint8_t>(L.pause_flag + 1) });  // cmp [rax+other], dil
        }
        LeaRip(RDX, exit_str);
        LeaRip(RAX, enter_str);
        AddRsp(0x20);
        Pop(RDI);
        Pop(RBX);
        Ret();
        End();
        if (F.second_pause_function) {
            Begin("pause_twin");
            LeaRip(RDX, exit_str);
            LeaRip(RAX, enter_str);
            Ret();
            End();
        }
        if (F.resume_named_elsewhere) {
            Begin("resume_elsewhere");
            LeaRip(RDX, exit_str);
            Ret();
            End();
        }

    });
    emit.push_back([&] {
        BeginLeaf("car_count");
        B({ 0x8B, 0x05 }); RipTo(car_count_static, 0);    // mov eax, [rip+count]
        Ret();
        BeginLeaf("lap_count");
        B({ 0x8B, 0x05 }); RipTo(car_count_static + 8, 0);  // mov eax, [rip + count]
        Ret();
        BeginLeaf("started_get");
        if (F.started_u32) B({ 0x8B, 0x05 });              // mov eax, [rip+started]
        else B({ 0x0F, 0xB6, 0x05 });                      // movzx eax, byte [rip+started]
        RipTo(started, 0);
        Ret();
        BeginLeaf("session_get");
        B({ 0x0F, 0xB6, 0x05 }); RipTo(session, 0);        // movzx eax, byte [rip+session]
        Ret();
        Begin("fill_context");
        MovRegRip(RAX, context_static);
        LeaRip(RCX, labels_.at("car_count"));
        Bytes(F.context_clobber);
        MovMemReg(RAX, L.context_slot, RCX);
        LeaRip(RCX, labels_.at("started_get"));
        MovMemReg(RAX, L.started_slot, RCX);
        MovMemReg(RBX, L.context_slot, RDI);               // a field at the same offset in another object
        if (F.second_car_count_getter) {
            LeaRip(RCX, labels_.at("lap_count"));
            MovMemReg(RAX, L.context_slot, RCX);
        }
        Ret();
        End();
        Begin("send_front_end");
        B({ 0xB9 }); D32(kFrontEndEvent);                  // mov ecx, hash
        B({ 0xFF, 0x50, 0x38 });                           // call [rax+0x38]
        Ret();
        End();
        auto frontEndCase = [&](const char* name, std::uint32_t flag) {
            Begin(name);
            B({ 0x81, 0xF9 }); D32(kFrontEndEvent);        // cmp ecx, hash
            B({ 0x75, 0x0F });                             // jne the next case
            B({ 0x83, 0xBF }); D32(0x98); B({ 0x00 });     // cmp dword [rdi+0x98], 0
            B({ 0x0F, 0x95, 0x05 }); RipTo(flag, 0);       // setne byte [rip+flag]
            Ret();
            B({ 0x81, 0xF9 }); D32(0xDF2FE15C);            // cmp ecx, another event's hash
            Ret();
            End();
        };
        if (!F.no_front_end_case) frontEndCase("front_end_case", front_end_flag);
        if (F.second_front_end_case) frontEndCase("front_end_twin", front_end_flag + 8);
        Begin("assert_car_count");
        SubRsp(0x28);
        MovRegRip(RAX, context_static);
        B({ 0xFF, 0x90 }); D32(L.context_slot);            // call [rax+slot]
        B({ 0x83, 0xF8, 0x01 });                           // cmp eax, 1
        B({ 0x74, 0x07 });                                 // je past the lea
        LeaRip(RCX, car_count_str);
        AddRsp(0x28);
        Ret();
        End();
        Begin("assert_started");
        SubRsp(0x28);
        MovRegRip(RAX, context_static);
        B({ 0xFF, 0x90 }); D32(L.started_slot);            // call [rax+slot]
        B({ 0x84, 0xC0 });                                 // test al, al
        B({ 0x75, 0x07 });                                 // jne past the lea
        LeaRip(RCX, started_str);
        AddRsp(0x28);
        Ret();
        End();
        Begin("race_teardown");
        MovByteRip(cleared_twice, 0);
        if (!F.teardown_past_decode) MovByteRip(session, 0);
        if (!F.started_cleared_in_leaf) MovByteRip(started, 0);
        MovByteRip(never_set, 0);
        if (F.second_session || F.teardown_past_decode) MovByteRip(session_twin, 0);
        if (F.teardown_past_decode) {
            B({ 0x62, 0xF1, 0xFD, 0x48, 0x40, 0xC1 });     // vpmullq zmm0, zmm0, zmm1 (EVEX)
            labels_["teardown_past_decode"] = Here();
            MovByteRip(session, 0);
        }
        Ret();
        End();
        Begin("race_start");
        MovByteRip(started, 1);
        Ret();
        End();
        Begin("session_start");
        MovByteRip(session, 1);
        MovByteRip(cleared_twice, 1);
        if (F.second_session || F.teardown_past_decode) MovByteRip(session_twin, 1);
        Ret();
        End();
        Begin("session_reader");
        B({ 0x80, 0x3D }); RipTo(session, 1); B({ 0x00 }); // cmp byte [rip+session], 0
        B({ 0x38, 0x05 }); RipTo(session, 0);              // cmp [rip+session], al
        MovByteRip(cleared_twice, 0);
        if (F.session_read_past_decode) {
            B({ 0x62, 0xF1, 0xFD, 0x48, 0x40, 0xC1 });     // vpmullq zmm0, zmm0, zmm1 (EVEX)
            labels_["session_past_decode"] = Here();
            B({ 0x80, 0x3D }); RipTo(session, 1); B({ 0x00 });  // cmp byte [rip + session], 0
        }
        Ret();
        End();
        if (F.second_started_clear) {
            Begin("started_clear_twin");
            MovByteRip(started, 0);
            Ret();
            End();
        }
        if (F.second_session_setter) {
            Begin("session_start_twin");
            MovByteRip(session, 1);
            Ret();
            End();
        }
        if (F.session_stored_from_reg) {
            Begin("session_store");
            B({ 0x88, 0x05 }); RipTo(session, 0);          // mov [rip+session], al
            Ret();
            End();
        }
        if (F.session_cleared_in_leaf) {
            BeginLeaf("session_clear_leaf");
            MovByteRip(session, 0);
            Ret();
        }
        if (F.started_cleared_in_leaf) {
            BeginLeaf("started_clear_leaf");
            MovByteRip(started, 0);
            Ret();
        }
    });
    emit.push_back([&] {
        Begin("mat_mul");
        Ret();
        End();
        // rig, out[, offset]: the loop of a skin build, one matrix per bone.
        // Only the instructions the resolver reads of it are here, so it is
        // not a working loop.
        auto skin = [&](const char* name, bool offset) {
            Begin(name);
            Push(RSI);
            Push(RDI);
            SubRsp(0x28);
            MovRegReg(RSI, RCX);
            const std::uint32_t loop = Here();
            B({ 0x4C, 0x8B, 0x86 }); D32(L.rig_bones);          // mov r8, [rsi+bones]
            B({ 0x49, 0x83, 0xC0, L.bone_model });              // add r8, model
            B({ 0x48, 0x8D, 0x0C, 0x92 });                      // lea rcx, [rdx+rdx*4]
            B({ 0x48, 0x03, 0x96 }); D32(L.rig_binds);          // add rdx, [rsi+binds]
            B({ 0x48, 0xC1, 0xE1, L.bone_shift });              // shl rcx, shift
            Call("mat_mul");
            if (offset)
                for (int i = 0; i < 14; ++i) B({ 0x90 });       // where the offset is added
            B({ 0x3B, 0xBE }); D32(L.rig_count);                // cmp edi, [rsi+count]
            B({ 0x0F, 0x8C }); D32(loop - (Here() + 4));        // jl loop
            AddRsp(0x28);
            Pop(RDI);
            Pop(RSI);
            Ret();
            End();
        };
        skin("skin_plain", false);
        skin("skin_offset", true);
        Begin("skin_wrapper");
        Push(RBX);
        SubRsp(0x20);
        MovRegReg(RBX, RCX);
        MovRegMem(RCX, RBX, L.driver_rig + (F.skin_rig_mismatch ? 8 : 0));
        MovRegReg(RDX, RAX);
        Call("skin_plain");
        AddRsp(0x20);
        Pop(RBX);
        Ret();
        End();
        BeginLeaf("driver_dtor");
        Ret();
        Begin("driver_other");
        SubRsp(0x28);
        Call("alloc");
        AddRsp(0x28);
        Ret();
        End();
        Begin("driver_update");
        Push(RSI);
        SubRsp(0x40);
        MovRegReg(RSI, RCX);
        MovRegMem(RCX, RSI, L.driver_rig);
        MovRegMem(RAX, RSI, L.driver_node);
        MovRegReg(RDX, RBX);
        B({ 0x48, 0x05 }); D32(L.node_matrix);              // add rax, matrix
        Call("alloc");
        MovRegMem(RCX, RSI, L.driver_rig);
        MovRegReg(RDX, RAX);
        B({ 0x4C, 0x8B, 0xC3 });                            // mov r8, rbx
        Call("skin_offset");
        MovRegReg(RCX, RSI);
        Call("skin_wrapper");
        AddRsp(0x40);
        Pop(RSI);
        Ret();
        End();
        if (F.second_skin_slot) {
            Begin("driver_update_twin");
            SubRsp(0x28);
            Call("skin_wrapper");
            AddRsp(0x28);
            Ret();
            End();
        }
        // Compares each name and stores the bone's index on a match.
        auto names = [&](std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> fields) {
            for (const auto& [str, field] : fields) {
                LeaRip(RDX, str);
                MovRegReg(RCX, RBX);
                Call("alloc");
                B({ 0x85, 0xC0 });                              // test eax, eax
                B({ 0x75, 0x07 });                              // jne past the store
                B({ 0x45, 0x89, 0xB7 }); D32(field);            // mov [r15+field], r14d
            }
            Ret();
        };
        Begin("bone_setup");
        names({ { neck_str, L.rig_neck }, { head_str, L.rig_head } });
        End();
        // Another skeleton's setup naming the head alone.
        Begin("ragdoll_setup");
        names({ { head_str, L.rig_head + 0x40 } });
        End();
    });
    emit.push_back([&] {
        Begin("flow_fn");
        Ret();
        End();
        Begin("other_fn");
        Ret();
        End();
        auto registration = [&](std::uint32_t name, std::uint32_t fn, bool broken) {
            if (broken && mb == "registration_byte") patches.push_back(static_cast<std::uint32_t>(code_.size()));
            B({ 0x48, 0x8D, static_cast<std::uint8_t>(broken && mb == "name_lea" ? 0x0D : 0x05) }); RipTo(name, 0);  // lea rax, [rip+name]
            B({ 0x48, 0x89, 0x44, 0x24, static_cast<std::uint8_t>(broken && mb == "name_store" ? 0x18 : 0x08) });    // mov [rsp+8], rax
            B({ 0x48, 0x8D, static_cast<std::uint8_t>(broken && mb == "fn_lea" ? 0x0D : 0x05) }); RipTo(fn, 0);      // lea rax, [rip+fn]
            B({ 0x48, 0x89, 0x44, 0x24, static_cast<std::uint8_t>(broken && mb == "fn_store" ? 0x18 : 0x10) });      // mov [rsp+10h], rax
        };
        Begin("register_machines");
        SubRsp(0x28);
        registration(machine_str, mb == "fn_outside_text" ? kData + 0x300 : labels_.at("flow_fn"), true);
        // A longer name ending in the machine's, registered to another function.
        registration(decoy_machine_str + 4, labels_.at("other_fn"), false);
        if (mb == "second_fn") registration(machine_str, labels_.at("other_fn"), false);
        AddRsp(0x28);
        Ret();
        End();
        auto dispatch = [&](int m, std::uint8_t field, int moved, bool broken) {
            if (broken && mb == "dispatch_byte") patches.push_back(static_cast<std::uint32_t>(code_.size()));
            if (broken && mb == "rsp") m = moved = RSP;
            if (broken && mb == "machine_r8") m = moved = R8;
            if (broken && mb == "machine_r9") m = moved = R9;
            if (broken && mb == "field_zero") field = 0;
            if (broken && mb == "field_high") field = 0x80;
            const std::uint8_t b = static_cast<std::uint8_t>(m & 7);
            B({ static_cast<std::uint8_t>(m >= 8 ? 0x45 : 0x44), 0x8B,
                static_cast<std::uint8_t>((broken && mb == "state_load" ? 0x40 : 0x48) | b), field });  // mov r9d, [m+state]
            B({ 0x4C, 0x8D, static_cast<std::uint8_t>(broken && mb == "event_lea" ? 0x46 : 0x45), 0xF0 });  // lea r8, [rbp-x]
            B({ static_cast<std::uint8_t>(moved >= 8 ? 0x49 : 0x48), 0x8B, static_cast<std::uint8_t>(0xD0 | (moved & 7)) });  // mov rdx, m
            if (broken && mb == "context_lea") LeaMem(RCX, RBX, machine_context);
            else LeaRip(RCX, machine_context);                                                  // lea rcx, [rip+context]
            B({ 0xFF, static_cast<std::uint8_t>(broken && mb == "call" ? 0xD3 : 0xD0) });  // call rax
        };
        Begin("machine_dispatch");
        Push(RBX);
        SubRsp(0x40);
        MovRegReg(RBX, RCX);
        dispatch(RBX, L.machine_state, mb == "machine_move" ? RDI : RBX, true);
        dispatch(R14, L.machine_state, mb == "machine_move" ? RSI : R14, true);
        // Another object's field handed to the machine function.
        dispatch(RBX, 0x30, RDI, false);
        if (mb == "second_field") dispatch(RBX, static_cast<std::uint8_t>(L.machine_state + 4), RBX, false);
        AddRsp(0x40);
        Pop(RBX);
        Ret();
        End();
    });
    if (L.reverse_order) std::reverse(emit.begin(), emit.end());
    for (auto& e : emit) e();
    for (std::uint32_t at : patches) code_.at(at + F.machine_byte) = F.machine_byte_value;

    // Resolve the rel32 fixups and copy the code in.
    std::memcpy(&image[kText], code_.data(), code_.size());
    for (const Fixup& fx : fixups_) {
        const std::uint32_t target = labels_.at(fx.label);
        W32(fx.at, target - (fx.at + 4));
    }
    if (driver_vt != 0) {
        std::vector<const char*> slots = { "driver_dtor", "driver_other", "driver_update" };
        if (F.second_skin_slot) slots.push_back("driver_update_twin");
        for (std::size_t k = 0; k < slots.size(); ++k) W64(driver_vt + 8 * static_cast<std::uint32_t>(k), pointer_base_ + labels_.at(slots[k]));
    }
    std::sort(pdata_.begin(), pdata_.end());
    for (const auto& p : pdata_) {
        W32(pdata_at_, p[0]); W32(pdata_at_ + 4, p[1]); W32(pdata_at_ + 8, p[2]);
        pdata_at_ += 12;
    }
    const std::uint32_t opt = 0x98;
    W32(opt + 0x70 + 3 * 8, kPdata);
    W32(opt + 0x70 + 3 * 8 + 4, pdata_at_ - kPdata);

    expected.viewManagerUpdate = labels_.at("vm_update");
    expected.updateViewMatrix = labels_.at("update_view_matrix");
    expected.transform = L.transform;
    expected.viewManager = vm_static;
    expected.renderCamera = L.render_camera;
    expected.renderCameraIsPointer = L.held;
    expected.activeController = L.active_controller;
    for (int i = 0; i < 7; ++i)
        if (vt[i] != 0) vtables[std::string("romu::") + controllers[i]] = vt[i];
    using uht::bugbear::profile::Chain;
    paused = {pause_static, {L.pause_object, L.pause_flag}, Chain::Width::U8, {}};
    carCount = {car_count_static, {}, Chain::Width::U32, {}};
    frontEnd = {front_end_flag, {}, Chain::Width::U8, {}};
    raceSession = {session, {}, Chain::Width::U8, {}};
    flowState = {L.machine_state, {}, Chain::Width::U32, {kFlowHashes[0], kFlowHashes[1]}, labels_.at("flow_fn")};
    raceRunning = {gs_static, {L.race_phase}, Chain::Width::U32, {L.phase_countdown, L.phase_countdown + 1}};
    driverRig.driverUpdate = labels_.at("driver_update");
    driverRig.skinBuilds = { labels_.at("skin_plain"), labels_.at("skin_offset") };
    std::sort(driverRig.skinBuilds.begin(), driverRig.skinBuilds.end());
    driverRig.rig = L.driver_rig;
    driverRig.node = L.driver_node;
    driverRig.nodeMatrix = L.node_matrix;
    driverRig.bones = L.rig_bones;
    driverRig.boneStride = 5u << L.bone_shift;
    driverRig.boneModel = L.bone_model;
    driverRig.boneCount = L.rig_count;
    driverRig.neck = L.rig_neck;
    driverRig.head = L.rig_head;
}

}  // namespace bb_fixture
