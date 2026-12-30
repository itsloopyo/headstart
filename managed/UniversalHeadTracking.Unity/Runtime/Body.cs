// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using CameraUnlock.Core.Unity.Effects;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// What the head carries ([[follow]]: a torch, a headlamp) and the body it turns ([head]:
    /// the character's head bone), and the player's own head meshes hidden from the eye ([hide]).
    /// Each is put on with the pose and taken off with it, and nothing compounds: a value the
    /// game left alone since the last write is put back before the next.
    /// </summary>
    public sealed class Body
    {
        private const float BoneLookIntervalS = 1f;
        private static readonly Bounds NeverCull = new Bounds(Vector3.zero, Vector3.one * 2000f);
        private static readonly PropertyInfo IsHumanProperty = typeof(Animator).GetProperty("isHuman");
        private static readonly MethodInfo GetBoneTransform = typeof(Animator).GetMethod("GetBoneTransform");

        private readonly Profile _profile;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly CameraRig _rig;
        private readonly HashSet<string> _logged = new HashSet<string>();
        private readonly SaidOnce<string> _unreadable = new SaidOnce<string>();

        /// <summary>The player's LightMultiplier: how far a [[follow]] light turns for each degree the head turns.</summary>
        public float LightMultiplier;

        private readonly Dictionary<Transform, Carried> _carried = new Dictionary<Transform, Carried>();
        private readonly Dictionary<Transform, Carried> _carriedAfterCull = new Dictionary<Transform, Carried>();
        private readonly HashSet<Transform> _neverCulled = new HashSet<Transform>();

        // The local pose, so it is put back right even after its parent moved (a camera whose
        // transform carried the pose and was put back first).
        private struct Carried
        {
            public Vector3 LocalPosition;
            public Quaternion LocalRotation;
        }

        // The head bone: the game's own local rotation and what the turn left there.
        private Transform _bone;
        private Camera _boneFor;
        private Quaternion _boneOwn;
        private Quaternion _boneWritten;
        private bool _boneTurned;
        private bool _boneRefused;
        private float _nextBoneLook;
        private MemberPath _heldBy;

        private readonly List<KeyValuePair<Renderer, object>> _hiddenRenderers = new List<KeyValuePair<Renderer, object>>();
        // The object [hide]'s names were last looked for under, found or not; looked over again only when it changes.
        private readonly List<Transform> _hiddenUnder = new List<Transform>();
        private readonly HashSet<string> _saidNoneHidden = new HashSet<string>();
        private PropertyInfo _shadowMode;
        private object _shadowsOnly;

        public Body(Profile profile, TypeIndex types, IPathRoots roots, CameraRig rig)
        {
            _profile = profile;
            _types = types;
            _roots = roots;
            _rig = rig;
            rig.CameraChanged += _ => _boneFor = null;
        }

        public bool HasFollowsAfterCull => _profile.Follows.Exists(f => f.AfterCull);

        /// <summary>Before the tracked camera renders: torches turn with the head.</summary>
        public void CarryFollows()
        {
            if (_carried.Count == 0) Carry(false, _carried);
        }

        /// <summary>After the tracked camera rendered: the game gets its own transforms back.</summary>
        public void DropFollows() => Drop(_carried);

        /// <summary>
        /// onPreRender, after the game's own render callbacks placed what it draws in front of the
        /// camera: the stage = "pre_render" follows.
        /// </summary>
        public void CarryFollowsAfterCull(Camera cam)
        {
            if (!ReferenceEquals(cam, _rig.Camera) || !_rig.IsApplied(cam)) return;
            Drop(_carriedAfterCull);
            Carry(true, _carriedAfterCull);
        }

        public void DropFollowsAfterCull(Camera cam)
        {
            if (ReferenceEquals(cam, _rig.Camera)) Drop(_carriedAfterCull);
        }

        private void Carry(bool afterCull, Dictionary<Transform, Carried> carried)
        {
            _rig.Clean(out Vector3 eye, out Quaternion _);
            Quaternion delta = _rig.DeltaRotation;
            Vector3 trackedEye = _rig.Delta.MultiplyPoint3x4(eye);
            bool aboutEye = _rig.FirstPerson == null || _rig.FirstPersonView;
            foreach (Follow f in _profile.Follows)
            {
                if (f.AfterCull != afterCull) continue;
                PathValue v = f.Component.Evaluate(_roots, _types);
                if (!v.Ok)
                {
                    if (_unreadable.Add(f.Component.ToString(), v.Detail)) Log.Line("follow: " + f.Component + " unreadable: " + v.Detail);
                    continue;
                }
                Transform t = Gates.TransformOf(v.Value);
                if (t == null || carried.ContainsKey(t)) continue;
                if (afterCull && _neverCulled.Add(t)) NeverCulled(t);
                var c = new Carried { LocalPosition = t.localPosition, LocalRotation = t.localRotation };
                // Hung under a camera whose transform carries the pose, it has moved with the
                // camera already: turn it from where it is with the camera clean, not twice.
                Vector3 position = t.position;
                Quaternion rotation = t.rotation;
                if (_rig.TransformMoved(_rig.Camera) && t != _rig.Camera.transform && t.IsChildOf(_rig.Camera.transform))
                    _rig.UnderCleanCamera(ref position, ref rotation);
                Quaternion scaled = HeadFollowLight.Scale(delta, f.Light ? LightMultiplier : 1f);
                // With the game's third-person camera drawn, or the camera flying between it and
                // [first_person]'s eye, the light is on the character metres from the camera: it
                // turns where it is, as the character's head does, rather than swinging round the camera.
                if (!aboutEye)
                {
                    t.rotation = scaled * rotation;
                    carried[t] = c;
                    continue;
                }
                t.position = trackedEye + scaled * (position - eye);
                t.rotation = scaled * rotation;
                carried[t] = c;
            }
        }

        private static void Drop(Dictionary<Transform, Carried> carried)
        {
            foreach (KeyValuePair<Transform, Carried> kv in carried)
            {
                if (MemberPath.IsNull(kv.Key)) continue;
                kv.Key.localPosition = kv.Value.LocalPosition;
                kv.Key.localRotation = kv.Value.LocalRotation;
            }
            carried.Clear();
        }

        // Culling ran before the move, from where the game had it, and the move is not one the
        // game made, so it gets no motion vectors either.
        private static void NeverCulled(Transform t)
        {
            int count = 0;
            foreach (Renderer r in t.GetComponentsInChildren<Renderer>(true))
            {
#if !NET35
                r.motionVectorGenerationMode = MotionVectorGenerationMode.ForceNoMotion;
#endif
                if (r is SkinnedMeshRenderer skinned)
                {
                    skinned.updateWhenOffscreen = true;
                }
                else
                {
                    MeshFilter filter = r.GetComponent<MeshFilter>();
                    if (filter != null && filter.mesh != null) filter.mesh.bounds = NeverCull;
                }
                count++;
            }
            Log.Line("follow: " + t.name + " moves with the head as it is drawn (" + count + " renderers never culled)");
        }

        /// <summary>
        /// LateUpdate, after the game's animation: the character's head turns as the player's
        /// does. Skipped when the camera hangs under the bone, which would turn the view twice.
        /// </summary>
        public void TurnHead(bool applying)
        {
            HeadSection h = _profile.Head;
            if (!h.Enabled) return;
            Camera cam = _rig.Camera;
            if (cam == null) return;
            // A rotation the game did not touch since the last write is the game's own one
            // with the turn on it; put the game's back first, before a new camera looks for
            // its own bone.
            if (_boneTurned && HasBone && _bone.localRotation == _boneWritten) _bone.localRotation = _boneOwn;
            _boneTurned = false;
            if (!ReferenceEquals(_boneFor, cam) || (!HasBone && !_boneRefused && Engine.UnscaledTime >= _nextBoneLook))
                FindBone(cam);
            if (!HasBone) return;
            if (!applying || Held(h)) return;
            _boneOwn = _bone.localRotation;
            Quaternion turn = HeadFollowLight.Scale(h.PitchesWithView ? _rig.HeadTurn : _rig.HeadTurnFromLevel, (float)h.Multiplier);
            _bone.rotation = turn * _bone.rotation;
            _boneWritten = _bone.localRotation;
            _boneTurned = true;
        }

        private bool HasBone => _bone != null && !MemberPath.IsNull(_bone);

        private bool Held(HeadSection h)
        {
            foreach (MemberPath p in h.Unless)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (!v.Ok || !Gates.Truthy(v.Value)) continue;
                if (_heldBy != p)
                {
                    _heldBy = p;
                    Log.Line("head: " + p + " holds, the body's head stays as the game poses it");
                }
                return true;
            }
            if (_heldBy != null)
            {
                Log.Line("head: " + _heldBy + " let go, the head bone turns with the player's head again");
                _heldBy = null;
            }
            return false;
        }

        private void FindBone(Camera cam)
        {
            _boneFor = cam;
            _bone = null;
            _boneTurned = false;
            _boneRefused = false;
            // A character can spawn after its camera: a miss is looked at again once a second.
            _nextBoneLook = Engine.UnscaledTime + BoneLookIntervalS;
            HeadSection h = _profile.Head;
            _bone = LookForBone(cam, h);
            if (_bone == null)
            {
                string what = h.BonePath != null ? h.BonePath.ToString() : h.Bone + " bone";
                if (_logged.Add("head|" + cam.name)) Log.Line("head: no " + what + " found for camera " + cam.name + " yet, the body's head stays as the game poses it");
                return;
            }
            if (cam.transform.IsChildOf(_bone))
            {
                Log.Line("head: camera " + cam.name + " hangs under " + _bone.name + ", so turning it would turn the view twice; the body's head stays as the game poses it");
                _bone = null;
                _boneRefused = true;
                return;
            }
            Log.Line("head: " + _bone.name + " turns with the player's head");
        }

        private Transform LookForBone(Camera cam, HeadSection h)
        {
            if (h.BonePath != null)
            {
                PathValue v = h.BonePath.Evaluate(_roots, _types);
                return v.Ok ? Gates.TransformOf(v.Value) : null;
            }
            Animator animator = HeadAnimator(cam, h);
            return animator != null ? Bone(animator, h.Bone) : null;
        }

        private Animator HeadAnimator(Camera cam, HeadSection h)
        {
            if (h.Animator != null)
            {
                PathValue v = h.Animator.Evaluate(_roots, _types);
                return v.Ok ? (v.Value as Animator) ?? (Gates.TransformOf(v.Value)?.GetComponentInChildren<Animator>()) : null;
            }
            // In first person the camera is not part of the character; the character is.
            return _rig.FirstPerson?.Animator ?? HumanoidAbove(cam.transform);
        }

        // The humanoid Animator the camera belongs to: on one of its parents, or under the
        // topmost of them.
        private static Animator HumanoidAbove(Transform t)
        {
            Transform top = t;
            for (Transform p = t; p != null; p = p.parent)
            {
                top = p;
                Animator a = p.GetComponent<Animator>();
                if (a != null && IsHuman(a)) return a;
            }
            foreach (Animator a in top.GetComponentsInChildren<Animator>())
            {
                if (IsHuman(a)) return a;
            }
            return null;
        }

        private static bool IsHuman(Animator a) => IsHumanProperty != null && (bool)IsHumanProperty.GetValue(a, null);

        internal static Transform Bone(Animator a, string bone)
        {
            // GetBoneTransform throws on an Animator with no humanoid avatar (Jump Space's rig).
            if (GetBoneTransform == null || !IsHuman(a)) return null;
            Type bones = GetBoneTransform.GetParameters()[0].ParameterType;
            object which = Enum.Parse(bones, bone);
            return (Transform)GetBoneTransform.Invoke(a, new[] { which });
        }

        /// <summary>The player's own head meshes cast shadows only while the pose is on, so the eye never sees inside them.</summary>
        public void HideOwnHead(bool applying)
        {
            HideSection h = _profile.Hide;
            if (h == null) return;
            if (!applying)
            {
                ShowOwnHead();
                return;
            }
            var found = new List<Transform>();
            foreach (MemberPath p in h.Under)
            {
                PathValue v = p.Evaluate(_roots, _types);
                Transform under = v.Ok ? Gates.TransformOf(v.Value) : null;
                if (under != null) found.Add(under);
            }
            // The player can change who `under` is (KSP's kerbals): the last one is put back and the new one looked over.
            bool same = found.Count > 0 && found.Count == _hiddenUnder.Count;
            for (int i = 0; same && i < found.Count; i++) same = ReferenceEquals(found[i], _hiddenUnder[i]);
            if (same) return;
            ShowOwnHead();
            if (found.Count == 0) return;
            _hiddenUnder.AddRange(found);
            if (_shadowMode == null)
            {
                _shadowMode = typeof(Renderer).GetProperty("shadowCastingMode");
                _shadowsOnly = Enum.Parse(_shadowMode.PropertyType, "ShadowsOnly");
            }
            // Inactive renderers too: a part the game switches on later (KSP's helmet put back on) comes on hidden.
            foreach (Transform under in found)
            foreach (Renderer r in under.GetComponentsInChildren<Renderer>(true))
            {
                if (h.Names.Count > 0 && !h.Names.Contains(r.gameObject.name)) continue;
                _hiddenRenderers.Add(new KeyValuePair<Renderer, object>(r, _shadowMode.GetValue(r, null)));
                _shadowMode.SetValue(r, _shadowsOnly, null);
            }
            if (_hiddenRenderers.Count == 0 && _saidNoneHidden.Add(found[0].name))
                Log.Line("hide: no renderer under " + found[0].name + " has a name [hide] lists, so nothing is hidden");
        }

        private void ShowOwnHead()
        {
            foreach (KeyValuePair<Renderer, object> kv in _hiddenRenderers)
            {
                if (!MemberPath.IsNull(kv.Key)) _shadowMode.SetValue(kv.Key, kv.Value, null);
            }
            _hiddenRenderers.Clear();
            _hiddenUnder.Clear();
        }
    }
}
