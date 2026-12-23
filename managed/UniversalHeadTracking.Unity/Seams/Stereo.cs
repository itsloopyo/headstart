// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.CompilerServices;
using CameraUnlock.Core.Unity.Rendering;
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
        // PresenterD3D11::Step.
        private const int Left = 0, Hud = 1, Right = 2;
        private const int UiLayerOnly = 1 << 5;

        private static readonly PropertyInfo ActiveTarget = typeof(RenderTexture).GetProperty("active", BindingFlags.Public | BindingFlags.Static);
        // Camera.allowHDR since Unity 5.6, Camera.hdr before it.
        private static readonly PropertyInfo Hdr = typeof(Camera).GetProperty("allowHDR") ?? typeof(Camera).GetProperty("hdr");

        private readonly Transform _under;
        private readonly double _screenM;
        private readonly Action<IntPtr, int> _issue;
        private readonly IntPtr _events;
        private readonly TypeIndex _types;
        // Made with the first frame that is drawn in 3D.
        private TemporalEffects _temporal;
        private Camera _split;
        // Null on the built-in pipeline.
        private readonly PipelineLoop _pipeline;
        private readonly PipelineUi _pipelineUi;
        // HDRP sets a camera's view up before it says the camera is about to draw, so the eye is moved ahead of that.
        private readonly bool _moveAhead;
        // UniversalAdditionalCameraData.renderType, null without a URP that stacks cameras.
        private readonly PropertyInfo _overlayType;

        // The cameras that draw to the screen, in the order they draw.
        private readonly List<Camera> _cameras = new List<Camera>();
        private readonly List<float> _depths = new List<float>();
        private readonly List<bool> _flat = new List<bool>();
        private int _scene;
        private bool _fullView;
        // HUD cameras whose HDR was on: an HDR buffer has no alpha, so their layer would have no cover.
        private readonly List<Camera> _hdr = new List<Camera>();

        private int _slot = -1;
        private Plan _plan;
        private bool _tookLeft;
        private bool _failed;
        private bool _uiSeen;
        private int _said = -1;

        private Camera _moved;
        private Vector3 _movedFrom, _movedTo;
        private bool _viewSet;
        private Matrix4x4 _view;
        private readonly List<KeyValuePair<Transform, Vector3>> _children = new List<KeyValuePair<Transform, Vector3>>();

        // native/unity dllmain.cpp's StereoPlan.
        private struct Plan
        {
            public float Horizon;
            public float ScreenAt;
        }

        /// <summary>Whether this frame is drawn in 3D.</summary>
        public bool On => _slot >= 0;

        /// <summary>The scene's cameras are drawing from the right eye now.</summary>
        public bool SecondEye { get; private set; }

        /// <summary>Cameras the profile turns with the head and never moves: a sky at a scale of its own.</summary>
        public Func<Camera, bool> FarLayer = _ => false;

        private Stereo(StereoSection section, Transform under, TypeIndex types, Action<IntPtr, int> issue)
        {
            _screenM = section.ScreenM;
            _under = under;
            _types = types;
            _issue = issue;
            _events = Events();
            if (!RenderPipelineHelper.IsSRP) return;
            _pipeline = PipelineLoop.Watch(PipelineDrew);
            _pipelineUi = new PipelineUi();
            // GraphicsSettings.currentRenderPipeline since Unity 2019.3, renderPipelineAsset before it.
            string pipeline = Property("Rendering.GraphicsSettings", "currentRenderPipeline", "renderPipelineAsset");
            _moveAhead = pipeline.Contains("HDRenderPipeline");
            _overlayType = types.Find("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData")?.GetProperty("renderType");
        }

        /// <summary>Null, with the feature line saying why, in a game 3D cannot be drawn in.</summary>
        public static Stereo Create(StereoSection section, Transform under, TypeIndex types)
        {
            string why = Refused(section, out Action<IntPtr, int> issue);
            Log.Feature("stereo", why);
            if (why != null) return null;
            Start();
            return new Stereo(section, under, types, issue);
        }

        private static string Refused(StereoSection section, out Action<IntPtr, int> issue)
        {
            issue = null;
            if (section.Off != null) return section.Off;
            string renderer = Property("SystemInfo", "graphicsDeviceType");
            if (renderer != "Direct3D11") return "the game draws with " + renderer + ", and 3D needs Direct3D 11";
            if (RenderPipelineHelper.IsSRP && !PipelineLoop.Exists) return "this Unity's render pipeline does not say when it has drawn";
            MethodInfo m = typeof(GL).GetMethod("IssuePluginEvent", new[] { typeof(IntPtr), typeof(int) });
            if (m == null) return "this Unity has no GL.IssuePluginEvent that takes a callback";
            issue = (Action<IntPtr, int>)Delegate.CreateDelegate(typeof(Action<IntPtr, int>), m);
            return null;
        }

        // The first of `names` this Unity has.
        private static string Property(string type, params string[] names)
        {
            Type t = typeof(Application).Assembly.GetType("UnityEngine." + type);
            foreach (string name in names)
            {
                PropertyInfo p = t?.GetProperty(name, BindingFlags.Public | BindingFlags.Static);
                if (p != null) return p.GetValue(null, null).ToString();
            }
            throw new MissingMemberException("UnityEngine." + type, names[0]);
        }

        /// <summary>After every LateUpdate and before any camera draws.</summary>
        public void BeginFrame()
        {
            // The last frame's, where it never came to its end.
            GiveBack();
            _tookLeft = false;
            _slot = _failed ? -1 : Begin((float)_screenM, out _plan);
            if (_slot < 0)
            {
                Off();
                return;
            }
            if (!_uiSeen)
            {
                _uiSeen = true;
                Ui(Property("QualitySettings", "activeColorSpace") == "Linear", UiBlend.AlphaSquared());
            }
            Collect();
            StereoLayers layers = StereoLayers.Of(_depths, _flat);
            _scene = layers.Scene == 0 || _pipeline == null ? layers.Scene : _cameras.Count;
            // Two players' views side by side cannot be apart by one distance.
            if (!_fullView) _scene = 0;
            Say();
            if (_scene == 0)
            {
                Off();
                return;
            }
            if (_temporal == null) _temporal = new TemporalEffects(_types);
            _temporal.Hold(_cameras);
            _pipelineUi?.Take();
            if (_pipeline != null) return;
            for (int i = _scene; i < _cameras.Count; i++) TakeOffHdr(_cameras[i]);
            if (_split == null) _split = MakeSplit();
            _split.depth = layers.SplitDepth;
            _split.enabled = true;
        }

        /// <summary>Where the crosshair is in the left eye's picture (0 to 1, from the top left) and how far off what it is on is.</summary>
        public void AimAt(float x, float y, float distance)
        {
            if (On) Aim(_slot, x, y, distance, out _plan);
        }

        // Which cameras are drawn for each eye, when that changes: the first thing to know of a picture that is flat.
        private void Say()
        {
            int now = _scene * 1000 + _cameras.Count;
            if (now == _said) return;
            _said = now;
            var names = new List<string>();
            for (int i = 0; i < _cameras.Count; i++) names.Add(_cameras[i].name + (_flat[i] ? " (flat)" : ""));
            Log.Line(_scene == 0
                ? "3d: no camera draws the scene to the whole screen, so the picture is flat; of " + _cameras.Count + ": " + string.Join(", ", names.ToArray())
                : "3d: drawn for each eye: " + string.Join(", ", names.GetRange(0, _scene).ToArray()) + "; the HUD's: "
                  + (_scene == _cameras.Count ? "none" : string.Join(", ", names.GetRange(_scene, names.Count - _scene).ToArray())));
        }

        private void Off()
        {
            _slot = -1;
            if (_split != null) _split.enabled = false;
            foreach (Camera c in _hdr)
            {
                if (c != null) Hdr.SetValue(c, true, null);
            }
            _hdr.Clear();
        }

        private void Collect()
        {
            _cameras.Clear();
            _depths.Clear();
            _flat.Clear();
            _fullView = false;
            foreach (Camera c in Camera.allCameras)
            {
                if (ReferenceEquals(c, _split) || c.targetTexture != null || c.targetDisplay != 0) continue;
                int at = _cameras.Count;
                while (at > 0 && _depths[at - 1] > c.depth) at--;
                _cameras.Insert(at, c);
                _depths.Insert(at, c.depth);
                bool flat = c.orthographic || c.cullingMask == UiLayerOnly;
                _flat.Insert(at, flat);
                Rect view = c.rect;
                _fullView |= !flat && view.width >= 1f && view.height >= 1f;
            }
        }

        private void TakeOffHdr(Camera c)
        {
            if (!(bool)Hdr.GetValue(c, null)) return;
            Hdr.SetValue(c, false, null);
            _hdr.Add(c);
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
            Hdr.SetValue(c, false, null);
            return c;
        }

        // What the game has for itself between two frames.
        private void GiveBack()
        {
            _temporal?.Release();
            _pipelineUi?.GiveBack();
        }

        /// <summary>A camera is about to draw, with the head pose on it already.</summary>
        public void BeforeCamera(Camera cam)
        {
            if (On) _pipelineUi?.Take();
            if (!SecondEye || _moveAhead || _moved != null) return;
            Move(cam);
        }

        private void Move(Camera cam)
        {
            int at = _cameras.IndexOf(cam);
            if (at < 0 || at >= _scene || FarLayer(cam)) return;
            float across = cam.projectionMatrix.m00;
            float move;
            if (!cam.orthographic) move = 2f * _plan.Horizon * _plan.ScreenAt / across;
            // Drawn with the scene but level with the HUD (StereoLayers): held on the screen itself.
            else if (_pipeline != null || AfterDepth(at)) move = 2f * _plan.Horizon / across;
            else return;
            MoveRight(cam, move);
        }

        // Whether nothing with depth draws after the scene's camera `at`.
        private bool AfterDepth(int at)
        {
            for (int i = at; i < _scene; i++)
            {
                if (!_flat[i]) return false;
            }
            return true;
        }

        /// <summary>A camera has drawn, and the head pose is still on it.</summary>
        public void AfterCamera(Camera cam)
        {
            if (!_moveAhead && ReferenceEquals(cam, _moved)) PutBack();
            if (!SecondEye && On && ReferenceEquals(cam, _split)) TakeLeft();
        }

        // Rounds of other cameras come too: a mirror's, a map's, ours of the second eye.
        private void PipelineDrew(ICollection<Camera> cameras)
        {
            if (SecondEye || !On || _tookLeft) return;
            foreach (Camera c in cameras)
            {
                if (!_cameras.Contains(c)) continue;
                TakeLeft();
                return;
            }
        }

        private void TakeLeft()
        {
            Send(Left);
            _tookLeft = true;
        }

        // A camera of URP's that draws over another's picture, with that one and never by itself.
        private bool DrawnWithAnother(Camera cam)
        {
            if (_overlayType == null) return false;
            Component data = cam.GetComponent(_overlayType.DeclaringType);
            return data != null && _overlayType.GetValue(data, null).ToString() == "Overlay";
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
            _movedFrom = t.position;
            _movedTo = _movedFrom + along;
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
        }

        private void PutBack()
        {
            Camera cam = _moved;
            _moved = null;
            if (cam == null) return;
            Transform t = cam.transform;
            // A game that moves its camera from its own render callback keeps that move.
            t.position = t.position == _movedTo ? _movedFrom : t.position - (_movedTo - _movedFrom);
            foreach (KeyValuePair<Transform, Vector3> child in _children)
            {
                if (child.Key != null) child.Key.localPosition = child.Value;
            }
            _children.Clear();
            if (_viewSet) cam.worldToCameraMatrix = _view;
        }

        /// <summary>
        /// The frame is drawn, HUD and all. The host's PoseAgain puts back on what the head pose put on
        /// ahead of the cameras this frame.
        /// </summary>
        public void EndOfFrame(Host host)
        {
            if (On && _tookLeft) DrawRight(host);
            GiveBack();
        }

        private void DrawRight(Host host)
        {
            Send(Hud);
            SecondEye = true;
            try
            {
                host.PoseAgain();
                for (int i = 0; i < _scene; i++)
                {
                    Camera c = _cameras[i];
                    if (c == null || !c.isActiveAndEnabled || (_pipeline != null && DrawnWithAnother(c))) continue;
                    if (_moveAhead) Move(c);
                    c.Render();
                    if (_moveAhead && _moved != null) PutBack();
                }
            }
            finally
            {
                SecondEye = false;
                if (_moved != null) PutBack();
            }
            Send(Right);
        }

        /// <summary>After something threw: no more 3D in this game until it is started again.</summary>
        public void Fail(Exception e)
        {
            _failed = true;
            SecondEye = false;
            if (_moved != null) PutBack();
            GiveBack();
            Off();
            Log.Feature("stereo", "drawing the second eye threw " + e.GetType().Name + ": " + e.Message);
        }

        public void Dispose()
        {
            Off();
            GiveBack();
            _pipeline?.Dispose();
            if (_split != null) UnityEngine.Object.Destroy(_split.gameObject);
        }

        // The picture is taken from what the game has bound, which Unity binds when it is asked for the screen.
        private void Send(int step)
        {
            ActiveTarget.SetValue(null, null, null);
            _issue(_events, _slot * 3 + step);
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Start();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Ui(bool linear, bool alphaSquared);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Events();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Begin(float screenM, out Plan plan);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Aim(int slot, float x, float y, float distance, out Plan plan);
    }
}
