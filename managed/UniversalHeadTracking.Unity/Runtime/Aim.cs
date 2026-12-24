// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using CameraUnlock.Core.Unity.Rendering;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Look and aim apart: the game aims down its clean camera, the player sees the tracked
    /// one, so the crosshair goes where the clean aim lands in the tracked view. The aim is
    /// traced from the clean eye (what the shot or the interaction would hit) and that point
    /// projected through the tracked view. The game's own crosshair elements are moved there;
    /// with [reticle] dot the backend draws a dot there instead, hiding [reticle] hide.
    /// </summary>
    public sealed class Aim
    {
        private const int MaxHits = 32;
        private const float MinClipW = 1e-4f;
        private static readonly Func<GameObject, GameObject, bool> Under = (a, b) => a.transform.IsChildOf(b.transform);

        private readonly Profile _profile;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly CameraRig _rig;
        private readonly List<CanvasElement> _elements = new List<CanvasElement>();
        private readonly List<MemberPath> _elementPaths = new List<MemberPath>();
        // [reticle] paths that have not yet read past naming what the game does not have.
        private readonly List<MemberPath> _unresolved = new List<MemberPath>();
        private readonly AimHold _hold;
        private readonly List<GameObject> _targets = new List<GameObject>();
        private readonly List<GameObject> _movers = new List<GameObject>();
        private bool[] _rides = new bool[0];
        // [reticle] ui_camera: elements the game draws with a camera of its own, moved through it.
        private readonly List<KeyValuePair<MemberPath, ScreenElement>> _drawn = new List<KeyValuePair<MemberPath, ScreenElement>>();
        // [reticle] placed (also in _drawn): put back after each frame wherever they are drawn.
        private readonly List<ScreenElement> _placed = new List<ScreenElement>();
        private readonly List<Hidden> _hidden = new List<Hidden>();
        private readonly RaycastHit[] _hits = new RaycastHit[MaxHits];
        private readonly HashSet<string> _logged = new HashSet<string>();
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly SaidOnce<string> _noLayer = new SaidOnce<string>();
        // Called through delegates, as they are each frame: reflection boxes every argument.
        private delegate bool ColliderRaycast(Collider collider, Ray ray, out RaycastHit hit, float maxDistance);
        private ColliderRaycast _colliderRaycast;
        private Func<Collider, Bounds> _colliderBounds;
        private bool _targetOff;
        private readonly Type _graphic;
        private readonly IMGUIReticle _dot;
        private readonly GuiShift _gui;
        private Vector2 _ndc;
        private float _ahead;
        private bool _onScreen;
        // Off the picture, where the crosshair is while a mark in the world stands in for it.
        private static readonly Vector2 Away = new Vector2(8f, 8f);
        private bool _away;
        private readonly ScreenElement _own;
        private readonly bool _playerOne;

        /// <summary>
        /// [players] reticle: this player's own crosshair, moved within its camera's viewport;
        /// null when the profile names none (and then nothing reads it).
        /// </summary>
        public Func<GameObject> Own;

        private sealed class Hidden
        {
            public object Target;
            public bool WasEnabled;
        }

        /// <param name="hold">Held while a [reticle] path names what the game does not have.</param>
        /// <param name="playerOne">False for another local player's aim ([players]): only its own crosshair moves, and the [reticle] elements and dot stay player one's.</param>
        public Aim(Profile profile, TypeIndex types, IPathRoots roots, CameraRig rig, GameObject host, AimHold hold, bool playerOne = true)
        {
            _profile = profile;
            _hold = hold;
            _types = types;
            _roots = roots;
            _rig = rig;
            _graphic = types.Find("UnityEngine.UI.Graphic");
            _playerOne = playerOne;
            // Only a profile with a [players] reticle looks NGUI up: the others never move one.
            if (profile.Players?.Reticle != null) _own = new ScreenElement(NguiCamera(types), LogOnce);
            if (profile.Reticle == null || !playerOne) return;
            if (profile.Reticle.PointerType != null)
                throw new InvalidOperationException(profile.Source + ": [reticle] pointer is done by the IL2CPP backend only, not the Mono host");
            foreach (MemberPath p in profile.Reticle.Elements)
            {
                MemberPath path = p;
                if (profile.Reticle.UiCamera == null)
                {
                    _elements.Add(new CanvasElement(() => GameObjectAt(path), rig, LogOnce));
                    _elementPaths.Add(path);
                }
                else _drawn.Add(new KeyValuePair<MemberPath, ScreenElement>(path, new ScreenElement(_ => UiCameraNow(), LogOnce)));
            }
            // [reticle] placed: moved from where the game put them this frame (ScreenElement takes a
            // value other than the one it wrote as the game's own placement).
            foreach (MemberPath p in profile.Reticle.Placed)
            {
                Func<int, Camera> ui = null;
                if (profile.Reticle.UiCamera != null) ui = _ => UiCameraNow();
                ScreenElement placed = new ScreenElement(ui, LogOnce);
                _drawn.Add(new KeyValuePair<MemberPath, ScreenElement>(p, placed));
                _placed.Add(placed);
            }
            if (profile.Reticle.Imgui.Count > 0) _gui = new GuiShift(profile.Reticle.Imgui, types);
            if (profile.Reticle.Dot)
            {
                _dot = host.AddComponent<IMGUIReticle>();
                _dot.InitializeWithOffset(DotOffset, () => _rig.Active && _onScreen && _rig.Camera != null);
            }
            _unresolved.AddRange(_elementPaths);
            foreach (KeyValuePair<MemberPath, ScreenElement> d in _drawn) _unresolved.Add(d.Key);
            CheckPaths();
        }

        private void CheckPaths() => _hold.CheckPaths("crosshair", _unresolved, p => p.Evaluate(_roots, _types));

        /// <summary>
        /// Carries the aim on past the surface it hit, for a surface the game sees through (a
        /// portal): adds the rest of the way to <c>distance</c>, or returns false when nothing
        /// is beyond it.
        /// </summary>
        public delegate bool AimOnward(RaycastHit hit, Vector3 direction, ref float distance);

        public AimOnward Onward;

        /// <summary>How opaque the [reticle] dot is drawn.</summary>
        public float DotOpacity
        {
            set
            {
                if (_dot != null) _dot.Opacity = value;
            }
        }

        /// <summary>Where the clean aim lands in the tracked view, ±1 at the view's edges.</summary>
        public Vector2 Ndc => _ndc;
        public bool OnScreen => _onScreen;

        /// <summary>
        /// Where the crosshair is on the screen (0 to 1, from the top left) and how far in front of the
        /// view what it is on is. With no head pose on it is where the game has it, in the middle.
        /// False out of play, and while the aim is behind the view.
        /// </summary>
        public bool InPicture(bool inPlay, out Vector2 at, out float ahead)
        {
            at = Vector2.zero;
            ahead = 0f;
            Camera cam = _rig.Camera;
            if (!inPlay || cam == null) return false;
            Vector2 ndc = Vector2.zero;
            if (_rig.Active)
            {
                if (!_onScreen) return false;
                ndc = _ndc;
                ahead = _ahead;
            }
            else
            {
                Transform t = cam.transform;
                ahead = Vector3.Dot(Trace(t.position, t.forward) - t.position, t.forward);
            }
            Rect view = cam.rect;
            at = new Vector2(view.x + view.width * (ndc.x * 0.5f + 0.5f), 1f - (view.y + view.height * (ndc.y * 0.5f + 0.5f)));
            return true;
        }

        /// <summary>Whether the game shows where it is aimed.</summary>
        public bool Marks => _profile.Reticle != null;

        /// <summary>Where the clean aim lands in the world.</summary>
        public Vector3 Point()
        {
            _rig.Clean(out Vector3 eye, out Quaternion rotation);
            return Trace(eye, rotation * Vector3.forward);
        }

        private void LogOnce(string line)
        {
            if (_logged.Add(line)) Log.Line(line);
        }

        private GameObject GameObjectAt(MemberPath path)
        {
            PathValue v = path.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_said.Add(path.ToString(), v.Detail)) Log.Line("reticle: " + path + " unreadable: " + v.Detail);
                return null;
            }
            Transform t = Gates.TransformOf(v.Value);
            return t == null ? null : t.gameObject;
        }

        /// <summary>Called after the game's LateUpdate and before the UI draws.</summary>
        public void Update()
        {
            CheckPaths();
            Camera cam = _rig.Camera;
            _away = _rig.Inside && cam != null;
            if (_away)
            {
                _onScreen = false;
                _ndc = Away;
                MoveParts(cam);
                return;
            }
            if (!_rig.Active || cam == null)
            {
                Restore();
                return;
            }
            _rig.Clean(out Vector3 eye, out Quaternion rotation);
            Vector3 forward = rotation * Vector3.forward;
            Vector3 point = Trace(eye, forward);
            Matrix4x4 vp = _rig.DrawnProjection(cam) * _rig.TrackedView();
            Vector4 clip = vp * new Vector4(point.x, point.y, point.z, 1f);
            _onScreen = clip.w > MinClipW;
            if (!_onScreen)
            {
                Restore();
                return;
            }
            _ndc = new Vector2(clip.x / clip.w, clip.y / clip.w);
            _ahead = clip.w;
            MoveParts(cam);
        }

        // The crosshair, or its parts, to _ndc.
        private void MoveParts(Camera cam)
        {
            foreach (CanvasElement e in _elements) e.ApplyNdcOffset(_ndc, cam);
            if (_gui != null)
            {
                Rect viewport = cam.rect;
                ScreenOffset.Pixels(viewport.width, viewport.height, Screen.width, Screen.height, _ndc.x, _ndc.y, out float px, out float py);
                _gui.Shift(px, py);
            }
            ApplyDrawn(cam);
            if (_own != null && Own != null) _own.Apply(Own(), cam, _ndc);
            if (_playerOne && _profile.Reticle != null && _profile.Reticle.Dot) Hide();
        }

        // IMGUIReticle draws at the screen's centre plus this, and the aim's NDC spans the
        // camera's share of the screen.
        private Vector2 DotOffset()
        {
            Rect view = _rig.Camera.rect;
            ScreenOffset.FromScreenCentre(view.x, view.y, view.width, view.height, Screen.width, Screen.height, _ndc.x, _ndc.y,
                out float x, out float y);
            return new Vector2(x, y);
        }

        // [reticle] ui_camera, read each frame: the game may make its HUD camera again on a load.
        private Camera UiCameraNow()
        {
            PathValue v = _profile.Reticle.UiCamera.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_said.Add("ui_camera", v.Detail)) Log.Line("reticle: ui_camera " + _profile.Reticle.UiCamera + " unreadable: " + v.Detail);
                return null;
            }
            Camera c = v.Value as Camera;
            if (c == null && _logged.Add("ui_camera type")) Log.Line("reticle: ui_camera " + _profile.Reticle.UiCamera + " is a " + v.Value.GetType().Name + ", not a Camera");
            return c;
        }

        // NGUI's own lookup of the camera that draws a layer (UICamera.FindCameraForLayer), for a
        // crosshair that is an NGUI widget; null when the game has no NGUI.
        private static Func<int, Camera> NguiCamera(TypeIndex types)
        {
            Type ui = types.Find("UICamera");
            MethodInfo find = ui?.GetMethod("FindCameraForLayer", BindingFlags.Public | BindingFlags.Static, null, new[] { typeof(int) }, null);
            if (find == null) return null;
            PropertyInfo cached = ui.GetProperty("cachedCamera", BindingFlags.Public | BindingFlags.Instance);
            if (cached == null) throw new MissingMemberException("this game's NGUI UICamera has FindCameraForLayer but no cachedCamera");
            return layer =>
            {
                object c = find.Invoke(null, new object[] { layer });
                return MemberPath.IsNull(c) ? null : cached.GetValue(c, null) as Camera;
            };
        }

        /// <summary>Puts the crosshair back where this frame's Update put it, after game code moved it.</summary>
        public void Reapply()
        {
            Camera cam = _rig.Camera;
            if (cam == null || !(_away || (_rig.Active && _onScreen))) return;
            foreach (CanvasElement e in _elements) e.ApplyNdcOffset(_ndc, cam);
            ApplyDrawn(cam);
            if (_own != null && Own != null) _own.Apply(Own(), cam, _ndc);
        }

        // A part under another moved part, [reticle] elements included, rides on it: moving it too
        // would carry it twice. The elements are put back after each frame (AfterFrame), so a part
        // the game sets in world space each frame (Shipbreaker's
        // GrappleCrosshairController.UpdateCrosshair writes rectTransform.position) is set under
        // an unmoved parent and drawn with exactly the parent's offset. [reticle]
        // keep_between_frames keeps the elements moved between frames, so the profile refuses it with placed or
        // ui_camera, the only ways a part gets here.
        private void ApplyDrawn(Camera cam)
        {
            if (_drawn.Count == 0) return;
            _targets.Clear();
            for (int i = 0; i < _drawn.Count; i++) _targets.Add(GameObjectAt(_drawn[i].Key));
            _movers.Clear();
            _movers.AddRange(_targets);
            // Only an element a CanvasElement can move carries anything: a RectTransform under a canvas.
            foreach (MemberPath p in _elementPaths)
            {
                GameObject g = GameObjectAt(p);
                if (g != null && Canvases.UnderCanvas(g)) _movers.Add(g);
            }
            if (_rides.Length < _targets.Count) _rides = new bool[_targets.Count];
            Riding.Parts(_targets, _movers, Under, _rides);
            for (int i = 0; i < _drawn.Count; i++)
            {
                if (_rides[i])
                {
                    if (_said.Add("rides", _drawn[i].Key.ToString())) Log.Line("reticle: " + _drawn[i].Key + " sits under another listed element, so it moves with that one");
                    _drawn[i].Value.Restore();
                    continue;
                }
                _drawn[i].Value.Apply(_targets[i], cam, _ndc);
            }
        }

        /// <summary>Whether this aim moves any of the game's crosshair parts, so AfterFrame has to run.</summary>
        public bool MovesParts => _elements.Count > 0 || _drawn.Count > 0 || _own != null;

        /// <summary>
        /// After the frame is drawn: the crosshair parts the aim moved on a canvas, and the placed
        /// parts, go back to the game's own value, so game code that runs between frames reads its
        /// own. A game that keeps a part's place to write back later, tweens it, or lerps it from
        /// where it now is would otherwise take the offset in as its own, and it would stay on with
        /// the head back at centre. A part drawn through an NGUI camera keeps its offset: NGUI's
        /// panels build their geometry in their own LateUpdate, which may run before the host's.
        /// [reticle] keep_between_frames elements keep theirs too, and the next frame's Update moves
        /// them from the game's place the offset kept. They still come off in Restore, when the aim
        /// stops or its point is behind the view.
        /// </summary>
        public void AfterFrame()
        {
            bool putBack = _profile.Reticle == null || !_profile.Reticle.KeepBetweenFrames;
            foreach (CanvasElement e in _elements) e.AfterFrame(putBack);
            foreach (KeyValuePair<MemberPath, ScreenElement> d in _drawn)
            {
                if (d.Value.OnCanvas) d.Value.Restore();
            }
            foreach (ScreenElement e in _placed) e.Restore();
            if (_own != null && _own.OnCanvas) _own.Restore();
        }

        public void Restore()
        {
            foreach (CanvasElement e in _elements) e.Restore();
            foreach (KeyValuePair<MemberPath, ScreenElement> d in _drawn) d.Value.Restore();
            _gui?.Restore();
            _own?.Restore();
            foreach (Hidden h in _hidden) SetEnabled(h.Target, h.WasEnabled);
            _hidden.Clear();
        }

        private Vector3 Trace(Vector3 eye, Vector3 forward)
        {
            AimSection a = _profile.Aim;
            // [aim] target and skip read player one's state; the profile reader keeps them from [players] reticle.
            if (_playerOne && a.Target != null && !_targetOff && TargetDistance(a, eye, forward, out float picked))
                return eye + forward * picked;
            int mask = Mask(a.Mask, a.Layers, a.ExcludeLayers, "aim");
            int triggerMask = 0;
            foreach (string l in a.TriggerLayers) triggerMask |= LayerBit(l, "aim");
            mask |= triggerMask;
            Transform skip = _playerOne ? SkipRoot(a.Skip) : null;
            Vector3 origin = eye + forward * (float)a.MinDistanceM;
            float reach = (float)(a.MaxDistanceM - a.MinDistanceM);
            int n = Engine.Raycast(origin, forward, _hits, reach, mask, a.Triggers || triggerMask != 0);
            int best = NearestHit(n, skip, a.Triggers, triggerMask);
            bool hit = best >= 0;
            float distance = hit ? (float)a.MinDistanceM + _hits[best].distance : 0f;
            if (hit && Onward != null) hit = Onward(_hits[best], forward, ref distance);
            if (!hit) distance = (float)(_profile.Reticle?.DistanceM ?? a.MaxDistanceM);
            return eye + forward * distance;
        }

        // The index in _hits of the nearest of the first `count` that stops the aim, or -1.
        private int NearestHit(int count, Transform skip, bool triggers, int triggerMask)
        {
            int best = -1;
            for (int i = 0; i < count; i++)
            {
                RaycastHit h = _hits[i];
                if (skip != null && h.transform != null && h.transform.IsChildOf(skip)) continue;
                // A trigger stops the aim only on a trigger layer; the game's other triggers
                // (zones, interaction volumes) are not what a shot hits.
                if (!triggers && h.collider != null && h.collider.isTrigger && (triggerMask & (1 << h.collider.gameObject.layer)) == 0) continue;
                if (best < 0 || h.distance < _hits[best].distance) best = i;
            }
            return best;
        }

        /// <summary>
        /// [aim] target: how far down the clean aim the game's own pick lies; false when the game
        /// has picked nothing, or the pick is not in front of the eye.
        /// </summary>
        private bool TargetDistance(AimSection a, Vector3 eye, Vector3 forward, out float distance)
        {
            distance = 0f;
            PathValue v = a.Target.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                // Null is the game picking nothing; anything else unreadable is said once.
                if (v.Status != PathStatus.Null && _said.Add("target", v.Detail))
                    Log.Line("aim: target " + a.Target + " unreadable: " + v.Detail);
                return false;
            }
            if (v.Value == null) return false;
            if (!(v.Value is Collider c))
            {
                // A profile naming the wrong member: said once, and the target is not read again.
                Log.Line("aim: target " + a.Target + " is a " + v.Value.GetType().FullName + ", not a Collider, so [aim] target is off and the trace alone places the aim");
                _targetOff = true;
                return false;
            }
            if (c == null) return false;
            if (_colliderRaycast == null && _colliderBounds == null) FindColliderMembers();
            float min = (float)a.MinDistanceM;
            float reach = (float)a.MaxDistanceM;
            if (_colliderRaycast != null)
            {
                if (_colliderRaycast(c, new Ray(eye, forward), out RaycastHit hit, reach))
                {
                    distance = hit.distance;
                    return distance > min;
                }
            }
            // The game's pick may be a sphere cast that took the collider beside the line: the
            // aim ends level with its middle. A disabled collider's bounds are empty at the
            // world's origin, and say nothing.
            if (_colliderBounds == null) return false;
            Bounds b = _colliderBounds(c);
            if (b.extents == Vector3.zero) return false;
            distance = Vector3.Dot(b.center - eye, forward);
            return distance > min && distance < reach;
        }

        /// <summary>
        /// Collider.Raycast and Collider.bounds, read off the game's own UnityEngine (the host
        /// builds against stubs without them). A game may strip either; the target needs one.
        /// </summary>
        private void FindColliderMembers()
        {
            MethodInfo raycast = typeof(Collider).GetMethod("Raycast", BindingFlags.Public | BindingFlags.Instance, null,
                new[] { typeof(Ray), typeof(RaycastHit).MakeByRefType(), typeof(float) }, null);
            MethodInfo bounds = typeof(Collider).GetProperty("bounds", BindingFlags.Public | BindingFlags.Instance)?.GetGetMethod();
            if (raycast != null) _colliderRaycast = (ColliderRaycast)Delegate.CreateDelegate(typeof(ColliderRaycast), raycast);
            if (bounds != null) _colliderBounds = (Func<Collider, Bounds>)Delegate.CreateDelegate(typeof(Func<Collider, Bounds>), bounds);
            if (_colliderRaycast == null && _colliderBounds == null)
                throw new MissingMemberException("[aim] target needs UnityEngine.Collider.Raycast or Collider.bounds, and this game has neither");
            if (_colliderRaycast == null) Log.Line("aim: this game has no Collider.Raycast, so the aim ends level with the target's middle");
            if (_colliderBounds == null) Log.Line("aim: this game has no Collider.bounds, so a target off the aim line leaves the trace's depth");
        }

        /// <summary>A layer mask from paths to the game's own masks (or'd), or named layers, else Unity's default.</summary>
        public int Mask(List<MemberPath> paths, List<string> layers, List<string> exclude, string what)
        {
            int mask = paths.Count > 0 ? 0 : Physics.DefaultRaycastLayers;
            foreach (MemberPath path in paths)
            {
                PathValue v = path.Evaluate(_roots, _types);
                if (!v.Ok || v.Value == null)
                {
                    if (_said.Add(what, v.Detail)) Log.Line(what + ": mask " + path + " unreadable, using Unity's default: " + v.Detail);
                    mask = Physics.DefaultRaycastLayers;
                    break;
                }
                mask |= v.Value is LayerMask lm ? lm.value : Convert.ToInt32(v.Value);
            }
            if (paths.Count == 0 && layers.Count > 0)
            {
                mask = 0;
                foreach (string l in layers) mask |= LayerBit(l, what);
            }
            foreach (string l in exclude) mask &= ~LayerBit(l, what);
            return mask;
        }

        private int LayerBit(string name, string what)
        {
            int layer = LayerMask.NameToLayer(name);
            if (layer < 0)
            {
                if (_noLayer.Add(what, name)) Log.Line(what + ": this game has no layer named " + name);
                return 0;
            }
            return 1 << layer;
        }

        public Transform SkipRoot(MemberPath path)
        {
            if (path == null) return null;
            PathValue v = path.Evaluate(_roots, _types);
            return v.Ok ? Gates.TransformOf(v.Value) : null;
        }

        private void Hide()
        {
            if (_hidden.Count > 0) return;
            foreach (MemberPath p in _profile.Reticle.Hide)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (!v.Ok) continue;
                foreach (object target in Hideable(v.Value))
                {
                    _hidden.Add(new Hidden { Target = target, WasEnabled = Enabled(target) });
                    SetEnabled(target, false);
                }
            }
        }

        // A GameObject is hidden by its UI graphics and renderers, never SetActive: the game
        // owns the object's active state and may toggle it itself.
        private IEnumerable<object> Hideable(object value)
        {
            if (value is Behaviour || value is Renderer)
            {
                yield return value;
                yield break;
            }
            GameObject go = (value as GameObject) ?? (value as Component)?.gameObject;
            if (go == null) yield break;
            if (_graphic != null)
            {
                foreach (Component c in go.GetComponents<Component>())
                {
                    if (c != null && _graphic.IsInstanceOfType(c)) yield return c;
                }
            }
            foreach (Renderer r in go.GetComponents<Renderer>()) yield return r;
        }

        private static bool Enabled(object o) => o is Behaviour b ? b.enabled : o is Renderer r && r.enabled;

        private static void SetEnabled(object o, bool on)
        {
            if (MemberPath.IsNull(o)) return;
            if (o is Behaviour b) b.enabled = on;
            else if (o is Renderer r) r.enabled = on;
        }
    }
}
