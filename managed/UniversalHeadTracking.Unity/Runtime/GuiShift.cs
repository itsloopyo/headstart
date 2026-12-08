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
    /// [reticle] imgui: a crosshair the game draws itself in OnGUI. While each named method runs,
    /// GUI.matrix is moved by the pixels the aim is off the view's centre, so everything the method
    /// draws lands on the aim, and is put back after it. Each method is patched once for the life
    /// of the process, as soon as its type has loaded; a rebuilt host takes the patches over.
    /// </summary>
    internal sealed class GuiShift
    {
        private const string HarmonyId = "headstart.unity.reticle_imgui";
        private const float PatchRetryS = 1f;

        private static readonly HashSet<MethodBase> Patched = new HashSet<MethodBase>();
        private static readonly Harmony Harmony = new Harmony(HarmonyId);
        private static bool _on;
        private static float _x;
        private static float _y;

        private readonly TypeIndex _types;
        private readonly List<string> _pending;
        private readonly HashSet<string> _waiting = new HashSet<string>();
        private float _nextTry;

        public GuiShift(List<string> methods, TypeIndex types)
        {
            _types = types;
            _pending = new List<string>(methods);
            _on = false;
        }

        /// <summary>Moves what the methods draw by (<paramref name="x"/>, <paramref name="y"/>) pixels, y up.</summary>
        public void Shift(float x, float y)
        {
            PatchLoaded();
            _x = x;
            _y = y;
            _on = true;
        }

        public void Restore() => _on = false;

        private void PatchLoaded()
        {
            if (_pending.Count == 0 || Engine.UnscaledTime < _nextTry) return;
            _nextTry = Engine.UnscaledTime + PatchRetryS;
            for (int i = _pending.Count - 1; i >= 0; i--)
            {
                string name = _pending[i];
                int dot = name.LastIndexOf('.');
                Type type = _types.Find(name.Substring(0, dot));
                if (type == null)
                {
                    if (_waiting.Add(name)) Log.Line("reticle: [reticle] imgui " + name + ": no such type loaded yet, looked for again each second");
                    continue;
                }
                _pending.RemoveAt(i);
                string method = name.Substring(dot + 1);
                int count = 0;
                foreach (MethodInfo m in type.GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly))
                {
                    if (m.Name != method || m.IsAbstract || m.IsGenericMethodDefinition) continue;
                    count++;
                    if (Patched.Contains(m)) continue;
                    Harmony.Patch(m, prefix: Own(nameof(Prefix)), finalizer: Own(nameof(Finalizer)));
                    Patched.Add(m);
                }
                if (count == 0) throw new InvalidOperationException("[reticle] imgui " + name + ": " + type.FullName + " declares no such method");
                Log.Line("reticle: " + name + " draws on the aim (" + count + " overload(s))");
            }
        }

        private static HarmonyMethod Own(string patch) =>
            new HarmonyMethod(typeof(GuiShift).GetMethod(patch, BindingFlags.NonPublic | BindingFlags.Static));

        // GUI y runs down the screen. The move goes on ahead of the matrix the game has set when
        // the method starts, so it is in screen pixels whatever that matrix scales by; a method
        // that sets GUI.matrix itself replaces the move, so the method named is the one that draws.
        // The matrix is put back only where the move went on, so with it off the method runs as
        // the game wrote it.
        private static void Prefix(out Matrix4x4? __state)
        {
            __state = null;
            if (!_on) return;
            Matrix4x4 was = GUI.matrix;
            __state = was;
            GUI.matrix = Matrix4x4.TRS(new Vector3(_x, -_y, 0f), Quaternion.identity, Vector3.one) * was;
        }

        private static Exception Finalizer(Exception __exception, Matrix4x4? __state)
        {
            if (__state.HasValue) GUI.matrix = __state.Value;
            return __exception;
        }
    }
}
