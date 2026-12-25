// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Gone Home's CameraCompositor sits on a camera that sees nothing. As that camera is about to draw, it has the
    /// player's camera draw into a texture the size of the screen, runs its image effects from there to a second one and
    /// back, draws what the player holds over that, runs more effects, copies the result to the screen and draws the
    /// HUD's cameras. For an eye this goes through the same with the compositor's own methods, in textures the size of
    /// the eye's picture in a headset, and leaves the HUD out.
    /// </summary>
    [Module("unity.gone_home.compositor")]
    public sealed class GoneHomeCompositor : Module, IComposer
    {
        private static readonly PropertyInfo Filter = typeof(Texture).GetProperty("filterMode");

        private FieldInfo _instance, _player, _held, _hud, _picture, _scratch;
        // The effects before what the player holds is drawn, and after it.
        private FieldInfo _effects, _effectsOverHeld;
        private FieldInfo _sortScene, _sortHud;
        private MethodInfo _makeTextures, _freeTextures, _draw, _runEffects;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.gone_home.compositor", "name");
            Type t = GameType("CameraCompositor");
            _instance = Field(t, "s_instance");
            _player = Field(t, "m_mainCamera");
            _held = Field(t, "m_nonMainSceneCameras");
            _hud = Field(t, "m_uiCameras");
            _picture = Field(t, "m_mainSceneRT");
            _scratch = Field(t, "m_scratchRT");
            _effects = Field(t, "m_mainScenePostFXcomponentInfos");
            _effectsOverHeld = Field(t, "m_nonMainScenePostFXcomponentInfos");
            _sortScene = Field(t, "m_sceneCamerasOpaqueSortMode");
            _sortHud = Field(t, "m_uiCamerasOpaqueSortMode");
            _makeTextures = Method(t, "AcquireRenderTextures");
            _freeTextures = Method(t, "ReleaseRenderTextures");
            _draw = Method(t, "RenderCameras");
            _runEffects = Method(t, "ApplyPostFX");
        }

        public void Collect(List<Camera> scene, List<Camera> hud)
        {
            var on = _instance.GetValue(null) as MonoBehaviour;
            if (on == null || !on.isActiveAndEnabled) return;
            var player = (Camera)_player.GetValue(on);
            if (player == null || (RenderTexture)_picture.GetValue(on) == null) return;
            scene.Add(player);
            Add(_held, on, scene);
            Add(_hud, on, hud);
        }

        // It draws them by depth, as CameraCompositor.OnPreCull sorts its lists.
        private static void Add(FieldInfo list, object on, List<Camera> to)
        {
            var cameras = (List<Camera>)list.GetValue(on);
            cameras.Sort((a, b) => a.depth.CompareTo(b.depth));
            foreach (Camera c in cameras)
            {
                if (c != null) to.Add(c);
            }
        }

        public void Begin() { }

        public bool KeepsView => false;

        public float ShareOfScreen => 1f;

        public void DrawScene(RenderTexture into, int width, int height, Vector2 flatAt)
        {
            object on = _instance.GetValue(null);
            var player = (Camera)_player.GetValue(on);
            object picture = _picture.GetValue(on), scratch = _scratch.GetValue(on), target = player.targetTexture;
            if (into != null) _makeTextures.Invoke(on, new object[] { new Resolution { width = width, height = height } });
            try
            {
                player.targetTexture = (RenderTexture)_picture.GetValue(on);
                player.Render();
                // What Unity copies to the screen goes to the main camera's texture while it has one.
                player.targetTexture = null;
                RunEffects(on, _effects, FilterMode.Point);
                _draw.Invoke(null, new[] { _held.GetValue(on), _picture.GetValue(on), _sortScene.GetValue(on) });
                RunEffects(on, _effectsOverHeld, FilterMode.Bilinear);
                RenderTextures.Copy((RenderTexture)_picture.GetValue(on), into);
            }
            finally
            {
                player.targetTexture = (RenderTexture)target;
                if (into != null)
                {
                    _freeTextures.Invoke(on, null);
                    _picture.SetValue(on, picture);
                    _scratch.SetValue(on, scratch);
                }
            }
        }

        private void RunEffects(object on, FieldInfo effects, FilterMode filter)
        {
            var list = (ICollection)effects.GetValue(on);
            if (list == null) return;
            var arguments = new[] { list, _picture.GetValue(on), _scratch.GetValue(on), null, null };
            Filter.SetValue(arguments[1], filter, null);
            Filter.SetValue(arguments[2], filter, null);
            _runEffects.Invoke(null, arguments);
            _picture.SetValue(on, arguments[3]);
            _scratch.SetValue(on, arguments[4]);
        }

        public void DrawHud()
        {
            object on = _instance.GetValue(null);
            _draw.Invoke(null, new[] { _hud.GetValue(on), null, _sortHud.GetValue(on) });
        }
    }
}
