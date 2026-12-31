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
    /// VR headset what a camera's lens does is off as well. Reflections and lit haze that go wrong for an eye are put right.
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

        // Lens, for URP's.
        private static readonly string[] LensInVolumes = { "LensDistortion", "PaniniProjection", "ChromaticAberration", "Vignette", "DepthOfField", "FilmGrain" };

        // Scion's, which The Forest and Painscreek have. The same component does the exposure and the bloom, so it goes on.
        private static readonly string[,] LensOnCamera =
        {
            { "ScionEngine.ScionPostProcess", "vignette" },
            { "ScionEngine.ScionPostProcess", "chromaticAberration" },
            { "ScionEngine.ScionPostProcess", "depthOfField" },
            { "ScionEngine.ScionPostProcessNoTonemap", "vignette" },
            { "ScionEngine.ScionPostProcessNoTonemap", "chromaticAberration" },
            { "ScionEngine.ScionPostProcessNoTonemap", "depthOfField" },
        };

        private static readonly string[] DirtInVolumes = { "UnityEngine.Rendering.Universal.Bloom", "UnityEngine.Rendering.HighDefinition.Bloom" };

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
        // eye, and the player's own eyes focus. The grain of a film is another one for each picture that is drawn.
        private static readonly string[,] Lens =
        {
            { "UnityEngine.Rendering.PostProcessing.LensDistortion", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.ChromaticAberration", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.Vignette", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.DepthOfField", "IsEnabledAndSupported" },
            { "UnityEngine.Rendering.PostProcessing.Grain", "IsEnabledAndSupported" },
            { "UnityEngine.PostProcessing.ChromaticAberrationComponent", "get_active" },
            { "UnityEngine.PostProcessing.VignetteComponent", "get_active" },
            { "UnityEngine.PostProcessing.DepthOfFieldComponent", "get_active" },
            { "UnityEngine.PostProcessing.GrainComponent", "get_active" },
        };

        private struct Member
        {
            public Type On;
            public FieldInfo Field;
            public PropertyInfo Property;
            // In place of the two, for a bloom.
            public LensDirt Dirt;
            // What the log calls it.
            public string What;
            // What stands in for a temporal value; false for a switch, 0 for a strength.
            public object Instead;

            public object Get(object o) => Dirt != null ? Dirt.Get(o) : Field != null ? Field.GetValue(o) : Property.GetValue(o, null);

            public void Set(object o, object value)
            {
                if (Dirt != null) Dirt.Set(o, (float)value);
                else if (Field != null) Field.SetValue(o, value);
                else Property.SetValue(o, value, null);
            }

            public bool Temporal(object value) => value is bool on ? on : value is float strength ? strength > 0f : StereoLayers.TemporalChoice(value.ToString());
        }

        private struct Held
        {
            public Member Member;
            public UnityEngine.Object On;
            public object Was;
        }

        private readonly List<Member> _cameras = new List<Member>();
        private readonly List<Member> _assets = new List<Member>();
        private readonly Dictionary<Type, Member> _volumes = new Dictionary<Type, Member>();
        private readonly List<UnityEngine.Object> _components = new List<UnityEngine.Object>();
        private readonly List<Held> _held = new List<Held>();
        private readonly Type _volumeComponent;
        private int _lookedAt;
        private readonly List<string> _said = new List<string>();
        private readonly bool _vr;
        private readonly EyeDrawing _eyes;

        /// <param name="vr">For the inside of a VR headset, where what a lens does is off as well; else for 3D.</param>
        public TemporalEffects(TypeIndex types, bool vr)
        {
            _vr = vr;
            _eyes = new EyeDrawing(vr);
            for (int i = 0; i < OnCamera.GetLength(0); i++) Add(_cameras, types.Find(OnCamera[i, 0]), OnCamera[i, 1], "anti-aliasing");
            Add(_assets, types.Find(UrpAsset), "upscalingFilter", "upscaling");
            var volumes = new List<Member>();
            foreach (string name in InVolumes) Add(volumes, types.Find(name), "active", "motion blur");
            foreach (string name in vr ? LensInVolumes : new string[0]) Add(volumes, types.Find("UnityEngine.Rendering.Universal." + name), "active", name);
            foreach (string name in vr ? DirtInVolumes : new string[0]) AddDirt(volumes, types.Find(name), "dirtIntensity");
            if (vr) AddDirt(_cameras, types.Find("SENaturalBloomAndDirtyLens"), "lensDirtIntensity");
            for (int i = 0; vr && i < LensOnCamera.GetLength(0); i++) Add(_cameras, types.Find(LensOnCamera[i, 0]), LensOnCamera[i, 1], "lens");
            foreach (Member m in volumes) _volumes[m.On] = m;
            _volumeComponent = types.Find("UnityEngine.Rendering.VolumeComponent");
            var harmony = new Harmony(HarmonyId);
            for (int i = 0; i < Answers.GetLength(0); i++) Patch(harmony, types.Find(Answers[i, 0]), Answers[i, 1], nameof(No));
            Patch(harmony, types.Find("UnityEngine.PostProcessing.FxaaComponent"), "get_active", nameof(ForTaa));
            Patch(harmony, types.Find("UnityEngine.PostProcessing.ScreenSpaceReflectionComponent"), "PopulateCommandBuffer", nameof(ReflectFromEye));
            Patch(harmony, types.Find("CameraExtension")?.GetMethod("GetProjectionExtents", new[] { typeof(Camera), typeof(float), typeof(float) }), nameof(ExtentsOfEye));
            MethodInfo haze = VolumetricLights.In(types.Find);
            if (vr) Patch(harmony, haze, nameof(HazeOfEye), before: true);
            _light = LightHistory.Of(types.Find);
            Patch(harmony, _light?.Before, nameof(LightAnew), before: true);
            EyeLenses.Patch(types);
            foreach (MethodInfo pass in MotionBlurs.In(types.Find)) Patch(harmony, pass, nameof(NoBlur), before: true);
            foreach (MethodInfo pass in vr ? LensPasses.In(types.Find) : new List<MethodInfo>()) Patch(harmony, pass, nameof(NoLensPass), before: true);
            for (int i = 0; vr && i < Lens.GetLength(0); i++) Patch(harmony, types.Find(Lens[i, 0]), Lens[i, 1], nameof(NoLens));
            if (vr) Patch(harmony, types.Find("UnityEngine.PostProcessing.BloomComponent")?.GetMethod("Prepare", new[] { typeof(RenderTexture), typeof(Material), typeof(Texture) }), nameof(CleanLens));
            if (vr) _dirt = LensDirt.Of(types.Find("UnityEngine.Rendering.PostProcessing.Bloom"), "dirtIntensity");
            MethodInfo bloom = _dirt == null ? null : types.Find("UnityEngine.Rendering.PostProcessing.BloomRenderer")?.GetMethod("Render");
            Patch(harmony, bloom, nameof(DirtOff), before: true);
            Patch(harmony, bloom, nameof(DirtBack));
            if (vr) _edges = BeautifyEdges.Of(types.Find);
            foreach (MethodInfo reader in vr && _edges != null ? _edges.Readers : new List<MethodInfo>())
            {
                Patch(harmony, reader, nameof(EdgesOff), before: true);
                Patch(harmony, reader, nameof(EdgesBack), always: true);
            }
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

        private static void AddDirt(List<Member> to, Type bloom, string strength)
        {
            LensDirt dirt = LensDirt.Of(bloom, strength);
            if (dirt != null) to.Add(new Member { On = bloom, Dirt = dirt, What = "lens dirt", Instead = 0f });
        }

        private static void Patch(Harmony harmony, Type type, string method, string postfix) => Patch(harmony, type?.GetMethod(method), postfix);

        private static void Patch(Harmony harmony, MethodInfo m, string with, bool before = false, bool always = false)
        {
            if (m == null) return;
            Patches on = Harmony.GetPatchInfo(m);
            foreach (Patch p in (before ? on?.Prefixes : always ? on?.Finalizers : on?.Postfixes) ?? new System.Collections.ObjectModel.ReadOnlyCollection<Patch>(new Patch[0]))
            {
                if (p.owner == HarmonyId) return;
            }
            var ours = new HarmonyMethod(typeof(TemporalEffects).GetMethod(with, BindingFlags.NonPublic | BindingFlags.Static));
            harmony.Patch(m, prefix: before ? ours : null, postfix: before || always ? null : ours, finalizer: always ? ours : null);
        }

        // Without it a faint box stood in each eye where the two overlap.
        private static void LightAnew(object __instance)
        {
            if (EyeDrawing.Any) _light.Restart(__instance);
        }

        private static LightHistory _light;

        private static bool NoBlur(RenderTexture __0, RenderTexture __1) => !EyeDrawing.Any || GoesOnAsItCame(__0, __1);

        private static bool NoLensPass(RenderTexture __0, RenderTexture __1) => !EyeDrawing.Inside || GoesOnAsItCame(__0, __1);

        // False: the effect does not draw.
        private static bool GoesOnAsItCame(RenderTexture from, RenderTexture to)
        {
            RenderTextures.Copy(from, to);
            return false;
        }

        private static void No(ref bool __result) => __result &= !EyeDrawing.Any;

        private static void NoLens(ref bool __result) => __result &= !EyeDrawing.Inside;

        // LensDirt in the first post-processing stack, which sets the strength anew each time.
        private static void CleanLens(Material __1)
        {
            if (EyeDrawing.Inside) __1.SetFloat("_Bloom_DirtIntensity", 0f);
        }

        // LensDirt in the second one, whose blend of the game's profiles the strength is a part of.
        private static void DirtOff(object __instance, ref float __state)
        {
            if (!EyeDrawing.Inside) return;
            object bloom = Settings(__instance);
            __state = _dirt.Get(bloom);
            _dirt.Set(bloom, 0f);
        }

        private static void DirtBack(object __instance, float __state)
        {
            if (EyeDrawing.Inside) _dirt.Set(Settings(__instance), __state);
        }

        private static object Settings(object renderer) => renderer.GetType().GetProperty("settings").GetValue(renderer, null);

        private static LensDirt _dirt;

        private static void EdgesOff(ref BeautifyEdges.Taken __state) => __state = EyeDrawing.Inside ? _edges.TakeOff() : null;

        // Also when the reader throws: a camera whose volumes the game blends itself would keep the 0.
        private static void EdgesBack(BeautifyEdges.Taken __state) => _edges.PutBack(__state);

        private static BeautifyEdges _edges;

        // The first post-processing stack's own FXAA, where the game asks for its TAA.
        private static void ForTaa(object __instance, ref bool __result)
        {
            if (!EyeDrawing.Any || __result) return;
            object model = __instance.GetType().GetProperty("model").GetValue(__instance, null);
            object settings = model.GetType().GetProperty("settings").GetValue(model, null);
            __result = (bool)model.GetType().GetProperty("enabled").GetValue(model, null) &&
                       settings.GetType().GetField("method").GetValue(settings).ToString() == "Taa";
        }

        // A helper that games have from Playdead's public temporal anti-aliasing. It takes a camera's edges from its field
        // of view, as though the lens were centred. Below Zero's clouds then lay elsewhere in the sky for each eye.
        private static void ExtentsOfEye(Camera camera, ref Vector4 __result)
        {
            if (!EyeDrawing.Any || camera == null || camera.orthographic) return;
            Matrix4x4 lens = camera.projectionMatrix;
            float x = 1f / lens.m00;
            float y = 1f / lens.m11;
            // The last two are an offset of so many of the picture's pixels.
            __result = new Vector4(x, y, StereoLayers.Middle(lens.m00, lens.m02) + __result.z * x / __result.x,
                StereoLayers.Middle(lens.m11, lens.m12) + __result.w * y / __result.y);
        }

        // By itself, as a game that never calls it may be built without it. Not in the stubs the host builds against.
        private static class Gpu
        {
            public static readonly Func<Matrix4x4, bool, Matrix4x4> Lens = (Func<Matrix4x4, bool, Matrix4x4>)Delegate.CreateDelegate(
                typeof(Func<Matrix4x4, bool, Matrix4x4>), typeof(GL).GetMethod("GetGPUProjectionMatrix", new[] { typeof(Matrix4x4), typeof(bool) }));
        }

        // The public volumetric lights draw the haze about a lamp through a lens they make from the camera's field of
        // view, which is centred. For an eye, whose lens is not, Pathologic 2's haze stood beside its lamp.
        private static void HazeOfEye(Component __0, ref Matrix4x4 __1)
        {
            if (!EyeDrawing.Inside) return;
            Camera cam = __0.GetComponent<Camera>();
            Matrix4x4 lens = cam.projectionMatrix;
            VolumetricLights.DepthOf(VolumetricLights.Near, cam.farClipPlane, out lens.m22, out lens.m23);
            __1 = Gpu.Lens(lens, true) * cam.worldToCameraMatrix;
        }

        // The first stack's reflections read how far the lens is off the middle from two entries of its matrix that
        // hold something else and are 0. Off the middle, each eye saw them moved aside, as a second picture.
        private static void ReflectFromEye(object __instance)
        {
            if (!EyeDrawing.Any) return;
            if (_reflections == null) _reflections = new Reflections(__instance);
            _reflections.SeeThrough(__instance);
        }

        private static Reflections _reflections;

        // What ReflectFromEye goes through, looked up once: it runs for each eye.
        private sealed class Reflections
        {
            // The stubs the host builds against have neither.
            private static readonly MethodInfo GetVector = typeof(Material).GetMethod("GetVector", new[] { typeof(string) });
            private static readonly MethodInfo SetVector = typeof(Material).GetMethod("SetVector", new[] { typeof(string), typeof(Vector4) });
            private static readonly object[] Shader = { "Hidden/Post FX/Screen Space Reflection" };
            private static readonly object[] FromPixel = { "_ProjInfo" };
            private readonly FieldInfo _context, _camera, _materials;
            private readonly MethodInfo _material;

            public Reflections(object component)
            {
                _context = component.GetType().GetField("context");
                _camera = _context.FieldType.GetField("camera");
                _materials = _context.FieldType.GetField("materialFactory");
                _material = _materials.FieldType.GetMethod("Get");
            }

            public void SeeThrough(object component)
            {
                object context = _context.GetValue(component);
                Matrix4x4 lens = ((Camera)_camera.GetValue(context)).projectionMatrix;
                object material = _material.Invoke(_materials.GetValue(context), Shader);
                var fromPixel = (Vector4)GetVector.Invoke(material, FromPixel);
                fromPixel.z = StereoLayers.LowEdge(lens.m00, lens.m02);
                fromPixel.w = StereoLayers.LowEdge(lens.m11, lens.m12);
                SetVector.Invoke(material, new object[] { "_ProjInfo", fromPixel });
            }
        }

        /// <summary>Before the frame's first camera draws.</summary>
        public void Hold(List<Camera> cameras)
        {
            _eyes.Begin();
            foreach (Member m in _cameras)
            {
                foreach (Camera c in cameras) Hold(m, c.GetComponent(m.On));
            }
            if (_assets.Count > 0 && CameraRig.RenderPipeline() is UnityEngine.Object asset && _assets[0].On.IsInstanceOfType(asset)) Hold(_assets[0], asset);
            if (_volumes.Count == 0) return;
            if (Environment.TickCount - _lookedAt >= LookEveryMs)
            {
                _lookedAt = Environment.TickCount;
                _components.Clear();
                // Once for them all: it goes through every object the game has loaded.
                foreach (UnityEngine.Object component in Resources.FindObjectsOfTypeAll(_volumeComponent))
                {
                    if (_volumes.ContainsKey(component.GetType())) _components.Add(component);
                }
            }
            foreach (UnityEngine.Object component in _components) Hold(_volumes[component.GetType()], component);
        }

        private void Hold(Member m, UnityEngine.Object on)
        {
            if (on == null) return;
            // One that is off draws nothing. Scion's, never yet on, throws when its depth of field is set: Painscreek's
            // camera has two of them, both off until the player's settings turn one on.
            if (on is Behaviour part && !part.enabled) return;
            object was = m.Get(on);
            if (!m.Temporal(was)) return;
            m.Set(on, m.Instead);
            _held.Add(new Held { Member = m, On = on, Was = was });
            if (!(m.Instead is Enum) || _said.Contains(m.What)) return;
            _said.Add(m.What);
            Log.Line((_vr ? "vr" : "3d") + ": the game's " + m.What + " is " + m.Instead + " in place of " + was + " while both eyes are drawn");
        }

        /// <summary>After the frame's last camera has drawn, and wherever 3D stops part-way.</summary>
        public void Release()
        {
            _eyes.End();
            EyeLenses.Release();
            foreach (Held h in _held)
            {
                if (h.On != null && Equals(h.Member.Get(h.On), h.Member.Instead)) h.Member.Set(h.On, h.Was);
            }
            _held.Clear();
        }
    }
}
