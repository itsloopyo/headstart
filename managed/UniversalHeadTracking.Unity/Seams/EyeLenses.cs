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

        private static IEnumerable<CodeInstruction> Through(IEnumerable<CodeInstruction> instructions, ILGenerator il, MethodBase original)
        {
            // The camera it is handed, or else the effect. A static method without a camera, -1, is left alone.
            int from = Array.FindIndex(original.GetParameters(), p => p.ParameterType == typeof(Camera)) + (original.IsStatic ? 0 : 1);
            foreach (CodeInstruction i in instructions)
            {
                Type[] takes = i.operand is MethodInfo called && from >= 0 && Hands(called) ? Array.ConvertAll(called.GetParameters(), p => p.ParameterType) : null;
                if (takes == null)
                {
                    yield return i;
                    continue;
                }
                var code = new List<CodeInstruction>();
                var load = new CodeInstruction(OpCodes.Ldarg_S, (byte)from);
                if (takes[1] == typeof(Matrix4x4))
                {
                    code.Add(load);
                    code.Add(new CodeInstruction(OpCodes.Call, Ours(nameof(SetMatrix), typeof(Material), takes[0], takes[1], typeof(object))));
                }
                else
                {
                    LocalBuilder value = il.DeclareLocal(takes[1]);
                    code.Add(new CodeInstruction(OpCodes.Stloc, value));
                    code.Add(new CodeInstruction(OpCodes.Dup));
                    code.Add(new CodeInstruction(OpCodes.Ldloc, value));
                    code.Add(load);
                    code.Add(new CodeInstruction(OpCodes.Call, Ours(nameof(View), takes[0], takes[1], typeof(object))));
                    code.Add(new CodeInstruction(i.opcode, i.operand));
                }
                code[0].labels.AddRange(i.labels);
                foreach (CodeInstruction c in code) yield return c;
            }
        }

        // Hands a shader something by its name or number.
        private static bool Hands(MethodInfo called)
        {
            ParameterInfo[] takes = called.GetParameters();
            if (takes.Length != 2 || (takes[0].ParameterType != typeof(int) && takes[0].ParameterType != typeof(string))) return false;
            Type value = takes[1].ParameterType;
            return called.DeclaringType == typeof(Material) && called.Name == "SetMatrix" && value == typeof(Matrix4x4)
                || (called.Name == "SetVector" || called.Name == "SetGlobalVector") && value == typeof(Vector4)
                || called.Name == "SetVectorArray" && takes[0].ParameterType == typeof(int) && value == typeof(Vector4[]);
        }

        private static MethodInfo Ours(string name, params Type[] takes) =>
            typeof(EyeLenses).GetMethod(name, BindingFlags.NonPublic | BindingFlags.Static, null, takes, null);

        // By themselves, as a game without these effects may be built without them. Not in the stubs the host builds against.
        private static class Gpu
        {
            public static readonly Action<Material, int, Matrix4x4> SetMatrix = (Action<Material, int, Matrix4x4>)Delegate.CreateDelegate(
                typeof(Action<Material, int, Matrix4x4>), typeof(Material).GetMethod("SetMatrix", new[] { typeof(int), typeof(Matrix4x4) }));
            public static readonly Func<string, int> Id = (Func<string, int>)Delegate.CreateDelegate(
                typeof(Func<string, int>), typeof(Shader).GetMethod("PropertyToID", new[] { typeof(string) }));
            public static readonly int Corners = Id(CentredLenses.FogCorners);
            public static readonly int[] Views = Array.ConvertAll(CentredLenses.Views, name => Id(name));
        }

        private static void SetMatrix(Material material, string name, Matrix4x4 value, object from) => SetMatrix(material, Gpu.Id(name), value, from);

        private static void SetMatrix(Material material, int id, Matrix4x4 value, object from)
        {
            if (id == Gpu.Corners)
            {
                if (!EyeDrawing.Any) Early.Add(material);
                else if (CameraOf(from) is Camera cam && OffCentre(cam)) value = Corners(cam);
            }
            Gpu.SetMatrix(material, id, value);
        }

        private static Vector4 View(string name, Vector4 value, object from) => View(Gpu.Id(name), value, from);

        private static Vector4 View(int id, Vector4 value, object from)
        {
            if (!EyeDrawing.Any || Array.IndexOf(Gpu.Views, id) < 0) return value;
            if (!(CameraOf(from) is Camera cam) || !OffCentre(cam)) return value;
            Matrix4x4 lens = cam.projectionMatrix;
            CentredLenses.View(ref value.x, ref value.y, ref value.z, ref value.w, lens.m00, lens.m02, lens.m11, lens.m12);
            return value;
        }

        // The effect fills it anew for each camera, with a second one for Unity's own VR.
        private static Vector4[] View(int id, Vector4[] value, object from)
        {
            value[0] = View(id, value[0], from);
            return value;
        }

        // A render pass is on no camera, and draws for the one that is being drawn.
        private static Camera CameraOf(object from) => from as Camera ?? (from is Component on ? on.GetComponent<Camera>() : MemberPath.IsNull(_drawing) ? null : _drawing);

        private static Camera _drawing;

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

        /// <summary>After the frame's last eye.</summary>
        public static void Release() => _drawing = null;

        /// <summary>
        /// A camera is about to draw, with the lens of the eye on it if it draws for one. What was worked out ahead has to
        /// be told of a centred lens too: a scope's glass is drawn after the eyes, and would have the last one's.
        /// </summary>
        public static void BeforeCamera(Camera cam)
        {
            _drawing = cam;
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
