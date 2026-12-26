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
    /// 3D. The frame the game draws is the left eye's. A camera of ours that draws nothing sits after
    /// the scene's cameras and before the HUD's: there the picture is taken and cleared, so the HUD
    /// is drawn over nothing and taken by itself. A scriptable render pipeline draws the HUD's cameras
    /// into the scene's picture, so there the split is where it has drawn them all, before the canvases
    /// that lie over the screen. Once the frame is done, the scene's cameras are drawn again from the
    /// right eye. native/common's stereo_presenter.h packs the three pictures as
    /// the frame is shown.
    /// </summary>
    internal sealed class Stereo
    {
        private readonly Transform _under;
        private readonly StereoPictures _pictures;
        private readonly TypeIndex _types;
        // Made with the first frame that is drawn in 3D.
        private TemporalEffects _temporal;
        private Camera _split;
        // Null on the built-in pipeline.
        private readonly PipelineLoop _pipeline;
        private readonly PipelineUi _pipelineUi;
        // HDRP sets a camera's view up before it says the camera is about to draw, so the eye is moved ahead of that.
        private readonly bool _hdrp;
        // Null on the built-in pipeline.
        private readonly CameraStacks _stacks;

        private readonly ScreenCameras _screen = new ScreenCameras();
        // Those that draw the scene, in the order they draw: the first of the screen's, or what the composer names.
        private readonly List<Camera> _scene = new List<Camera>();
        // How many of the first of them draw into textures that the rest have in their pictures.
        private int _intoTextures;
        private readonly List<Camera> _drawn = new List<Camera>();
        // The HUD's cameras that the composer draws.
        private readonly List<Camera> _hud = new List<Camera>();
        // The composer makes this frame's picture.
        private bool _composed;

        private int _slot = -1;
        private Plan _plan;
        private bool _tookLeft;
        /// <summary>Something threw, and the picture is flat until the game is started again.</summary>
        public bool Failed { get; private set; }
        private bool _uiSeen;
        private readonly HashSet<int> _said = new HashSet<int>();
        private readonly HashSet<string> _saidLines = new HashSet<string>();

        private Camera _moved;
        private Vector3 _movedFrom, _movedTo, _along;
        private float _movedBy;
        private bool _viewSet;
        private Matrix4x4 _view, _viewTo;
        // Where the scene's cameras were before they drew the second eye.
        private readonly List<Vector3> _before = new List<Vector3>();
        private readonly RenderingPaths _paths = new RenderingPaths();
        private readonly HudCanvases _canvases = new HudCanvases();
        private readonly SceneCanvases _sceneCanvases = new SceneCanvases();
        private readonly List<Camera> _withDepth = new List<Camera>();
        private readonly List<KeyValuePair<Transform, Vector3>> _children = new List<KeyValuePair<Transform, Vector3>>();

        // native/unity dllmain.cpp's StereoPlan.
        private struct Plan
        {
            public float Horizon;
            public float ScreenAt;
            public float Hud;
        }

        /// <summary>Whether this frame is drawn in 3D.</summary>
        public bool On => _slot >= 0;

        /// <summary>The scene's cameras are drawing by hand, after the game's own frame.</summary>
        public bool ByHand { get; private set; }

        /// <summary>
        /// 3D is on, and the composer makes the picture from a camera whose view stays on it, so what the game does for
        /// each eye is done again for both.
        /// </summary>
        public bool KeepsView => On && _composed && Composer.KeepsView;

        // They draw from the right eye.
        private bool _right;

        /// <summary>The module that makes the picture in a game that does so by hand, null in any other.</summary>
        public IComposer Composer { private get; set; }

        /// <summary>What the game's effects go on from, for the right eye.</summary>
        public PerEye PerEye { private get; set; }

        /// <summary>Cameras the profile turns with the head and never moves: a sky at a scale of its own.</summary>
        public Func<Camera, bool> FarLayer = _ => false;

        /// <summary>Adds the cameras posed with the head that draw into textures the scene is made from.</summary>
        public Action<List<Camera>> AddIntoTextures = _ => { };

        private Stereo(StereoSection section, Transform under, TypeIndex types, StereoPictures pictures)
        {
            _under = under;
            _types = types;
            _pictures = pictures;
            string pipeline = CameraRig.RenderPipelineName();
            if (pipeline == null) return;
            _pipeline = PipelineLoop.Watch(PipelineDrew);
            _pipelineUi = new PipelineUi();
            _hdrp = Pipelines.IsHdrp(pipeline);
            _stacks = new CameraStacks(types, "3d");
        }

        /// <summary>Null, with the feature line saying why, in a game 3D cannot be drawn in.</summary>
        public static Stereo Create(StereoSection section, Transform under, TypeIndex types)
        {
            Stereo made = null;
            string why;
            try
            {
                why = Refused(section, types, out StereoPictures pictures);
                if (why == null) made = new Stereo(section, under, types, pictures);
            }
            catch (Exception e)
            {
                // Head tracking does without it.
                why = "setting it up threw " + e.GetType().Name + ": " + e.Message;
            }
            Log.Feature("stereo", why);
            return made;
        }

        private static string Refused(StereoSection section, TypeIndex types, out StereoPictures pictures)
        {
            pictures = null;
            if (section.Off != null) return section.Off;
            if (CameraRig.RenderPipelineName() != null && !PipelineLoop.Exists) return "this Unity's render pipeline does not say when it has drawn";
            MethodInfo m = typeof(GL).GetMethod("IssuePluginEvent", new[] { typeof(IntPtr), typeof(int) });
            if (m == null) return "this Unity has no GL.IssuePluginEvent that takes a callback";
            if (types.Find("UnityEngine.WaitForEndOfFrame") == null) return "this Unity does not say when a frame is drawn";
            var issue = (Action<IntPtr, int>)Delegate.CreateDelegate(typeof(Action<IntPtr, int>), m);
            string renderer = Property("SystemInfo", "graphicsDeviceType");
            Start(renderer);
            pictures = StereoPictures.For(renderer, issue, out string why);
            return why;
        }

        // The first of `names` this Unity has.
        internal static string Property(string type, params string[] names)
        {
            Type t = typeof(Application).Assembly.GetType("UnityEngine." + type);
            foreach (string name in names)
            {
                PropertyInfo p = t?.GetProperty(name, BindingFlags.Public | BindingFlags.Static);
                if (p != null) return p.GetValue(null, null).ToString();
            }
            throw new MissingMemberException("UnityEngine." + type, names[0]);
        }

        /// <summary>
        /// After every LateUpdate and before any camera draws. `hudCameras` are those that the game has draw into the
        /// picture of the player's camera, HUD and all. `screenAt` is how far off what sits on the screen itself is.
        /// </summary>
        public void BeginFrame(Func<List<Camera>> hudCameras, float screenAt)
        {
            // The last frame's, where it never came to its end.
            GiveBack();
            _tookLeft = false;
            _slot = Begin(screenAt, out _plan);
            if (_slot < 0)
            {
                Rest();
                return;
            }
            if (!_uiSeen)
            {
                _uiSeen = true;
                Ui(Property("QualitySettings", "activeColorSpace") == "Linear", UiBlend.AlphaSquared());
            }
            _screen.Collect(_split);
            if (_pipeline == null && _screen.HasDepth) _screen.RaiseHud();
            StereoLayers layers = StereoLayers.Of(_screen.Depths, _screen.Flat);
            _composed = Compose();
            _intoTextures = 0;
            int scene = _composed || !_screen.HasDepth ? 0 : layers.Scene == 0 || _pipeline == null ? layers.Scene : _screen.All.Count;
            if (!_composed)
            {
                if (scene > 0 && _pipeline == null) AddIntoTextures(_scene);
                _intoTextures = _scene.Count;
                _scene.AddRange(_screen.All.GetRange(0, scene));
                _hud.AddRange(_screen.All.GetRange(scene, _screen.All.Count - scene));
            }
            Say();
            if (_scene.Count == 0)
            {
                _pictures.Flat();
                Off();
                return;
            }
            if (_temporal == null) _temporal = new TemporalEffects(_types, false);
            _drawn.Clear();
            _drawn.AddRange(_scene);
            if (!_composed) _drawn.AddRange(_hud);
            _temporal.Hold(_drawn);
            _pipelineUi?.Take();
            _canvases.Raise(hudCameras());
            FindCanvases();
            if (_pipeline != null && !_composed) return;
            foreach (Camera c in _hud) _screen.TakeOffHdr(c);
            if (_composed)
            {
                _screen.Rest(_scene);
                _screen.Rest(_screen.All);
                _screen.ClearAt(layers.SplitDepth, _under);
                if (_split != null) _split.enabled = false;
                Composer.Begin();
                return;
            }
            if (_split == null) _split = MakeSplit();
            _split.depth = layers.SplitDepth;
            _split.enabled = true;
        }

        // Asks the composer which cameras draw. False, and none known, where it makes no picture now.
        private bool Compose()
        {
            _scene.Clear();
            _hud.Clear();
            Composer?.Collect(_scene, _hud);
            return _scene.Count > 0;
        }

        /// <summary>A frame with no 3D in it.</summary>
        public void Rest()
        {
            GiveBack();
            Off();
            _pictures.Rest();
        }

        /// <summary>Where the crosshair is in the left eye's picture (0 to 1, from the top left) and how far off what it is on is.</summary>
        public void AimAt(float x, float y, float distance)
        {
            if (On) Aim(_slot, x, y, distance, ref _plan);
        }

        // Which cameras are drawn for each eye, once for each such set: the first thing to know of a picture that is flat.
        private void Say()
        {
            int asked = _scene.Count * 2 + (_composed ? 1 : 0);
            foreach (Camera c in _scene) asked = asked * 31 + c.GetInstanceID();
            foreach (Camera c in _hud) asked = asked * 31 + c.GetInstanceID();
            if (!_said.Add(asked)) return;
            // A scene's cameras are new ones each time it is loaded, and the same to read of.
            string line = _scene.Count == 0
                ? "3d: the cameras draw no scene across the screen, or views side by side, so the picture is flat; of " + _hud.Count + ": " + Names(_hud)
                : "3d: drawn for each eye" + (_composed ? ", by hand: " : ": ") + Names(_scene) + "; the HUD's: " + (_hud.Count == 0 ? "none" : Names(_hud));
            if (_saidLines.Add(line)) Log.Line(line);
        }

        private static string Names(List<Camera> cameras)
        {
            var names = new List<string>();
            foreach (Camera c in cameras) names.Add(c.name + (ScreenCameras.IsFlat(c) ? " (flat)" : ""));
            return string.Join(", ", names.ToArray());
        }

        private void Off()
        {
            _slot = -1;
            if (_split != null) _split.enabled = false;
        }

        private Camera MakeSplit()
        {
            var go = new GameObject("Headstart 3D");
            go.hideFlags = HideFlags.HideAndDontSave;
            go.transform.SetParent(_under, false);
            var c = (Camera)go.AddComponent(typeof(Camera));
            c.enabled = false;
            c.clearFlags = CameraClearFlags.Nothing;
            c.cullingMask = 0;
            c.orthographic = true;
            // Cameras in a row with one viewport share a buffer that reaches the screen after the last of
            // them (seen in Unity 2019.4), so with theirs this one would take the picture before it is there.
            // What is in its own viewport is written back once more after that, into the HUD's layer: a corner.
            c.rect = new Rect(0f, 0f, 2f / Screen.width, 2f / Screen.height);
            ScreenCameras.WithoutHdr(c);
            return c;
        }

        // What the game has for itself between two frames.
        private void GiveBack()
        {
            _temporal?.Release();
            _pipelineUi?.GiveBack();
            _canvases.GiveBack();
            _screen.GiveBack();
        }

        /// <summary>A camera is about to draw, with the head pose on it already.</summary>
        public void BeforeCamera(Camera cam)
        {
            if (On) _pipelineUi?.Take();
            if (On && !_right) _sceneCanvases.Drawing(cam);
            if (!_right || _hdrp || _moved != null) return;
            Move(cam);
        }

        private void Move(Camera cam)
        {
            int at = _scene.IndexOf(cam);
            if (at < 0 || !Moves(at)) return;
            MoveRight(cam, StereoLayers.EyeMove(cam.orthographic, cam.projectionMatrix.m00, ShareOf(cam), _plan.Horizon, _plan.ScreenAt, _plan.Hud));
        }

        // A HUD camera that is drawn with the scene is held where the HUD is, and a background at the horizon.
        private bool Moves(int at) => !FarLayer(_scene[at]) && (!_scene[at].orthographic || OverDepth(at));

        private float ShareOf(Camera cam) => _composed ? Composer.ShareOfScreen : cam.rect.width;

        private void FindCanvases()
        {
            _withDepth.Clear();
            for (int i = 0; i < _scene.Count; i++)
            {
                if (_scene[i] != null && Moves(i)) _withDepth.Add(_scene[i]);
            }
            _sceneCanvases.Find(_withDepth);
        }

        private void HoldCanvases()
        {
            foreach (SceneCanvases.One c in _sceneCanvases.Lift())
                c.Transform.position += c.Right * StereoLayers.CanvasMove(c.On.orthographic, c.Across, ShareOf(c.On), _plan.Horizon, _plan.ScreenAt, _plan.Hud, c.Reach);
        }

        // Whether the scene's camera `at` draws over one with depth, and is no background.
        private bool OverDepth(int at)
        {
            for (int i = _intoTextures; i < at; i++)
            {
                if (_scene[i] != null && !ScreenCameras.IsFlat(_scene[i])) return true;
            }
            return false;
        }

        /// <summary>A camera has drawn, and the head pose is still on it.</summary>
        public void AfterCamera(Camera cam)
        {
            if (ReferenceEquals(cam, _moved) && !KeepsView) PutBack();
            if (!ByHand && On && ReferenceEquals(cam, _split)) TakeLeft();
        }

        // Rounds of other cameras come too: a mirror's, a map's, ours of the second eye.
        private void PipelineDrew(ICollection<Camera> cameras)
        {
            if (ByHand || !On || _tookLeft) return;
            if (_composed)
            {
                // What the game's own renderer features drew for the camera that only clears.
                if (cameras.Contains(_screen.Clear)) RenderTextures.ClearScreen();
                return;
            }
            foreach (Camera c in cameras)
            {
                if (!_screen.All.Contains(c)) continue;
                TakeLeft();
                return;
            }
        }

        private void TakeLeft()
        {
            _pictures.Take(_slot, StereoPictures.Left);
            _tookLeft = true;
        }

        /// <summary>
        /// The camera is drawing the second eye's picture: how far to the right it was taken for that, and how far off
        /// what sits on the screen itself is, both in the units of its view.
        /// </summary>
        public bool AtRightEye(Camera cam, out float move, out float screenAt)
        {
            move = _movedBy;
            screenAt = _plan.ScreenAt;
            return _moved != null && ReferenceEquals(cam, _moved);
        }

        // The transform is what the engine lights and fogs from, so it is moved, and what hangs under
        // it (the gun in the player's hands) is held where it was. A camera with a view matrix of its
        // own does not follow its transform and has the move put into the matrix as well.
        private void MoveRight(Camera cam, float move)
        {
            Transform t = cam.transform;
            Matrix4x4 view = cam.worldToCameraMatrix;
            Vector3 along = new Vector3(view.m00, view.m01, view.m02) * move;
            _moved = cam;
            _movedBy = move;
            _movedFrom = t.localPosition;
            _movedTo = t.position + along;
            _along = along;
            _children.Clear();
            for (int i = 0; i < t.childCount; i++)
            {
                Transform child = t.GetChild(i);
                _children.Add(new KeyValuePair<Transform, Vector3>(child, child.localPosition));
            }
            var at = new Vector3[_children.Count];
            for (int i = 0; i < at.Length; i++) at[i] = _children[i].Key.position;
            t.position = _movedTo;
            _movedTo = t.position;
            for (int i = 0; i < at.Length; i++) _children[i].Key.position = at[i];
            Matrix4x4 now = cam.worldToCameraMatrix;
            _viewSet = Mathf.Abs(now.m03 - view.m03) < Mathf.Abs(move) * 0.5f;
            if (!_viewSet) return;
            _view = view;
            view.m03 -= move;
            cam.worldToCameraMatrix = view;
            _viewTo = cam.worldToCameraMatrix;
        }

        private void PutBack()
        {
            Camera cam = _moved;
            _moved = null;
            if (cam == null) return;
            Transform t = cam.transform;
            if (t.position == _movedTo) t.localPosition = _movedFrom;
            // The game has either put it back where it stood before the second eye, or taken off only a shake of its own.
            else if (t.localPosition != _before[_scene.IndexOf(cam)]) t.position -= _along;
            foreach (KeyValuePair<Transform, Vector3> child in _children)
            {
                if (child.Key != null) child.Key.localPosition = child.Value;
            }
            _children.Clear();
            if (_viewSet && Same(cam.worldToCameraMatrix, _viewTo)) cam.worldToCameraMatrix = _view;
        }

        private static bool Same(Matrix4x4 a, Matrix4x4 b) =>
            a.m03 == b.m03 && a.m13 == b.m13 && a.m23 == b.m23 && a.m00 == b.m00 && a.m11 == b.m11 && a.m22 == b.m22;

        /// <summary>
        /// The frame is drawn, HUD and all. The host's PoseAgain puts back on what the head pose put on
        /// ahead of the cameras this frame.
        /// </summary>
        public void EndOfFrame(Host host)
        {
            if (On && _composed) DrawBoth(host);
            else if (On && _tookLeft)
            {
                _pictures.Take(_slot, StereoPictures.Hud);
                Draw(host, StereoPictures.Right);
            }
            else if (On) _pictures.Flat();
            GiveBack();
        }

        // Only the HUD that Unity draws by itself is on the screen, over nothing.
        private void DrawBoth(Host host)
        {
            _screen.Wake();
            host.SceneIsOn();
            // The game's own code has run since the frame began.
            if (!Compose())
            {
                _pictures.Flat();
                return;
            }
            Composer.DrawHud();
            _pictures.Take(_slot, StereoPictures.Hud);
            Draw(host, StereoPictures.Left);
            Draw(host, StereoPictures.Right);
        }

        private void Draw(Host host, int eye)
        {
            _before.Clear();
            foreach (Camera c in _scene) _before.Add(c == null ? Vector3.zero : c.transform.localPosition);
            ByHand = true;
            _right = eye == StereoPictures.Right;
            try
            {
                for (int i = 0; _hdrp && i < _scene.Count; i++)
                {
                    if (_scene[i] != null) _paths.DrawToTarget(_scene[i]);
                }
                if (_right) PerEye.TakeRight(_scene);
                // It ends with the pose off the game's camera.
                if (_right && !KeepsView && host.HasEachEye) RepeatForRight(host);
                host.PoseAgain();
                if (_right) HoldCanvases();
                if (KeepsView)
                {
                    host.KeepView();
                    if (_right) Move(_scene[0]);
                    host.EachEye();
                }
                if (_composed) Composer.DrawScene(null, 0, 0, _right ? new Vector2(StereoLayers.FlatMove(Composer.ShareOfScreen, _plan.Horizon, _plan.Hud), 0f) : Vector2.zero);
                else DrawScene();
            }
            finally
            {
                ByHand = _right = false;
                PerEye.GiveBack();
                if (_moved != null) PutBack();
                _sceneCanvases.GiveBack();
                host.LetGoOfView();
                // What the game's own callbacks and the head's pose did about this extra picture leaves no trace.
                for (int i = 0; i < _before.Count; i++)
                {
                    if (_scene[i] != null) _scene[i].transform.localPosition = _before[i];
                }
                _paths.GiveBack();
            }
            _pictures.Take(_slot, eye);
        }

        // What the game did for its own picture, which is the left eye's, it does anew with its camera at the right eye.
        private void RepeatForRight(Host host)
        {
            host.KeepView();
            try
            {
                Move(host.Drawn);
                host.EachEye();
            }
            finally
            {
                if (_moved != null) PutBack();
                host.LetGoOfView();
            }
        }

        private void DrawScene()
        {
            foreach (Camera c in _scene)
            {
                if (c == null || !c.isActiveAndEnabled || (_stacks != null && _stacks.DrawnWithAnother(c))) continue;
                if (_hdrp) Move(c);
                _stacks?.EmitCanvases(c);
                c.Render();
                if (_hdrp && _moved != null) PutBack();
            }
        }

        /// <summary>After something threw: no more 3D in this game until it is started again.</summary>
        public void Fail(Exception e)
        {
            if (Failed) return;
            Failed = true;
            ByHand = _right = false;
            if (_moved != null) PutBack();
            Off();
            Rest();
            Log.Feature("stereo", "a step of the frame threw " + e.GetType().Name + ": " + e.Message);
        }

        public void Dispose()
        {
            Off();
            GiveBack();
            _pipeline?.Dispose();
            _pictures.Dispose();
            _screen.Drop();
            if (_split != null) UnityEngine.Object.Destroy(_split.gameObject);
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Start(string graphicsDeviceType);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Ui(bool linear, bool alphaSquared);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Begin(float screenM, out Plan plan);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Aim(int slot, float x, float y, float distance, ref Plan plan);
    }
}
