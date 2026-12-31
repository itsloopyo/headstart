// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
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
        private readonly CarriedHold _carriedHold = new CarriedHold(1f);

        // What VR throws turns it off for good, and the game's frame goes on.
        private void InVr(Action<Host> step) => InVr((h, s) => s(h), step);

        // The step is handed its argument for the same reason as EachRig's.
        private void InVr<T>(Action<Host, T> step, T arg)
        {
            try
            {
                step(this, arg);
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
            if (_vr.Up) _scopes.Repeat = false;
            if (_scopes.Wait == DrawsEachEye) return;
            _scopes.Wait = DrawsEachEye;
            // What waited for a frame that is no longer drawn for the eyes.
            _scopes.FinishWaiting();
        }

        // What the game does for each eye waits until they are drawn: in VR, and in 3D that keeps the view as in the last frame.
        private bool DrawsEachEye => _vr.Up || (_stereo != null && _stereo.KeepsView);

        // The frame is over, and what was to wait for its eyes has run or does now.
        private void FinishEachEye()
        {
            _scopes.FinishWaiting();
            // The game's scripts may run before the host does in the next frame.
            _scopes.Wait = DrawsEachEye;
            // The left eye's picture in 3D is the game's own frame, so these run in it, and once more for the right one.
            _scopes.Repeat = !_vr.Up && _stereo != null && _stereo.On && !_stereo.KeepsView;
        }

        // Why a game that its own module draws for each eye has no 3D and no VR, or null.
        private string _noComposer;

        private string RefuseVr()
        {
            string pipeline = CameraRig.RenderPipelineName();
            return (pipeline == null ? null : Vr.RefusePipeline(pipeline)) ?? _profile.NoInside ?? _noComposer;
        }

        private readonly List<Camera> _hudCameras = new List<Camera>();
        private readonly SaidOnce<string> _hudCameraSaid = new SaidOnce<string>();
        private Func<List<Camera>> _hudCamerasNow;

        private List<Camera> HudCameras()
        {
            _hudCameras.Clear();
            foreach (MemberPath path in _profile.Stereo.HudCameras)
            {
                PathValue v = path.Evaluate(this, _types);
                if (v.Ok && v.Value is Camera hud) _hudCameras.Add(hud);
                else if (_hudCameraSaid.Add(path.ToString(), v.Detail ?? ""))
                    Log.Line("stereo: [stereo] hud_cameras " + path + (v.Ok ? " reads a " + v.Value.GetType().FullName + ", not a camera" : " unreadable: " + v.Detail));
            }
            return _hudCameras;
        }

        // Before any camera draws.
        private void PrepareVr()
        {
            _vrFlat = _rig.Inside && !_vr.TakeScene(_rig, HudCameras());
            if (_rig.Inside && !_vrFlat)
            {
                _vrTaken = Time.frameCount;
                return;
            }
            _rig.Inside = false;
            _vr.DrawnFlat();
            _aim.Update();
            _scopes.FinishWaiting();
            // The game's cameras draw this frame, so what it calls from here on is for them.
            _scopes.Wait = false;
        }

        private CameraRig.Sight SeenInside(bool hud)
        {
            _rig.CameraMoved();
            _rig.Clean(out Vector3 from, out Quaternion _);
            Quaternion level = _rig.LeanBasis();
            return _vr.SightOf(hud, from + level * _vrRest, level, _rig.InsideScale);
        }

        // How far from the game's camera the eyes are with no lean, in the game's units: [vr] eye_offset_m, less where something is in the way.
        private Vector3 _vrRest;

        private Vector3 VrEyeOffset(float scale)
        {
            double[] o = _profile.Vr.EyeOffsetM;
            return new Vector3((float)o[0], (float)o[1], (float)o[2]) * scale;
        }

        // The frame is drawn.
        private void ShowVr()
        {
            if (_vrTaken != Time.frameCount) _rig.Inside = false;
            // What the game calls while an eye draws is for that eye.
            _scopes.Wait = false;
            try
            {
                bool there = _vr.LookAgain();
                if (!_rig.Inside) _vr.ShowScreen();
                else if (there) DrawVr();
            }
            finally
            {
                FinishEachEye();
                _vr.GiveBack();
            }
            _vr.TakePace();
        }

        private void DrawVr()
        {
            // The game's own code has run since the frame's gates were read. The last picture stays up.
            if (!_vr.StillDraws(_rig) || !VrScale(out float scale) || !VrUpright()) return;
            Player one = _players[0];
            _rig.InsideCarried = _carriedHold.Holds(VrCarried(), Time.time);
            _rig.InsideScale = scale;
            _rig.InsideCorner = Mathf.Max(CameraRig.CornerOf(_vr.Lens(0)(1f, 2f)), CameraRig.CornerOf(_vr.Lens(1)(1f, 2f)));
            _rig.CameraMoved();
            _rig.Clean(out Vector3 from, out Quaternion rotation);
            _vrRest = VrEyeOffset(scale);
            Vector3 head = _vr.Head * scale;
            _rig.LeanNearClip = (float)_profile.Vr.NearClipM * scale;
            _rig.LeanNearFrom = _rig.Camera.nearClipPlane;
            float raise = _vr.Raise * scale;
            var lean = new HeadPose { X = head.x, Y = head.y + raise, Z = head.z };
            if (_settings.CollisionEnabled) lean = one.Lean.Collide(lean, ref _vrRest, ref raise, _rig.Camera, Engine.UnscaledDeltaTime);
            Vr.RaisedBy(raise / scale);
            float field = GlassField();
            Vector3 aim = _aim.Marks || field > 0f ? _aim.VrPoint(from, rotation * Vector3.forward, scale) : Vector3.zero;
            Vr.Glass? glass = field > 0f ? new Vr.Glass { From = from, Turn = rotation, Field = field, Aim = aim } : (Vr.Glass?)null;
            bool drew;
            _drawsEyes = true;
            try
            {
                drew = _vr.DrawEyes(_rig, from, _rig.LeanBasis(), new Vector3(lean.X, lean.Y, lean.Z), _vrRest, scale, glass, _scopes.RunWaiting);
            }
            finally
            {
                _drawsEyes = false;
            }
            if (drew)
            {
                if (_aim.Marks && _profile.Vr.MinReticleM > 0)
                {
                    Vector3 forward = rotation * Vector3.forward;
                    float leanForward = Vector3.Dot(_vr.HeadInWorld - from, forward);
                    float depth = _profile.Vr.ReticleDepth((aim - from).magnitude, scale, leanForward);
                    aim = from + forward * depth;
                }
                _vr.ShowWorld(_aim.Marks, aim);
            }
            // Only now is the HUD's panel where the next frame has it, which the game's scripts lay their marks out for before
            // the host runs again.
            _rig.Hold();
        }

        // 0 where the player looks through no glass.
        private float GlassField()
        {
            if (_profile.Vr.Glass.Count == 0) return 0f;
            bool through;
            float hip;
            try
            {
                through = _gates.AllTruthy(_profile.Vr.Glass);
                hip = (float)ZoomBase();
            }
            catch (Exception e)
            {
                // The game's own code, which the paths call.
                if (_logged.Add("vr glass")) Log.Line("vr: [vr] glass or [zoom] base threw " + (e.InnerException ?? e) + "; nothing is magnified while it does");
                return 0f;
            }
            return Vr.GlassField(_rig.Camera.fieldOfView, through, _rig.FovAiming, hip);
        }

        // [players]: another one's view is on the screen beside player one's.
        private bool SharesScreen()
        {
            for (int i = 1; i < _players.Count; i++)
            {
                Camera cam = _players[i].Rig.Camera;
                if (cam == null || !cam.enabled || !cam.gameObject.activeInHierarchy) continue;
                if (_logged.Add("vr shares")) Log.Line("vr: the screen has several players' views on it, so the picture is flat while it does");
                return true;
            }
            return false;
        }

        private bool VrScale(out float scale)
        {
            scale = (float)_profile.Vr.Scale;
            if (_profile.Vr.ScalePath == null) return true;
            return VrPath("scale", _profile.Vr.ScalePath, v => (float)Gates.Number(v), s => s > 0f, out scale);
        }

        private bool VrCarried()
        {
            foreach (MemberPath path in _profile.Vr.Carried)
            {
                string why;
                try
                {
                    PathValue v = path.Evaluate(this, _types);
                    if (v.Ok && Gates.Truthy(v.Value)) return true;
                    if (v.Ok) continue;
                    why = "is unreadable: " + v.Detail;
                }
                catch (Exception e)
                {
                    // The game's own code, which the path calls.
                    why = "threw " + (e.InnerException ?? e);
                }
                if (_logged.Add("vr carried " + path)) Log.Line("vr: [vr] carried " + path + " " + why + "; it does not hold until it reads");
            }
            return false;
        }

        // Null while the player stands on nothing, as in a jump.
        private Transform VrGround()
        {
            string why;
            try
            {
                PathValue v = _profile.Vr.Ground.Evaluate(this, _types);
                if (v.Status == PathStatus.Null) return null;
                if (v.Ok && v.Value is Component c) return c.transform;
                why = v.Ok ? "is a " + v.Value.GetType().Name + ", not a component" : "is unreadable: " + v.Detail;
            }
            catch (Exception e)
            {
                // The game's own code, which the path calls.
                why = "threw " + (e.InnerException ?? e);
            }
            if (_logged.Add("vr ground")) Log.Line("vr: [vr] ground " + _profile.Vr.Ground + " " + why + "; the view does not turn with it until it reads");
            return null;
        }

        // Hands the rig which way is up for the player.
        private bool VrUpright()
        {
            Vector3 up = Vector3.up;
            if (_profile.Vr.Up == VrUp.Path && !VrPath("up", _profile.Vr.UpPath, v => (Vector3)v, u => u.sqrMagnitude > 1e-6f, out up)) return false;
            _rig.InsideUp = _profile.Vr.UpIsCameras(_rig.ForceLocalYaw) ? (Vector3?)null : up;
            return true;
        }

        // False where a path of [vr] does not read now, as while a level is changed for another.
        private bool VrPath<T>(string key, MemberPath path, Func<object, T> read, Func<T, bool> good, out T value)
        {
            value = default(T);
            string why;
            try
            {
                PathValue v = path.Evaluate(this, _types);
                if (v.Ok) value = read(v.Value);
                if (v.Ok && good(value)) return true;
                why = v.Ok ? "reads " + value : "is unreadable: " + v.Detail;
            }
            catch (Exception e)
            {
                // The game's own code, which the path calls.
                why = "threw " + (e.InnerException ?? e);
            }
            if (_logged.Add("vr " + key)) Log.Line("vr: [vr] " + key + " " + path + " " + why + "; the picture is flat while it does");
            return false;
        }
    }
}
