// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.CompilerServices;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The player stands inside the game with a VR headset on, for as long as HeadStart's app says so. The
    /// game's own frame has the HUD alone in it, over nothing. Once it is done, the scene's cameras are drawn
    /// again from each of the player's eyes, into textures of ours, and native/common's
    /// unity_vr_frames.h hands the three to the app. A frame with no world in it goes out as it is on the
    /// screen. With VR down nothing here touches the game.
    /// URP draws the HUD's cameras into the scene's own picture, so there the eyes have those as well, each in the
    /// same place of its picture (Say names them), and the HUD is the canvases that lie over the screen.
    /// </summary>
    internal sealed class Vr
    {
        // Application.targetFrameRate for as quick as it goes, and no value a game would choose.
        private const int Unlimited = 32749;
        // How far ahead of the player what a composer lays flat over its picture is seen.
        private const float FlatMetres = 2f;

        private readonly Transform _under;
        private readonly TypeIndex _types;
        private readonly Func<string> _refusal;
        private readonly HeldSetting _frameRate = new HeldSetting(Unlimited, () => Application.targetFrameRate, v => Application.targetFrameRate = v);
        // Null without [vr] flat_detail.
        private EyeDetail _detail;
        private readonly ScreenCameras _screen = new ScreenCameras();
        // What draws from the player's view, in the order it draws: what draws into textures for the scene's cameras, and those.
        private readonly List<Camera> _views = new List<Camera>();
        private readonly List<bool> _toScreen = new List<bool>();
        // The HUD's cameras that the composer draws.
        private readonly List<Camera> _hud = new List<Camera>();
        // The HUD's cameras that URP stacks over the scene's, which a camera of ours draws in its place.
        private List<Camera> _stackedHud = new List<Camera>();
        // Those of them that are off while the eyes are drawn.
        private readonly List<Camera> _quiet = new List<Camera>();
        // The composer makes this frame's picture.
        private bool _composed;
        private readonly HashSet<string> _said = new HashSet<string>();
        private readonly Func<float, float, Matrix4x4>[] _lenses = new Func<float, float, Matrix4x4>[2];
        private readonly Eye[] _placed = new Eye[2];
        // From here on, made once VR first comes up.
        private EyePictures _eyes;
        // The samples to a pixel that the game draws its scene with.
        private Func<int> _samples;
        // The four are null on the built-in pipeline.
        private PipelineLoop _pipeline;
        private PipelineUi _pipelineUi;
        private CameraStacks _stacks;
        private Action _sayWhatMoved;
        // Null without HDRP.
        private HdrpSettings _hdrp;
        private readonly RenderingPaths _paths = new RenderingPaths();
        private readonly HudCanvases _canvases = new HudCanvases();
        private readonly SceneCanvases _sceneCanvases = new SceneCanvases();
        // Those of _views that see the world from the eye. What another one draws, a flat HUD, it draws over each eye as it is.
        private readonly List<Camera> _toEye = new List<Camera>();
        // What HDRP draws in has an eye's size.
        private bool _eyeSized;
        // What _samples said when the textures were made, and 1 for a composer.
        private int _antiAliasing;
        // The cameras _said was last asked about.
        private int _asked;
        private TemporalEffects _temporal;
        private Action<IntPtr, int> _issue;
        private IntPtr _events;
        private Seen _seen;
        private bool _failed;
        private bool _noGlass;
        // What is seen through a glass was drawn with the eyes, and its Direct3D texture.
        private Glass? _through;

        /// <summary>Whether the last frame drawn for the eyes had the glass before the aim.</summary>
        public bool GlassUp => _through.HasValue;

        /// <summary>How far away what that glass is over is.</summary>
        public float GlassAway => (_through.Value.Aim - _through.Value.From).magnitude;

        private IntPtr _magnified;

        // native/unity vr_calls.cpp's Seen.
        private struct Seen
        {
            public long Id;
            public int Width, Height;
            public Vector3 Head;
            public float Raise;
        }

        // Its Placed.
        private struct Eye
        {
            public Vector3 Position;
            public Quaternion Rotation;
        }

        // vr_math.h's Edges, and unity_vr.h's OnPanel and Sight.
        private struct Edges
        {
            public float Left, Right, Up, Down;
        }

        private struct OnPanel
        {
            public Eye At;
            public float Grow;
        }

        private struct Sight
        {
            public Eye At;
            public Edges Edges;
            public float Field;
        }

        /// <summary>
        /// What the player looks at through a scope or binoculars: the world as the game's own camera sees it from `From`,
        /// turned by `Turn`, `Field` degrees high and wide. The shot goes to `Aim`.
        /// </summary>
        public struct Glass
        {
            public Vector3 From, Aim;
            public Quaternion Turn;
            public float Field;
        }

        /// <summary>`refusal` is why the player cannot be inside this game, or null. It is asked once VR first comes up.</summary>
        public Vr(Transform under, TypeIndex types, Func<string> refusal)
        {
            _under = under;
            _types = types;
            _refusal = refusal;
            for (int i = 0; i < 2; i++)
            {
                int eye = i;
                _lenses[i] = (near, far) =>
                {
                    Projection(eye, near, far, out Matrix4x4 m);
                    return m;
                };
            }
        }

        /// <summary>The module that makes the picture in a game that does so by hand, null in any other.</summary>
        public IComposer Composer { private get; set; }

        /// <summary>What the game's effects go on from, for the right eye.</summary>
        public PerEye PerEye { private get; set; }

        /// <summary>[vr] centred: each eye looks at the middle of its picture.</summary>
        public bool Centred { private get; set; }

        /// <summary>[vr] flat_detail: a mesh changes its level of detail as far from the player as at the game's own field of view.</summary>
        public bool FlatDetail
        {
            set
            {
                if (!value) return;
                // Not in the stubs the host builds against.
                PropertyInfo bias = typeof(QualitySettings).GetProperty("lodBias");
                if (bias == null || bias.GetGetMethod() == null || bias.GetSetMethod() == null)
                {
                    Log.Line("vr: [vr] flat_detail does nothing: this game's Unity has no QualitySettings.lodBias");
                    return;
                }
                _detail = new EyeDetail((Func<float>)Delegate.CreateDelegate(typeof(Func<float>), bias.GetGetMethod()), (Action<float>)Delegate.CreateDelegate(typeof(Action<float>), bias.GetSetMethod()));
            }
        }

        /// <summary>VR is up, and what the game draws goes to the headset.</summary>
        public bool Up { get; private set; }

        /// <summary>VR is up and it is known where the player's head is.</summary>
        public bool KnowsHead => Up && _seen.Id != 0;

        /// <summary>Where the head is, in metres from where the player's eyes are with no lean: to the right, up and ahead.</summary>
        public Vector3 Head => _seen.Head;

        /// <summary>How many metres above the place the player stands that is, for one who has their eyes set higher.</summary>
        public float Raise => _seen.Raise;

        /// <summary>What an eye sees between two clip distances.</summary>
        public Func<float, float, Matrix4x4> Lens(int eye) => _lenses[eye];

        /// <summary>
        /// Before the eyes are drawn, how the player sees the panel that the HUD is on, whose edges are the picture's, or
        /// all that both eyes see, and some more. The game's camera is at `from`, the player's own room is turned by
        /// `level`, and the game's units are `scale` to a metre.
        /// </summary>
        public CameraRig.Sight SightOf(bool hud, Vector3 from, Quaternion level, float scale)
        {
            SightOf(hud, ref from, ref level, scale, (float)Screen.width / Screen.height, out Sight seen);
            Edges edges = seen.Edges;
            return new CameraRig.Sight
            {
                At = seen.At.Position,
                Turn = seen.At.Rotation,
                Lens = (near, far) =>
                {
                    LensOf(ref edges, near, far, out Matrix4x4 m);
                    return m;
                },
                Field = seen.Field,
            };
        }

        /// <summary>At the frame's start. Whether VR has gone up or down.</summary>
        public bool BeginFrame()
        {
            _frameRate.GiveBack();
            int now = _failed ? -1 : Look(false, Centred, out _seen);
            if (now < 0) _failed = true;
            bool was = Up;
            if (now > 0 && !Up) Begin();
            else if (now <= 0) Stop();
            return Up != was;
        }

        private void Begin()
        {
            if (_issue == null)
            {
                string renderer = RenderThread.Renderer();
                Action<IntPtr, int> issue = null;
                string refusal = _refusal();
                if (refusal == null) refusal = ReadHdrp();
                if (refusal == null) _eyes = EyePictures.For(renderer, out refusal);
                if (refusal == null) issue = RenderThread.Events(out refusal);
                if (refusal != null)
                {
                    _failed = true;
                    Log.Line("vr: the player cannot be inside this game: " + refusal + "; it is drawn as without a VR headset");
                    return;
                }
                if (!Start(RenderThread.AnyTexture(), Stereo.Property("QualitySettings", "activeColorSpace") == "Linear", UiBlend.AlphaSquared()))
                {
                    _failed = true;
                    return;
                }
                ReadPipeline();
                _events = Events();
                _issue = issue;
            }
            Up = true;
            Log.Line("vr: up, " + _seen.Width + " x " + _seen.Height + " for each eye");
        }

        private string ReadHdrp()
        {
            if (!Pipelines.IsHdrp(CameraRig.RenderPipelineName())) return null;
            _hdrp = new HdrpSettings(_types);
            return _hdrp.Missing == null ? null : "this HDRP has no " + _hdrp.Missing;
        }

        private void ReadPipeline()
        {
            var builtIn = (Func<int>)Delegate.CreateDelegate(typeof(Func<int>), typeof(QualitySettings).GetProperty("antiAliasing").GetGetMethod());
            if (CameraRig.RenderPipelineName() == null)
            {
                _samples = builtIn;
                return;
            }
            // HDRP resolves its own before it writes to a camera's texture. URP's quality levels may each have an asset of
            // their own, or none, and then Unity's own pipeline draws.
            _samples = _hdrp != null ? () => 1 : (Func<int>)(() =>
            {
                object asset = CameraRig.RenderPipeline();
                return asset == null ? builtIn() : (int)asset.GetType().GetProperty("msaaSampleCount").GetValue(asset, null);
            });
            _pipelineUi = new PipelineUi();
            _stacks = new CameraStacks(_types, "vr");
            _sayWhatMoved = ResidentDrawer.Refresher(_types.Find("UnityEngine.Rendering.GPUResidentDrawer"));
            _pipeline = PipelineLoop.Watch(PipelineDrew);
        }

        private void Stop()
        {
            if (!Up) return;
            Up = false;
            try
            {
                GiveBack();
                _frameRate.GiveBack();
                DrawnFlat();
                _screen.Drop();
                _eyes.Drop();
            }
            finally
            {
                _issue(_events, End());
            }
            Log.Line("vr: down, the game's picture is on its own screen again");
        }

        /// <summary>The game's own cameras draw to the screen from here on.</summary>
        public void DrawnFlat()
        {
            if (_eyeSized) _hdrp.Fit(Screen.width, Screen.height);
            _eyeSized = false;
            _through = null;
        }

        /// <summary>
        /// Before any camera draws: leaves the HUD alone on the screen. False, with nothing changed, when no
        /// camera draws a scene across it, or the rig's is not among those that do: the game shows another view.
        /// `hudCameras` are those that the game has draw into the picture of the player's camera, HUD and all.
        /// </summary>
        public bool TakeScene(CameraRig rig, List<Camera> hudCameras)
        {
            _screen.Collect();
            if (_pipeline == null && _screen.OnePicture) _screen.RaiseHud();
            StereoLayers layers = StereoLayers.Of(_screen.Depths, _screen.Flat);
            _composed = Compose();
            int scene = _composed ? _screen.All.Count : !_screen.OnePicture ? 0 : layers.Scene == 0 || _pipeline == null ? layers.Scene : _screen.All.Count;
            CollectStackedHud(rig);
            if (!_composed) CollectViews(rig, scene);
            bool ours = _views.Contains(rig.Camera);
            bool lenses = !ours || HaveLenses();
            if (lenses) Say(scene, ours);
            if (!ours || !lenses)
            {
                _screen.GiveBack();
                return false;
            }
            if (_temporal == null) _temporal = new TemporalEffects(_types, true);
            _temporal.Hold(_views);
            _pipelineUi?.Take();
            _canvases.Raise(hudCameras);
            for (int i = scene; i < _screen.All.Count; i++) _screen.TakeOffHdr(_screen.All[i]);
            foreach (Camera c in _hud) _screen.TakeOffHdr(c);
            foreach (Camera c in _views) _hdrp?.KeepHistory(c);
            _screen.Rest(_views);
            if (_hdrp != null && !_composed)
            {
                // With none of its cameras on, HDRP draws nothing and clears nothing.
                RenderTextures.ClearScreen();
                return true;
            }
            if (_composed)
            {
                _screen.Rest(_screen.All);
                Composer.Begin();
            }
            _screen.ClearAt(layers.SplitDepth, _under);
            if (_stackedHud.Count > 0) _stacks.Stack(_screen.Clear, _stackedHud);
            _screen.Clear.rect = _stackedHud.Count > 0 ? rig.Camera.rect : new Rect(0f, 0f, 1f, 1f);
            return true;
        }

        // HDRP draws a camera without its component by the defaults, with which an eye's lens cannot be told.
        private bool HaveLenses()
        {
            if (_hdrp == null) return true;
            foreach (Camera c in _views)
            {
                if (_hdrp.Has(c)) continue;
                string line = "vr: camera " + c.name + " has none of HDRP's own settings, which an eye's lens needs, so the picture is flat while it draws";
                if (_said.Add(line)) Log.Line(line);
                return false;
            }
            return true;
        }

        private struct StackedCameras : IStackedCameras<Camera>
        {
            public CameraStacks Stacks;
            public CameraRig Rig;

            public bool DrawnWithAnother(Camera cam) => Stacks.DrawnWithAnother(cam);
            public bool FillsView(Camera cam) => cam.rect.Equals(Rig.Camera.rect);
            public IEnumerable<Camera> Over(Camera cam) => Stacks.Over(cam);
            public Stacked Looks(Camera cam) => new Stacked { Orthographic = cam.orthographic, Post = Stacks.Post(cam), CullingMask = cam.cullingMask };
            public bool GoesWithHead(Camera cam) => Rig.Tracks(cam) || Rig.Carries(cam);
        }

        private void CollectStackedHud(CameraRig rig)
        {
            _stackedHud.Clear();
            if (_stacks == null || _composed) return;
            _stackedHud = StackedHuds.Among(_screen.All, new StackedCameras { Stacks = _stacks, Rig = rig });
        }

        // Asks the composer which cameras draw. False where it makes no picture now.
        private bool Compose()
        {
            _hud.Clear();
            if (Composer == null) return false;
            _views.Clear();
            _toScreen.Clear();
            Composer.Collect(_views, _hud);
            foreach (Camera _ in _views) _toScreen.Add(false);
            return _views.Count > 0;
        }

        /// <summary>Before each camera draws.</summary>
        public void BeforeCamera(Camera cam)
        {
            if (_screen.Rests) _pipelineUi?.Take();
            EyeLenses.BeforeCamera(cam);
        }

        // What URP does for the camera that stands in for the scene's may leave something on the screen (the game's
        // own renderer features draw for it too), and nothing of the HUD is there yet.
        private void PipelineDrew(ICollection<Camera> cameras)
        {
            if (_screen.Rests && _stackedHud.Count == 0 && cameras.Contains(_screen.Clear)) RenderTextures.ClearScreen();
        }

        private void CollectViews(CameraRig rig, int scene)
        {
            _views.Clear();
            _toScreen.Clear();
            if (scene == 0) return;
            rig.AddIntoTextures(_views);
            foreach (Camera c in _views) _toScreen.Add(false);
            for (int i = 0; i < scene; i++)
            {
                if (_stackedHud.Contains(_screen.All[i])) continue;
                _views.Add(_screen.All[i]);
                _toScreen.Add(true);
            }
        }

        // Once for each such set of cameras.
        private void Say(int scene, bool ours)
        {
            int asked = scene * 2 + (ours ? 1 : 0);
            foreach (Camera c in _views) asked = asked * 31 + c.GetInstanceID();
            foreach (Camera c in _screen.All) asked = asked * 31 + c.GetInstanceID();
            foreach (Camera c in _hud) asked = asked * 31 + c.GetInstanceID();
            if (asked == _asked) return;
            _asked = asked;
            var views = new List<string>();
            var hud = new List<string>();
            for (int i = 0; i < _views.Count; i++) views.Add(_views[i].name + (_composed ? " (by hand)" : !_toScreen[i] ? " (into a texture)" : _screen.Flat[_screen.All.IndexOf(_views[i])] ? " (flat, over each eye)" : ""));
            for (int i = scene; i < _screen.All.Count; i++) hud.Add(_screen.All[i].name);
            foreach (Camera c in _hud) hud.Add(c.name);
            foreach (Camera c in _stackedHud) hud.Add(c.name + " (stacked)");
            string line = WhatVrDraws.Line(views, hud, ours);
            if (_said.Add(line)) Log.Line(line);
        }

        /// <summary>
        /// The frame is drawn: reads once more where the head is, as late as can be, and waits for that where the last
        /// picture was drawn from the same. False when it is not known, or the headset has gone since the frame began.
        /// </summary>
        public bool LookAgain()
        {
            // The game's code finds them as it left them in what runs while they draw for the eyes.
            _screen.Wake();
            return Look(true, Centred, out _seen) > 0 && _seen.Id != 0;
        }

        /// <summary>
        /// Whether the rig's camera is still there to draw the scene TakeScene found, as the game's own code has run
        /// since. Leaves out what is not.
        /// </summary>
        public bool StillDraws(CameraRig rig)
        {
            if (_composed) return Compose() && _views.Contains(rig.Camera);
            for (int i = _views.Count - 1; i >= 0; i--)
            {
                if (_views[i] != null && Engine.ActiveAndEnabled(_views[i])) continue;
                _views.RemoveAt(i);
                _toScreen.RemoveAt(i);
            }
            return _views.Contains(rig.Camera);
        }

        /// <summary>
        /// Draws the scene from both eyes. The game's camera is at `from`, and the player's own room is turned by
        /// `level`; the head has moved `lean` from there in that frame. The game's units are `scale` to a metre. `eachEye` is what the
        /// game has to do anew for each, with its camera at that eye. False if the game took a camera away meanwhile,
        /// and there are no two eyes to show. `lean` is from `rest`, both in `level`'s frame. `glass` is what is seen through one, or null.
        /// </summary>
        public bool DrawEyes(CameraRig rig, Vector3 from, Quaternion level, Vector3 lean, Vector3 rest, float scale, Glass? glass, Action eachEye)
        {
            _through = null;
            MatchTextures(rig);
            int width = _seen.Width, height = _seen.Height;
            try
            {
                if (_hdrp != null && !_eyeSized)
                {
                    _hdrp.Fit(width, height);
                    _eyeSized = true;
                }
                foreach (Camera c in _views)
                {
                    if (_hdrp == null) break;
                    _hdrp.LikeAnEye(c);
                    _paths.DrawToTarget(c);
                }
                // URP leaves out of a stack what is off.
                foreach (Camera c in _stackedHud)
                {
                    if (c == null || !c.enabled) continue;
                    c.enabled = false;
                    _quiet.Add(c);
                }
                rig.AsTheGameHasThem();
                _toEye.Clear();
                foreach (Camera c in _views)
                {
                    if (!c.orthographic && (rig.Tracks(c) || rig.Carries(c))) _toEye.Add(c);
                }
                // Before BeginEyes: the shape of a camera's picture is still the game's.
                _sceneCanvases.Find(_toEye);
                List<SceneCanvases.One> canvases = _sceneCanvases.Lift();
                double unzoomed = rig.UnzoomedField;
                rig.BeginEyes(_views);
                // One for both eyes, whose fields may differ a little: a mesh is not to have two levels for that.
                _detail?.Hold(unzoomed, Mathf.Max(FieldOfView(0, (float)width / height), FieldOfView(1, (float)width / height)));
                // `from` is where the aim starts as well, so it stays the game's camera.
                lean += rest;
                for (int eye = 0; eye < 2; eye++) Place(eye, ref from, ref level, ref lean, scale, out _placed[eye]);
                Vector3 head = HeadInWorld;
                Quaternion turn = Quaternion.Slerp(_placed[0].Rotation, _placed[1].Rotation, 0.5f);
                for (int eye = 0; eye < 2; eye++)
                {
                    Eye seen = _placed[eye];
                    for (int i = 0; i < _views.Count; i++)
                    {
                        if (_views[i] == null) return false;
                        if (_toScreen[i]) _views[i].targetTexture = _eyes.Target(eye);
                    }
                    rig.LookFrom(new CameraRig.Sight { At = seen.Position, Turn = seen.Rotation, Lens = _lenses[eye], Field = FieldOfView(eye, (float)width / height) }, head, turn);
                    foreach (Camera c in _views)
                    {
                        if (rig.Carries(c)) rig.SeeThroughEye(c);
                    }
                    foreach (SceneCanvases.One c in canvases) PutOnPanel(c, seen.Position, from + level * rest, level, scale);
                    if (_composed && Composer.KeepsView) rig.KeepView();
                    if (eye == 1) PerEye.TakeRight(_views);
                    eachEye();
                    _sayWhatMoved?.Invoke();
                    if (_composed) Composer.DrawScene(_eyes.Target(eye), width, height, FlatAt(eye, scale));
                    else if (!DrawViews(rig, _views, _eyes.Target(eye))) return false;
                    rig.EndEye();
                    _eyes.Drew(eye);
                }
                // What is seen in the glass is zoomed, as it is on a flat screen.
                _detail?.GiveBack();
                if (glass.HasValue && !_composed && !_noGlass) TryGlass(rig, glass.Value, head, turn, canvases, eachEye);
                return !_failed;
            }
            finally
            {
                _detail?.GiveBack();
                for (int i = 0; i < _views.Count; i++)
                {
                    if (_toScreen[i] && _views[i] != null) _views[i].targetTexture = null;
                }
                RenderTextures.BindScreen();
                PerEye.GiveBack();
                _sceneCanvases.GiveBack();
                rig.EndEyes();
                _paths.GiveBack();
                foreach (Camera c in _quiet)
                {
                    if (c != null) c.enabled = true;
                }
                _quiet.Clear();
            }
        }

        // Both eyes are drawn by now, and are worth more than what is seen in the glass.
        private void TryGlass(CameraRig rig, Glass glass, Vector3 head, Quaternion turn, List<SceneCanvases.One> canvases, Action eachEye)
        {
            try
            {
                DrawGlass(rig, glass, head, turn, canvases, eachEye);
            }
            catch (Exception e)
            {
                _noGlass = true;
                Log.Line("vr: a scope magnifies nothing in the headset until the game is started again: " + e.GetType().Name + ": " + e.Message);
            }
        }

        private void DrawGlass(CameraRig rig, Glass glass, Vector3 head, Quaternion turn, List<SceneCanvases.One> canvases, Action eachEye)
        {
            // HDRP keeps the exposure and the last picture for each camera, so the eyes would go on from what the glass showed.
            if (_hdrp != null) throw new NotSupportedException("a scope would change the eyes' exposure in a game on HDRP");
            RenderTexture into = _eyes.Glass(GlassPixels());
            // The HUD is on its panel for the eyes alone.
            foreach (SceneCanvases.One c in canvases) c.Transform.localScale = Vector3.zero;
            var seen = new List<Camera>();
            for (int i = 0; i < _views.Count; i++)
            {
                if (_views[i] == null) return;
                if (!rig.InGlass(_views[i]))
                {
                    // URP draws what is stacked over a camera with it.
                    if (_stacks == null || !_views[i].enabled || !_stacks.DrawnWithAnother(_views[i])) continue;
                    _views[i].enabled = false;
                    _quiet.Add(_views[i]);
                    continue;
                }
                seen.Add(_views[i]);
                if (_toScreen[i]) _views[i].targetTexture = into;
            }
            // One stacked over a camera that is left out is drawn by nothing.
            if (!seen.Exists(c => c.targetTexture == into && (_stacks == null || !_stacks.DrawnWithAnother(c)))) throw new InvalidOperationException("no camera that draws the world draws it to the screen");
            PerEye.TakeGlass(seen);
            rig.LookFrom(new CameraRig.Sight { At = glass.From, Turn = glass.Turn, Lens = (near, far) => Matrix4x4.Perspective(glass.Field, 1f, near, far), Field = glass.Field }, head, turn);
            foreach (Camera c in seen)
            {
                if (rig.Carries(c)) rig.SeeThroughEye(c);
            }
            eachEye();
            _sayWhatMoved?.Invoke();
            bool drew = DrawViews(rig, seen, into);
            rig.EndEye();
            if (!drew) return;
            _magnified = _eyes.DrewGlass();
            _through = glass;
        }

        private static void PutOnPanel(SceneCanvases.One c, Vector3 eye, Vector3 from, Quaternion level, float scale)
        {
            // Not laid out yet, and nothing of it is seen in the flat game either.
            if (c.Wide <= 0f) return;
            // It may be on the camera's near clip, and what is there comes behind it as the head turns.
            float reach = Mathf.Max(c.Reach, 2f * c.On.nearClipPlane);
            CanvasOnPanel(ref eye, ref from, ref level, scale, reach, StereoLayers.LensOfCanvas(c.Wide, c.Reach), out OnPanel to);
            c.Transform.position = to.At.Position;
            c.Transform.rotation = to.At.Rotation;
            c.Transform.localScale = c.Scale * (to.Grow * reach / c.Reach);
        }

        // Where in an eye's picture the point is that lies FlatMetres ahead of the middle of the head, as IComposer has it.
        private Vector2 FlatAt(int eye, float scale)
        {
            Eye left = _placed[0], right = _placed[1], seen = _placed[eye];
            Vector3 ahead = Vector3.Lerp(left.Position, right.Position, 0.5f) + Quaternion.Slerp(left.Rotation, right.Rotation, 0.5f) * Vector3.forward * (FlatMetres * scale);
            Vector3 at = Quaternion.Inverse(seen.Rotation) * (ahead - seen.Position);
            Matrix4x4 lens = _lenses[eye](1f, 2f);
            return new Vector2(lens.m00 * at.x / at.z - lens.m02, lens.m11 * at.y / at.z - lens.m12);
        }

        // False if one is gone. A game may clear what is bound as its camera starts (Wobbly Life does, for its split
        // screens): it has the picture the camera draws into to clear, and not the screen with the HUD on it.
        private bool DrawViews(CameraRig rig, List<Camera> views, RenderTexture into)
        {
            foreach (Camera c in views)
            {
                if (c == null) return false;
                if (_stacks != null)
                {
                    if (_stacks.DrawnWithAnother(c)) continue;
                    _stacks.EmitCanvases(c);
                }
                // HDRP sets a camera's view up before it says the camera is about to draw.
                if (_hdrp != null) rig.BeforeEyeDraws(c);
                RenderTextures.Bind(into);
                c.Render();
                // The backend has failed in what the camera runs as it draws, and stopped this with it.
                if (_failed) return false;
            }
            return true;
        }

        public Vector3 HeadInWorld => (_placed[0].Position + _placed[1].Position) * 0.5f;

        /// <summary>Hands over what DrawEyes drew and the HUD that is on the screen, with a mark where the game is aimed.</summary>
        public void ShowWorld(bool aimed, Vector3 aim)
        {
            if (_composed) Composer.DrawHud();
            RenderTextures.BindScreen();
            if (_through.HasValue)
            {
                Glass g = _through.Value;
                Magnify(_magnified, ref g.Turn, ref g.Aim);
            }
            _issue(_events, World(_eyes.Left, _eyes.Right, aimed, ref aim));
        }

        /// <summary>Hands over the screen as it is.</summary>
        public void ShowScreen()
        {
            RenderTextures.BindScreen();
            _issue(_events, Flat());
        }

        /// <summary>
        /// Before Unity waits by the game's frame rate limit: the headset sets the pace (LookAgain waits for its next
        /// frame). The limit is the game's own again from the next frame's start. Vsync is left out on
        /// the native side, on Direct3D 11 and 12.
        /// </summary>
        public void TakePace()
        {
            if (Up) _frameRate.Hold();
        }

        private void MatchTextures(CameraRig rig)
        {
            // A composer copies its picture into them.
            int antiAliasing = _composed ? 1 : _samples();
            if (antiAliasing == _antiAliasing && _eyes.Fit(_seen.Width, _seen.Height)) return;
            // Deferred lighting has one sample to a pixel whatever the texture holds.
            bool deferred = false;
            for (int i = 0; i < _views.Count; i++) deferred |= _toScreen[i] && rig.RendersDeferred(_views[i]);
            _eyes.Make(_seen.Width, _seen.Height, deferred ? 1 : antiAliasing);
            _antiAliasing = antiAliasing;
        }

        /// <summary>What the game has for itself between two frames.</summary>
        public void GiveBack()
        {
            _temporal?.Release();
            _hdrp?.Release();
            _pipelineUi?.GiveBack();
            _canvases.GiveBack();
            _screen.GiveBack();
        }

        /// <summary>After something threw: no more VR in this game until it is started again.</summary>
        public void Fail(Exception e)
        {
            _failed = true;
            // Where no headset has been, there is nothing to say of one.
            if (_seen.Width > 0) Log.Line("vr: a step of the frame threw " + e.GetType().Name + ": " + e.Message + "; the headset gets nothing more from this game until it is started again");
            Stop();
        }

        public void Dispose()
        {
            Stop();
            _pipeline?.Dispose();
        }

        /// <summary>Why a game that draws through that render pipeline cannot be drawn for each eye, null when it can.</summary>
        public static string RefusePipeline(string name) =>
            !name.Contains("UniversalRenderPipeline") && !Pipelines.IsHdrp(name) ? "it draws through " + name + ", and only Unity's own pipeline, URP and HDRP can be drawn for each eye"
            : !PipelineLoop.Exists ? "this Unity's render pipeline does not say when it has drawn"
            : !RenderTextures.ClearsScreen ? "this Unity cannot clear its own screen"
            : null;

        /// <summary>The level body orientation before applying headset tracking.</summary>
        public static Quaternion Level(Quaternion camera, Vector3 up, bool hasAim)
        {
            LevelOf(ref camera, ref up, hasAim ? 1 : 0, out Quaternion level);
            return level;
        }

        /// <summary>Once a frame before Level: the player's body turns with what they stand on or ride, null for nothing.</summary>
        public static void StandOn(Transform ground)
        {
            Quaternion turned = ground != null ? ground.rotation : Quaternion.identity;
            Stand(ground != null ? ground.GetInstanceID() : 0, ref turned);
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern bool Start(IntPtr texture, bool linear, bool alphaSquared);

        // 1 with VR up, 0 with VR down, -1 once something has failed for good. `next` waits for the headset's next
        // frame if the last picture was drawn from this one.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Look(bool next, bool centred, out Seen seen);

        /// <summary>How much of Raise is left under what is over the player. Before the eyes are drawn.</summary>
        [MethodImpl(MethodImplOptions.InternalCall)]
        public static extern void RaisedBy(float metres);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void LevelOf(ref Quaternion camera, ref Vector3 up, int hasAim, out Quaternion level);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Stand(int ground, ref Quaternion turned);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Place(int eye, ref Vector3 from, ref Quaternion level, ref Vector3 lean, float scale, out Eye placed);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Projection(int eye, float near, float far, out Matrix4x4 projection);

        // Vertical, in degrees, of a camera that looks straight ahead and has all the eye sees in its picture.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern float FieldOfView(int eye, float aspect);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void SightOf(bool hud, ref Vector3 from, ref Quaternion level, float scale, float aspect, out Sight sight);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void CanvasOnPanel(ref Vector3 eye, ref Vector3 from, ref Quaternion level, float scale, float reach, float across, out OnPanel to);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void LensOf(ref Edges edges, float near, float far, out Matrix4x4 lens);

        /// <summary>
        /// How high and wide the picture in the player's glass sees, in degrees, or 0 where there is no glass. Once in each
        /// frame that is drawn for the eyes. `field` is the game's own field of view, `through` whether [vr] glass holds,
        /// `aiming` any sights, and `setting` the game's setting for it or 0.
        /// </summary>
        [MethodImpl(MethodImplOptions.InternalCall)]
        public static extern float GlassField(float field, bool through, bool aiming, float setting);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int GlassPixels();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Magnify(IntPtr picture, ref Quaternion clean, ref Vector3 aim);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Events();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int World(IntPtr left, IntPtr right, bool aimed, ref Vector3 aim);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Flat();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int End();
    }
}
