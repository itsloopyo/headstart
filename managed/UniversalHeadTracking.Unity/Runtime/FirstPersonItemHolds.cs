// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [first_person] hold with a body on $item: a bool method of the players' items answered with the
    /// profile's value for each player whose view is at the character's eye. Every other item, and that
    /// player's own once the view leaves the eye, gets the game's own answer.
    /// </summary>
    public sealed class FirstPersonItemHolds : IDisposable
    {
        private const string HarmonyId = "headstart.unity.first_person_item_holds";
        private const float PatchRetryS = 1f;

        // Every patched method runs on the main thread, as the rest of this does.
        private static readonly Dictionary<MethodBase, bool> ByMethod = new Dictionary<MethodBase, bool>();
        private static readonly HashSet<MethodBase> Said = new HashSet<MethodBase>();
        private static Func<object, bool> _atEye;

        private readonly List<FirstPersonHold> _waiting;
        private readonly TypeIndex _types;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private readonly HashSet<string> _saidWaiting = new HashSet<string>();
        private float _nextTry;

        /// <param name="atEye">Whether an item is a player's whose view is at the eye.</param>
        public FirstPersonItemHolds(List<FirstPersonHold> holds, TypeIndex types, Func<object, bool> atEye)
        {
            _waiting = new List<FirstPersonHold>(holds);
            _types = types;
            _atEye = atEye;
        }

        /// <summary>Finds each hold's method once its type has loaded. Main thread, each frame.</summary>
        public void Update()
        {
            if (_waiting.Count == 0 || Engine.UnscaledTime < _nextTry) return;
            _nextTry = Engine.UnscaledTime + PatchRetryS;
            for (int i = _waiting.Count - 1; i >= 0; i--)
            {
                FirstPersonHold h = _waiting[i];
                Type type = _types.Find(h.Type);
                string name = h.Type + "." + h.Member;
                if (type == null)
                {
                    if (_saidWaiting.Add(name)) Log.Line("first person: hold " + name + " waits for " + h.Type + " to load");
                    continue;
                }
                // Tried once: a throw below names what the game does not have, and is not retried.
                _waiting.RemoveAt(i);
                MethodInfo method = FirstPersonHolds.DeclaredMethod(type, h.Member, name);
                FirstPersonHolds.NeedBool(method, name);
                _harmony.Patch(method, postfix: new HarmonyMethod(typeof(FirstPersonItemHolds).GetMethod(nameof(Answer), BindingFlags.NonPublic | BindingFlags.Static)));
                ByMethod[method] = (bool)h.Value;
                Log.Line("first person: hold " + name + " found, to be answered " + h.Value + " for a player at the eye");
            }
        }

        public void Dispose()
        {
            _harmony.UnpatchAll(HarmonyId);
            ByMethod.Clear();
            Said.Clear();
            _atEye = null;
        }

        private static void Answer(MethodBase __originalMethod, object __instance, ref bool __result)
        {
            if (!ByMethod.TryGetValue(__originalMethod, out bool value) || !_atEye(__instance)) return;
            __result = value;
            if (Said.Add(__originalMethod)) Log.Line("first person: " + __originalMethod.Name + " is answered " + value + " while the view is at the eye");
        }
    }
}
