// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Takelings House Party is a MonoBleedingEdge game on URP: nothing here exists for net35.
#if !NET35
using System;
using System.Collections;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    public sealed partial class TakelingsSplitScreen
    {
        private const int PortraitDepthBits = 24;

        // An overlay camera from the shared camera's stack, drawing into a texture while the
        // screen is split, and how it was.
        private sealed class Portrait
        {
            public Camera Camera;
            public object RenderTypeWas;
            public bool PostProcessingWas;
            public bool HdrWas;
            public RenderTexture TargetWas;
            public CameraClearFlags ClearWas;
            public Color BackgroundWas;
            public Rect RectWas;
            public RenderTexture Texture;
            public int Width;
            public int Height;
            public GameObject Image;
            public Component Raw;
        }

        private readonly List<Portrait> _portraits = new List<Portrait>();
        private readonly List<Camera> _stackWas = new List<Camera>();
        private GameObject _portraitHud;

        // The game draws the VR player's portrait over the HUD with overlay cameras in the shared
        // camera's stack (Garden Rush's HalAvatarOverlayCamera, into the HeadBackDrop disc). A
        // stack draws only with its base camera, which stops drawing while the screen is split,
        // so each overlay camera draws into a texture of the screen's size, laid over the HUD.
        private void TakePortraits()
        {
            // The copies of the shared camera are made later and would carry its stack, so all of
            // it comes out, and goes back on leave. URP draws only the live overlay cameras in it.
            var stack = (IList)_cameraStack.GetValue(_shared.GetComponent(_cameraDataType), null);
            foreach (Camera c in stack) _stackWas.Add(c);
            stack.Clear();
            foreach (Camera c in _stackWas)
            {
                if (MemberPath.IsNull(c)) continue;
                Component data = c.GetComponent(_cameraDataType);
                object renderType = _cameraRenderType.GetValue(data, null);
                if (!renderType.Equals(_renderTypeOverlay)) continue;
                if (_portraitHud == null) MakePortraitHud();
                TakePortrait(c, data, renderType);
            }
        }

        private void MakePortraitHud()
        {
            int order = 0;
            foreach (KeyValuePair<Canvas, RenderMode> h in _hud) order = Math.Max(order, (int)_canvasSortingOrder.GetValue(h.Key, null));
            // Kept through a scene load, so only Leave takes it down; HudOver shows it.
            _portraitHud = new GameObject("Headstart takelings portraits");
            _portraitHud.SetActive(false);
            UnityEngine.Object.DontDestroyOnLoad(_portraitHud);
            var canvas = _portraitHud.AddComponent<Canvas>();
            canvas.renderMode = RenderMode.ScreenSpaceOverlay;
            _canvasSortingOrder.SetValue(canvas, order + 1, null);
        }

        private void TakePortrait(Camera c, Component data, object renderType)
        {
            var p = new Portrait
            {
                Camera = c,
                RenderTypeWas = renderType,
                PostProcessingWas = (bool)_cameraPostProcessing.GetValue(data, null),
                HdrWas = (bool)_cameraAllowHdr.GetValue(c, null),
                TargetWas = c.targetTexture,
                ClearWas = c.clearFlags,
                BackgroundWas = c.backgroundColor,
                RectWas = c.rect,
                Image = new GameObject("Headstart takelings portrait " + c.name),
            };
            _portraits.Add(p);
            // HDR and post-processing off, so the texture keeps the clear alpha around the
            // portrait. As an overlay it drew in its base camera's viewport; as a base camera
            // its own rect counts.
            _cameraRenderType.SetValue(data, _renderTypeBase, null);
            _cameraPostProcessing.SetValue(data, false, null);
            _cameraAllowHdr.SetValue(c, false, null);
            c.clearFlags = CameraClearFlags.SolidColor;
            c.backgroundColor = new Color(0f, 0f, 0f, 0f);
            c.rect = WholeScreen;
            p.Image.transform.SetParent(_portraitHud.transform, false);
            p.Raw = p.Image.AddComponent(_rawImageType);
            var rect = (RectTransform)p.Image.transform;
            rect.anchorMin = Vector2.zero;
            rect.anchorMax = new Vector2(1f, 1f);
            rect.sizeDelta = Vector2.zero;
            rect.anchoredPosition = Vector2.zero;
            SizePortrait(p);
        }

        private void SizePortrait(Portrait p)
        {
            p.Camera.targetTexture = null;
            if (p.Texture != null) UnityEngine.Object.Destroy(p.Texture);
            p.Width = Screen.width;
            p.Height = Screen.height;
            p.Texture = (RenderTexture)Activator.CreateInstance(typeof(RenderTexture), p.Width, p.Height, PortraitDepthBits);
            p.Camera.targetTexture = p.Texture;
            _rawImageTexture.SetValue(p.Raw, p.Texture, null);
        }

        // A portrait shows only while its camera draws, so a camera the game turns off leaves no
        // stale picture behind; the textures follow the screen's size.
        private void ShowPortraits()
        {
            foreach (Portrait p in _portraits)
            {
                bool drawing = !MemberPath.IsNull(p.Camera) && p.Camera.isActiveAndEnabled;
                p.Image.SetActive(drawing);
                if (drawing && (p.Width != Screen.width || p.Height != Screen.height)) SizePortrait(p);
            }
        }

        private void DropPortraits()
        {
            foreach (Portrait p in _portraits)
            {
                if (!MemberPath.IsNull(p.Camera)) RestoreOverlayCamera(p);
                UnityEngine.Object.Destroy(p.Texture);
            }
            _portraits.Clear();
            if (_stackWas.Count > 0 && !MemberPath.IsNull(_shared)) RefillSharedStack();
            _stackWas.Clear();
            if (!MemberPath.IsNull(_portraitHud)) UnityEngine.Object.Destroy(_portraitHud);
            _portraitHud = null;
        }

        private void RestoreOverlayCamera(Portrait p)
        {
            Component data = p.Camera.GetComponent(_cameraDataType);
            _cameraRenderType.SetValue(data, p.RenderTypeWas, null);
            _cameraPostProcessing.SetValue(data, p.PostProcessingWas, null);
            _cameraAllowHdr.SetValue(p.Camera, p.HdrWas, null);
            p.Camera.clearFlags = p.ClearWas;
            p.Camera.backgroundColor = p.BackgroundWas;
            p.Camera.rect = p.RectWas;
            p.Camera.targetTexture = p.TargetWas;
        }

        // Whatever the game put in the stack while it was split stays, before or after the
        // cameras taken out.
        private void RefillSharedStack()
        {
            var stack = (IList)_cameraStack.GetValue(_shared.GetComponent(_cameraDataType), null);
            int added = 0;
            foreach (Camera c in stack)
            {
                if (!_stackWas.Contains(c)) added++;
            }
            if (added > 0) Log.Line("takelings: the game added " + added + " camera(s) to the shared camera's stack while the screen was split; they drew in no view");
            for (int i = 0; i < _stackWas.Count; i++)
            {
                Camera c = _stackWas[i];
                if (!MemberPath.IsNull(c) && !stack.Contains(c)) stack.Insert(Math.Min(i, stack.Count), c);
            }
        }
    }
}
#endif
