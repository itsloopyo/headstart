// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <Windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "eyes_discovery.h"

namespace uht::saber::gs::eyes {

template <class T>
T Read(const void* at, std::size_t offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(at) + offset, sizeof value);
    return value;
}
template <class T>
void Write(void* at, std::size_t offset, const T& value) {
    std::memcpy(static_cast<std::uint8_t*>(at) + offset, &value, sizeof value);
}

// The engine's own set of pictures for views of a size: which one is the `which`th of that size past the first set, which is
// the game's. One that is missing is added by the engine, with the larger ones among its pictures where the game's own set of that
// size has them. Throws where it adds none.
int RowFor(const EyesCode& code, std::uintptr_t base, int width, int height, int which);
// The same, or -1 where there is none.
int FindRow(const EyesCode& code, std::uintptr_t base, int width, int height, int which);
// Whether the engine has made all its pictures anew since, as it does for another resolution or upscaler. What RowFor added went with
// them then, and is forgotten.
bool RowsGone(const EyesCode& code, std::uintptr_t base);
// Takes away those that RowFor added, but for the ones of this size.
void DropRows(const EyesCode& code, std::uintptr_t base, int width, int height);
// Puts a row in the place of the game's own, which much of the engine takes the size of a view from, and with the same again back.
void SwapRows(const EyesCode& code, std::uintptr_t base, int row);

// Whether an eye has a set of pictures of its own. The left one is drawn on the game's own where neither has another size (`sized`),
// and then goes on from the game's last view and the game from its last: the engine holds one picture of a kind for a set at a time,
// and does not come out of giving back one that it has back already.
constexpr bool HasOwnRow(int eye, bool sized) { return sized || eye != 0; }

// What a picture of an eye's own set is to be called, for the name that the engine gives it. The engine never has two sets of one size
// and answers a name that it knows with the picture that has it, so that both eyes would be drawn on the same ones. A picture that
// is named for no size is of no set and keeps its name.
std::string NameForEye(std::string_view name, int eye);

// What the engine keeps of an eye's view for the next frame, which is neither the other eye's nor the game's. The pictures among it
// go with their row.
class Kept {
public:
    Kept(const EyesCode& code, std::uintptr_t base) : code_(code), base_(base), clouds_(code.cloudsTo - code.cloudsFrom), view_((code.next - code.last) / sizeof(void*)) {}
    // Around DrawView for the eye.
    void Before(std::uint8_t* renderer);
    void After(std::uint8_t* renderer);
    // The engine has its pictures back on the row that they are of, or -1 where that is gone, and the next view starts afresh.
    void LetGo(int row);
    // Whether the engine has made its pictures anew since the eye was drawn, as for another setting. The sets of the eyes' sizes are
    // still there, with other pictures in them.
    bool MadeAnew() const { return Taken(held_).size() != held_.size(); }

private:
    void SwapClouds();
    // Those that the engine has handed out and not had back.
    std::vector<void*> Taken(const std::vector<void*>& of) const;
    const EyesCode code_;
    const std::uintptr_t base_;
    std::vector<std::uint8_t> clouds_;
    std::vector<void*> view_;
    std::vector<void*> held_;  // of both, those that were handed out once the eye was drawn
};

// Copies what the engine draws, among its own Direct3D 12 commands. Throws std::runtime_error for what cannot be copied.
class EyePictures {
public:
    EyePictures(const EyesCode& code, std::uintptr_t base) : code_(code), base_(base) {}

    // The thread that draws. `eye` 0 is the left one. Answers whether both are of one size and have come since the last left.
    bool Take(std::uint8_t* picture, int eye);
    // The back buffer with nothing on it.
    void Wipe();
    std::uint8_t* BackBuffer() const;
    ID3D12Resource* Resource(const std::uint8_t* picture) const { return Read<ID3D12Resource*>(picture, code_.native); }

    // Once nothing is taken any more. The graphics card is done with them some Presents later.
    void LetGo();

    // The thread that presents, once for each Present: both eyes next to each other, in the COMMON state.
    Microsoft::WRL::ComPtr<ID3D12Resource> Presenting();

private:
    // The commands being recorded, with `picture` in `state`.
    ID3D12GraphicsCommandList* Record(std::uint8_t* picture, D3D12_RESOURCE_STATES state) const;

    const EyesCode code_;
    const std::uintptr_t base_;
    int took_ = 0;  // a bit for each eye
    std::mutex lock_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12Resource> eyes_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> targets_;
    // What the graphics card may still be reading, and the Present it is let go of at.
    std::deque<std::pair<Microsoft::WRL::ComPtr<ID3D12Resource>, std::uint64_t>> spent_;
    std::uint64_t presents_ = 0;
};

}  // namespace uht::saber::gs::eyes
