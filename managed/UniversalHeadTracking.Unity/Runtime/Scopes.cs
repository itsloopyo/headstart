// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [[scope]]: a game method that runs with the camera clean or tracked for its duration. The pose
    /// is only on the camera while it renders, so most game code sees the clean camera anyway; a clean
    /// scope is for game code that runs inside the render (an OnPreCull, an image effect) and must aim
    /// straight, or for code that places a mark on a canvas the game hangs in front of the camera
    /// (Screen Space - Camera): in view_matrix mode the canvas is laid out from the clean transform,
    /// so the mark is placed through the clean view and the render carries it with the world. With
    /// hold = "frame" a clean scope also takes off the tracked view and the GameFov lens held between
    /// renders. A tracked scope is for code that places something by where the player looks (a
    /// portal's camera, a fog quad at the near plane). A drawn scope is a tracked one that also moves
    /// the camera's transform and puts GameFov on, for game code that only reads the camera to cull
    /// from its transform and lens before the render, and would otherwise leave gaps at the edges the
    /// head turns or GameFov widens to. Whatever the method writes to the camera is undone with the
    /// pose.
    /// The pose comes off or goes on in a prefix and is put back in a finalizer, so a throw
    /// cannot leave it.
    /// A head_direction scope is for a method that returns a world direction the game scans
    /// along (a signalscope, a scanner): it returns where the head looks while the pose is
    /// drawn, unless one of its unless paths reads true.
    /// An eye scope is for game code that casts a ray from the camera's transform (what is
    /// hovered, where a piece goes): while [first_person] is on, or the swoop flies, the
    /// transform is put at the clean first-person eye for the method and back after it.
    /// An each_eye scope is for a method that prepares the drawing by the camera (it places a
    /// portal's cameras): while the player is inside the game with a VR headset on, it runs for
    /// each eye once the frame is done, with the camera at that eye, and not where the game calls it.
    /// The middle of an eye's picture is not where the eye looks, so one that fills_view sees through a
    /// wider lens that is centred there.
    /// A clean, tracked or drawn scope that is on_hud is for a method that places something on the HUD by where
    /// the camera sees it: inside a VR headset it sees through the panel that the HUD is on then, and through
    /// the lens at GameFov on a flat screen.
    /// A skipped scope is for a method that sends a camera's picture somewhere of its own as the camera draws,
    /// as one that draws the scene smaller does: it does not run while 3D or a VR headset has a camera draw for an eye.
    /// An after_eyes scope is for a method that takes what is drawn on by a step each time a camera has drawn, as the waves
    /// of a sea: with a camera drawing for both eyes it runs once, after them.
    /// Patched as soon as the method's type is loaded.
    /// </summary>
    public sealed class Scopes
    {
        private const string HarmonyId = "headstart.unity.scopes";
        private const int MaxHits = 16;
        private const float PatchRetryS = 1f;
        // How far short of a wall between `from` and the eye the ray's start is kept.
        private const float WallMarginM = 0.02f;
        private const float MinRayM = 1e-4f;

        private static Scopes _instance;
        private static readonly Dictionary<MethodBase, ScopeView> Views = new Dictionary<MethodBase, ScopeView>();
        private static readonly HashSet<MethodBase> OnHud = new HashSet<MethodBase>();
        private static readonly Dictionary<MethodBase, Scope> Directions = new Dictionary<MethodBase, Scope>();
        private static readonly Dictionary<MethodBase, Scope> Eyes = new Dictionary<MethodBase, Scope>();
        // The calls of each_eye methods that wait for the eyes, on what they were made.
        private readonly WaitingCalls<KeyValuePair<MethodInfo, object>> _waiting = new WaitingCalls<KeyValuePair<MethodInfo, object>>();
        private readonly LateCalls _late = new LateCalls();
        private static readonly HashSet<MethodBase> FillView = new HashSet<MethodBase>();
        // An eye scope inside another leaves the camera where the outer one put it.
        private static int _eyeDepth;

        private readonly SaidOnce<string> _logged = new SaidOnce<string>();
        private readonly RaycastHit[] _hits = new RaycastHit[MaxHits];

        private readonly CameraRig _rig;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly List<Scope> _pending;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private float _nextTry;

        public Scopes(Profile profile, TypeIndex types, IPathRoots roots, CameraRig rig)
        {
            _instance = this;
            _rig = rig;
            _types = types;
            _roots = roots;
            _pending = new List<Scope>(profile.Scopes);
        }

        /// <summary>Set by the host each frame: each_eye methods wait for RunWaiting.</summary>
        public bool Wait
        {
            get => _waiting.Wait;
            set => _waiting.Wait = value;
        }

        /// <summary>Set by the host each frame: they run when the game calls them, and RunWaiting runs them once more.</summary>
        public bool Repeat
        {
            set => _waiting.Repeat = value;
        }

        public bool HasCalls => _waiting.Any;

        /// <summary>
        /// Set by the host: the cameras draw for the eyes of a headset, or 3D is on. The game's own frame is the left eye
        /// then, and with it at a smaller scale and the right eye at the whole one the two would not match.
        /// </summary>
        public Func<bool> DrawsForAnEye { private get; set; }

        /// <summary>Whether the player looks through [vr] glass, which shows what lies along the aim: a head_direction scope leaves the
        /// game's own answer then.</summary>
        public Func<bool> LooksThroughGlass { private get; set; }

        private static bool SkippedPrefix() => _instance == null || !_instance.DrawsForAnEye();

        /// <summary>Runs what waits, for the eye that is being drawn.</summary>
        public void RunWaiting() => _waiting.Run(Call);

        /// <summary>Runs what no eye was drawn for and what is for after them, by the game's own camera, and then nothing waits.</summary>
        public void FinishWaiting()
        {
            _waiting.Finish(Call);
            _late.Run(Call);
        }

        // What the method throws goes where it would have gone, to the game's Player.log.
        private void Call(KeyValuePair<MethodInfo, object> call)
        {
            if (MemberPath.IsNull(call.Value)) return;
            bool centred = _rig.DrawsEye && FillView.Contains(call.Key);
            try
            {
                if (centred) _rig.CentreLens();
                call.Key.Invoke(call.Value, null);
            }
            catch (TargetInvocationException e)
            {
                Debug.LogError(e.InnerException);
                if (_logged.Add("each_eye", call.Key.Name)) Log.Line("scope: " + call.Key.DeclaringType + "." + call.Key.Name + " threw (later throws there go only to Player.log): " + e.InnerException);
            }
            finally
            {
                if (centred) _rig.EyeLens();
            }
        }

        private static bool EachEyePrefix(MethodInfo __originalMethod, object __instance)
        {
            Scopes self = _instance;
            return self == null || !self._waiting.Keep(new KeyValuePair<MethodInfo, object>(__originalMethod, __instance));
        }

        private static bool AfterEyesPrefix(MethodInfo __originalMethod, object __instance) =>
            _instance == null || !_instance._late.Keep(__originalMethod, __instance, _instance.DrawsForAnEye());

        /// <summary>Patches the scopes whose types have loaded since the last try.</summary>
        public void Update()
        {
            if (_pending.Count == 0 || Engine.UnscaledTime < _nextTry) return;
            _nextTry = Engine.UnscaledTime + PatchRetryS;
            for (int i = _pending.Count - 1; i >= 0; i--)
            {
                Scope s = _pending[i];
                Type type = _types.Find(s.Type);
                if (type == null) continue;
                _pending.RemoveAt(i);
                Patch(s, DeclaredMethods(s, type));
            }
        }

        private static List<MethodInfo> DeclaredMethods(Scope s, Type type)
        {
            var found = new List<MethodInfo>();
            foreach (MethodInfo m in type.GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly))
            {
                if (m.Name == s.Method && !m.IsAbstract && !m.IsGenericMethodDefinition) found.Add(m);
            }
            if (found.Count == 0) throw new InvalidOperationException("[[scope]] " + s.Type + "." + s.Method + ": " + type.FullName + " declares no such method");
            return found;
        }

        private void Patch(Scope s, List<MethodInfo> found)
        {
            if (s.View == ScopeView.HeadDirection)
            {
                foreach (MethodInfo m in found)
                {
                    if (m.ReturnType != typeof(Vector3))
                        throw new InvalidOperationException("[[scope]] " + s.Type + "." + s.Method + " returns " + m.ReturnType.Name + ", and a head_direction scope needs a Vector3");
                    Directions[m] = s;
                    _harmony.Patch(m, postfix: Own(nameof(DirectionPostfix)));
                }
                Log.Line("scope: " + s.Type + "." + s.Method + " returns where the head looks (" + found.Count + " overload(s))");
                return;
            }
            if (s.View == ScopeView.Eye)
            {
                foreach (MethodInfo m in found)
                {
                    Eyes[m] = s;
                    _harmony.Patch(m, prefix: Own(nameof(EyePrefix)), finalizer: Own(nameof(EyeFinalizer)));
                }
                Log.Line("scope: " + s.Type + "." + s.Method + " runs with the camera at the first-person eye (" + found.Count + " overload(s))");
                return;
            }
            if (s.View == ScopeView.Skipped)
            {
                foreach (MethodInfo m in found)
                {
                    if (m.ReturnType != typeof(void))
                        throw new InvalidOperationException("[[scope]] " + s.Type + "." + s.Method + " answers something, so it cannot be skipped");
                    _harmony.Patch(m, prefix: Own(nameof(SkippedPrefix)));
                }
                Log.Line("scope: " + s.Type + "." + s.Method + " does not run while an eye is drawn (" + found.Count + " overload(s))");
                return;
            }
            if (s.View == ScopeView.AfterEyes)
            {
                foreach (MethodInfo m in found)
                {
                    RefuseToWait(s, m, "after the eyes");
                    _harmony.Patch(m, prefix: Own(nameof(AfterEyesPrefix)));
                }
                Log.Line("scope: " + s.Type + "." + s.Method + " runs once after both eyes are drawn (" + found.Count + " overload(s))");
                return;
            }
            foreach (MethodInfo m in found)
            {
                if (s.EachEye)
                {
                    RefuseToWait(s, m, "once for each eye");
                    HarmonyMethod wait = Own(nameof(EachEyePrefix));
                    // Ahead of Prefix, which has nothing to put on for a call that waits.
                    wait.priority = Priority.First;
                    _harmony.Patch(m, prefix: wait);
                    if (s.FillsView) FillView.Add(m);
                }
                Views[m] = s.View;
                if (s.OnHud) OnHud.Add(m);
                _harmony.Patch(m, prefix: Own(nameof(Prefix)), finalizer: Own(nameof(Finalizer)));
            }
            Log.Line("scope: " + s.Type + "." + s.Method + " runs with the " + (s.View == ScopeView.Clean ? "clean" : s.View == ScopeView.Drawn ? "drawn" : "tracked") + " camera" + (s.OnHud ? ", in a headset through the HUD's panel" : "") + " (" + found.Count + " overload(s))");
        }

        private static void RefuseToWait(Scope s, MethodInfo m, string when)
        {
            if (m.IsStatic || m.ReturnType != typeof(void) || m.GetParameters().Length > 0)
                throw new InvalidOperationException("[[scope]] " + s.Type + "." + s.Method + " can run " + when + " only if it takes nothing, answers nothing and is not static");
        }

        private static HarmonyMethod Own(string patch) =>
            new HarmonyMethod(typeof(Scopes).GetMethod(patch, BindingFlags.NonPublic | BindingFlags.Static));

        public void Dispose() => _harmony.UnpatchAll(HarmonyId);

        /// <summary>What a clean, tracked or drawn scope changed, for its finalizer to put back.</summary>
        private sealed class ViewState
        {
            // Clean: each camera the pose was taken off, and whether its transform carried it.
            public List<KeyValuePair<Camera, bool>> Lifted;
            // Clean: what hold = "frame" held on each camera, taken off.
            public List<KeyValuePair<Camera, CameraRig.HeldState>> Held;
            // Clean: inside, what a tracked or drawn scope around it has on the camera, taken off.
            public CameraRig.ScopeSight Sight;
            // Clean: what an image effect that is running has on its camera, taken off.
            public object Effect;
            // Tracked or drawn.
            public CameraRig.ScopePose Posed;
        }

        private static void Prefix(MethodBase __originalMethod, out ViewState __state)
        {
            __state = null;
            Scopes self = _instance;
            if (self == null || !Views.TryGetValue(__originalMethod, out ScopeView view)) return;
            CameraRig rig = self._rig;
            bool onHud = OnHud.Contains(__originalMethod);
            if (view == ScopeView.Clean && !(onHud && rig.Inside))
            {
                object effect = ImageEffects.Lift();
                CameraRig.ScopeSight sight = rig.LiftSight();
                List<KeyValuePair<Camera, CameraRig.HeldState>> held = rig.LiftHeld(onHud);
                if (!rig.AnyApplied && held == null && sight == null && effect == null) return;
                __state = new ViewState { Lifted = new List<KeyValuePair<Camera, bool>>(), Held = held, Sight = sight, Effect = effect };
                foreach (Camera c in rig.AppliedCameras())
                {
                    __state.Lifted.Add(new KeyValuePair<Camera, bool>(c, rig.TransformMoved(c)));
                    rig.Undo(c);
                }
            }
            else
            {
                // Tracked: the view matrix alone for a deferred camera, so the method's own reads
                // of the transform stay clean, as in view_matrix mode. Drawn moves the transform too.
                CameraRig.ScopePose posed = rig.ApplyScope(drawn: view != ScopeView.Tracked, onHud: onHud);
                if (posed != null) __state = new ViewState { Posed = posed };
            }
        }

        /// <summary>Where an eye scope found the camera's transform, to put it back.</summary>
        private sealed class EyeState
        {
            public Transform Transform;
            public Vector3 Position;
            public Quaternion Rotation;
        }

        private static void EyePrefix(MethodBase __originalMethod, out EyeState __state)
        {
            __state = null;
            Scopes self = _instance;
            if (self == null || !Eyes.TryGetValue(__originalMethod, out Scope scope)) return;
            CameraRig rig = self._rig;
            Camera cam = rig.Camera;
            if (cam == null || MemberPath.IsNull(cam) || rig.FirstPerson == null) return;
            if (_eyeDepth > 0)
            {
                _eyeDepth++;
                __state = new EyeState();
                return;
            }
            // Read the camera as the game has it now, not as it stood earlier in the frame.
            rig.CameraMoved();
            if (!rig.FirstPersonView && !rig.Flying) return;
            // Moving a transform the pose is on (transform modes, mid-render) would move the
            // tracked camera; the eye is only for game code that runs between renders.
            if (rig.Mode != ApplyMode.ViewMatrix && rig.IsApplied(cam)) return;
            rig.Clean(out Vector3 eye, out Quaternion rotation);
            if (!self.KeepOutOfWalls(scope, ref eye)) return;
            Transform t = cam.transform;
            __state = new EyeState { Transform = t, Position = t.position, Rotation = t.rotation };
            _eyeDepth = 1;
            t.position = eye;
            t.rotation = rotation;
        }

        // Stops the eye short of anything between the scope's from point (inside the character, kept
        // out of walls by the game) and it, so a head through a wall does not cast from the far side.
        // False, said once, when from cannot be read: the method then runs from the game's camera.
        private bool KeepOutOfWalls(Scope scope, ref Vector3 eye)
        {
            PathValue v = scope.From.Evaluate(_roots, _types);
            Transform from = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (from == null)
            {
                if (_logged.Add(scope.Method, v.Detail))
                    Log.Line("scope: " + scope.Type + "." + scope.Method + " runs from the game's camera, not the eye: from " + scope.From + " unreadable: " + (v.Ok ? "not a Transform" : v.Detail));
                return false;
            }
            Vector3 start = from.position;
            Vector3 along = eye - start;
            float length = along.magnitude;
            if (length < MinRayM) return true;
            along /= length;
            Transform own = CharacterOf(from);
            int n = Engine.Raycast(start, along, _hits, length, Physics.DefaultRaycastLayers, triggers: false);
            float nearest = length;
            for (int i = 0; i < n; i++)
            {
                RaycastHit h = _hits[i];
                if (h.transform != null && h.transform.IsChildOf(own)) continue;
                if (h.distance < nearest) nearest = h.distance;
            }
            if (nearest < length) eye = start + along * Mathf.Max(0f, nearest - WallMarginM);
            return true;
        }

        // The character the point is in: the body its rigidbody moves (never a ship or seat it stands on), else its root.
        private static Transform CharacterOf(Transform point)
        {
            Rigidbody body = Engine.InParent<Rigidbody>(point);
            if (body != null) return body.transform;
            Transform root = point;
            while (root.parent != null) root = root.parent;
            return root;
        }

        private static Exception EyeFinalizer(Exception __exception, EyeState __state)
        {
            if (__state == null) return __exception;
            _eyeDepth--;
            if (__state.Transform == null) return __exception;
            if (!MemberPath.IsNull(__state.Transform))
            {
                __state.Transform.position = __state.Position;
                __state.Transform.rotation = __state.Rotation;
            }
            // The clean view read while the camera was at the eye is from where the game had it.
            _instance?._rig.CameraMoved();
            return __exception;
        }

        private static void DirectionPostfix(MethodBase __originalMethod, ref Vector3 __result)
        {
            Scopes self = _instance;
            if (self == null || !(self._rig.Active || self._rig.Inside) || self._rig.Camera == null || !Directions.TryGetValue(__originalMethod, out Scope s)) return;
            if (self._rig.Inside && self.LooksThroughGlass()) return;
            foreach (MemberPath p in s.Unless)
            {
                PathValue v = p.Evaluate(self._roots, self._types);
                if (v.Ok && Gates.Truthy(v.Value)) return;
            }
            __result = self._rig.TrackedForward;
        }

        private static readonly Comparison<KeyValuePair<Camera, bool>> TrackedFirst = (x, y) =>
            (ReferenceEquals(y.Key, _instance._rig.Camera) ? 1 : 0) - (ReferenceEquals(x.Key, _instance._rig.Camera) ? 1 : 0);

        private static Exception Finalizer(Exception __exception, ViewState __state)
        {
            if (__state == null) return __exception;
            CameraRig rig = _instance._rig;
            if (__state.Posed != null)
            {
                rig.UndoScope(__state.Posed);
                return __exception;
            }
            if (__state.Held != null) rig.PutHeldBack(__state.Held);
            if (__state.Sight != null) rig.PutSightBack(__state.Sight);
            // The tracked camera goes back on first, so a camera hung under it rides its transform
            // again instead of taking a pose of its own as well.
            __state.Lifted.Sort(TrackedFirst);
            foreach (KeyValuePair<Camera, bool> kv in __state.Lifted)
            {
                if (MemberPath.IsNull(kv.Key)) continue;
                rig.Reapply(kv.Key, onTransform: kv.Value);
            }
            if (__state.Effect != null) ImageEffects.PutBack(__state.Effect);
            return __exception;
        }
    }
}
