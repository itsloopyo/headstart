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
    /// [first_person] hold: what the game itself reads to decide how the character moves and
    /// faces (a strafe or aim mode of its own), held at a value on player one's character while
    /// first person is played, so left and right sidestep, back walks backward and the body
    /// stays facing the view by the game's own code and animations.
    /// <para>
    /// A field hold writes a bool or enum field each frame and puts back what it held when the
    /// hold lets go. A method hold answers a bool method or property getter of the game's for that
    /// one instance; every other instance (other players, the AI) gets the game's own answer.
    /// A scaled method hold multiplies the method's first argument, a Vector3, for that one
    /// instance before the game's code runs. With fade_out_s it eases the scale back to 1 when a
    /// push-gated hold lets go for the push (it came inside the line, or stopped); with along_push_s
    /// it lays the step along the push for that long after the hold takes, and through the fade.
    /// The instance is the component of the member's type on the [first_person] body or under it.
    /// A hold lets go when first person is off or held by a gate, when [first_person.controls]
    /// do not hold (where the profile has them), and while any of its `unless` paths reads true.
    /// One with pushed_off_ahead_deg takes hold once the character is pushed further than that
    /// from straight ahead in the view, as the controls read the push, and lets go once the push
    /// is PushMarginDeg inside it, so a push held near the line does not switch every frame.
    /// A field hold with world_while_held turns those Vector3 fields of the same component from its
    /// own frame into the world on the frame the hold changes the field, and back on the frame it
    /// puts the game's value back.
    /// </para>
    /// </summary>
    public sealed class FirstPersonHolds
    {
        private const string HarmonyId = "headstart.unity.first_person_holds";
        private const string Where = "[first_person] hold ";
        private const BindingFlags Declared = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
        private const float PatchRetryS = 1f;
        private const float ScanS = 1f;
        private const double PushMarginDeg = 5;

        private sealed class Hold
        {
            public FirstPersonHold Section;
            public string Name;
            public bool Tried;
            public Type Type;
            public FieldInfo Field;
            public object Value;
            // world_while_held: Vector3 fields of the same component, in its own frame unless the field is at Value.
            public FieldInfo[] Turned = new FieldInfo[0];
            // The body last searched, and the component found on it (null: none, looked for again at NextScan).
            public Transform SearchedBody;
            public Component Found;
            public float NextScan;
            public Component Target;
            public object Was;
            // fade_out_s: the instance a scaled hold eases out on, and since when (Time.time).
            public Component FadeOn;
            public float FadeFrom;
            // When the hold last took its target (Time.time), for along_push_s.
            public float HeldFrom;
            public FirstPersonControls Controls;
        }

        // Every patched method runs on the main thread, as the rest of this does.
        private static readonly Dictionary<MethodBase, Hold> ByMethod = new Dictionary<MethodBase, Hold>();
        private static readonly object True = true;
        private static readonly object False = false;

        private readonly List<Hold> _holds = new List<Hold>();
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly CameraRig _rig;
        private readonly FirstPersonControls _controls;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        // Keyed by the unless path's own text, so a path that stays unreadable builds no key each frame.
        private readonly SaidOnce<string> _unlessUnread = new SaidOnce<string>();
        private float _nextTry;
        private bool _allTried;

        /// <param name="controls">[first_person.controls] when the profile has them, else null.</param>
        public FirstPersonHolds(List<FirstPersonHold> holds, TypeIndex types, IPathRoots roots, CameraRig rig, FirstPersonControls controls)
        {
            _types = types;
            _roots = roots;
            _rig = rig;
            _controls = controls;
            foreach (FirstPersonHold h in holds) _holds.Add(new Hold { Section = h, Name = h.Type + "." + h.Member, Controls = controls });
        }

        /// <summary>Finds each hold's member once its type has loaded. Main thread, each frame.</summary>
        public void Update()
        {
            if (_allTried || Engine.UnscaledTime < _nextTry) return;
            _nextTry = Engine.UnscaledTime + PatchRetryS;
            bool all = true;
            foreach (Hold h in _holds)
            {
                if (h.Tried) continue;
                Type type = _types.Find(h.Section.Type);
                if (type == null)
                {
                    if (_said.Add("wait", h.Name)) Log.Line("first person: hold " + h.Name + " waits for " + h.Section.Type + " to load");
                    all = false;
                    continue;
                }
                // Tried once: a throw below names what the game does not have, and is not retried.
                h.Tried = true;
                Resolve(h, type);
            }
            _allTried = all;
        }

        private void Resolve(Hold h, Type type)
        {
            if (!typeof(MonoBehaviour).IsAssignableFrom(type)) throw new InvalidOperationException(Where + h.Name + ": " + type.FullName + " is not a MonoBehaviour");
            if (h.Section.IsMethod) ResolveMethod(h, type);
            else ResolveField(h, type);
            h.Type = type;
            Log.Line("first person: hold " + h.Name + " found, to be held at " + h.Value);
        }

        private void ResolveMethod(Hold h, Type type)
        {
            MethodInfo method = DeclaredMethod(type, h.Section.Member, h.Name);
            if (h.Section.Scale > 0)
            {
                ParameterInfo[] args = method.GetParameters();
                if (args.Length == 0 || args[0].ParameterType != typeof(Vector3))
                    throw new InvalidOperationException(Where + h.Name + ": scale multiplies the first argument, and " + h.Name + "'s is not a Vector3");
                h.Value = "x" + h.Section.Scale.ToString(System.Globalization.CultureInfo.InvariantCulture) +
                          (h.Section.MaxSpeedMps > 0 ? " up to " + h.Section.MaxSpeedMps.ToString(System.Globalization.CultureInfo.InvariantCulture) + " m/s" : "");
                ByMethod[method] = h;
                _harmony.Patch(method, prefix: new HarmonyMethod(typeof(FirstPersonHolds).GetMethod(nameof(Multiply), BindingFlags.NonPublic | BindingFlags.Static)));
                return;
            }
            NeedBool(method, h.Name);
            h.Value = (bool)h.Section.Value ? True : False;
            ByMethod[method] = h;
            _harmony.Patch(method, postfix: new HarmonyMethod(typeof(FirstPersonHolds).GetMethod(nameof(Answer), BindingFlags.NonPublic | BindingFlags.Static)));
        }

        internal static MethodInfo DeclaredMethod(Type type, string member, string name)
        {
            MethodInfo method = null;
            foreach (MethodInfo m in type.GetMethods(Declared))
            {
                if (m.Name != member) continue;
                if (method != null) throw new InvalidOperationException(Where + name + ": " + type.FullName + " declares more than one " + member);
                method = m;
            }
            if (method == null || method.IsAbstract) throw new InvalidOperationException(Where + name + ": " + type.FullName + " declares no " + member + " with a body");
            return method;
        }

        internal static void NeedBool(MethodInfo method, string name)
        {
            if (method.ReturnType != typeof(bool)) throw new InvalidOperationException(Where + name + " returns " + method.ReturnType.Name + ", not bool");
        }

        private static void ResolveField(Hold h, Type type)
        {
            FieldInfo field = null;
            for (Type t = type; t != null && field == null; t = t.BaseType) field = t.GetField(h.Section.Member, Declared);
            if (field == null) throw new InvalidOperationException(Where + h.Name + ": " + type.FullName + " has no field " + h.Section.Member);
            if (field.FieldType == typeof(bool))
            {
                if (!(h.Section.Value is bool b)) throw new InvalidOperationException(Where + h.Name + " is a bool, so value must be true or false");
                h.Value = b ? True : False;
            }
            else if (field.FieldType.IsEnum)
            {
                if (!(h.Section.Value is string name) || !Enum.IsDefined(field.FieldType, name))
                    throw new InvalidOperationException(Where + h.Name + " is a " + field.FieldType.Name + ", so value must be one of its names: " + string.Join(", ", Enum.GetNames(field.FieldType)));
                h.Value = Enum.Parse(field.FieldType, name);
            }
            else throw new InvalidOperationException(Where + h.Name + " is a " + field.FieldType.Name + ", not a bool or an enum");
            h.Field = field;
            var turned = new List<FieldInfo>();
            foreach (string name in h.Section.WorldWhileHeld)
            {
                FieldInfo v = null;
                for (Type t = type; t != null && v == null; t = t.BaseType) v = t.GetField(name, Declared);
                if (v == null) throw new InvalidOperationException(Where + h.Name + ": world_while_held: " + type.FullName + " has no field " + name);
                if (v.FieldType != typeof(Vector3)) throw new InvalidOperationException(Where + h.Name + ": world_while_held: " + name + " is a " + v.FieldType.Name + ", not a Vector3");
                turned.Add(v);
            }
            h.Turned = turned.ToArray();
        }

        /// <summary>Each frame at the end of the host's LateUpdate, after the controls have settled whether they hold.</summary>
        public void LateUpdate()
        {
            FirstPerson fp = _rig.FirstPerson;
            bool played = _controls != null ? _controls.Engaged : fp.On && !_rig.FirstPersonHeld;
            Transform body = played ? fp.Body : null;
            foreach (Hold h in _holds)
            {
                if (h.Type == null) continue;
                Component found = body == null || Released(h) ? null : On(h, body);
                Component target = found != null && Pushed(h) ? found : null;
                if (!ReferenceEquals(found, h.FadeOn)) h.FadeOn = null;
                if (!ReferenceEquals(target, h.Target))
                {
                    if (target == null && found != null && ReferenceEquals(found, h.Target) && h.Section.FadeOutS > 0)
                    {
                        h.FadeOn = found;
                        h.FadeFrom = Time.time;
                    }
                    LetGo(h);
                    h.Target = target;
                    if (target != null)
                    {
                        h.HeldFrom = Time.time;
                        if (h.Field != null)
                        {
                            h.Was = h.Field.GetValue(target);
                            if (!h.Value.Equals(h.Was)) Turn(h, target, true);
                        }
                        if (_said.Add("held", h.Name + "|" + target.name)) Log.Line("first person: " + h.Name + " is held at " + h.Value + " on " + target.name);
                    }
                }
                if (h.Target != null && h.Field != null && !MemberPath.IsNull(h.Target)) h.Field.SetValue(h.Target, h.Value);
            }
        }

        /// <summary>Lets every hold go until the next LateUpdate; the host calls it when its frame throws.</summary>
        public void Release()
        {
            foreach (Hold h in _holds)
            {
                LetGo(h);
                h.FadeOn = null;
            }
        }

        public void Dispose()
        {
            Release();
            _harmony.UnpatchAll(HarmonyId);
            var mine = new List<MethodBase>();
            foreach (KeyValuePair<MethodBase, Hold> kv in ByMethod) if (_holds.Contains(kv.Value)) mine.Add(kv.Key);
            foreach (MethodBase m in mine) ByMethod.Remove(m);
        }

        private static void LetGo(Hold h)
        {
            if (h.Target != null && h.Field != null && !MemberPath.IsNull(h.Target))
            {
                h.Field.SetValue(h.Target, h.Was);
                if (!h.Value.Equals(h.Was)) Turn(h, h.Target, false);
            }
            h.Target = null;
            h.Was = null;
        }

        private static void Turn(Hold h, Component target, bool toWorld)
        {
            Transform frame = target.transform;
            foreach (FieldInfo f in h.Turned)
            {
                var v = (Vector3)f.GetValue(target);
                f.SetValue(target, toWorld ? frame.TransformDirection(v) : frame.InverseTransformDirection(v));
            }
        }

        private bool Pushed(Hold h)
        {
            double line = h.Section.PushedOffAheadDeg;
            if (line < 0) return true;
            return FirstPersonTurn.PushedPast(_controls.PushOffAheadDeg, line, PushMarginDeg, h.Target != null);
        }

        private bool Released(Hold h)
        {
            foreach (MemberPath p in h.Section.Unless)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (v.Ok)
                {
                    if (Gates.Truthy(v.Value)) return true;
                }
                else if (v.Status != PathStatus.Null && _unlessUnread.Add(p.ToString(), v.Detail))
                {
                    Log.Line("first person: hold " + h.Name + ": unless " + p + " unreadable: " + v.Detail);
                }
            }
            return false;
        }

        // The body's own component of the member's type, searched where the controls search theirs:
        // the body and its children.
        private Component On(Hold h, Transform body)
        {
            bool same = ReferenceEquals(body, h.SearchedBody);
            if (same && (ReferenceEquals(h.Found, null) ? Engine.UnscaledTime < h.NextScan : !MemberPath.IsNull(h.Found))) return h.Found;
            h.SearchedBody = body;
            h.Found = null;
            h.NextScan = Engine.UnscaledTime + ScanS;
            foreach (MonoBehaviour b in body.GetComponentsInChildren<MonoBehaviour>(true))
            {
                if (b != null && h.Type.IsInstanceOfType(b))
                {
                    h.Found = b;
                    break;
                }
            }
            if (h.Found == null && _said.Add("none", h.Name + "|" + body.name)) Log.Line("first person: " + body.name + " has no " + h.Type.FullName + ", so " + h.Name + " is not held");
            return h.Found;
        }

        private static void Answer(MethodBase __originalMethod, object __instance, ref bool __result)
        {
            if (ByMethod.TryGetValue(__originalMethod, out Hold h) && h.Target != null && ReferenceEquals(__instance, h.Target)) __result = (bool)h.Value;
        }

        private static void Multiply(MethodBase __originalMethod, object __instance, ref Vector3 __0)
        {
            if (!ByMethod.TryGetValue(__originalMethod, out Hold h)) return;
            double scale;
            Component on;
            if (h.Target != null && ReferenceEquals(__instance, h.Target))
            {
                scale = h.Section.Scale;
                on = h.Target;
                if (Time.time - h.HeldFrom < h.Section.AlongPushS) LayAlongPush(h, on, ref __0);
            }
            else if (h.FadeOn != null && ReferenceEquals(__instance, h.FadeOn))
            {
                scale = FirstPersonTurn.FadedScale(h.Section.Scale, Time.time - h.FadeFrom, h.Section.FadeOutS);
                if (scale == 1)
                {
                    h.FadeOn = null;
                    return;
                }
                on = h.FadeOn;
                if (h.Section.AlongPushS > 0) LayAlongPush(h, on, ref __0);
            }
            else return;
            __0 *= FirstPersonTurn.StepFactor(__0.magnitude, scale, h.Section.MaxSpeedMps, Time.deltaTime);
        }

        private static void LayAlongPush(Hold h, Component on, ref Vector3 step)
        {
            if (!h.Controls.TryPush(out Vector3 push)) return;
            Vector3 up = on.transform.up;
            float x = step.x, y = step.y, z = step.z;
            FirstPersonTurn.LayAlong(ref x, ref y, ref z, push.x, push.y, push.z, up.x, up.y, up.z);
            step = new Vector3(x, y, z);
        }
    }
}
