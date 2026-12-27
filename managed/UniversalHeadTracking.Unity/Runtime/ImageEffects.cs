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
            public Matrix4x4 ToCamera, Projection, NonJittered;
            public float Field, Near, Far;
            public bool Orthographic;
        }

        private sealed class Was
        {
            public Camera Camera;
            public Vector3 Position;
            public Quaternion Rotation;
            public View View;
        }

        private static readonly DrawnViews<Camera, View> Drawn = new DrawnViews<Camera, View>();
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private readonly HashSet<Type> _looked = new HashSet<Type>();
        private float _nextLook;

        /// <summary>The camera's transform is where it drew from, for an effect that is running.</summary>
        public static bool On(Camera cam) => Drawn.On(cam);

        public static void Starts(Camera cam) => Drawn.Starts(cam);

        /// <summary>A camera with the pose or GameFov on has drawn, and neither is off yet.</summary>
        public static void Ends(Camera cam) => Drawn.Ends(cam, Read(cam));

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

        private void Patch(Type type)
        {
            for (; type != null && type != typeof(MonoBehaviour) && _looked.Add(type); type = type.BaseType)
            {
                MethodInfo m = type.GetMethod(Method, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly,
                    null, new[] { typeof(RenderTexture), typeof(RenderTexture) }, null);
                if (m == null || m.IsAbstract || type.ContainsGenericParameters) continue;
                _harmony.Patch(m, prefix: Own(nameof(Prefix)), finalizer: Own(nameof(Finalizer)));
                Log.Line("view: the image effect " + type.FullName + " sees its camera as it drew");
            }
        }

        private static HarmonyMethod Own(string patch) =>
            new HarmonyMethod(typeof(ImageEffects).GetMethod(patch, BindingFlags.NonPublic | BindingFlags.Static));

        public void Dispose() => _harmony.UnpatchAll(HarmonyId);

        private static void Prefix(MonoBehaviour __instance, out Was __state)
        {
            __state = null;
            Camera cam = __instance.GetComponent<Camera>();
            if (cam == null || !Drawn.Enter(cam, out View drew)) return;
            Transform t = cam.transform;
            __state = new Was { Camera = cam, Position = t.localPosition, Rotation = t.localRotation, View = Read(cam) };
            Matrix4x4 world = drew.ToCamera.inverse;
            t.position = new Vector3(world.m03, world.m13, world.m23);
            // Unity's view matrix looks down its -z.
            t.rotation = Quaternion.LookRotation(new Vector3(-world.m02, -world.m12, -world.m22), new Vector3(world.m01, world.m11, world.m21));
            cam.worldToCameraMatrix = drew.ToCamera;
            PutLensOn(cam, ref drew, ref __state.View);
        }

        private static Exception Finalizer(Exception __exception, Was __state)
        {
            if (__state == null) return __exception;
            Drawn.Leave();
            Camera cam = __state.Camera;
            if (MemberPath.IsNull(cam)) return __exception;
            cam.transform.localPosition = __state.Position;
            cam.transform.localRotation = __state.Rotation;
            // Follows the transform again, but for one that hold = "frame" or the game had set.
            cam.ResetWorldToCameraMatrix();
            if (cam.worldToCameraMatrix != __state.View.ToCamera) cam.worldToCameraMatrix = __state.View.ToCamera;
            View now = Read(cam);
            PutLensOn(cam, ref __state.View, ref now);
            return __exception;
        }

        private static View Read(Camera cam)
        {
            var v = new View
            {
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
