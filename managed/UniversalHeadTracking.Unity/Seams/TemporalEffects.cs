// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// What a game works out from the frame before: temporal anti-aliasing, which another kind stands
    /// in for, and motion blur, which is off. One camera draws both eyes, so in 3D the frame before is
    /// the other eye's. Nothing here is touched until 3D is first drawn, and each choice of the game's
    /// is its own again once the frame is done, so its settings menu reads what the player chose. Inside a
    /// VR headset what a camera's lens does is off as well.
    /// </summary>
    internal sealed class TemporalEffects
    {
        private const string HarmonyId = "com.itsloopyo.headstart.stereo";
        private const int LookEveryMs = 5000;

        // On a camera: a kind of anti-aliasing, or a switch for one that is always temporal.
        private static readonly string[,] OnCamera =
        {
            { "UnityEngine.Rendering.PostProcessing.PostProcessLayer", "antialiasingMode" },
            { "UnityEngine.Rendering.Universal.UniversalAdditionalCameraData", "antialiasing" },
            { "UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData", "antialiasing" },
            { "UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData", "allowDeepLearningSuperSampling" },
            // Its upscaler can be the temporal one, which puts TAA back whatever `antialiasing` says.
            { "UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData", "allowDynamicResolution" },
            { "CTAA_PC", "CTAA_Enabled" },
        };

        // Volume components, left out of the blend while their `active` is false. Their IsActive is
        // short enough for Mono to have put it inside its callers, where a patch does not reach.
        private static readonly string[] InVolumes =
        {
            "UnityEngine.Rendering.Universal.MotionBlur",
            "UnityEngine.Rendering.HighDefinition.MotionBlur",
        };

        // On URP's asset: its STP switches temporal anti-aliasing on whatever the camera says.
        private const string UrpAsset = "UnityEngine.Rendering.Universal.UniversalRenderPipelineAsset";

        private static readonly string[,] Answers =
        {
            { "UnityEngine.Rendering.PostProcessing.MotionBlur", "IsEnabledAndSupported" },
            { "UnityEngine.PostProcessing.MotionBlurComponent", "get_active" },
            { "UnityEngine.PostProcessing.TaaComponent", "get_active" },
        };

        // What a camera's lens does to a flat picture. In a headset the middle of an eye's picture is not where
        // the eye looks, so what bends or darkens the picture round its middle does so elsewhere for the other
        // eye, and the player's own eyes focus.
        private static readonly string[,] Lens =
        {
            { "UnityEngine.Rendering.PostProcessing.LensDistortion", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.ChromaticAberration", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.Vignette", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.DepthOfField", "IsEnabledAndSupported" },
            { "UnityEngine.PostProcessing.ChromaticAberrationComponent", "get_active" },
            { "UnityEngine.PostProcessing.VignetteComponent", "get_active" },
            { "UnityEngine.PostProcessing.DepthOfFieldComponent", "get_active" },
        };

        private static bool _drawing;
        private static bool _inside;

        private struct Member
        {
            public Type On;
            public FieldInfo Field;
            public PropertyInfo Property;
            // What the log calls it.
            public string What;
            // What stands in for a temporal value; false for a switch.
            public object Instead;

            public object Get(object o) => Field != null ? Field.GetValue(o) : Property.GetValue(o, null);

            public void Set(object o, object value)
            {
                if (Field != null) Field.SetValue(o, value);
                else Property.SetValue(o, value, null);
            }

            public bool Temporal(object value) => value is bool on ? on : StereoLayers.TemporalChoice(value.ToString());
        }

        private struct Held
        {
            public Member Member;
            public UnityEngine.Object On;
            public object Was;
        }

        private readonly List<Member> _cameras = new List<Member>();
        private readonly List<Member> _assets = new List<Member>();
        private readonly List<Member> _volumes = new List<Member>();
        private readonly List<UnityEngine.Object> _blurs = new List<UnityEngine.Object>();
        private readonly List<Held> _held = new List<Held>();
        private int _lookedAt;
        private readonly List<string> _said = new List<string>();
        private readonly bool _vr;

        /// <param name="vr">For the inside of a VR headset, where what a lens does is off as well; else for 3D.</param>
        public TemporalEffects(TypeIndex types, bool vr)
        {
            _vr = vr;
            for (int i = 0; i < OnCamera.GetLength(0); i++) Add(_cameras, types.Find(OnCamera[i, 0]), OnCamera[i, 1], "anti-aliasing");
            Add(_assets, types.Find(UrpAsset), "upscalingFilter", "upscaling");
            foreach (string name in InVolumes) Add(_volumes, types.Find(name), "active", "motion blur");
            var harmony = new Harmony(HarmonyId);
            for (int i = 0; i < Answers.GetLength(0); i++) Patch(harmony, types.Find(Answers[i, 0]), Answers[i, 1], nameof(No));
            Patch(harmony, types.Find("UnityEngine.PostProcessing.FxaaComponent"), "get_active", nameof(ForTaa));
            for (int i = 0; vr && i < Lens.GetLength(0); i++) Patch(harmony, types.Find(Lens[i, 0]), Lens[i, 1], nameof(NoLens));
            _lookedAt = Environment.TickCount - LookEveryMs;
        }

        private static void Add(List<Member> to, Type type, string name, string what)
        {
            if (type == null) return;
            var m = new Member { On = type, Field = type.GetField(name), Property = type.GetProperty(name), What = what };
            // An older version of the package without the choice has no temporal anti-aliasing.
            if (m.Field == null && m.Property == null) return;
            Type value = m.Field != null ? m.Field.FieldType : m.Property.PropertyType;
            m.Instead = value == typeof(bool) ? false : Enum.Parse(value, StereoLayers.InsteadOf(Enum.GetNames(value)));
            to.Add(m);
        }

        private static void Patch(Harmony harmony, Type type, string method, string postfix)
        {
            MethodInfo m = type?.GetMethod(method);
            if (m == null) return;
            foreach (Patch p in Harmony.GetPatchInfo(m)?.Postfixes ?? new System.Collections.ObjectModel.ReadOnlyCollection<Patch>(new Patch[0]))
            {
                if (p.owner == HarmonyId) return;
            }
            harmony.Patch(m, postfix: new HarmonyMethod(typeof(TemporalEffects).GetMethod(postfix, BindingFlags.NonPublic | BindingFlags.Static)));
        }

        private static void No(ref bool __result) => __result &= !_drawing;

        private static void NoLens(ref bool __result) => __result &= !_inside;

        // The first post-processing stack's own FXAA, where the game asks for its TAA.
        private static void ForTaa(object __instance, ref bool __result)
        {
            if (!_drawing || __result) return;
            object model = __instance.GetType().GetProperty("model").GetValue(__instance, null);
            object settings = model.GetType().GetProperty("settings").GetValue(model, null);
            __result = (bool)model.GetType().GetProperty("enabled").GetValue(model, null) &&
                       settings.GetType().GetField("method").GetValue(settings).ToString() == "Taa";
        }

        /// <summary>Before the frame's first camera draws.</summary>
        public void Hold(List<Camera> cameras)
        {
            _drawing = true;
            _inside = _vr;
            foreach (Member m in _cameras)
            {
                foreach (Camera c in cameras) Hold(m, c.GetComponent(m.On));
            }
            if (_assets.Count > 0 && CameraRig.RenderPipeline() is UnityEngine.Object asset && _assets[0].On.IsInstanceOfType(asset)) Hold(_assets[0], asset);
            if (_volumes.Count == 0) return;
            if (Environment.TickCount - _lookedAt >= LookEveryMs)
            {
                _lookedAt = Environment.TickCount;
                _blurs.Clear();
                foreach (Member m in _volumes) _blurs.AddRange(Resources.FindObjectsOfTypeAll(m.On));
            }
            foreach (UnityEngine.Object blur in _blurs) Hold(_volumes.Find(m => m.On == blur.GetType()), blur);
        }

        private void Hold(Member m, UnityEngine.Object on)
        {
            if (on == null) return;
            object was = m.Get(on);
            if (!m.Temporal(was)) return;
            m.Set(on, m.Instead);
            _held.Add(new Held { Member = m, On = on, Was = was });
            if (m.Instead is bool || _said.Contains(m.What)) return;
            _said.Add(m.What);
            Log.Line((_vr ? "vr" : "3d") + ": the game's " + m.What + " is " + m.Instead + " in place of " + was + " while both eyes are drawn");
        }

        /// <summary>After the frame's last camera has drawn, and wherever 3D stops part-way.</summary>
        public void Release()
        {
            _drawing = false;
            _inside = false;
            foreach (Held h in _held)
            {
                if (h.On != null && Equals(h.Member.Get(h.On), h.Member.Instead)) h.Member.Set(h.On, h.Was);
            }
            _held.Clear();
        }
    }
}
