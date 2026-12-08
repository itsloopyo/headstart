// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Data;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// The Forest's lean with a ranged weapon up (the-forest-headtracking Ads/AimStateReader.cs,
    /// Ads/AimState.cs, Ads/AimLean.cs, CameraRig/LeanRig.cs, Core/HeadTrackingPlugin.cs:582-612).
    /// <para>
    /// The aim is read off the player's Animator: each weapon's raise and aim states on one
    /// layer, current or next so a transition counts from its first frame. As the weapon comes
    /// up the lean across the aim moves from the view to the rig (<see cref="AdsRigSplit"/>): a transform
    /// above the camera, the arms, the weapon and the round's start point, which the game leaves
    /// alone. The camera's own parent may have been placed from the rig before this runs (The
    /// Forest's camFollowHead copies the head joint onto it in its LateUpdate), so it is moved by
    /// the same amount, which is what that copy would write.
    /// </para>
    /// <para>
    /// The rig is put back at the start of every frame, so the camera is read and the lean is cut
    /// back against the world from where the game has it, and carried again once the lean is
    /// known. Nothing in the game puts it back, so every frame without a lean leaves it at rest.
    /// </para>
    /// <para>
    /// The sights are the aim test for the player's aim mode: sights locked is the hand-over to
    /// the rig, the free look modes leave the lean on the view, stock sights eases the pose out.
    /// </para>
    /// These settings are what a generic [ads] rig would take: animator, layer, sights, drawn,
    /// rig, carry.
    /// </summary>
    [Module("unity.the_forest.ads_rig")]
    public sealed class TheForestAdsRig : Module
    {
        private sealed class Sights
        {
            public int[] States;
            public float ForwardStopM;
        }

        private readonly AdsRigSplit _split = new AdsRigSplit();
        private readonly List<Sights> _sights = new List<Sights>();
        private readonly List<int> _drawn = new List<int>();
        private readonly List<Transform> _carried = new List<Transform>();
        private readonly HashSet<string> _logged = new HashSet<string>();

        private MemberPath _animator;
        private int _layer;
        private MemberPath _rigPath;
        private List<MemberPath> _carryPaths;

        private Transform _rig;
        private Vector3 _rest;
        private Vector3 _carriedWorld;
        private bool _carrying;
        private int _shapedFrame = -1;
        private string _lastAim = "";
        private int _aimFrame = -1;
        private bool _aiming;
        private bool _sighted;
        private float _stop;

        public override void Start()
        {
            const string where = "[[module]] unity.the_forest.ads_rig";
            Profile.Reader r = Context.Reader;
            TomlTable t = Context.Settings;
            r.OnlyKeys(t, where, "name", "animator", "layer", "sights", "drawn", "rig", "carry");
            _animator = r.Path(t, "animator");
            _rigPath = r.Path(t, "rig");
            if (_animator == null || _rigPath == null) r.Fail(where + " needs animator and rig");
            _layer = (int)r.Number(t, "layer", 0);
            _carryPaths = r.Paths(t, "carry");
            if (!(t["sights"] is List<object> sights)) { r.Fail(where + " needs sights, a list of { states, forward_stop_m }"); return; }
            foreach (object o in sights)
            {
                if (!(o is TomlTable s)) { r.Fail(where + " sights must be a list of tables"); return; }
                r.OnlyKeys(s, where + " sights", "states", "forward_stop_m");
                List<string> names = r.Strings(s, "states");
                if (names.Count == 0) r.Fail(where + " sights entries need states");
                _sights.Add(new Sights { States = names.ConvertAll(Animator.StringToHash).ToArray(), ForwardStopM = (float)r.Number(s, "forward_stop_m", double.PositiveInfinity) });
            }
            foreach (string n in r.Strings(t, "drawn")) _drawn.Add(Animator.StringToHash(n));
        }

        public override void Dispose() => Release();

        public override void BeginFrame() => Release();

        public override bool AimTest => true;

        public override bool Aiming()
        {
            ReadAimOnce();
            return _sighted;
        }

        private void ReadAimOnce()
        {
            if (_aimFrame == Time.frameCount) return;
            _aimFrame = Time.frameCount;
            ReadAim(out _aiming, out _sighted, out _stop);
        }

        public override void ShapeClampedPose(ref HeadPose head)
        {
            _shapedFrame = Time.frameCount;
            CameraRig rig = Context.Rig;
            Quaternion basis = rig.LeanBasis();
            rig.Clean(out Vector3 _, out Quaternion rotation);
            Vector3 forward = Quaternion.Inverse(basis) * (rotation * Vector3.forward);

            ReadAimOnce();
            bool handOver = _aiming && !(_sighted && AimModes.IsFreeLook(Context.Host.AimMode));
            bool rigFound = FindRig();
            _split.Update(new Vec3(head.X, head.Y, head.Z), new Vec3(forward.x, forward.y, forward.z),
                handOver, _sighted, _stop, rigFound, (ulong)(Time.unscaledTime * 1000f));
            head.X = _split.Camera.X;
            head.Y = _split.Camera.Y;
            head.Z = _split.Camera.Z;
            Vec3 share = _split.Rig;
            if (rigFound && (share.X != 0f || share.Y != 0f || share.Z != 0f))
            {
                Carry(basis * new Vector3(share.X, share.Y, share.Z));
                rig.CameraMoved();
            }
        }

        public override void LateUpdate(bool applying, HeadPose head)
        {
            if (_shapedFrame != Time.frameCount) _split.Stop();
            Context.Host.Aim.DotOpacity = _split.DotOpacity;
        }

        private void ReadAim(out bool aiming, out bool sighted, out float stop)
        {
            aiming = false;
            sighted = false;
            stop = float.PositiveInfinity;
            PathValue v = _animator.Evaluate(Context.Roots, Context.Types);
            Animator a = v.Ok ? v.Value as Animator : null;
            if (a == null || !a.isActiveAndEnabled || a.layerCount <= _layer)
            {
                LogAim(v.Ok ? "" : "animator " + _animator + " unreadable: " + v.Detail);
                return;
            }
            int current = a.GetCurrentAnimatorStateInfo(_layer).shortNameHash;
            int next = a.GetNextAnimatorStateInfo(_layer).shortNameHash;
            foreach (Sights s in _sights)
            {
                if (Contains(s.States, current, next))
                {
                    aiming = sighted = true;
                    stop = s.ForwardStopM;
                    LogAim("sights up, the lean across the aim goes onto the rig");
                    return;
                }
            }
            foreach (int h in _drawn)
            {
                if (h == current || h == next)
                {
                    aiming = true;
                    LogAim("drawn, the lean across the aim goes onto the rig");
                    return;
                }
            }
            LogAim("");
        }

        private void LogAim(string what)
        {
            if (what == _lastAim) return;
            _lastAim = what;
            Log.Line("the forest: " + (what.Length == 0 ? "no ranged weapon up" : what));
        }

        private static bool Contains(int[] hashes, int current, int next)
        {
            foreach (int h in hashes)
            {
                if (h == current || h == next) return true;
            }
            return false;
        }

        // Read on every use and never kept across a load: the player object is rebuilt.
        private bool FindRig()
        {
            PathValue v = _rigPath.Evaluate(Context.Roots, Context.Types);
            Transform rig = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (!ReferenceEquals(rig, _rig))
            {
                _rig = rig;
                _carrying = false;
                if (rig == null && _logged.Add("rig|" + v.Detail)) Log.Line("the forest: rig " + _rigPath + " unreadable, the lean stays on the view: " + v.Detail);
            }
            _carried.Clear();
            foreach (MemberPath p in _carryPaths)
            {
                PathValue c = p.Evaluate(Context.Roots, Context.Types);
                Transform t = c.Ok ? Gates.TransformOf(c.Value) : null;
                if (t == null)
                {
                    if (_logged.Add("carry|" + c.Detail)) Log.Line("the forest: " + p + " unreadable, the lean stays on the view: " + c.Detail);
                    return false;
                }
                _carried.Add(t);
            }
            return rig != null;
        }

        private void Carry(Vector3 world)
        {
            _rest = _rig.localPosition;
            Transform parent = _rig.parent;
            _rig.localPosition = _rest + parent.InverseTransformPoint(parent.position + world);
            foreach (Transform t in _carried) t.position += world;
            _carriedWorld = world;
            _carrying = true;
        }

        private void Release()
        {
            if (!_carrying) return;
            _carrying = false;
            if (MemberPath.IsNull(_rig)) return;
            _rig.localPosition = _rest;
            foreach (Transform t in _carried)
            {
                if (!MemberPath.IsNull(t)) t.position -= _carriedWorld;
            }
        }
    }
}
