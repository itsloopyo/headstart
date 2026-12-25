// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using HarmonyLib;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Outer Wilds draws the helmet, the gauges on its visor and the tool in hand through a lens of its own, 70 degrees
    /// high and centred, which OWCamera.OnPreRender hands the shaders as _ViewmodelMatrixVP. An eye of a headset is
    /// neither, so for one it is the eye's. In 3D they are a hand's width from the eyes and would stand far out of the
    /// screen, cut off at its edge, so both eyes see them at the same place on it. The gauges are laid out for the edges
    /// of a screen, which are further to the side than a headset shows both eyes, so inside one they go further off and
    /// closer together, and the helmet has the shape it was made in rather than the one the game stretches it to for a
    /// screen that is not 16:9.
    /// </summary>
    [Module("unity.outer_wilds.helmet")]
    public sealed class OuterWildsHelmet : Module
    {
        private const string HarmonyId = "headstart.unity.outer_wilds";
        private const string ToolMatrix = "_ViewmodelMatrixVP";
        private const float GaugesAheadM = 1f;
        // Half the width of the gauges' picture per metre ahead: 31 degrees.
        private const float GaugesHalfWidth = 0.6f;

        private static readonly Func<Matrix4x4, bool, Matrix4x4> ForGpu = (Func<Matrix4x4, bool, Matrix4x4>)Delegate.CreateDelegate(
            typeof(Func<Matrix4x4, bool, Matrix4x4>), typeof(GL).GetMethod("GetGPUProjectionMatrix", new[] { typeof(Matrix4x4), typeof(bool) }));
        private static readonly Action<string, Matrix4x4> SetForShaders = (Action<string, Matrix4x4>)Delegate.CreateDelegate(
            typeof(Action<string, Matrix4x4>), typeof(Shader).GetMethod("SetGlobalMatrix", new[] { typeof(string), typeof(Matrix4x4) }));

        private static OuterWildsHelmet _instance;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private FieldInfo _camera, _drawsTools, _toolFov, _gaugesOf, _shellOf, _shellSizeOf;
        private Type _helmetType;
        private Component _helmet;
        private Transform _gauges, _shell;
        private Vector3 _gaugesAt, _gaugesSize, _shellSize;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.outer_wilds.helmet", "name");
            try
            {
                Type camera = GameType("OWCamera"), helmet = GameType("HUDHelmetAnimator");
                _camera = Field(camera, "_mainCamera");
                _drawsTools = Field(camera, "_useViewmodels");
                _toolFov = Field(camera, "_viewmodelFOV");
                _gaugesOf = Field(helmet, "_hudRenderer");
                _shellOf = Field(helmet, "_helmetRoot");
                _shellSizeOf = Field(helmet, "_initLocalScale");
                MethodInfo draws = Method(camera, "OnPreRender");
                _instance = this;
                _harmony.Patch(draws, postfix: new HarmonyMethod(typeof(OuterWildsHelmet).GetMethod(nameof(Lens), BindingFlags.NonPublic | BindingFlags.Static)));
                _helmetType = helmet;
            }
            catch (Exception e) when (e is InvalidOperationException || e is MissingMemberException)
            {
                // Head tracking on a flat screen does without it.
                Log.Line("module: unity.outer_wilds.helmet does nothing, so the helmet and tools look wrong in 3D and in a VR headset: " + e.Message);
            }
        }

        public override void Dispose()
        {
            _instance = null;
            _harmony.UnpatchAll(HarmonyId);
            AfterRender();
        }

        private static void Lens(object __instance)
        {
            OuterWildsHelmet self = _instance;
            if (self == null || !(bool)self._drawsTools.GetValue(__instance)) return;
            var cam = (Camera)self._camera.GetValue(__instance);
            CameraRig rig = self.Context.Rig;
            if (!ReferenceEquals(cam, rig.Camera)) return;
            if (rig.DrawsEye) SetForShaders(ToolMatrix, ForGpu(cam.projectionMatrix, true) * cam.worldToCameraMatrix);
            else if (self.Context.Host.AtRightEye(cam, out float move, out float screenAt))
            {
                Matrix4x4 lens = Matrix4x4.Perspective((float)self._toolFov.GetValue(__instance), cam.aspect, cam.nearClipPlane, cam.farClipPlane);
                lens.m02 += StereoLayers.LevelWithScreen(cam.projectionMatrix.m00, move, screenAt);
                Matrix4x4 left = cam.worldToCameraMatrix;
                left.m03 += move;
                SetForShaders(ToolMatrix, ForGpu(lens, true) * left);
            }
        }

        public override void BeforeRender()
        {
            if (_helmetType == null || !Context.Rig.Inside) return;
            if (_helmet == null) _helmet = (Component)UnityEngine.Object.FindObjectOfType(_helmetType);
            if (_helmet == null) return;
            _shell = (Transform)_shellOf.GetValue(_helmet);
            _shellSize = _shell.localScale;
            _shell.localScale = (Vector3)_shellSizeOf.GetValue(_helmet);
            var gauges = (Renderer)_gaugesOf.GetValue(_helmet);
            _gauges = gauges.transform;
            _gaugesAt = _gauges.localPosition;
            _gaugesSize = _gauges.localScale;
            Transform eye = _helmet.transform;
            Vector3 at = eye.InverseTransformPoint(_gauges.position);
            float halfWidth = gauges.GetComponent<MeshFilter>().sharedMesh.bounds.extents.x * _gauges.lossyScale.x;
            float across = GaugesHalfWidth * GaugesAheadM / halfWidth;
            _gauges.localScale *= across;
            _gauges.position = eye.TransformPoint(new Vector3(at.x * across, at.y * across, GaugesAheadM));
        }

        public override void AfterRender()
        {
            if (_gauges != null)
            {
                _gauges.localPosition = _gaugesAt;
                _gauges.localScale = _gaugesSize;
            }
            if (_shell != null) _shell.localScale = _shellSize;
            _gauges = _shell = null;
        }
    }
}
