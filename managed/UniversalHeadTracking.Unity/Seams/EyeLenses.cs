// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Tells the effects in CentredLenses what an eye's own lens sees. A headset's lens is off centre, the other way in
    /// each eye, so fog worked out for a centred one is of a view some 15 degrees to the side. A centred lens is left
    /// to the game, as all of 3D without a headset is but for a game that sets one off centre itself.
    /// </summary>
    internal static class EyeLenses
    {
        private const string HarmonyId = "headstart.unity.eye_lenses";

        // Firewatch works its fog out in Update, before the eyes, and draws it from a command buffer in each.
        private static readonly HashSet<Material> Early = new HashSet<Material>();
        private static readonly List<Material> Gone = new List<Material>();
        private static bool _patched;

        public static void Patch(TypeIndex types)
        {
            if (_patched) return;
            _patched = true;
            List<MethodInfo> readers = CentredLenses.In(types.Find);
            if (readers.Count == 0) return;
            // One that is missing throws here, and not in the game's own method.
            RuntimeHelpers.RunClassConstructor(typeof(Gpu).TypeHandle);
            var harmony = new Harmony(HarmonyId);
            var ours = new HarmonyMethod(typeof(EyeLenses).GetMethod(nameof(Through), BindingFlags.NonPublic | BindingFlags.Static));
            foreach (MethodInfo m in readers)
            {
                harmony.Patch(m, transpiler: ours);
                Log.Line("view: " + m.DeclaringType.FullName + " goes by the lens of the eye it draws for");
            }
        }

        private static IEnumerable<CodeInstruction> Through(IEnumerable<CodeInstruction> instructions, MethodBase original)
        {
            // The camera it is handed, or the effect, which sits on one.
            int from = Array.FindIndex(original.GetParameters(), p => p.ParameterType == typeof(Camera)) + 1;
            foreach (CodeInstruction i in instructions)
            {
                MethodInfo ours = i.operand is MethodInfo called ? Instead(called) : null;
                if (ours == null)
                {
                    yield return i;
                    continue;
                }
                // What jumps to the call has to find it on the stack as well.
                var load = new CodeInstruction(OpCodes.Ldarg_S, (byte)from);
                load.labels.AddRange(i.labels);
                i.labels.Clear();
                yield return load;
                i.opcode = OpCodes.Call;
                i.operand = ours;
                yield return i;
            }
        }

        private static MethodInfo Instead(MethodInfo called)
        {
            if (called.DeclaringType != typeof(Material) || called.Name != "SetMatrix") return null;
            return typeof(EyeLenses).GetMethod(nameof(SetMatrix), BindingFlags.NonPublic | BindingFlags.Static, null,
                new[] { typeof(Material), called.GetParameters()[0].ParameterType, typeof(Matrix4x4), typeof(Component) }, null);
        }

        // By themselves, as a game without these effects may be built without them. Not in the stubs the host builds against.
        private static class Gpu
        {
            public static readonly Action<Material, int, Matrix4x4> SetMatrix = (Action<Material, int, Matrix4x4>)Delegate.CreateDelegate(
                typeof(Action<Material, int, Matrix4x4>), typeof(Material).GetMethod("SetMatrix", new[] { typeof(int), typeof(Matrix4x4) }));
            public static readonly Func<string, int> Id = (Func<string, int>)Delegate.CreateDelegate(
                typeof(Func<string, int>), typeof(Shader).GetMethod("PropertyToID", new[] { typeof(string) }));
            public static readonly int Corners = Id(CentredLenses.FogCorners);
        }

        private static void SetMatrix(Material material, string name, Matrix4x4 value, Component from) => SetMatrix(material, Gpu.Id(name), value, from);

        private static void SetMatrix(Material material, int id, Matrix4x4 value, Component from)
        {
            if (id == Gpu.Corners)
            {
                if (!EyeDrawing.Any) Early.Add(material);
                else if (from.GetComponent<Camera>() is Camera cam && OffCentre(cam)) value = Corners(cam);
            }
            Gpu.SetMatrix(material, id, value);
        }

        private static bool OffCentre(Camera cam)
        {
            Matrix4x4 lens = cam.projectionMatrix;
            return !cam.orthographic && (lens.m02 != 0f || lens.m12 != 0f);
        }

        private static Matrix4x4 Corners(Camera cam)
        {
            // Not the transform, which a camera with a view matrix of its own need not follow.
            Matrix4x4 view = cam.worldToCameraMatrix;
            Matrix4x4 lens = cam.projectionMatrix;
            var right = new Vector3(view.m00, view.m01, view.m02);
            var up = new Vector3(view.m10, view.m11, view.m12);
            var ahead = new Vector3(-view.m20, -view.m21, -view.m22);
            Matrix4x4 rows = Matrix4x4.identity;
            for (int i = 0; i < 4; i++)
            {
                CentredLenses.Corner(i, lens.m00, lens.m02, lens.m11, lens.m12, out float x, out float y);
                Vector3 to = (ahead + right * x + up * y) * cam.farClipPlane;
                rows.SetRow(i, new Vector4(to.x, to.y, to.z, 0f));
            }
            return rows;
        }

        /// <summary>
        /// A camera is about to draw, with the lens of the eye on it if it draws for one. What was worked out ahead has to
        /// be told of a centred lens too: a scope's glass is drawn after the eyes, and would have the last one's.
        /// </summary>
        public static void BeforeCamera(Camera cam)
        {
            if (Early.Count == 0 || !EyeDrawing.Any || cam.orthographic) return;
            Matrix4x4 corners = Corners(cam);
            foreach (Material m in Early)
            {
                if (MemberPath.IsNull(m)) Gone.Add(m);
                else Gpu.SetMatrix(m, Gpu.Corners, corners);
            }
            if (Gone.Count == 0) return;
            foreach (Material m in Gone) Early.Remove(m);
            Gone.Clear();
        }
    }
}
