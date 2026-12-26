// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// A game whose cameras draw the world into a texture that a RawImage lays over the screen among its HUD (R.E.P.O.,
    /// for its coarse pixels). For VR and 3D the image is left out of the HUD, and the cameras that draw into its
    /// texture draw it for each eye: into the eye's own picture in a headset, and as the game has it in 3D.
    /// image: the RawImage. with: the cameras that draw something the scene is made from into textures of their own,
    /// which each eye needs its own of too.
    /// </summary>
    [Module("unity.scene_on_canvas")]
    public sealed class SceneOnCanvas : Module, IComposer
    {
        private readonly List<Camera> _scene = new List<Camera>();
        // Those of the scene that draw into the image's texture.
        private readonly List<Camera> _shown = new List<Camera>();
        private readonly List<Camera> _hud = new List<Camera>();
        private readonly List<Camera> _asked = new List<Camera>();
        private MemberPath _path;
        private List<MemberPath> _with;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private Type _rendererType;
        private PropertyInfo _cull, _texture;
        private Behaviour _image;
        private RenderTexture _picture;
        // What draws the image, and what its canvas draws beneath it, while they are left out of the HUD.
        private readonly List<Component> _hidden = new List<Component>();
        // URP leaves no part of the screen clear, so there the HUD's cameras draw into this.
        private RenderTexture _layer;
        private int _layerWidth, _layerHeight;
        // URP's own settings of a camera, null in a game without it.
        private Type _settingsType;
        private PropertyInfo _post;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.scene_on_canvas", "name", "image", "with");
            _path = Context.Reader.Path(Context.Settings, "image");
            _with = Context.Reader.Paths(Context.Settings, "with");
            _rendererType = GameType("UnityEngine.CanvasRenderer");
            _cull = Property(_rendererType, "cull");
            _texture = Property(GameType("UnityEngine.UI.RawImage"), "texture");
            _settingsType = Context.Types.Find("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData");
            if (_settingsType != null) _post = Property(_settingsType, "renderPostProcessing");
        }

        // The image is the game's own again until Begin takes it out.
        public override void BeforeRender() => Show();

        public override void Dispose()
        {
            Show();
            DropLayer();
        }

        private void Show()
        {
            foreach (Component c in _hidden)
            {
                if (c != null) _cull.SetValue(c, false, null);
            }
            _hidden.Clear();
        }

        public void Collect(List<Camera> scene, List<Camera> hud)
        {
            _scene.Clear();
            _shown.Clear();
            _hud.Clear();
            PathValue v = _path.Evaluate(Context.Roots, Context.Types);
            _image = v.Ok ? v.Value as Behaviour : null;
            _picture = _image == null || !_image.isActiveAndEnabled ? null : _texture.GetValue(_image, null) as RenderTexture;
            if (_picture == null) return;
            _asked.Clear();
            foreach (MemberPath path in _with)
            {
                PathValue with = path.Evaluate(Context.Roots, Context.Types);
                if (with.Ok && with.Value is Camera c && c != null) _asked.Add(c);
                else if (_said.Add(path.ToString(), with.Detail ?? "")) Log.Line("module: unity.scene_on_canvas: with " + path + (with.Ok ? " is no camera" : " unreadable: " + with.Detail));
            }
            foreach (Camera c in Camera.allCameras)
            {
                if (_asked.Contains(c)) Add(_scene, c);
                else if (ReferenceEquals(c.targetTexture, _picture))
                {
                    Add(_scene, c);
                    _shown.Add(c);
                }
                // Those of 3D and VR themselves see nothing.
                else if (c.targetTexture == null && c.targetDisplay == 0 && c.cullingMask != 0) Add(_hud, c);
            }
            if (_shown.Count == 0)
            {
                _scene.Clear();
                return;
            }
            scene.AddRange(_scene);
            hud.AddRange(_hud);
        }

        private static void Add(List<Camera> to, Camera c)
        {
            int at = to.Count;
            while (at > 0 && to[at - 1].depth > c.depth) at--;
            to.Insert(at, c);
        }

        public void Begin()
        {
            Hide(_image.GetComponent(_rendererType));
            // A canvas draws a parent before its children, and those in their order.
            for (Transform t = _image.transform; t.parent != null && t.GetComponent(typeof(Canvas)) == null; t = t.parent)
            {
                Hide(t.parent.GetComponent(_rendererType));
                for (int i = 0; t.parent.GetChild(i) != t; i++) HideUnder(t.parent.GetChild(i));
            }
        }

        private void HideUnder(Transform t)
        {
            Hide(t.GetComponent(_rendererType));
            for (int i = 0; i < t.childCount; i++) HideUnder(t.GetChild(i));
        }

        private void Hide(Component renderer)
        {
            if (renderer == null || (bool)_cull.GetValue(renderer, null)) return;
            _cull.SetValue(renderer, true, null);
            _hidden.Add(renderer);
        }

        public bool KeepsView => false;

        public float ShareOfScreen => Part().width;

        // The image's place on the screen, in shares of it from the bottom left.
        private Rect Part()
        {
            Canvas canvas = Canvases.RootCanvas(_image.transform);
            var on = (RectTransform)_image.transform;
            Vector2 from = At(canvas, on.TransformPoint(new Vector3(on.rect.x, on.rect.y, 0f))), to = At(canvas, on.TransformPoint(new Vector3(on.rect.xMax, on.rect.yMax, 0f)));
            return new Rect(from.x, from.y, to.x - from.x, to.y - from.y);
        }

        private Vector2 At(Canvas canvas, Vector3 corner)
        {
            Camera cam = canvas.renderMode == RenderMode.ScreenSpaceOverlay ? null : canvas.worldCamera != null ? canvas.worldCamera : _hud[0];
            Vector3 at = cam == null ? new Vector3(corner.x / Screen.width, corner.y / Screen.height, 0f) : cam.WorldToViewportPoint(corner);
            return new Vector2(at.x, at.y);
        }

        public void DrawScene(RenderTexture into, int width, int height, Vector2 flatAt)
        {
            try
            {
                foreach (Camera c in _scene)
                {
                    if (into != null && _shown.Contains(c)) c.targetTexture = into;
                    c.Render();
                }
                if (into != null) return;
                // What Unity copies to the screen goes to the main camera's texture while it has one.
                foreach (Camera c in _shown) c.targetTexture = null;
                RenderTextures.Show(_picture, Part());
            }
            finally
            {
                foreach (Camera c in _shown) c.targetTexture = _picture;
            }
        }

        public void DrawHud()
        {
            bool pipeline = CameraRig.RenderPipeline() != null;
            if (pipeline) FitLayer();
            else RenderTextures.BindScreen();
            foreach (Camera c in _hud) DrawHud(c, pipeline);
            if (pipeline) RenderTextures.Copy(_layer, null);
        }

        private void DrawHud(Camera c, bool pipeline)
        {
            CameraClearFlags clears = c.clearFlags;
            Color to = c.backgroundColor;
            // URP's post-processing leaves a picture with no clear part, and there is no scene in this one for it.
            Component settings = _settingsType == null ? null : c.GetComponent(_settingsType);
            bool post = settings != null && (bool)_post.GetValue(settings, null);
            if (post) _post.SetValue(settings, false, null);
            // In the game the scene lies over all that they clear. URP clears to the colour whatever the camera says.
            if (pipeline || clears == CameraClearFlags.Skybox || clears == CameraClearFlags.SolidColor)
            {
                c.clearFlags = CameraClearFlags.SolidColor;
                c.backgroundColor = new Color(0f, 0f, 0f, 0f);
            }
            if (pipeline) c.targetTexture = _layer;
            try
            {
                c.Render();
            }
            finally
            {
                if (pipeline) c.targetTexture = null;
                c.clearFlags = clears;
                c.backgroundColor = to;
                if (post) _post.SetValue(settings, true, null);
            }
        }

        private void FitLayer()
        {
            if (_layer != null && _layerWidth == Screen.width && _layerHeight == Screen.height) return;
            DropLayer();
            _layerWidth = Screen.width;
            _layerHeight = Screen.height;
            _layer = RenderTextures.Make(_layerWidth, _layerHeight, 24, 1, out IntPtr _);
        }

        private void DropLayer()
        {
            if (_layer != null) UnityEngine.Object.Destroy(_layer);
            _layer = null;
        }
    }
}
