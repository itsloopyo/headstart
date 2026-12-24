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
    /// vr_publisher_d3d11.h hands the three to the app. A frame with no world in it goes out as it is on the
    /// screen. With VR down nothing here touches the game.
    /// </summary>
    internal sealed class Vr
    {
        private const int DepthBits = 24;
        // Application.targetFrameRate for as quick as it goes, and no value a game would choose.
        private const int Unlimited = 32749;

        private readonly Transform _under;
        private readonly TypeIndex _types;
        private readonly Func<string> _refusal;
        private readonly HeldSetting _frameRate = new HeldSetting(Unlimited, () => Application.targetFrameRate, v => Application.targetFrameRate = v);
        private readonly ScreenCameras _screen = new ScreenCameras();
        // What draws from the player's view, in the order it draws: what draws into textures for the scene's cameras, and those.
        private readonly List<Camera> _views = new List<Camera>();
        private readonly List<bool> _toScreen = new List<bool>();
        // Those of them that are off for the game's own frame.
        private readonly List<Camera> _resting = new List<Camera>();
        private readonly HashSet<string> _said = new HashSet<string>();
        private readonly RenderTexture[] _eyes = new RenderTexture[2];
        private readonly IntPtr[] _natives = new IntPtr[2];
        private readonly Func<float, float, Matrix4x4>[] _lenses = new Func<float, float, Matrix4x4>[2];
        private int _width, _height;
        // Bound once VR draws, so that a game without them has all else.
        private static class Textures
        {
            // The samples to a pixel of the game's own screen.
            public static readonly Func<int> AntiAliasing =
                (Func<int>)Delegate.CreateDelegate(typeof(Func<int>), typeof(QualitySettings).GetProperty("antiAliasing").GetGetMethod());

            // Whether its Direct3D texture is there still.
            public static readonly Func<RenderTexture, bool> IsCreated =
                (Func<RenderTexture, bool>)Delegate.CreateDelegate(typeof(Func<RenderTexture, bool>), typeof(RenderTexture).GetMethod("IsCreated"));
        }

        // The game's own setting that the textures were made by.
        private int _antiAliasing;
        // The cameras _said was last asked about.
        private int _asked;
        private Camera _clear;
        private TemporalEffects _temporal;
        private Action<IntPtr, int> _issue;
        private IntPtr _events;
        private Seen _seen;
        private bool _failed;

        // native/unity vr_calls.cpp's Seen.
        private struct Seen
        {
            public long Id;
            public int Width, Height;
            public Vector3 Head;
        }

        // Its Placed.
        private struct Eye
        {
            public Vector3 Position;
            public Quaternion Rotation;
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

        /// <summary>VR is up, and what the game draws goes to the headset.</summary>
        public bool Up { get; private set; }

        /// <summary>VR is up and it is known where the player's head is.</summary>
        public bool KnowsHead => Up && _seen.Id != 0;

        /// <summary>Where the head is, in metres from where the player stands: to the right, up and ahead.</summary>
        public Vector3 Head => _seen.Head;

        /// <summary>What an eye sees between two clip distances.</summary>
        public Func<float, float, Matrix4x4> Lens(int eye) => _lenses[eye];

        /// <summary>At the frame's start. Whether VR has gone up or down.</summary>
        public bool BeginFrame()
        {
            _frameRate.GiveBack();
            int now = _failed ? -1 : Look(false, out _seen);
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
                string renderer = Stereo.Property("SystemInfo", "graphicsDeviceType");
                string refusal = renderer != "Direct3D11" ? "it draws with " + renderer + ", and a headset gets its pictures from Direct3D 11 alone" : _refusal();
                if (refusal != null)
                {
                    _failed = true;
                    Log.Line("vr: the player cannot be inside this game: " + refusal + "; it is drawn as without a VR headset");
                    return;
                }
                MethodInfo m = typeof(GL).GetMethod("IssuePluginEvent", new[] { typeof(IntPtr), typeof(int) })
                    ?? throw new MissingMethodException("UnityEngine.GL", "IssuePluginEvent(IntPtr, int)");
                Start(RenderTextures.Native(Texture2D.whiteTexture), Stereo.Property("QualitySettings", "activeColorSpace") == "Linear", UiBlend.AlphaSquared());
                _events = Events();
                _issue = (Action<IntPtr, int>)Delegate.CreateDelegate(typeof(Action<IntPtr, int>), m);
            }
            Up = true;
            Log.Line("vr: up, " + _seen.Width + " x " + _seen.Height + " for each eye");
        }

        private void Stop()
        {
            if (!Up) return;
            Up = false;
            try
            {
                GiveBack();
                _frameRate.GiveBack();
                if (_clear != null) UnityEngine.Object.Destroy(_clear.gameObject);
                _clear = null;
                DropTextures();
            }
            finally
            {
                _issue(_events, End());
            }
            Log.Line("vr: down, the game's picture is on its own screen again");
        }

        /// <summary>
        /// Before any camera draws: leaves the HUD alone on the screen. False, with nothing changed, when no
        /// camera draws a scene across it, or the rig's is not among those that do: the game shows another view.
        /// </summary>
        public bool TakeScene(CameraRig rig)
        {
            _screen.Collect(_clear);
            if (_screen.OnePicture) _screen.RaiseHud();
            StereoLayers layers = StereoLayers.Of(_screen.Depths, _screen.Flat);
            int scene = _screen.OnePicture ? layers.Scene : 0;
            CollectViews(rig, scene);
            bool ours = _views.Contains(rig.Camera);
            Say(scene, ours);
            if (!ours)
            {
                _screen.GiveBack();
                return false;
            }
            if (_temporal == null) _temporal = new TemporalEffects(_types, true);
            _temporal.Hold(_views);
            for (int i = scene; i < _screen.All.Count; i++) _screen.TakeOffHdr(_screen.All[i]);
            foreach (Camera c in _views)
            {
                c.enabled = false;
                _resting.Add(c);
            }
            if (_clear == null) _clear = MakeClear();
            _clear.depth = layers.SplitDepth;
            _clear.enabled = true;
            return true;
        }

        // Those that draw into textures come first, as in Unity's own frame, whatever their depths: the scene has their pictures in it.
        private void CollectViews(CameraRig rig, int scene)
        {
            _views.Clear();
            _toScreen.Clear();
            if (scene == 0) return;
            foreach (Camera c in Camera.allCameras)
            {
                if (c.targetTexture == null || !rig.Tracks(c)) continue;
                int at = _views.Count;
                while (at > 0 && _views[at - 1].depth > c.depth) at--;
                _views.Insert(at, c);
                _toScreen.Add(false);
            }
            for (int i = 0; i < scene; i++)
            {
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
            if (asked == _asked) return;
            _asked = asked;
            var views = new List<string>();
            var hud = new List<string>();
            for (int i = 0; i < _views.Count; i++) views.Add(_views[i].name + (_toScreen[i] ? "" : " (into a texture)"));
            for (int i = scene; i < _screen.All.Count; i++) hud.Add(_screen.All[i].name);
            string line = scene == 0
                ? "vr: no camera draws a scene across the screen, so the picture is flat; the cameras: " + string.Join(", ", hud.ToArray())
                : !ours ? "vr: the scene is not drawn by the camera the head moves, so the picture is flat; what draws it: " + string.Join(", ", views.ToArray())
                : "vr: drawn for each eye: " + string.Join(", ", views.ToArray()) + "; the HUD's: " + (hud.Count == 0 ? "none" : string.Join(", ", hud.ToArray()));
            if (_said.Add(line)) Log.Line(line);
        }

        // Clears the screen in the scene's place, to nothing.
        private Camera MakeClear()
        {
            var go = new GameObject("Headstart VR");
            go.hideFlags = HideFlags.HideAndDontSave;
            go.transform.SetParent(_under, false);
            var c = (Camera)go.AddComponent(typeof(Camera));
            c.enabled = false;
            c.clearFlags = CameraClearFlags.SolidColor;
            c.backgroundColor = new Color(0f, 0f, 0f, 0f);
            c.cullingMask = 0;
            c.orthographic = true;
            ScreenCameras.WithoutHdr(c);
            return c;
        }

        /// <summary>
        /// The frame is drawn: reads once more where the head is, as late as can be, and waits for that where the last
        /// picture was drawn from the same. False when it is not known, or the headset has gone since the frame began.
        /// </summary>
        public bool LookAgain()
        {
            // The game's code finds them as it left them in what runs while they draw for the eyes.
            Wake();
            return Look(true, out _seen) > 0 && _seen.Id != 0;
        }

        /// <summary>
        /// Whether the rig's camera is still there to draw the scene TakeScene found, as the game's own code has run
        /// since. Leaves out what is not.
        /// </summary>
        public bool StillDraws(CameraRig rig)
        {
            for (int i = _views.Count - 1; i >= 0; i--)
            {
                if (_views[i] != null && _views[i].isActiveAndEnabled) continue;
                _views.RemoveAt(i);
                _toScreen.RemoveAt(i);
            }
            return _views.Contains(rig.Camera);
        }

        /// <summary>
        /// Draws the scene from both eyes. The game's camera is at `from`, and `level` is its turn alone; the head
        /// has moved `lean` from there in that frame. The game's units are `scale` to a metre. `eachEye` is what the
        /// game has to do anew for each, with its camera at that eye. False if the game took a camera away meanwhile,
        /// and there are no two eyes to show.
        /// </summary>
        public bool DrawEyes(CameraRig rig, Vector3 from, Quaternion level, Vector3 lean, float scale, Action eachEye)
        {
            MatchTextures(rig);
            try
            {
                rig.BeginEyes(_views);
                for (int eye = 0; eye < 2; eye++)
                {
                    Place(eye, ref from, ref level, ref lean, scale, out Eye seen);
                    for (int i = 0; i < _views.Count; i++)
                    {
                        if (_views[i] == null) return false;
                        if (_toScreen[i]) _views[i].targetTexture = _eyes[eye];
                    }
                    rig.LookFrom(seen.Position, seen.Rotation, _lenses[eye], FieldOfView(eye, (float)_width / _height));
                    eachEye();
                    foreach (Camera c in _views)
                    {
                        if (c == null) return false;
                        c.Render();
                    }
                    rig.EndEye();
                }
                return true;
            }
            finally
            {
                for (int i = 0; i < _views.Count; i++)
                {
                    if (_toScreen[i] && _views[i] != null) _views[i].targetTexture = null;
                }
                rig.EndEyes();
            }
        }

        /// <summary>Hands over what DrawEyes drew and the HUD that is on the screen, with a mark where the game is aimed.</summary>
        public void ShowWorld(bool aimed, Vector3 aim)
        {
            RenderTextures.BindScreen();
            _issue(_events, World(_natives[0], _natives[1], aimed, ref aim));
        }

        /// <summary>Hands over the screen as it is.</summary>
        public void ShowScreen()
        {
            RenderTextures.BindScreen();
            _issue(_events, Flat());
        }

        /// <summary>
        /// Before Unity waits by the game's frame rate limit: the headset sets the pace (LookAgain waits for its next
        /// frame). The limit is the game's own again from the next frame's start. Vsync is left out on the native side.
        /// </summary>
        public void TakePace()
        {
            if (Up) _frameRate.Hold();
        }

        private void MatchTextures(CameraRig rig)
        {
            int antiAliasing = Textures.AntiAliasing();
            if (_width == _seen.Width && _height == _seen.Height && antiAliasing == _antiAliasing && Textures.IsCreated(_eyes[0]) && Textures.IsCreated(_eyes[1])) return;
            DropTextures();
            // Deferred lighting has one sample to a pixel whatever the texture holds.
            bool deferred = false;
            for (int i = 0; i < _views.Count; i++) deferred |= _toScreen[i] && rig.RendersDeferred(_views[i]);
            int samples = deferred ? 1 : antiAliasing;
            for (int i = 0; i < 2; i++) _eyes[i] = RenderTextures.Make(_seen.Width, _seen.Height, DepthBits, samples, out _natives[i]);
            _width = _seen.Width;
            _height = _seen.Height;
            _antiAliasing = antiAliasing;
        }

        private void DropTextures()
        {
            for (int i = 0; i < 2; i++)
            {
                if (_eyes[i] != null) UnityEngine.Object.Destroy(_eyes[i]);
                _eyes[i] = null;
            }
            _width = _height = 0;
        }

        private void Wake()
        {
            foreach (Camera c in _resting)
            {
                if (c != null) c.enabled = true;
            }
            _resting.Clear();
            if (_clear != null) _clear.enabled = false;
        }

        /// <summary>What the game has for itself between two frames.</summary>
        public void GiveBack()
        {
            Wake();
            _temporal?.Release();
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

        public void Dispose() => Stop();

        /// <summary>The turn (yaw) alone of a camera.</summary>
        public static Quaternion Level(Quaternion camera)
        {
            LevelOf(ref camera, out Quaternion level);
            return level;
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Start(IntPtr texture, bool linear, bool alphaSquared);

        // 1 with VR up, 0 with VR down, -1 once something has failed for good. `next` waits for the headset's next
        // frame if the last picture was drawn from this one.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Look(bool next, out Seen seen);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void LevelOf(ref Quaternion camera, out Quaternion level);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Place(int eye, ref Vector3 from, ref Quaternion level, ref Vector3 lean, float scale, out Eye placed);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Projection(int eye, float near, float far, out Matrix4x4 projection);

        // Vertical, in degrees, of a camera that looks straight ahead and has all the eye sees in its picture.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern float FieldOfView(int eye, float aspect);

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
