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
        private const int UiLayerOnly = 1 << 5;

        // Camera.allowHDR since Unity 5.6, Camera.hdr before it.
        private static readonly PropertyInfo Hdr = typeof(Camera).GetProperty("allowHDR") ?? typeof(Camera).GetProperty("hdr");

        private static readonly PropertyInfo Path = typeof(Camera).GetProperty("renderingPath");

        private readonly Transform _under;
        private readonly double _screenM;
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
        // UniversalAdditionalCameraData.renderType, null without a URP that stacks cameras.
        private readonly PropertyInfo _overlayType;
        // The cameras stacked over one of URP's.
        private readonly FieldInfo _stack;
        // Gives a camera the canvases it shows, which Unity does itself for a frame's cameras and for the one that
        // Camera.Render draws, and not for those stacked over that one. Null without a stack to do it for.
        private readonly Action<Camera> _emitCanvases;

        // The cameras that draw to the screen, in the order they draw.
        private readonly List<Camera> _cameras = new List<Camera>();
        private readonly List<float> _depths = new List<float>();
        private readonly List<bool> _flat = new List<bool>();
        private int _scene;
        private readonly List<ScreenCell> _views = new List<ScreenCell>();
        private bool _onePicture;
        // HUD cameras that draw over the whole scene for this frame.
        private readonly List<Raised> _raised = new List<Raised>();
        // HUD cameras whose HDR was on: an HDR buffer has no alpha, so their layer would have no cover.
        private readonly List<Camera> _hdr = new List<Camera>();

        private int _slot = -1;
        private Plan _plan;
        private bool _tookLeft;
        private bool _failed;
        private bool _uiSeen;
        private readonly HashSet<int> _said = new HashSet<int>();

        private Camera _moved;
        private Vector3 _movedFrom, _movedTo, _along;
        private bool _viewSet;
        private Matrix4x4 _view, _viewTo;
        // Where the scene's cameras were before they drew the second eye.
        private readonly List<Vector3> _before = new List<Vector3>();
        // Those with a rendering path of their own under HDRP.
        private readonly List<KeyValuePair<Camera, object>> _paths = new List<KeyValuePair<Camera, object>>();
        private readonly List<KeyValuePair<Transform, Vector3>> _children = new List<KeyValuePair<Transform, Vector3>>();

        private struct Raised
        {
            public Camera Camera;
            public float Was, To;
        }

        // native/unity dllmain.cpp's StereoPlan.
        private struct Plan
        {
            public float Horizon;
            public float ScreenAt;
            public float Hud;
        }

        /// <summary>Whether this frame is drawn in 3D.</summary>
        public bool On => _slot >= 0;

        /// <summary>The scene's cameras are drawing from the right eye now.</summary>
        public bool SecondEye { get; private set; }

        /// <summary>Cameras the profile turns with the head and never moves: a sky at a scale of its own.</summary>
        public Func<Camera, bool> FarLayer = _ => false;

        private Stereo(StereoSection section, Transform under, TypeIndex types, StereoPictures pictures)
        {
            _screenM = section.ScreenM;
            _under = under;
            _types = types;
            _pictures = pictures;
            string pipeline = CameraRig.RenderPipelineName();
            if (pipeline == null) return;
            _pipeline = PipelineLoop.Watch(PipelineDrew);
            _pipelineUi = new PipelineUi();
            _hdrp = pipeline.Contains("HDRenderPipeline");
            Type data = types.Find("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData");
            _overlayType = data?.GetProperty("renderType");
            if (_overlayType == null) return;
            _stack = data.GetField("m_Cameras", BindingFlags.NonPublic | BindingFlags.Instance);
            MethodInfo emit = typeof(Camera).Assembly.GetType("UnityEngine.Rendering.ScriptableRenderContext")
                ?.GetMethod("EmitGeometryForCamera", new[] { typeof(Camera) });
            if (_stack != null && emit != null) _emitCanvases = (Action<Camera>)Delegate.CreateDelegate(typeof(Action<Camera>), emit);
            else Log.Line("3d: this Unity cannot give a stacked camera its canvases again, so what they show is in the left eye alone");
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
            Start();
            pictures = StereoPictures.For(Property("SystemInfo", "graphicsDeviceType"), issue, out string why);
            return why;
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
                _pictures.Rest();
                return;
            }
            if (!_uiSeen)
            {
                _uiSeen = true;
                Ui(Property("QualitySettings", "activeColorSpace") == "Linear", UiBlend.AlphaSquared());
            }
            Collect();
            if (_pipeline == null && _onePicture) RaiseHud();
            StereoLayers layers = StereoLayers.Of(_depths, _flat);
            _scene = layers.Scene == 0 || _pipeline == null ? layers.Scene : _cameras.Count;
            if (!_onePicture) _scene = 0;
            Say();
            if (_scene == 0)
            {
                _pictures.Flat();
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
            if (On) Aim(_slot, x, y, distance, ref _plan);
        }

        // Which cameras are drawn for each eye, once for each such set: the first thing to know of a picture that is flat.
        private void Say()
        {
            if (!_said.Add(_scene * 1000 + _cameras.Count)) return;
            var names = new List<string>();
            for (int i = 0; i < _cameras.Count; i++) names.Add(_cameras[i].name + (_flat[i] ? " (flat)" : ""));
            Log.Line(_scene == 0
                ? "3d: the cameras draw no one scene across the screen, so the picture is flat; of " + _cameras.Count + ": " + string.Join(", ", names.ToArray())
                : "3d: drawn for each eye: " + string.Join(", ", names.GetRange(0, _scene).ToArray()) + "; the HUD's: "
                  + (_scene == _cameras.Count ? "none" : string.Join(", ", names.GetRange(_scene, names.Count - _scene).ToArray())));
        }

        private void Off()
        {
            _slot = -1;
            if (_split != null) _split.enabled = false;
        }

        private void Collect()
        {
            _cameras.Clear();
            _depths.Clear();
            _flat.Clear();
            _views.Clear();
            foreach (Camera c in Camera.allCameras)
            {
                if (ReferenceEquals(c, _split) || c.targetTexture != null || c.targetDisplay != 0) continue;
                int at = _cameras.Count;
                while (at > 0 && _depths[at - 1] > c.depth) at--;
                _cameras.Insert(at, c);
                _depths.Insert(at, c.depth);
                bool flat = c.orthographic || c.cullingMask == UiLayerOnly;
                _flat.Insert(at, flat);
                if (flat) continue;
                Rect view = c.rect;
                _views.Add(new ScreenCell(view.x, view.y, view.width, view.height));
            }
            _onePicture = StereoLayers.OnePicture(_views);
        }

        private void RaiseHud()
        {
            for (int at; (at = StereoLayers.HudUnderScene(_depths, _flat, out float over)) >= 0;)
            {
                Camera c = _cameras[at];
                _raised.Add(new Raised { Camera = c, Was = c.depth, To = over });
                c.depth = over;
                _cameras.RemoveAt(at);
                _depths.RemoveAt(at);
                _flat.RemoveAt(at);
                int to = _depths.Count;
                while (_depths[to - 1] > over) to--;
                _cameras.Insert(to, c);
                _depths.Insert(to, over);
                _flat.Insert(to, true);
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
            foreach (Raised r in _raised)
            {
                if (r.Camera != null && r.Camera.depth == r.To) r.Camera.depth = r.Was;
            }
            _raised.Clear();
            foreach (Camera c in _hdr)
            {
                if (c != null) Hdr.SetValue(c, true, null);
            }
            _hdr.Clear();
        }

        /// <summary>A camera is about to draw, with the head pose on it already.</summary>
        public void BeforeCamera(Camera cam)
        {
            if (On) _pipelineUi?.Take();
            if (!SecondEye || _hdrp || _moved != null) return;
            Move(cam);
        }

        private void Move(Camera cam)
        {
            int at = _cameras.IndexOf(cam);
            if (at < 0 || at >= _scene || FarLayer(cam)) return;
            // A HUD camera that is drawn with the scene is held where the HUD is, and a background at the horizon.
            if (cam.orthographic && !OverDepth(at)) return;
            MoveRight(cam, StereoLayers.EyeMove(cam.orthographic, cam.projectionMatrix.m00, cam.rect.width, _plan.Horizon, _plan.ScreenAt, _plan.Hud));
        }

        // Whether the scene's camera `at` draws over one with depth, and is no background.
        private bool OverDepth(int at)
        {
            for (int i = 0; i < at; i++)
            {
                if (!_flat[i]) return true;
            }
            return false;
        }

        /// <summary>A camera has drawn, and the head pose is still on it.</summary>
        public void AfterCamera(Camera cam)
        {
            if (ReferenceEquals(cam, _moved)) PutBack();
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
            _pictures.Take(_slot, StereoPictures.Left);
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
            else if (t.localPosition != _before[_cameras.IndexOf(cam)]) t.position -= _along;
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
            if (On && _tookLeft) DrawRight(host);
            else if (On) _pictures.Flat();
            GiveBack();
        }

        private void DrawRight(Host host)
        {
            _pictures.Take(_slot, StereoPictures.Hud);
            _before.Clear();
            for (int i = 0; i < _scene; i++) _before.Add(_cameras[i] == null ? Vector3.zero : _cameras[i].transform.localPosition);
            SecondEye = true;
            try
            {
                for (int i = 0; _hdrp && i < _scene; i++) DrawToScreen(_cameras[i]);
                host.PoseAgain();
                for (int i = 0; i < _scene; i++)
                {
                    Camera c = _cameras[i];
                    if (c == null || !c.isActiveAndEnabled || (_pipeline != null && DrawnWithAnother(c))) continue;
                    if (_hdrp) Move(c);
                    if (_emitCanvases != null) EmitStackedCanvases(c);
                    c.Render();
                    if (_hdrp && _moved != null) PutBack();
                }
            }
            finally
            {
                SecondEye = false;
                if (_moved != null) PutBack();
                // What the game's own callbacks and the head's pose did about this extra picture leaves no trace.
                for (int i = 0; i < _before.Count; i++)
                {
                    if (_cameras[i] != null) _cameras[i].transform.localPosition = _before[i];
                }
                foreach (KeyValuePair<Camera, object> p in _paths)
                {
                    if (p.Key != null) Path.SetValue(p.Key, p.Value, null);
                }
                _paths.Clear();
            }
            _pictures.Take(_slot, StereoPictures.Right);
        }

        // For a camera that is not drawn after all they would still be there in the next frame, and be drawn twice.
        private void EmitStackedCanvases(Camera under)
        {
            Component data = under.GetComponent(_stack.DeclaringType);
            if (data == null || !(_stack.GetValue(data) is List<Camera> stack)) return;
            foreach (Camera c in stack)
            {
                if (c != null && c.isActiveAndEnabled && DrawnWithAnother(c)) _emitCanvases(c);
            }
        }

        private void DrawToScreen(Camera c)
        {
            if (c == null) return;
            object path = Path.GetValue(c, null);
            if (!StereoLayers.DrawsAside(Convert.ToInt32(path))) return;
            _paths.Add(new KeyValuePair<Camera, object>(c, path));
            Path.SetValue(c, Enum.ToObject(Path.PropertyType, StereoLayers.PlayerSettings), null);
        }

        /// <summary>After something threw: no more 3D in this game until it is started again.</summary>
        public void Fail(Exception e)
        {
            _failed = true;
            SecondEye = false;
            if (_moved != null) PutBack();
            GiveBack();
            Off();
            Log.Feature("stereo", "a step of the frame threw " + e.GetType().Name + ": " + e.Message);
        }

        public void Dispose()
        {
            Off();
            GiveBack();
            _pipeline?.Dispose();
            _pictures.Dispose();
            if (_split != null) UnityEngine.Object.Destroy(_split.gameObject);
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Start();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Ui(bool linear, bool alphaSquared);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Begin(float screenM, out Plan plan);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Aim(int slot, float x, float y, float distance, ref Plan plan);
    }
}
