// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [first_person]: the eye for a game that has no first-person view. It sits on the
    /// character's head bone, offset to the eyes, and faces where the body faces (or, with
    /// facing = "camera", where the game's camera looks) with the horizon level; the head pose
    /// goes on top of that. The bone's position is read and never its rotation, so the head
    /// bone turned with the player's head ([head]) does not feed back. With a body on $item,
    /// each [players] player has one of these, read on its own item by the host each frame.
    /// </summary>
    public sealed class FirstPerson
    {
        private const float LookIntervalS = 1f;
        // Further than this from the last frame's, the bone has jumped (a respawn, a teleport) and
        // the eye goes straight there.
        private const float SmoothJumpM = 1f;
        // Not zero: a zero scale leaves the bone's matrix with no inverse.
        private const float HeadShrink = 0.001f;
        // Longer than a camera goes undrawn while first person is played, so the shadow is not made anew.
        private const int ShadowKeptFrames = 10;
        private const float StraightUpOrDownY = 0.999f;
        private const float LyingFlatSqr = 1e-6f;
        private const float NoFacingSqr = 1e-12f;

        private readonly FirstPersonSection _section;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly HashSet<string> _logged = new HashSet<string>();
        private readonly SaidOnce<string> _unreadable = new SaidOnce<string>();

        private readonly string _label;
        private Transform _body;
        private Transform _bone;
        private Animator _animator;
        private float _nextLook;

        // smoothing_s: the bone's offset from the body as drawn, and as it stood at the end of
        // the last frame (the view is read more than once a frame).
        private int _smoothFrame = -1;
        private bool _smoothed;
        private Vector3 _offset;
        private Vector3 _offsetBefore;
        private bool _limp;
        // look_behind on $item, read by the host with the body.
        private bool _behind;

        // The bone shrunk by ShrinkHead and the scale it had; null while none is.
        private Transform _shrunk;
        private Vector3 _shrunkScale;
        // The bone last said to be shrunk: with a body on $item the head is shrunk afresh for each render.
        private Transform _saidShrunk;
        private readonly HeadShadow _shadow;
        // Body on $item: the frame the head was last shrunk for its own camera.
        private int _shrunkFrame = -1;

        // Body on $item with shrink_head: the skinned renderers that skin to the body, made to skin again
        // for each camera, and the setting each had.
        private static readonly PropertyInfo PerRenderSkinning =
            typeof(SkinnedMeshRenderer).GetProperty("forceMatrixRecalculationPerRender");
        // Read by reflection: the Unity stubs this is built against do not carry it.
        private static readonly PropertyInfo RootBone = typeof(SkinnedMeshRenderer).GetProperty("rootBone");
        // limp_hides_body: Renderer.forceRenderingOff (Unity 2019.3 on), by reflection for the same reason.
        private static readonly PropertyInfo RenderingOff = typeof(Renderer).GetProperty("forceRenderingOff");
        // limp_hides_body: what is drawn of the body (its own renderers and those skinned to it), made
        // again with each look for renderers; and those turned off for this render, with the setting each had.
        private readonly List<Renderer> _bodyRenderers = new List<Renderer>();
        private readonly List<KeyValuePair<Renderer, bool>> _hidden = new List<KeyValuePair<Renderer, bool>>();
        private readonly Dictionary<SkinnedMeshRenderer, bool> _perRender = new Dictionary<SkinnedMeshRenderer, bool>();
        private float _nextSkinLook;

        public bool On;

        /// <summary>Which way the eye faces, for a module that steers the view itself; null faces the body's way.</summary>
        public Func<Quaternion> Facing;

        /// <summary>How many degrees above that facing the eye looks, asked after it; null looks along it.
        /// The offset to the eyes stays in the facing.</summary>
        public Func<float> PitchUpDeg;

        /// <param name="label">"" for player one, else "player n: ", for the log.</param>
        public FirstPerson(FirstPersonSection section, TypeIndex types, IPathRoots roots, string label = "")
        {
            _section = section;
            _types = types;
            _roots = roots;
            _label = label;
            On = section.StartOn;
            if (section.ShrinkHead) _shadow = new HeadShadow(label);
            // Skinning runs once a frame for every camera; the head is shrunk for one player's camera
            // alone only where Unity can skin again per render (2021.2 on).
            if (section.OnItem && section.ShrinkHead && PerRenderSkinning == null)
                throw new NotSupportedException("[first_person] body on $item shrinks each player's head for its own camera alone, which needs " +
                                                "SkinnedMeshRenderer.forceMatrixRecalculationPerRender (Unity 2021.2 or later); set shrink_head = false");
            if (section.OnItem && section.ShrinkHead && RootBone == null)
                throw new NotSupportedException("[first_person] body on $item finds the renderers skinned to each body by SkinnedMeshRenderer.rootBone, which this Unity does not have; set shrink_head = false");
            if (section.LimpHidesBody && RenderingOff == null)
                throw new NotSupportedException("[first_person] limp_hides_body turns the body off for one camera's render with Renderer.forceRenderingOff (Unity 2019.3 or later), which this Unity does not have");
        }

        /// <summary>Whether this is read on a [players] item by the host (body on $item).</summary>
        public bool OnItem => _section.OnItem;

        public FirstPersonSection Section => _section;

        /// <summary>The character's root transform while one is found.</summary>
        public Transform Body => Find() ? _body : null;

        /// <summary>The character's Animator, for [head] to turn its head bone by.</summary>
        public Animator Animator => Find() ? _animator : null;

        private bool HasBone => _bone != null && !MemberPath.IsNull(_bone);

        /// <param name="camera">The game camera's rotation this frame, for facing = "camera".</param>
        public bool TryView(Quaternion camera, out Vector3 eye, out Quaternion rotation)
        {
            eye = Vector3.zero;
            rotation = Quaternion.identity;
            if (!On || !Find()) return false;
            // The offset to the eyes is laid in the level facing; the view also takes the camera's pitch.
            Quaternion level;
            Vector3 up = _section.UpFromBody ? _body.up : Vector3.up;
            if (Facing != null)
            {
                level = Facing();
                rotation = PitchUpDeg == null ? level : level * Quaternion.Euler(-PitchUpDeg(), 0f, 0f);
            }
            else if (_section.Facing == FirstPersonFacing.Camera)
            {
                rotation = CameraFacing(camera, up, out level);
            }
            else
            {
                level = Level(_body.forward, _body.up, up);
                rotation = level;
            }
            if (_section.OnItem ? _behind : ReadBehind())
            {
                Quaternion about = Quaternion.AngleAxis(180f, up);
                level = about * level;
                rotation = about * rotation;
            }
            double[] o = _section.EyeOffsetM;
            eye = Anchor() + level * new Vector3((float)o[0], (float)o[1], (float)o[2]);
            return true;
        }

        private static Quaternion CameraFacing(Quaternion camera, Vector3 worldUp, out Quaternion level)
        {
            Vector3 forward = camera * Vector3.forward;
            float rise = Vector3.Dot(forward, worldUp);
            level = Level(forward, rise > 0 ? camera * Vector3.down : camera * Vector3.up, worldUp);
            // Straight up or down, the view keeps the yaw the camera's top gives it.
            return Mathf.Abs(rise) > StraightUpOrDownY
                ? Quaternion.LookRotation(forward, level * (rise > 0 ? Vector3.back : Vector3.forward))
                : Quaternion.LookRotation(forward, worldUp);
        }

        internal static Quaternion Level(Vector3 forward, Vector3 up) => Level(forward, up, Vector3.up);

        // `forward` with the horizon level about `worldUp`; one lying flat (a body face down or up,
        // a camera looking straight down) faces the way `up` points.
        private static Quaternion Level(Vector3 forward, Vector3 up, Vector3 worldUp)
        {
            forward -= Vector3.Dot(forward, worldUp) * worldUp;
            if (forward.sqrMagnitude < LyingFlatSqr) forward = up - Vector3.Dot(up, worldUp) * worldUp;
            if (forward.sqrMagnitude < NoFacingSqr) throw new InvalidOperationException("first person: forward and up are both vertical, so the view has no facing");
            return Quaternion.LookRotation(forward.normalized, worldUp);
        }

        // The bone's position, its offset from the body smoothed by smoothing_s (limp_smoothing_s
        // while limp), so a head the physics throws about does not throw the eye with it, while
        // the body's own travel reaches the eye at once.
        private Vector3 Anchor()
        {
            Vector3 bone = _bone.position;
            if (_section.SmoothingS <= 0 && _section.Upright == null) return bone;
            if (_smoothFrame != Time.frameCount)
            {
                if (_smoothFrame != Time.frameCount - 1) _smoothed = false;
                _smoothFrame = Time.frameCount;
                _offsetBefore = _offset;
                if (!_section.OnItem && _section.Upright != null) SetLimp(ReadLimp());
            }
            Vector3 raw = bone - _body.position;
            double tau = _limp ? _section.LimpSmoothingS : _section.SmoothingS;
            if (!_smoothed || tau <= 0 || (raw - _offsetBefore).sqrMagnitude > SmoothJumpM * SmoothJumpM)
            {
                _offset = raw;
                _offsetBefore = raw;
                _smoothed = true;
            }
            else
            {
                _offset = Vector3.Lerp(_offsetBefore, raw, SmoothStep(Engine.UnscaledDeltaTime, tau));
            }
            return _body.position + _offset;
        }

        /// <summary>How far an exponential smoothing of time constant `tau` moves toward its target in `dt`.</summary>
        private static float SmoothStep(float dt, double tau) => tau <= 0 ? 1f : 1f - Mathf.Exp(-dt / (float)tau);

        private void SetLimp(bool limp)
        {
            if (limp == _limp) return;
            _limp = limp;
            Log.Line(_label + (limp ? "first person: the body has gone limp, the eye smoothed over " : "first person: the body is upright again, the eye smoothed over ") +
                     (limp ? _section.LimpSmoothingS : _section.SmoothingS).ToString("0.###", System.Globalization.CultureInfo.InvariantCulture) + " s");
        }

        private bool ReadLimp()
        {
            PathValue v = _section.Upright.Evaluate(_roots, _types);
            if (v.Ok) return !Gates.Truthy(v.Value);
            if (v.Status != PathStatus.Null && _unreadable.Add("limp", v.Detail)) Log.Line(_label + "first person: upright " + _section.Upright + " unreadable: " + v.Detail);
            return false;
        }

        private bool ReadBehind()
        {
            if (_section.LookBehind == null) return false;
            PathValue v = _section.LookBehind.Evaluate(_roots, _types);
            if (v.Ok) return Gates.Truthy(v.Value);
            if (v.Status != PathStatus.Null && _unreadable.Add("behind", v.Detail)) Log.Line(_label + "first person: look_behind " + _section.LookBehind + " unreadable: " + v.Detail);
            return false;
        }

        /// <summary>
        /// Body on $item: this player's character, read with $item set to its item by the host
        /// each frame. The bone is looked for again only when the body changes.
        /// </summary>
        public void ReadOnItem()
        {
            PathValue v = _section.Body.Evaluate(_roots, _types);
            Transform body = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (body == null)
            {
                // A null link on the way is a player with no character now (dead, between spawns).
                if (v.Status != PathStatus.Null) LogBodyUnreadable(v);
                Lost();
                return;
            }
            if (!ReferenceEquals(body, _body) || !HasBone)
            {
                Lost();
                if (Engine.UnscaledTime < _nextLook) return;
                _nextLook = Engine.UnscaledTime + LookIntervalS;
                _body = body;
                if (!FindBone())
                {
                    _body = null;
                    return;
                }
            }
            if (_section.Upright != null) SetLimp(ReadLimp());
            _behind = ReadBehind();
            if (Time.frameCount - _shrunkFrame > ShadowKeptFrames) _shadow?.Drop();
            if (_section.ShrinkHead) SkinPerRender();
        }

        private void LogBodyUnreadable(PathValue v)
        {
            if (_unreadable.Add("body", v.Detail))
                Log.Line(_label + "first person: body " + _section.Body + " unreadable: " + (v.Ok ? "not a Transform, Component or GameObject" : v.Detail));
        }

        /// <summary>Body on $item: this player has no item, or no character, this frame.</summary>
        public void Lost()
        {
            ShrinkHead(false);
            _shadow?.Drop();
            RestoreSkinning();
            _body = null;
            _bone = null;
            _animator = null;
            _smoothed = false;
            _limp = false;
            _behind = false;
        }

        // Every skinned renderer that skins to the body skins again for each camera, so the head
        // shrunk for this player's camera is shrunk in it and whole in every other. Clothes are
        // often renderers of their own outside the body, bound to its bones with their root bone
        // on it (Wobbly Life's hats), so the scene's renderers are looked over, not the body's
        // children: one whose root bone (or itself, with none) is under the body skins to it.
        // Looked over once a second: the game makes new renderers when the clothes change; the
        // destroyed ones are let go.
        private void SkinPerRender()
        {
            if (Engine.UnscaledTime < _nextSkinLook) return;
            _nextSkinLook = Engine.UnscaledTime + LookIntervalS;
            ForgetDestroyedSkins();
            SkinBodyPerRender();
            if (_section.LimpHidesBody) ListBodyRenderers();
        }

        private void ForgetDestroyedSkins()
        {
            var gone = new List<SkinnedMeshRenderer>();
            foreach (SkinnedMeshRenderer r in _perRender.Keys) if (MemberPath.IsNull(r)) gone.Add(r);
            foreach (SkinnedMeshRenderer r in gone) _perRender.Remove(r);
        }

        private void SkinBodyPerRender()
        {
            foreach (UnityEngine.Object o in UnityEngine.Object.FindObjectsOfType(typeof(SkinnedMeshRenderer)))
            {
                SkinnedMeshRenderer r = (SkinnedMeshRenderer)o;
                if (_perRender.ContainsKey(r)) continue;
                Transform bone = (Transform)RootBone.GetValue(r, null);
                Transform root = bone != null ? bone : r.transform;
                if (!root.IsChildOf(_body)) continue;
                _perRender[r] = (bool)PerRenderSkinning.GetValue(r, null);
                PerRenderSkinning.SetValue(r, true, null);
            }
        }

        private void ListBodyRenderers()
        {
            _bodyRenderers.Clear();
            foreach (SkinnedMeshRenderer r in _perRender.Keys) _bodyRenderers.Add(r);
            foreach (Renderer r in _body.GetComponentsInChildren<Renderer>(true))
                if (!(r is SkinnedMeshRenderer s && _perRender.ContainsKey(s))) _bodyRenderers.Add(r);
        }

        private void RestoreSkinning()
        {
            foreach (KeyValuePair<SkinnedMeshRenderer, bool> kv in _perRender)
            {
                if (!MemberPath.IsNull(kv.Key)) PerRenderSkinning.SetValue(kv.Key, kv.Value, null);
            }
            _perRender.Clear();
            _bodyRenderers.Clear();
            _nextSkinLook = 0f;
        }

        // The body and bone once found are kept until destroyed; a missing one is looked for
        // again once a second, so a character spawned after a load is picked up.
        private bool Find()
        {
            if (HasBone && !MemberPath.IsNull(_body)) return true;
            if (_section.OnItem)
            {
                // Read by the host; a body destroyed since is gone until the next read.
                if (_body != null || _bone != null) Lost();
                return false;
            }
            _bone = null;
            _smoothed = false;
            if (Engine.UnscaledTime < _nextLook) return false;
            _nextLook = Engine.UnscaledTime + LookIntervalS;

            PathValue v = _section.Body.Evaluate(_roots, _types);
            _body = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (_body == null)
            {
                LogBodyUnreadable(v);
                return false;
            }
            return FindBone();
        }

        // The eye's bone on _body, logged with the renderers a [hide] would name.
        private bool FindBone()
        {
            _animator = _body.GetComponentInChildren<Animator>();
            LookForBone();
            if (_bone == null) return false;
            Log.Line(_label + "first person: the eye sits on " + _body.name + "'s " + _bone.name + " (" + Chain(_body, _bone) + ")");
            // What a [hide] for this view would name: the renderers on the character, once per body name.
            if (_logged.Add("renderers|" + _body.name)) LogRenderers();
            return true;
        }

        private void LookForBone()
        {
            if (_section.BoneChild != null)
            {
                _bone = Child(_body, _section.BoneChild);
                if (_bone == null && _logged.Add("child|" + _body.name)) Log.Line(_label + "first person: " + _body.name + " has no " + _section.BoneChild + " under it");
            }
            else if (_section.BonePath != null)
            {
                PathValue b = _section.BonePath.Evaluate(_roots, _types);
                _bone = b.Ok ? Gates.TransformOf(b.Value) : null;
                if (_bone == null && _unreadable.Add("bone", b.Detail)) Log.Line(_label + "first person: bone " + _section.BonePath + " unreadable: " + b.Detail);
            }
            else if (_animator == null)
            {
                if (_logged.Add("animator")) Log.Line(_label + "first person: " + _body.name + " has no Animator to find its " + _section.Bone + " bone on");
            }
            else
            {
                _bone = Runtime.Body.Bone(_animator, _section.Bone);
                if (_bone == null && _logged.Add("humanoid")) Log.Line(_label + "first person: " + _body.name + "'s Animator has no humanoid " + _section.Bone + " bone");
            }
        }

        private void LogRenderers()
        {
            var renderers = new List<string>();
            foreach (Renderer r in _body.GetComponentsInChildren<Renderer>(true)) renderers.Add(Chain(_body, r.transform));
            Log.Line(_label + "first person: renderers on " + _body.name + ": " + (renderers.Count == 0 ? "none" : string.Join(", ", renderers.ToArray())));
        }

        /// <summary>
        /// shrink_head: while `atEye`, the eye's bone is scaled to a point (set again every frame, after
        /// the game's animation), so the head's skin and what hangs from the bone collapse into the neck
        /// instead of filling the view; the eye is read from the bone's position alone, so it does not
        /// move. Otherwise, or when the bone changes, the scale it had is put back.
        /// The head's shadow stays whole (HeadShadow).
        /// </summary>
        public void ShrinkHead(bool atEye)
        {
            bool on = atEye && _section.ShrinkHead && HasBone;
            // limp_hides_body: while the body lies limp, none of it is drawn for this render, the head
            // included, so the head is left whole. Turned off, not scaled: the ragdoll's transforms,
            // and the physics behind them, are not touched.
            bool hideBody = on && _limp && _section.LimpHidesBody;
            HideBody(hideBody);
            if (hideBody) on = false;
            Transform target = _bone;
            if (on && _bone == _body)
            {
                // A bone path that reads the character itself: shrinking it would take the whole body.
                if (_logged.Add("shrink-body")) Log.Line(_label + "first person: the eye's bone is the character itself, so shrink_head leaves it whole; set shrink_head = false");
                on = false;
            }
            if (_shrunk != null && (!on || _shrunk != target))
            {
                if (!MemberPath.IsNull(_shrunk)) _shrunk.localScale = _shrunkScale;
                _shrunk = null;
            }
            if (!on)
            {
                // Body on $item: the head is whole again after each render, and its shadow stands until
                // ReadOnItem finds that some frames went by without one. In the other players' views it falls
                // where the whole head's own does.
                if (!_section.OnItem || hideBody) _shadow?.Drop();
                return;
            }
            if (_shrunk == null)
            {
                _shrunk = target;
                _shrunkScale = target.localScale;
                if (!ReferenceEquals(target, _saidShrunk) && _logged.Add("shrink|" + target.name)) Log.Line(_label + "first person: " + target.name + " is shrunk to a point while the view is at the eye");
                _saidShrunk = target;
            }
            target.localScale = _shrunkScale * HeadShrink;
            _shrunkFrame = Time.frameCount;
            _shadow?.Follow(_body, target, _shrunkScale);
        }

        /// <summary>As a camera is about to draw.</summary>
        public void PlaceHeadShadow() => _shadow?.Place();

        private void HideBody(bool hide)
        {
            if (!hide)
            {
                foreach (KeyValuePair<Renderer, bool> kv in _hidden)
                    if (!MemberPath.IsNull(kv.Key)) RenderingOff.SetValue(kv.Key, kv.Value, null);
                _hidden.Clear();
                return;
            }
            if (_hidden.Count > 0) return;
            foreach (Renderer r in _bodyRenderers)
            {
                if (MemberPath.IsNull(r)) continue;
                _hidden.Add(new KeyValuePair<Renderer, bool>(r, (bool)RenderingOff.GetValue(r, null)));
                RenderingOff.SetValue(r, true, null);
            }
            if (_logged.Add("hide-body")) Log.Line(_label + "first person: the body lies limp, so none of it is drawn while the view is at the eye");
        }

        // The names from `root` down to `t`, for the log; `t` itself when it is not under `root`.
        private static string Chain(Transform root, Transform t)
        {
            if (t == root) return t.name;
            string chain = t.name;
            for (Transform p = t.parent; p != null && p != root; p = p.parent) chain = p.name + "/" + chain;
            return t.IsChildOf(root) ? root.name + "/" + chain : chain + ", not under " + root.name;
        }

        // The first transform named `name` under `root`, depth first, active or not.
        private static Transform Child(Transform root, string name)
        {
            foreach (Transform t in root.GetComponentsInChildren<Transform>(true))
            {
                if (t.name == name) return t;
            }
            return null;
        }
    }
}
