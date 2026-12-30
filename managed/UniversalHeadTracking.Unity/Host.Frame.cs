// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Globalization;
using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Data;
using CameraUnlock.Core.Tracking;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    // The host's frame: Tick from Update (settings edits, hotkeys), Frame from LateUpdate (the
    // gates, the pose and what follows it).
    public sealed partial class Host
    {
        private void Tick()
        {
            ApplyEdits();
            _hotkeys.Poll();
            if (_hotkeys.Toggle) ToggleTracking();
            if (_hotkeys.CycleTrackingMode) CycleTrackingMode();
            if (_hotkeys.YawMode) ToggleYawMode();
            if (_hotkeys.AimMode) CycleAimMode();
            if (_hotkeys.FirstPerson) ToggleFirstPerson();
            _scopes.Update();
            if (_imageEffects.LookNow())
            {
                foreach (Player p in _players) _imageEffects.Look(p.Rig);
            }
            _controls?.Update();
            _holds?.Update();
            _itemHolds?.Update();
            foreach (Player p in _players)
            {
                bool receiving = p.Receiver.IsReceiving;
                if (receiving == p.WasReceiving) continue;
                p.WasReceiving = receiving;
                Log.Line(p.Label + (receiving ? "tracker: data arriving" : "tracker: data stopped"));
            }
        }

        private void ApplyEdits()
        {
            if (!EditWatch.TakeEdit()) return;
            Settings again = Settings.Reread();
            if (again != null) Apply(again);
            // Read until the files hold what was last read: changed but not readable yet
            // (Headstart mid-write, a scanner holding it), or edited while Reload read, and no
            // further notification may come, so the next frame tries again.
            else if (Settings.FileChanged()) EditWatch.Again();
        }

        private void ToggleTracking()
        {
            _enabled = !_enabled;
            Log.Line("hotkey: head tracking " + (_enabled ? "on" : "off"));
        }

        private void CycleTrackingMode()
        {
            TrackingMode mode = _players[0].Session.CycleMode();
            for (int i = 1; i < _players.Count; i++) _players[i].Session.Mode = mode;
            Log.Line("hotkey: tracking mode " + mode);
            TrackingModeChannels.Encode(mode, out bool rotation, out bool position);
            Settings.Save("[General] RotationEnabled, PositionEnabled", s =>
            {
                s.RotationEnabled = rotation;
                s.PositionEnabled = position;
            });
        }

        private void ToggleYawMode()
        {
            if (_profile.WorldSpaceYaw.HasValue)
            {
                Log.Line("hotkey: yaw mode is pinned by " + _profile.Source + " ([view] yaw_mode), so the key does nothing here");
                return;
            }
            bool world = !_rig.WorldSpaceYaw;
            foreach (Player p in _players) p.Rig.WorldSpaceYaw = world;
            Log.Line("hotkey: yaw " + (world ? "about world up" : "about the camera's own up"));
            Settings.Save("[General] WorldSpaceYaw", s => s.WorldSpaceYaw = world);
        }

        private void CycleAimMode()
        {
            AimMode mode = AimModes.Next(_players[0].Shaper.AimMode);
            foreach (Player p in _players) p.Shaper.AimMode = mode;
            Log.Line("hotkey: " + AimModes.Label(mode));
            Settings.SaveAimMode(mode);
        }

        private void ToggleFirstPerson()
        {
            bool on = !_rig.FirstPerson.On;
            _firstPersonOn = on;
            foreach (Player p in _players)
            {
                if (p.Rig.FirstPerson != null) p.Rig.FirstPerson.On = on;
            }
            Log.Line("hotkey: first person " + (on ? "on" : "off"));
        }

        // The view is at the character's eye, or on its way there or back.
        private bool _atEye;

        private void Frame()
        {
            float dt = Engine.UnscaledDeltaTime;
            foreach (Module m in _modules) m.BeginFrame();
            Camera cam;
            if (_profile.Players != null)
            {
                AssignPlayers();
                cam = _rig.Camera;
            }
            else
            {
                cam = _rig.Resolve();
            }
            _widescreen?.Frame(cam, _settings.Widescreen);
            Player one = _players[0];
            _gates.InHeadset = _vr.KnowsHead;
            SharedHolds(cam, out string shared, out string sharedFirstPerson);
            string settling = Settling(one, cam);
            string scene = settling ?? shared ?? one.ItemBlocked;
            _inPlay = scene == null;
            float scale = 1f;
            _rig.Inside = _inPlay && _vr.KnowsHead && !SharesScreen() && VrScale(out scale) && VrUpright();
            _rig.InsideScale = scale;
            // The HUD's marks are placed before DrawVr reads it again.
            _rig.InsideCarried = _rig.Inside && _carriedHold.Holds(VrCarried(), Time.time);
            if (_profile.Vr.Ground != null) Vr.StandOn(_rig.Inside ? VrGround() : null);
            // Before the host reads the rig's clean view this frame (the lean's collision does). An eye
            // [[scope]] run from the game's Update reads it earlier, with last frame's hold.
            bool firstPersonHeld = (settling ?? sharedFirstPerson ?? one.ItemBlockedFirstPerson) != null;
            if (_rig.FirstPerson != null) _rig.FirstPersonHeld = firstPersonHeld;
            bool aiming = Aiming();
            // Read only in play: some games build their settings object on first read.
            double zoomBase = scene == null ? ZoomBase() : 0;
            float scaleTarget = scene == null ? ScaleTarget(cam.transform) : 1f;
            if (_profile.CameraYaw.Count > 0) FollowCameraYaw(cam != null ? cam.transform : null);
            _scale = Mathf.Lerp(_scale, scaleTarget, 1f - Mathf.Exp(-ScaleEaseRate * dt));

            _rig.CheckWeapons(_hold);
            string reason = scene ?? (_vr.Up ? (_rig.Inside && !_vrFlat ? "the player's head is in the game itself" : "the picture in the VR headset is flat") : !_enabled ? "head tracking toggled off" : null);
            bool hasPose = one.Session.Update(dt);
            reason = reason ?? (!hasPose ? "no tracker data yet" : null);
            HeadPose head = default(HeadPose);
            bool drawing = false;
            if (!_vr.Up) head = Shape(one, cam, hasPose, reason == null, aiming, zoomBase, dt, out drawing);
            // A frame a gate holds (a menu, a load, a scripted camera) is kept out of GameFov's
            // un-zoomed reference too: its camera is not the play camera.
            _rig.FovAiming = aiming || scene != null;
            // GameFov applies in menus too: the setting last read in play stays its base there, so
            // the picture does not jump as a menu opens.
            if (scene == null) _settingFovBase = zoomBase;
            _rig.SettingFovBase = _settingFovBase;
            bool firstPerson = Present(one, cam, head, drawing, firstPersonHeld, out bool flying);
            _atEye = firstPerson || flying;

            // Compared before the line is built, so a frame in a menu makes no string.
            string clean = drawing && reason == null ? null : reason ?? "easing off";
            if (!_viewLogged || clean != _lastClean)
            {
                _viewLogged = true;
                _lastClean = clean;
                Log.Line(clean == null ? "view: head pose applied" : "view: clean view, " + clean);
            }
            if (drawing && reason == null) LogPose(head);

            for (int i = 1; i < _players.Count; i++) UpdatePlayer(_players[i], shared, sharedFirstPerson, zoomBase, dt);

            // Read first: a turn inside a headset reads the camera anew, which moves the swoop on.
            bool nearEye = flying && _rig.FlyingNearEye;
            // Inside a headset the head is not on the cameras (drawing), and still turns the character's.
            bool headTurns = drawing || (_rig.Inside && !_vrFlat);
            _body.TurnHead(headTurns);
            // With [first_person], what [hide] names is hidden only while the view is at the eye,
            // so the character stays whole in the game's own camera and through the swoop.
            _body.HideOwnHead(_profile.FirstPerson != null ? firstPerson : drawing || firstPerson || _rig.Inside);
            // The head stays shrunk while the swoop is close to the eye, so neither end of the
            // flight passes through it.
            // A body on $item is shrunk by each player's rig while its own camera renders.
            if (_rig.FirstPerson != null && !_rig.FirstPerson.OnItem) _rig.FirstPerson.ShrinkHead(firstPerson || nearEye);
            _online?.Update(headTurns);
            _aim.Update();
            Marker.Show(_rig.Active && _aim.OnScreen, _aim.Ndc, one.Shaper.MarkerOpacity);
            foreach (Module m in _modules) m.LateUpdate(headTurns, head);
            _controls?.LateUpdate();
            _holds?.LateUpdate();
        }

        // What holds the whole view back (the game is not in play) apart from what holds
        // only the head pose back: first person stays on without a tracker.
        // `shared` holds every player's view; a gate read on player one's item holds its own.
        // With no camera for player one the gates are not read, and the others are held too.
        // `sharedFirstPerson` is the same for first person, which takes the cutscene gates its
        // own way (Gates.Check).
        private void SharedHolds(Camera cam, out string shared, out string sharedFirstPerson)
        {
            bool marked = false;
            shared = cam == null ? "no camera for player one" : _gates.Blocked(cam.transform, false, ref marked);
            sharedFirstPerson = cam == null || !marked ? shared : _gates.Blocked(cam.transform, true, ref marked);
            if (cam == null || (shared != null && sharedFirstPerson != null)) return;
            string module = null;
            foreach (Module m in _modules)
            {
                module = m.Blocked();
                if (module != null) break;
            }
            shared = shared ?? module;
            sharedFirstPerson = sharedFirstPerson ?? module;
        }

        private static string Settling(Player p, Camera cam) =>
            cam == null ? "no camera"
            : Engine.UnscaledTime - p.CameraSince < CameraSettleSeconds ? "camera settling after a change"
            : null;

        // Whether the sights are up: any [ads] aiming path or any module's aim test. Every one is
        // read each frame.
        private bool Aiming()
        {
            bool aiming = false;
            if (_profile.Ads != null)
            {
                foreach (MemberPath p in _profile.Ads.Aiming)
                {
                    PathValue v = p.Evaluate(this, _types);
                    if (v.Ok && Gates.Truthy(v.Value)) aiming = true;
                }
            }
            foreach (Module m in _modules)
            {
                if (m.AimTest && m.Aiming()) aiming = true;
            }
            return aiming;
        }

        // Another local player: the shared gates (`shared`, and `sharedFirstPerson` for first person,
        // the toggle), the gates on its own item, its own tracker, camera, lean and, with a body on
        // $item, first person.
        private void UpdatePlayer(Player p, string shared, string sharedFirstPerson, double zoomBase, float dt)
        {
            bool hasPose = p.Session.Update(dt);
            Camera cam = p.Rig.Camera;
            string settling = Settling(p, cam);
            string scene = settling ?? shared ?? p.ItemBlocked;
            // Before anything reads the rig's clean view this frame (the lean's collision does).
            bool firstPersonHeld = (settling ?? sharedFirstPerson ?? p.ItemBlockedFirstPerson) != null;
            if (p.Rig.FirstPerson != null) p.Rig.FirstPersonHeld = firstPersonHeld;
            string reason = scene ?? (!_enabled ? "head tracking toggled off" : !hasPose ? "no tracker data yet" : null);
            HeadPose head = Shape(p, cam, hasPose, reason == null, false, zoomBase, dt, out bool drawing);
            Present(p, cam, head, drawing, firstPersonHeld, out bool _);
            p.Aim?.Update();
        }

        // Hands a player's rig what it draws this frame. Whether the view is at the character's
        // eye; `flying` while the swoop is under way.
        private static bool Present(Player p, Camera cam, HeadPose head, bool drawing, bool firstPersonHeld, out bool flying)
        {
            CameraRig rig = p.Rig;
            bool hasFirstPerson = cam != null && rig.FirstPerson != null;
            bool firstPerson = !firstPersonHeld && hasFirstPerson && rig.FirstPerson.On;
            // The swoop out runs on with first person off and the tracker off.
            flying = hasFirstPerson && rig.Flying;
            rig.Head = head;
            rig.Active = !rig.Inside && (drawing || firstPerson || flying);
            rig.Hold();
            firstPerson = firstPerson && rig.FirstPersonView;
            if (firstPerson != p.WasFirstPerson)
            {
                p.WasFirstPerson = firstPerson;
                Log.Line(p.Label + (firstPerson ? "first person: the view is from the character's eyes" : "first person: the game's own view"));
            }
            return firstPerson;
        }

        // The pose a player's rig draws this frame, or the default pose when nothing is drawn.
        private HeadPose Shape(Player p, Camera cam, bool hasPose, bool open, bool aiming, double zoomBase, float dt, out bool drawing)
        {
            HeadPose head = default(HeadPose);
            p.Rig.LeanNearClip = 0f;
            if (hasPose)
            {
                TrackingPose r = p.Session.Rotation;
                Vec3 o = p.Session.PositionOffset;
                head = new HeadPose { Yaw = r.Yaw, Pitch = r.Pitch, Roll = r.Roll, X = -o.X, Y = o.Y, Z = -o.Z };
            }
            p.Shaper.ZoomBase = zoomBase;
            p.Shaper.OwnFov = cam != null && p.Rig.OwnFov;
            p.Shaper.Flown = cam != null && p.Rig.Flying;
            p.Shaper.FlownShare = p.Rig.FlownShare;
            drawing = cam != null && p.Shaper.Shape(ref head, open, aiming, p.Rig.DrawnFov, dt, (ulong)(Engine.UnscaledTime * 1000f));
            if (!drawing)
            {
                p.Lean.Reset();
                return default(HeadPose);
            }
            if (_scale != 1f)
            {
                head.Yaw *= _scale;
                head.Pitch *= _scale;
                head.Roll *= _scale;
                head.X *= _scale;
                head.Y *= _scale;
                head.Z *= _scale;
            }
            if (p.Index == 0)
            {
                foreach (Module m in _modules) m.ShapePose(ref head);
            }
            if (_settings.CollisionEnabled) head = p.Lean.Collide(head, cam, dt);
            if (p.Index == 0)
            {
                foreach (Module m in _modules) m.ShapeClampedPose(ref head);
            }
            return head;
        }

        // native/unity-il2cpp/src/backend.cpp FollowCameraYaw: said once each time the answer changes.
        private void FollowCameraYaw(Transform view)
        {
            string why = null;
            foreach (Gate g in _profile.CameraYaw)
            {
                if (_gates.Holds(g, view)) { why = g.Reason; break; }
            }
            foreach (Player p in _players) p.Rig.ForceLocalYaw = why != null;
            if (why == _cameraYaw) return;
            Log.Line(why == null ? "yaw: follows the yaw mode again" : "yaw: turns about the camera's own up: " + why);
            _cameraYaw = why;
        }

        // The smallest factor of the [[scale]]s whose condition holds, or 1.
        private float ScaleTarget(Transform view)
        {
            float target = 1f;
            foreach (PoseScale s in _profile.Scales)
            {
                if (_gates.Holds(s.When, view) && s.Factor < target) target = (float)s.Factor;
            }
            return target;
        }

        // The pose as drawn, in the words native/common's PoseApplier uses.
        private void LogPose(HeadPose h)
        {
            if (!_poseLog.ShouldLog(h, Engine.UnscaledTime)) return;
            Log.Line(string.Format(CultureInfo.InvariantCulture,
                "view: head yaw {0:0.0} pitch {1:0.0} roll {2:0.0}, eye moved {3:0.0} {4:0.0} {5:0.0} cm (right, up, forward)",
                h.Yaw, h.Pitch, h.Roll, h.X * 100, h.Y * 100, h.Z * 100));
        }

        private double ZoomBase()
        {
            if (_profile.Zoom.Base == null) return 0;
            PathValue v = _profile.Zoom.Base.Evaluate(this, _types);
            return v.Ok ? Gates.Number(v.Value) : 0;
        }
    }
}
