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
        // Why the game's world is not drawn for the eyes, when it never is: the picture in the headset is flat.
        private string _vrFlat;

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
                    _vrFlat = _profile.Players != null ? "the game draws for several players"
                        : CameraRig.RenderPipeline() != null ? "the game draws through " + CameraRig.RenderPipelineName() + ", and only Unity's own pipeline can be drawn for each eye"
                        : null;
                    if (_vrFlat != null) Log.Line("vr: the picture is flat, as " + _vrFlat);
                }
            }
            if (_scopes.Wait == _vr.Up) return;
            _scopes.Wait = _vr.Up;
            // What waited for a frame that is no longer drawn for the eyes.
            RunWaiting();
        }

        private void RunWaiting()
        {
            _scopes.RunWaiting();
            _scopes.ForgetWaiting();
        }

        // Before any camera draws.
        private void PrepareVr()
        {
            if (_rig.Inside && _vr.TakeScene(_rig)) return;
            _rig.Inside = false;
            _aim.Update();
            RunWaiting();
        }

        // The frame is drawn.
        private void ShowVr()
        {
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
            Player one = _players[0];
            float scale = VrScale();
            _rig.InsideScale = scale;
            _rig.InsideCorner = Mathf.Max(CameraRig.CornerOf(_vr.Lens(0)(1f, 2f)), CameraRig.CornerOf(_vr.Lens(1)(1f, 2f)));
            // The game's own code has moved its camera since the frame's gates were read.
            _rig.CameraMoved();
            _rig.Clean(out Vector3 from, out Quaternion _);
            Vector3 head = _vr.Head * scale;
            _rig.LeanNearClip = 0f;
            var lean = new HeadPose { X = head.x, Y = head.y, Z = head.z };
            if (_settings.CollisionEnabled) lean = one.Lean.Collide(lean, _rig.Camera, Engine.UnscaledDeltaTime);
            Vector3 aim = _aim.Marks ? _aim.Point() : Vector3.zero;
            _vr.DrawEyes(_rig, from, _rig.LeanBasis(), new Vector3(lean.X, lean.Y, lean.Z), scale, _scopes.RunWaiting);
            _vr.ShowWorld(_aim.Marks, aim);
        }

        private float VrScale()
        {
            VrSection s = _profile.Vr;
            if (s.ScalePath == null) return (float)s.Scale;
            PathValue v = s.ScalePath.Evaluate(this, _types);
            if (!v.Ok) throw new InvalidOperationException("[vr] scale " + s.ScalePath + " is unreadable: " + v.Detail);
            var scale = (float)Gates.Number(v.Value);
            if (!(scale > 0f)) throw new InvalidOperationException("[vr] scale " + s.ScalePath + " reads " + scale);
            return scale;
        }
    }
}
