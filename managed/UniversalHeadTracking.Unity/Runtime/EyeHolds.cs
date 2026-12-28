// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>[stereo] hold: patches the methods the profile names, once the eyes of a headset are first drawn.</summary>
    internal sealed class EyeHolds : IDisposable
    {
        private const string HarmonyId = "headstart.unity.eyeholds";

        // Every patched method is a Unity message or runs from one, on the main thread, as the rest of this does.
        private static readonly Dictionary<MethodBase, List<EyeHold>> ByMethod = new Dictionary<MethodBase, List<EyeHold>>();
        private static bool _on;

        private readonly List<StereoHold> _holds;
        private readonly TypeIndex _types;
        private readonly string _profile;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private bool _looked;

        public EyeHolds(List<StereoHold> holds, TypeIndex types, string profile)
        {
            _holds = holds;
            _types = types;
            _profile = profile;
        }

        /// <summary>Every frame: whether the scene is drawn for the eyes of a headset.</summary>
        public void Hold(bool on)
        {
            _on = on;
            if (!on || _looked) return;
            _looked = true;
            foreach (StereoHold h in _holds)
            {
                string name = h.Type + "." + h.Member;
                EyeHold hold = EyeHold.Of(h, _types.Find, out string refused);
                if (hold == null)
                {
                    Log.Line("vr: " + _profile + ": [stereo] hold " + name + " refused: " + refused);
                    continue;
                }
                if (!ByMethod.TryGetValue(hold.During, out List<EyeHold> all))
                {
                    try
                    {
                        _harmony.Patch(hold.During, prefix: Own(nameof(Prefix)), finalizer: Own(nameof(Finalizer)));
                    }
                    catch (Exception e)
                    {
                        Log.Line("vr: " + _profile + ": [stereo] hold " + name + " refused: " + h.During + " cannot be followed: " + e);
                        continue;
                    }
                    ByMethod.Add(hold.During, all = new List<EyeHold>());
                }
                all.Add(hold);
                Log.Line("vr: " + name + " is " + Convert.ToString(h.Value, System.Globalization.CultureInfo.InvariantCulture) + " in each " + h.During + " while the eyes of a headset are drawn ([stereo] hold)");
            }
        }

        private static HarmonyMethod Own(string patch) =>
            new HarmonyMethod(typeof(EyeHolds).GetMethod(patch, BindingFlags.NonPublic | BindingFlags.Static));

        public void Dispose()
        {
            _on = false;
            _harmony.UnpatchAll(HarmonyId);
            ByMethod.Clear();
        }

        private static void Prefix(MethodBase __originalMethod, object __instance, out object[] __state)
        {
            __state = _on && ByMethod.TryGetValue(__originalMethod, out List<EyeHold> all) ? EyeHold.TakeOn(all, __instance) : null;
        }

        private static Exception Finalizer(Exception __exception, MethodBase __originalMethod, object __instance, object[] __state)
        {
            if (__state != null) EyeHold.PutBack(ByMethod[__originalMethod], __instance, __state);
            return __exception;
        }
    }
}
