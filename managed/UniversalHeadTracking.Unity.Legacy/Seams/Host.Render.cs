// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Unity 4.3 has no Camera.onPreCull, onPreRender or onPostRender and no Canvas, so the render
    /// callbacks the shared host takes from them come from a <see cref="CameraHook"/> put on every
    /// camera instead: Unity sends OnPreCull, OnPreRender and OnPostRender to the components on the
    /// camera being drawn. The frame tick (Canvas.willRenderCanvases, after every LateUpdate and
    /// before any camera draws) is the first camera's OnPreCull each frame, which comes after
    /// every LateUpdate. Camera.onPreCull's callbacks run after all of a camera's scripts; a hook
    /// runs among them, so a script the game adds to a camera after the hook reads the posed view.
    /// </summary>
    public sealed partial class Host
    {
        private readonly List<CameraHook> _hooks = new List<CameraHook>();
        private CameraHooker _hooker;
        private bool _renderHooked;
        private bool _tickHooked;
        private bool _followsHooked;
        private int _tickFrame = -1;

        static partial void RefuseWhatTheEngineLacks(Profile profile)
        {
            string why = Unity4.Refusal(profile);
            if (why != null) throw new NotSupportedException(why);
        }

        private void HookRender()
        {
            _renderHooked = true;
            _hooker = gameObject.AddComponent<CameraHooker>();
            _hooker.Host = this;
            Log.Line("render: Unity 4, so the pose goes on from a component on each camera");
        }

        private void UnhookRender()
        {
            _renderHooked = false;
            if (_hooker != null) Destroy(_hooker);
            foreach (CameraHook h in _hooks)
            {
                if (h != null) Destroy(h);
            }
            _hooks.Clear();
        }

        private void HookFrameTick() => _tickHooked = true;

        private void UnhookFrameTick() => _tickHooked = false;

        private void HookFollowsAfterCull() => _followsHooked = true;

        private void UnhookFollowsAfterCull() => _followsHooked = false;

        // Every enabled camera, and each player's camera whether enabled or not (a game may draw
        // a disabled one itself with Camera.Render). Camera.allCameras is Unity 4's only list.
        internal void HookCameras()
        {
            try
            {
                _hooks.RemoveAll(h => h == null);
                foreach (Camera c in Camera.allCameras) Hook(c);
                foreach (Player p in _players)
                {
                    if (p.Rig.Camera != null) Hook(p.Rig.Camera);
                }
            }
            catch (Exception e)
            {
                LogFirst("hooking cameras", e);
                throw;
            }
        }

        private void Hook(Camera c)
        {
            if (c.GetComponent<CameraHook>() != null) return;
            CameraHook h = c.gameObject.AddComponent<CameraHook>();
            h.Host = this;
            h.Camera = c;
            _hooks.Add(h);
        }

        internal void CameraPreCull(Camera cam)
        {
            if (!_renderHooked) return;
            if (_tickHooked && _tickFrame != Time.frameCount)
            {
                _tickFrame = Time.frameCount;
                OnWillRenderCanvases();
            }
            BeforeCameraRender(cam);
        }

        internal void CameraPreRender(Camera cam)
        {
            if (_followsHooked) CarryFollowsAfterCull(cam);
        }

        internal void CameraPostRender(Camera cam)
        {
            if (_renderHooked) AfterCameraRender(cam);
            if (_followsHooked) DropFollowsAfterCull(cam);
        }
    }

    /// <summary>Puts a <see cref="CameraHook"/> on each new camera, every frame.</summary>
    internal sealed class CameraHooker : MonoBehaviour
    {
        internal Host Host;

        private void LateUpdate() => Host.HookCameras();
    }

    /// <summary>The render callbacks of the camera it is on, handed to the host.</summary>
    internal sealed class CameraHook : MonoBehaviour
    {
        internal Host Host;
        internal Camera Camera;

        private void OnPreCull() => Host.CameraPreCull(Camera);

        private void OnPreRender() => Host.CameraPreRender(Camera);

        private void OnPostRender() => Host.CameraPostRender(Camera);
    }
}
