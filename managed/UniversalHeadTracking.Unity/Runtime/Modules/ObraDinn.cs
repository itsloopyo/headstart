// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using HarmonyLib;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Return of the Obra Dinn draws itself into textures of 800 x 450. Its OneBit has the player's camera draw the
    /// sky, the world and a mask or two there, turns those into black and white dots and lines, lays the sketch of a
    /// face or a prompt over them, and its Monitor stretches the result over the screen. Its camera is off, and what
    /// it sees is read off it between those draws. An eye goes through the same with the game's own methods: in 3D at
    /// the game's own size and on the screen, in a headset at half the size of the eye's picture. What is laid flat
    /// over the world is moved to where both eyes see it in one place. The book and the menus take the whole picture,
    /// and it is left to the game then.
    /// </summary>
    [Module("unity.obra_dinn.monitor")]
    public sealed class ObraDinnMonitor : Module, IComposer
    {
        private const string HarmonyId = "headstart.unity.obra_dinn";
        // A headset's pixels to one of the game's, which its own upscaling draws two by two.
        private const int EyePixels = 2;
        // Monitor.kPassMonitorSoft and kPassMonitorExact.
        private const int SoftPass = 0, ExactPass = 1;
        private const int FramesToKeep = 90;

        // For the patches: the size the game makes its picture at for an eye, 0 while that is its own.
        private static int _width, _height;
        private static Func<int> _ownWidth, _ownHeight;
        private static Func<float, float, Matrix4x4> _lens;
        private static MethodInfo _clipPlanes, _viewProj;
        private static readonly Func<Matrix4x4, bool, Matrix4x4> ForGpu = (Func<Matrix4x4, bool, Matrix4x4>)Delegate.CreateDelegate(
            typeof(Func<Matrix4x4, bool, Matrix4x4>), typeof(GL).GetMethod("GetGPUProjectionMatrix", new[] { typeof(Matrix4x4), typeof(bool) }));

        private static readonly MethodInfo SetVector = typeof(Material).GetMethod("SetVector", new[] { typeof(string), typeof(Vector4) });
        private static readonly PropertyInfo Width = typeof(Texture).GetProperty("width"), Height = typeof(Texture).GetProperty("height");
        private static readonly PropertyInfo Format = typeof(RenderTexture).GetProperty("format"), Filter = typeof(Texture).GetProperty("filterMode");

        private Type _monitor;
        private FieldInfo _oneBit, _material, _final, _source, _settings, _assets, _examine, _prompt, _overlay, _temp;
        private MethodInfo _prepare, _toScreen, _render, _overlayIsVisible, _clear, _blit, _blitSoft, _makeTemp, _releaseTemp, _flush, _scale;
        private PropertyInfo _blackingOut, _analog, _black, _white, _texture;
        private ConstructorInfo _makeSpec, _makeTarget;
        private MethodInfo _withDepth, _freeTarget;

        private Harmony _harmony;
        private MonoBehaviour _on;
        // The game's RenderTarget that an eye's picture is made in, and the frame it last was.
        private object _picture;
        private static int _drawn;
        // Six planes that everything is inside of.
        private static Array _allRound;

        public void Begin() { }

        public bool KeepsView => true;

        // As Monitor.CalcViewportScale2 has it, which is in the monitor's material until the frame's border is drawn.
        public float ShareOfScreen
        {
            get
            {
                object picture = _texture.GetValue(_final.GetValue(_on), null);
                int width = (int)Width.GetValue(picture, null);
                return (float)_scale.Invoke(_on, new[] { width, Height.GetValue(picture, null) }) * width / Screen.width;
            }
        }

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.obra_dinn.monitor", "name");
            _monitor = GameType("Monitor");
            Type oneBit = GameType("OneBit"), lined = Within(oneBit, "LinedSettings"), assets = GameType("OneBitAssets");
            Type target = GameType("RenderTarget"), spec = Within(target, "Spec"), pool = GameType("RenderTargetPool"), temp = Within(pool, "Temp");
            Type settings = GameType("Settings"), resolution = GameType("Resolution");
            _oneBit = Field(_monitor, "oneBit");
            _material = Field(_monitor, "monitorMaterial");
            _final = Field(_monitor, "finalTarget");
            _scale = Method(_monitor, "CalcViewportScale");
            _prepare = Method(_monitor, "OnPreRender");
            _toScreen = Method(_monitor, "OnRenderImage");
            _blackingOut = Property(_monitor, "blackingOut");
            _source = Field(oneBit, "sourceCamera");
            _settings = Field(oneBit, "linedSettings");
            _assets = Field(oneBit, "assets");
            _render = Method(oneBit, "RenderForMonitor");
            _overlayIsVisible = Method(oneBit, "GetOverlayIsVisible");
            _examine = Field(lined, "examine");
            _prompt = Field(lined, "preOverlayCamera");
            _overlay = Field(assets, "overlayTexture");
            _clear = Method(GameType("Util"), "ClearRenderTexture");
            _analog = Property(settings, "outputModeIsAnalog");
            _black = Property(settings, "colorBlack");
            _white = Property(settings, "colorWhite");
            _texture = Property(target, "rt");
            _blit = target.GetMethod("Blit", new[] { typeof(Texture), typeof(RenderTexture), typeof(Material), typeof(int) });
            _blitSoft = Method(target, "BlitBilinear");
            _makeSpec = spec.GetConstructor(new[] { typeof(int), typeof(int) });
            _withDepth = Method(spec, "InitWantDepth");
            _makeTarget = target.GetConstructor(new[] { spec });
            _freeTarget = Method(target, "Free");
            _makeTemp = pool.GetMethod("CreateTemp", new[] { typeof(int), typeof(int), Format.PropertyType, Filter.PropertyType, typeof(bool) });
            _releaseTemp = Method(temp, "Release");
            _temp = Field(temp, "rt");
            _flush = Method(pool, "Flush");
            _ownWidth = (Func<int>)Delegate.CreateDelegate(typeof(Func<int>), Property(resolution, "bufferW").GetGetMethod());
            _ownHeight = (Func<int>)Delegate.CreateDelegate(typeof(Func<int>), Property(resolution, "bufferH").GetGetMethod());
        }

        private static Type Within(Type type, string name) =>
            type.GetNestedType(name, BindingFlags.Public | BindingFlags.NonPublic) ?? throw new InvalidOperationException("unity.obra_dinn.monitor: the game has no type " + name + " in " + type.Name);

        public void Collect(List<Camera> scene, List<Camera> hud)
        {
            _on = null;
            foreach (Camera c in Camera.allCameras)
            {
                var monitor = c.GetComponent(_monitor) as MonoBehaviour;
                if (monitor == null || !monitor.isActiveAndEnabled) continue;
                object oneBit = _oneBit.GetValue(monitor);
                var source = (Camera)_source.GetValue(oneBit);
                if (source == null || (bool)_overlayIsVisible.Invoke(null, null)) return;
                _on = monitor;
                scene.Add(source);
                return;
            }
        }

        public void DrawScene(RenderTexture into, int width, int height, Vector2 flatAt)
        {
            object oneBit = _oneBit.GetValue(_on), settings = _settings.GetValue(oneBit), assets = _assets.GetValue(oneBit);
            var prompt = (Camera)_prompt.GetValue(settings);
            var source = (Camera)_source.GetValue(oneBit);
            bool examine = (bool)_examine.GetValue(settings);
            object overlay = _overlay.GetValue(assets), moved = null;
            try
            {
                if (into != null) MakeFor(width / EyePixels, height / EyePixels);
                if (into != null || flatAt.x != 0f || flatAt.y != 0f)
                {
                    // It is as large on the world's picture as the game has it, pixel for pixel.
                    int ownWidth = (int)Width.GetValue(overlay, null), ownHeight = (int)Height.GetValue(overlay, null);
                    int toWidth = into != null ? _width : ownWidth, toHeight = into != null ? _height : ownHeight;
                    if (examine)
                    {
                        moved = Move(overlay, ownWidth, ownHeight, toWidth, toHeight, flatAt);
                        _overlay.SetValue(assets, _temp.GetValue(moved));
                    }
                    if (prompt != null)
                    {
                        Matrix4x4 place = Matrix4x4.Scale(new Vector3((float)ownWidth / toWidth, (float)ownHeight / toHeight, 1f));
                        place.m03 = flatAt.x;
                        place.m13 = flatAt.y;
                        prompt.projectionMatrix = place * prompt.projectionMatrix;
                    }
                }
                if (into == null)
                {
                    _prepare.Invoke(_on, null);
                    _toScreen.Invoke(_on, new object[] { null, null });
                }
                else DrawInto(oneBit, into);
            }
            finally
            {
                _width = _height = 0;
                _lens = null;
                _overlay.SetValue(assets, overlay);
                if (moved != null) _releaseTemp.Invoke(moved, null);
                if (prompt != null) prompt.ResetProjectionMatrix();
                // The game finds what the player looks at with this camera, whose shape is that of the texture it last
                // drew into: this one has the shape of the game's own picture and lasts, and the camera is off.
                if (into != null && source != null) source.targetTexture = (RenderTexture)overlay;
            }
        }

        // From here on until DrawScene's end the game makes its picture at that size, for the eye that is being drawn.
        private void MakeFor(int width, int height)
        {
            if (_harmony == null) Patch();
            _width = width;
            _height = height;
            _lens = Context.Rig.LensOfEye;
            _drawn = Time.frameCount;
        }

        private void DrawInto(object oneBit, RenderTexture into)
        {
            if (_picture == null) _picture = _makeTarget.Invoke(new[] { _withDepth.Invoke(_makeSpec.Invoke(new object[] { _width, _height }), null) });
            _render.Invoke(oneBit, new[] { _picture });
            object picture = _texture.GetValue(_picture, null);
            if ((bool)_blackingOut.GetValue(null, null)) _clear.Invoke(null, new[] { picture, Color.black, false });
            var material = (Material)_material.GetValue(_on);
            Set(material, "_BlackColor", (Color)_black.GetValue(null, null));
            Set(material, "_WhiteColor", (Color)_white.GetValue(null, null));
            SetVector.Invoke(material, new object[] { "_MonitorViewportScale", new Vector4(1f, 1f, 0f, 0f) });
            material.SetFloat("_EdgeBlurStep", 0f);
            if (!(bool)_analog.GetValue(null, null))
            {
                _blit.Invoke(null, new[] { picture, into, material, ExactPass });
                return;
            }
            material.SetTexture("_BlurMainTex", (Texture)picture);
            _blitSoft.Invoke(null, new[] { picture, into, material, SoftPass });
        }

        // Material.SetColor would take the colour for one of a monitor's, and the game sets it as it is.
        private static void Set(Material material, string name, Color c) => SetVector.Invoke(material, new object[] { name, new Vector4(c.r, c.g, c.b, c.a) });

        // The face's sketch in a texture of that size, moved by `at` from its middle. Round the game's own is black.
        private object Move(object overlay, int ownWidth, int ownHeight, int width, int height, Vector2 at)
        {
            object moved = _makeTemp.Invoke(null, new[] { width, height, Format.GetValue(overlay, null), Filter.GetValue(overlay, null), false });
            object to = _temp.GetValue(moved);
            _clear.Invoke(null, new[] { to, Color.black, false });
            StereoLayers.Clip(ownWidth, width, at.x, out int x, out int left, out int across);
            StereoLayers.Clip(ownHeight, height, at.y, out int y, out int bottom, out int up);
            if (across > 0 && up > 0) RenderTextures.CopyPart((RenderTexture)overlay, x, y, across, up, (RenderTexture)to, left, bottom);
            return moved;
        }

        // Its pictures are all in the texture of DrawScene.
        public void DrawHud() { }

        public override void BeginFrame()
        {
            if (_picture == null || Time.frameCount - _drawn < FramesToKeep) return;
            _freeTarget.Invoke(_picture, null);
            _picture = null;
            _flush.Invoke(null, null);
        }

        public override void Dispose()
        {
            _harmony?.UnpatchAll(HarmonyId);
            if (_picture != null) _freeTarget.Invoke(_picture, null);
        }

        // Mono puts what is as short as Resolution's getters inside what calls them, so those are what is patched.
        private void Patch()
        {
            Type oneBit = GameType("OneBit"), layer = GameType("RenderLayer");
            _clipPlanes = Method(layer, "GetClipPlanes");
            _viewProj = Method(layer, "GetViewProj");
            var harmony = new Harmony(HarmonyId);
            var ours = new HarmonyMethod(typeof(ObraDinnMonitor).GetMethod(nameof(AtOurSize), BindingFlags.NonPublic | BindingFlags.Static));
            try
            {
                harmony.Patch(Method(oneBit, "Render"), transpiler: ours);
                harmony.Patch(Method(oneBit, "RenderForMonitor"), transpiler: ours);
                harmony.Patch(Method(oneBit, "GetDitherOffset"), transpiler: ours);
                harmony.Patch(GameType("RenderTargetPool").GetMethod("CreateTemp", new[] { typeof(double), typeof(bool) }), transpiler: ours);
                PropertyInfo planes = Property(GameType("Lightcaster"), "mainCameraFrustumPlanes");
                _allRound = MakeAllRound(planes.PropertyType.GetElementType());
                harmony.Patch(planes.GetGetMethod(),
                    postfix: new HarmonyMethod(typeof(ObraDinnMonitor).GetMethod(nameof(LightAllRound), BindingFlags.NonPublic | BindingFlags.Static)));
            }
            catch
            {
                harmony.UnpatchAll(HarmonyId);
                throw;
            }
            _harmony = harmony;
        }

        private static Array MakeAllRound(Type plane)
        {
            Array planes = Array.CreateInstance(plane, 6);
            for (int i = 0; i < planes.Length; i++) planes.SetValue(Activator.CreateInstance(plane, Vector3.up, 1e6f), i);
            return planes;
        }

        // LightcastLight puts out a lamp that lights nothing its camera sees, and in a headset the player looks past
        // that. The game works these planes out anew in every frame.
        private static void LightAllRound(Array __result)
        {
            if (Time.frameCount - _drawn <= 1) Array.Copy(_allRound, __result, __result.Length);
        }

        private static IEnumerable<CodeInstruction> AtOurSize(IEnumerable<CodeInstruction> code, MethodBase original)
        {
            var made = new List<CodeInstruction>();
            int found = 0;
            foreach (CodeInstruction i in code)
            {
                var called = i.operand as MethodInfo;
                string ours = called != null && called.DeclaringType.Name == "Resolution" && called.Name == "get_bufferW" ? nameof(BufferWidth)
                    : called != null && called.DeclaringType.Name == "Resolution" && called.Name == "get_bufferH" ? nameof(BufferHeight)
                    : called == _viewProj ? nameof(ViewProj)
                    : i.opcode == OpCodes.Ldc_R4 && Mathf.Abs((float)i.operand - 16f / 9f) < 1e-4f ? nameof(Aspect)
                    : null;
                if (ours != null)
                {
                    i.opcode = OpCodes.Call;
                    i.operand = typeof(ObraDinnMonitor).GetMethod(ours, BindingFlags.NonPublic | BindingFlags.Static);
                    found++;
                }
                made.Add(i);
            }
            if (found == 0) throw new InvalidOperationException("unity.obra_dinn.monitor: " + original.DeclaringType.Name + "." + original.Name + " no longer reads the size of the game's picture");
            return made;
        }

        private static int BufferWidth() => _width > 0 ? _width : _ownWidth();

        private static int BufferHeight() => _height > 0 ? _height : _ownHeight();

        private static float Aspect() => _width > 0 ? (float)_width / _height : 16f / 9f;

        // RenderLayer.GetViewProj makes this matrix anew from the camera's field of view, which has no middle of its own.
        // Its call is replaced and not the method: 32-bit Mono hands an instance method that returns a struct its
        // arguments in another order than the static one Harmony puts in its place, and the game crashed.
        private static Matrix4x4 ViewProj(object layer, Camera camera)
        {
            if (_lens == null) return (Matrix4x4)_viewProj.Invoke(layer, new object[] { camera });
            var planes = (Vector4)_clipPlanes.Invoke(layer, new object[] { camera });
            return ForGpu(_lens(planes.x, planes.y), false) * camera.worldToCameraMatrix;
        }
    }
}
