// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    // The pose put on between renders for a [[scope]] method (Scopes).
    public sealed partial class CameraRig
    {
        /// <summary>
        /// What a tracked or drawn [[scope]] put on the camera, and what hold = "frame" held on it
        /// from the last render, for UndoScope to put back.
        /// </summary>
        public sealed class ScopePose
        {
            internal Camera Camera;
            internal bool Posed;
            internal bool Lensed;
            internal bool ViewHeld;
            internal bool FovHeld;
            internal Matrix4x4 Projection;
            internal Matrix4x4 NonJittered;
            // Inside, put on by PutHeadOn.
            internal bool Head;
        }

        /// <summary>
        /// Puts the pose on the tracked camera for a [[scope]] method that runs between renders;
        /// null when it is on already, as in an image effect, or there is nothing to put on. drawn: the camera as it is
        /// drawn, the pose on the transform as well as the view matrix and the lens at GameFov
        /// (which the render takes whether or not the pose is on), for game code that only reads
        /// the camera to cull from its transform and lens; else the pose on the view matrix alone
        /// in view_matrix mode, at the game's FOV. onHud: the method places something on the HUD, so it gets the
        /// lens at GameFov too. Inside, the camera sees through the panel that the HUD is on then, and for any other
        /// method all that both eyes see.
        /// </summary>
        public ScopePose ApplyScope(bool drawn, bool onHud)
        {
            Camera cam = _camera;
            if (cam == null || _applied.ContainsKey(cam) || ImageEffects.On(cam)) return null;
            if (Inside && DrawsEye)
            {
                // Another camera of the eye's picture draws.
                PutEyeOn(cam);
                return new ScopePose { Camera = cam, Posed = true };
            }
            if (Inside)
            {
                var head = new ScopePose { Camera = cam, Head = true, ViewHeld = _held.Contains(cam) };
                PutSightBack(new ScopeSight { Seen = SeenInside(onHud), OnTransform = drawn ? OnTransform.Always : OnTransform.Never, ViewHeld = head.ViewHeld });
                return head;
            }
            bool pose = _active;
            // One that a scope around this has it through already is that one's to take off.
            bool fov = StereoLayers.LensAtGameFov(drawn, onHud) && Fov != null && !cam.orthographic && !_fovSaved.ContainsKey(cam);
            if (!pose && !fov) return null;
            var p = new ScopePose { Camera = cam, Posed = pose, Lensed = fov, ViewHeld = _held.Contains(cam), FovHeld = _fovHeld.Contains(cam) };
            if (p.FovHeld)
            {
                p.Projection = cam.projectionMatrix;
                if (GetNonJittered != null) p.NonJittered = GetNonJittered(cam);
            }
            try
            {
                if (pose) Apply(cam, drawn ? OnTransform.Always : OnTransform.Never, atTick: false);
                else ReleaseFovHold(cam);
                // GameFov goes on after the pose, as for a render (OnPreRender).
                if (fov) ApplyFov(cam);
            }
            catch
            {
                UndoScope(p);
                throw;
            }
            return p;
        }

        /// <summary>
        /// Takes a scope's pose off. With hold = "frame" the view and projection the camera held
        /// stay on, so game code later in the frame still projects through the screen.
        /// </summary>
        public void UndoScope(ScopePose p)
        {
            Camera cam = p.Camera;
            if (p.Head)
            {
                _scopeSight = null;
                TakeHeadOff(p.ViewHeld);
                return;
            }
            // Taken off in the opposite order it went on: GameFov, then the pose.
            if (p.Lensed) UndoFov(cam);
            if (p.Posed) Undo(cam, keepView: p.ViewHeld);
            // The clean view read for the pose was the camera before the game's own camera code
            // ran this frame, so the next reader takes it again.
            CameraMoved();
            if (!p.FovHeld || MemberPath.IsNull(cam)) return;
            cam.projectionMatrix = p.Projection;
            if (SetNonJittered != null) SetNonJittered(cam, p.NonJittered);
            _fovHeld.Add(cam);
        }

        /// <summary>Inside, what a tracked or drawn [[scope]] has the camera see.</summary>
        public sealed class ScopeSight
        {
            internal Sight Seen;
            internal OnTransform OnTransform;
            internal bool ViewHeld;
        }

        private ScopeSight _scopeSight;

        /// <summary>Takes that off for a clean [[scope]] the method runs; null where there is none.</summary>
        public ScopeSight LiftSight()
        {
            ScopeSight on = _scopeSight;
            if (on == null) return null;
            _scopeSight = null;
            TakeHeadOff(false);
            return on;
        }

        /// <summary>Puts it on, again after what LiftSight took it off for.</summary>
        public void PutSightBack(ScopeSight sight)
        {
            // The method may have destroyed it.
            if (MemberPath.IsNull(_camera)) return;
            try
            {
                PutHeadOn(sight.Seen, sight.OnTransform);
            }
            catch
            {
                TakeHeadOff(sight.ViewHeld);
                throw;
            }
            _scopeSight = sight;
        }

        /// <summary>What a clean [[scope]] took off one camera that hold = "frame" holds.</summary>
        public struct HeldState
        {
            internal bool View;
            internal Matrix4x4 WorldToCamera;
            internal bool Fov;
            internal Matrix4x4 Projection;
            internal Matrix4x4 NonJittered;
        }

        private readonly HeldViews<Camera, HeldState> _heldViews = new HeldViews<Camera, HeldState>();
        private readonly List<Camera> _heldCameras = new List<Camera>();
        // Cameras drawn or held afresh while a clean scope has the held views off: theirs is newer.
        private readonly HashSet<Camera> _heldAgain = new HashSet<Camera>();

        /// <summary>
        /// Takes the tracked view and the GameFov lens held between renders off each camera, for a
        /// clean [[scope]] method that projects through the camera; null when nothing is held. onHud:
        /// the lens stays, as Unity has laid out the canvas the method places things on by it.
        /// </summary>
        public List<KeyValuePair<Camera, HeldState>> LiftHeld(bool onHud)
        {
            _heldAgain.Clear();
            _heldCameras.Clear();
            _heldCameras.AddRange(_held);
            if (StereoLayers.LensAtGameFov(false, onHud)) return _heldViews.Lift(_heldCameras, MemberPath.IsNull, TakeOffHeldView);
            foreach (Camera c in _fovHeld)
            {
                if (!_heldCameras.Contains(c)) _heldCameras.Add(c);
            }
            return _heldViews.Lift(_heldCameras, MemberPath.IsNull, TakeOffHeld);
        }

        private HeldState TakeOffHeldView(Camera cam)
        {
            var s = new HeldState { View = _held.Contains(cam) };
            if (s.View)
            {
                s.WorldToCamera = cam.worldToCameraMatrix;
                cam.ResetWorldToCameraMatrix();
            }
            return s;
        }

        private HeldState TakeOffHeld(Camera cam)
        {
            HeldState s = TakeOffHeldView(cam);
            s.Fov = _fovHeld.Contains(cam);
            if (s.Fov)
            {
                s.Projection = cam.projectionMatrix;
                if (GetNonJittered != null) s.NonJittered = GetNonJittered(cam);
                ReleaseFovHold(cam);
            }
            return s;
        }

        /// <summary>Puts back what LiftHeld took off, on each camera the rig still holds.</summary>
        public void PutHeldBack(List<KeyValuePair<Camera, HeldState>> lifted) =>
            _heldViews.PutBack(lifted, StillHeld, PutHeldOn);

        // A camera the rig let go of during the method (tracking off, another camera) keeps what it has now.
        private bool StillHeld(Camera cam) =>
            !MemberPath.IsNull(cam) && !_applied.ContainsKey(cam) && (_held.Contains(cam) || ReferenceEquals(cam, _camera));

        private void PutHeldOn(Camera cam, HeldState s)
        {
            if (s.View && _held.Contains(cam) && !_heldAgain.Contains(cam)) cam.worldToCameraMatrix = s.WorldToCamera;
            if (!s.Fov || _fovHeld.Contains(cam)) return;
            cam.projectionMatrix = s.Projection;
            if (SetNonJittered != null) SetNonJittered(cam, s.NonJittered);
            _fovHeld.Add(cam);
        }
    }
}
