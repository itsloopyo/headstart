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
    /// Unity's built-in pipeline runs a camera's image effects (OnRenderImage) after Camera.onPostRender, where the
    /// pose comes off. One that reads the camera, as sun shafts and fog do, would lay its work over the picture as if
    /// the head had not turned: Green Hell's sun rays came from where the sun is with the head straight. While such a
    /// method runs, its camera is as it drew the picture.
    /// </summary>
    internal sealed class ImageEffects : IDisposable
    {
        private const string HarmonyId = "headstart.unity.image_effects";
        private const string Method = "OnRenderImage";
        private const float LookEveryS = 1f;

        private struct View
        {
            public Vector3 Position;
            public Quaternion Rotation;
            public Matrix4x4 ToCamera, Projection, NonJittered;
            public OwnMatrix<Camera, Matrix4x4>.Kept Own;
            public float Field, Near, Far;
            public bool Orthographic;
        }

        private static readonly DrawnViews<Camera, View> Drawn = new DrawnViews<Camera, View>(Read, ReadBefore, Show, Restore);
        private static readonly OwnMatrix<Camera, Matrix4x4> Views = new OwnMatrix<Camera, Matrix4x4>(
            c => c.worldToCameraMatrix, (c, m) => c.worldToCameraMatrix = m, c => c.ResetWorldToCameraMatrix(), (a, b) => a == b);
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private readonly HashSet<Type> _looked = new HashSet<Type>();
        private float _nextLook;

        /// <summary>The camera's transform is where it drew from, for an effect that is running.</summary>
        public static bool On(Camera cam) => Drawn.On(cam);

        public static void Starts(Camera cam) => Drawn.Starts(cam);

        /// <summary>A camera with the pose or GameFov on has drawn, and neither is off yet.</summary>
        public static void Ends(Camera cam) => Drawn.Ends(cam);

        /// <summary>For a clean [[scope]] that an effect runs: the camera as the game has it, until PutBack.</summary>
        public static object Lift() => Drawn.Lift();

        public static void PutBack(object lifted) => Drawn.PutBack((DrawnViews<Camera, View>.Shown)lifted);

        /// <summary>A game adds effects and cameras as it goes: it is time to look for them again.</summary>
        public bool LookNow()
        {
            if (Engine.UnscaledTime < _nextLook) return false;
            _nextLook = Engine.UnscaledTime + LookEveryS;
            Drawn.Forget(MemberPath.IsNull);
            return true;
        }

        /// <summary>Patches the effects on the cameras the pose goes on.</summary>
        public void Look(CameraRig rig)
        {
            foreach (Camera c in rig.Posed())
            {
                foreach (MonoBehaviour b in c.gameObject.GetComponents<MonoBehaviour>())
                {
                    // Null where the game's script is missing.
                    if (b != null) Patch(b.GetType());
                }
            }
        }

        private void Patch(Type effect)
        {
            for (Type type = effect; type != null && type != typeof(MonoBehaviour) && _looked.Add(type); type = type.BaseType)
            {
                MethodInfo m = type.GetMethod(Method, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly,
                    null, new[] { typeof(RenderTexture), typeof(RenderTexture) }, null);
                if (m == null || m.IsAbstract || type.ContainsGenericParameters) continue;
                if (PictureHistory.KeptBy(type))
                {
                    Log.Line("view: the image effect " + type.FullName + " compares one picture's camera with the last one's, so it goes on seeing the camera without the head");
                    continue;
                }
                try
                {
                    _harmony.Patch(m, prefix: Own(nameof(Prefix)), finalizer: Own(nameof(Finalizer)));
                }
                catch (Exception e)
                {
                    // The game's own method, which may be one that Harmony cannot rewrite. The others still go on.
                    Log.Line("view: the image effect " + type.FullName + " is laid over the picture as if the head had not turned, as it cannot be patched: " + e);
                    continue;
                }
                Log.Line("view: the image effect " + type.FullName + " sees its camera as it drew");
            }
        }

        private static HarmonyMethod Own(string patch) =>
            new HarmonyMethod(typeof(ImageEffects).GetMethod(patch, BindingFlags.NonPublic | BindingFlags.Static));

        public void Dispose() => _harmony.UnpatchAll(HarmonyId);

        private static void Prefix(MonoBehaviour __instance, out DrawnViews<Camera, View>.Shown __state)
        {
            __state = null;
            Camera cam = __instance.GetComponent<Camera>();
            if (cam != null) __state = Drawn.PutOn(cam);
        }

        private static Exception Finalizer(Exception __exception, DrawnViews<Camera, View>.Shown __state)
        {
            if (__state != null) Drawn.TakeOff(__state);
            return __exception;
        }

        private static void Show(Camera cam, View drew)
        {
            // What a clean [[scope]] ran may have destroyed it.
            if (MemberPath.IsNull(cam)) return;
            Transform t = cam.transform;
            Matrix4x4 world = drew.ToCamera.inverse;
            t.position = new Vector3(world.m03, world.m13, world.m23);
            // Unity's view matrix looks down its -z.
            t.rotation = Quaternion.LookRotation(new Vector3(-world.m02, -world.m12, -world.m22), new Vector3(world.m01, world.m11, world.m21));
            View now = Read(cam);
            cam.worldToCameraMatrix = drew.ToCamera;
            PutLensOn(cam, ref drew, ref now);
        }

        private static void Restore(Camera cam, View before)
        {
            // The effect may have destroyed it.
            if (MemberPath.IsNull(cam)) return;
            cam.transform.localPosition = before.Position;
            cam.transform.localRotation = before.Rotation;
            // Follows the transform again, but for one that hold = "frame" or the game had set.
            Views.PutBack(cam, before.Own);
            View now = Read(cam);
            PutLensOn(cam, ref before, ref now);
        }

        // Not at a render's end: a deferred camera with hold = "frame" has its transform and its view matrix at the same
        // place then, and the matrix would not be left set.
        private static View ReadBefore(Camera cam)
        {
            View v = Read(cam);
            v.Own = Views.Read(cam);
            return v;
        }

        private static View Read(Camera cam)
        {
            Transform t = cam.transform;
            var v = new View
            {
                Position = t.localPosition, Rotation = t.localRotation,
                ToCamera = cam.worldToCameraMatrix, Projection = cam.projectionMatrix,
                Field = cam.fieldOfView, Near = cam.nearClipPlane, Far = cam.farClipPlane, Orthographic = cam.orthographic,
            };
            if (CameraRig.GetNonJittered != null) v.NonJittered = CameraRig.GetNonJittered(cam);
            return v;
        }

        private static void PutLensOn(Camera cam, ref View to, ref View from)
        {
            if (to.Projection == from.Projection && to.Field == from.Field && to.Near == from.Near && to.Far == from.Far && to.Orthographic == from.Orthographic) return;
            cam.orthographic = to.Orthographic;
            cam.fieldOfView = to.Field;
            cam.nearClipPlane = to.Near;
            cam.farClipPlane = to.Far;
            // Follows the field of view, but for one that was set.
            cam.ResetProjectionMatrix();
            if (cam.projectionMatrix != to.Projection) cam.projectionMatrix = to.Projection;
            if (CameraRig.SetNonJittered != null && CameraRig.GetNonJittered(cam) != to.NonJittered) CameraRig.SetNonJittered(cam, to.NonJittered);
        }
    }
}
