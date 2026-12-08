// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image.h"
#include "lt.h"

// The engine calls the backend makes, through the interfaces FindInterfaces
// found. Game thread only: they run inside the engine's own render call.
namespace uht::lithtech {

class Engine {
public:
    // `model` is F.E.A.R. 2's ILTModel as discovery checked it, 0 where it was
    // refused; F.E.A.R.'s comes from Connect.
    Engine(std::uintptr_t client, std::uintptr_t renderer, lt::Generation generation, lt::FearLayout fear, std::uintptr_t model)
        : client_(client), renderer_(renderer), generation_(generation), fear_(fear), model_(model) {}

    lt::Generation Generation() const { return generation_; }
    const lt::FearLayout& Fear() const { return fear_; }

    // Asks the client for its timer, model and common interfaces and checks each
    // is the executable's; throws naming the one that is not. Game thread, once.
    // F.E.A.R. 2 has none of them on this backend yet: nothing to connect.
    void Connect(const Module& exe);

    // Whether this is the engine's multiplayer executable; nothing where the
    // executable has no IsMultiplayerExe (F.E.A.R.'s expansions).
    std::optional<bool> MultiplayerExe() const;
    // The running game's mode, a STARTGAME_ value (single player, host, client)
    // or the layout's gameModeNone. F.E.A.R.'s layout only.
    bool GameMode(std::int32_t& mode) const;
    lt::Object ClientObject() const;
    bool GetTransform(lt::Object obj, lt::RigidTransform& out) const;
    bool SetTransform(lt::Object obj, const lt::RigidTransform& tf) const;
    // Radians; x horizontal, y vertical.
    void CameraFov(lt::Object camera, float& x, float& y) const;
    bool Intersect(const lt::IntersectQuery& query, lt::IntersectInfo& info) const;
    // False when the engine has no console variable of that name.
    bool ConsoleFloat(const char* name, float& out) const;
    bool RenderTargetDims(std::uint32_t& w, std::uint32_t& h) const;
    // Whether the game's simulation clock is stopped, which is what its pause
    // does; false when the engine would not say.
    bool SimulationPaused(bool& paused) const;
    // Every object whose bounds touch the box.
    std::vector<lt::Object> ObjectsInBox(const lt::Vector& centre, const lt::Vector& half) const;
    bool ObjectType(lt::Object obj, std::uint32_t& type) const;

    bool Socket(lt::Object model, const char* name, std::uint32_t& socket) const;
    bool SocketTransform(lt::Object model, std::uint32_t socket, lt::Transform& out) const;
    bool Node(lt::Object model, const char* name, std::uint32_t& node) const;
    // Every node's name, in node order.
    std::vector<std::string> NodeNames(lt::Object model) const;
    bool AddNodeControl(lt::Object model, std::uint32_t node, lt::NodeControlFn fn, void* user) const;
    bool RemoveNodeControl(lt::Object model, std::uint32_t node, lt::NodeControlFn fn, void* user) const;
    void DirtyNodes(lt::Object model) const;
    // Whether the model interface is there to call (F.E.A.R. 2's was checked at discovery).
    bool HasModel() const { return model_ != 0; }
    // ILTModel::GetSocket, where F.E.A.R. 2's body is told by the game asking it for its eye's socket.
    void* GetSocketAddress() const;
    // ILTModel::GetSocketTransform, where F.E.A.R. 2's camera reads the body's eye socket.
    void* GetSocketTransformAddress() const;

    // The player object's position (F.E.A.R. 2 reads only this of it).
    bool GetPos(lt::Object obj, lt::Vector& out) const;

    // The renderer's own functions the hooks go on. F.E.A.R. 2 draws the scene
    // from a view it is handed (SceneViewAddress) and has no WorldPosToScreenPos
    // this backend knows.
    void* SceneViewAddress() const;
    void* SceneAgainAddress() const;
    void* RenderSceneAddress() const;
    void* RenderCameraAddress() const;
    void* WorldPosToScreenPosAddress() const;

private:
    // This engine's index of a slot that both layouts have.
    std::size_t Pick(std::size_t fear, std::size_t fear2) const { return generation_ == lt::Generation::Fear2 ? fear2 : fear; }

    std::uintptr_t client_, renderer_;
    lt::Generation generation_;
    lt::FearLayout fear_;
    std::uintptr_t model_ = 0;
    std::uintptr_t timer_ = 0, common_ = 0;
};

}  // namespace uht::lithtech
