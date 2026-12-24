// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    // The player inside the game with a VR headset on (Vr): what each step of the frame does about it.
    public sealed partial class Host
    {
        // The frame whose scene was last left to the eyes. A callback of the game's that throws can keep PrepareVr from running.
        private int _vrTaken = -1;
        // In play and with the head known, no scene could be left to the eyes in the last frame.
        private bool _vrFlat;

        // What VR throws turns it off for good, and the game's frame goes on.
        private void InVr(Action<Host> step)
        {
            try
            {
                step(this);
            }
            catch (Exception e)
            {
                LogFirst("VR", e);
                _rig.Inside = false;
                _vr.Fail(e);
            }
        }

        private void BeginVr()
        {
            if (_vr.BeginFrame())
            {
                _players[0].Lean.Reset();
                if (_vr.Up)
                {
                    WatchEndOfFrame();
                    _stereo?.Rest();
                }
            }
            if (_scopes.Wait == _vr.Up) return;
            _scopes.Wait = _vr.Up;
            // What waited for a frame that is no longer drawn for the eyes.
            RunWaiting();
        }

        private string RefuseVr() =>
            CameraRig.RenderPipeline() != null ? "it draws through " + CameraRig.RenderPipelineName() + ", and only Unity's own pipeline can be drawn for each eye"
            : _profile.NoInside;

        private void RunWaiting()
        {
            _scopes.RunWaiting();
            _scopes.ForgetWaiting();
        }

        // Before any camera draws.
        private void PrepareVr()
        {
            _vrFlat = _rig.Inside && !_vr.TakeScene(_rig);
            if (_rig.Inside && !_vrFlat)
            {
                _vrTaken = Time.frameCount;
                return;
            }
            _rig.Inside = false;
            _aim.Update();
            RunWaiting();
        }

        // The frame is drawn.
        private void ShowVr()
        {
            if (_vrTaken != Time.frameCount) _rig.Inside = false;
            try
            {
                bool there = _vr.LookAgain();
                if (!_rig.Inside) _vr.ShowScreen();
                else if (there) DrawVr();
                else _scopes.RunWaiting();
            }
            finally
            {
                _scopes.ForgetWaiting();
                _vr.GiveBack();
            }
            _vr.TakePace();
        }

        private void DrawVr()
        {
            // The game's own code has run since the frame's gates were read. The last picture stays up.
            if (!_vr.StillDraws(_rig) || !VrScale(out float scale))
            {
                _scopes.RunWaiting();
                return;
            }
            Player one = _players[0];
            _rig.InsideScale = scale;
            _rig.InsideCorner = Mathf.Max(CameraRig.CornerOf(_vr.Lens(0)(1f, 2f)), CameraRig.CornerOf(_vr.Lens(1)(1f, 2f)));
            _rig.CameraMoved();
            _rig.Clean(out Vector3 from, out Quaternion _);
            Vector3 head = _vr.Head * scale;
            _rig.LeanNearClip = 0f;
            var lean = new HeadPose { X = head.x, Y = head.y, Z = head.z };
            if (_settings.CollisionEnabled) lean = one.Lean.Collide(lean, _rig.Camera, Engine.UnscaledDeltaTime);
            Vector3 aim = _aim.Marks ? _aim.Point() : Vector3.zero;
            if (_vr.DrawEyes(_rig, from, _rig.LeanBasis(), new Vector3(lean.X, lean.Y, lean.Z), scale, _scopes.RunWaiting)) _vr.ShowWorld(_aim.Marks, aim);
        }

        // False where the path does not read now, as while a level is changed for another.
        private bool VrScale(out float scale)
        {
            VrSection s = _profile.Vr;
            scale = (float)s.Scale;
            if (s.ScalePath == null) return true;
            string why;
            try
            {
                PathValue v = s.ScalePath.Evaluate(this, _types);
                scale = v.Ok ? (float)Gates.Number(v.Value) : 0f;
                if (scale > 0f) return true;
                why = v.Ok ? "reads " + scale : "is unreadable: " + v.Detail;
            }
            catch (Exception e)
            {
                // The game's own code, which the path calls.
                why = "threw " + (e.InnerException ?? e);
            }
            if (_logged.Add("vr scale")) Log.Line("vr: [vr] scale " + s.ScalePath + " " + why + "; the picture is flat while it does");
            return false;
        }
    }
}
