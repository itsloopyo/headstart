// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    // GameFov: the player's own field of view, on the rig's camera and the layers drawn with it.
    public sealed partial class CameraRig
    {
        /// <summary>GameFov on this rig's camera (the primary rig's only); null where it is not drawn.</summary>
        public FovOverride Fov;
        /// <summary>The player's GameFov, vertical degrees; 0 for the game's own.</summary>
        public double GameFov;
        /// <summary>The sights are up this frame, which keeps a scope out of the un-zoomed FOV.</summary>
        public bool FovAiming;
        private int _fovFrame = -1;
        private float _fovFor = -1f;
        private float _fovDrawn;
        // The game's FOV of each camera GameFov is on until its post-render.
        private readonly Dictionary<Camera, float> _fovSaved = new Dictionary<Camera, float>();
        // hold = "frame": cameras left on the projection they were drawn through until their next
        // render.
        private readonly HashSet<Camera> _fovHeld = new HashSet<Camera>();

        /// <summary>The game's un-zoomed FOV setting this frame, vertical degrees; 0 when the profile reads none.</summary>
        public double SettingFovBase { get; set; }

        // The rig camera's FOV before GameFov, put on or not: posed (first person's or the swoop's
        // lens) even where a layer camera draws before it.
        private float MainGameFov()
        {
            if (_camera == null) return -1f;
            return _fovSaved.TryGetValue(_camera, out float game) ? game : PosedFov(_camera);
        }

        /// <summary>
        /// The vertical FOV the camera is drawn at this frame at GameFov, for `posedFov`, the FOV
        /// the pose leaves it at (DrawnFov for the tracked camera): the same for the reticle's
        /// projection after LateUpdate and for the render.
        /// </summary>
        public float GameFovDrawn(float posedFov)
        {
            if (Fov == null) return posedFov;
            // The game's setting, where the profile reads one. In first person at the profile's FOV,
            // that FOV is the un-zoomed one GameFov replaces, and in a swoop to it the un-zoomed
            // one goes there with the flight.
            Fov.Base = SettingFovBase;
            double own = FirstPerson != null && _active ? FirstPerson.Section.Fov : 0;
            if (!(own > 0)) Fov.SetOwn(0, 0);
            else if (_flying) Fov.SetOwn(own, FlightShare(_flightGameFov, (float)own, _flownFov));
            else Fov.SetOwn(own, _firstPersonView ? 1 : 0);
            if (_fovFrame == Time.frameCount && _fovFor == posedFov) return _fovDrawn;
            double dt = _fovFrame < 0 ? 0.0 : Math.Min(Engine.UnscaledDeltaTime, 0.1f);
            if (_fovFrame == Time.frameCount) dt = 0.0;
            _fovFrame = Time.frameCount;
            _fovFor = posedFov;
            // A swoop's flown FOV is kept out of the un-zoomed reference, as the sights are.
            _fovDrawn = (float)Fov.Draw(posedFov, GameFov, FovAiming || _flying, dt);
            return _fovDrawn;
        }

        /// <summary>In a swoop to or from a [first_person] fov, how far its FOV is from the game camera's (0) to that fov (1); else 0.</summary>
        public double FlownShare
        {
            get
            {
                double own = FirstPerson != null ? FirstPerson.Section.Fov : 0;
                return _flying && own > 0 ? FlightShare(_flightGameFov, (float)own, _flownFov) : 0;
            }
        }

        // How far a swoop's FOV is from the game camera's (0) to first person's (1): the swoop eases
        // the tangent of the half angle (native/common/src/swoop.h), so it is read back from there.
        private static double FlightShare(float gameFov, float ownFov, float flownFov)
        {
            double g = Math.Tan(gameFov * Mathf.Deg2Rad / 2);
            double span = Math.Tan(ownFov * Mathf.Deg2Rad / 2) - g;
            if (Math.Abs(span) < 1e-6) return 1;
            return (Math.Tan(flownFov * Mathf.Deg2Rad / 2) - g) / span;
        }

        // The FOV the pose leaves `cam` at for the render, before GameFov: DrawnFov (the flown
        // one in a swoop, the profile's in first person, else the game's own) for the tracked
        // camera while the pose is on.
        private float PosedFov(Camera cam)
        {
            if (!ReferenceEquals(cam, _camera) || !_active) return cam.fieldOfView;
            return DrawnFov;
        }

        /// <summary>The projection the camera draws this frame through, the pose's FOV and GameFov included.</summary>
        public Matrix4x4 DrawnProjection(Camera cam)
        {
            // GameFov already on (put on at the tick): the camera's own projection is the drawn one.
            if (_fovSaved.ContainsKey(cam)) return cam.projectionMatrix;
            // First person and the swoop draw at their own lens, put on the camera only for its
            // render, which resets the projection to it (Apply).
            if (ReferenceEquals(cam, _camera) && (FirstPersonView || Flying))
                return Matrix4x4.Perspective(GameFovDrawn(DrawnFov), cam.aspect, cam.nearClipPlane, cam.farClipPlane);
            if (cam.orthographic) return cam.projectionMatrix;
            float own = cam.fieldOfView;
            float drawn = GameFovDrawn(PosedFov(cam));
            // A held projection is the last render's.
            if (drawn == own && !_fovHeld.Contains(cam)) return cam.projectionMatrix;
            return Matrix4x4.Perspective(drawn, cam.aspect, cam.nearClipPlane, cam.farClipPlane);
        }

        private void ApplyFov(Camera cam)
        {
            if (Inside || Fov == null || cam.orthographic || MemberPath.IsNull(cam)) return;
            // A second pre-render with no post between would read the drawn FOV as the game's.
            if (_fovSaved.ContainsKey(cam)) return;
            float game = cam.fieldOfView;
            float drawn = GameFovDrawn(game);
            if (drawn == game) return;
            _fovSaved[cam] = game;
            cam.fieldOfView = drawn;
            // A projection set before the render (temporal antialiasing's jitter) was built from
            // the game's FOV, and the render keeps it.
            ResetProjection(cam);
        }

        private void UndoFov(Camera cam)
        {
            if (!_fovSaved.TryGetValue(cam, out float game)) return;
            _fovSaved.Remove(cam);
            if (MemberPath.IsNull(cam)) return;
            cam.fieldOfView = game;
            ResetProjection(cam);
        }

        private void ReleaseFovHold(Camera cam)
        {
            if (!_fovHeld.Remove(cam) || MemberPath.IsNull(cam)) return;
            ResetProjection(cam);
        }

        private void ReleaseFovHolds()
        {
            foreach (Camera c in new List<Camera>(_fovHeld)) ReleaseFovHold(c);
        }
    }
}
