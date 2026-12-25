// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using CameraUnlock.Core.Unity.Rendering;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Where the host's render callbacks and frame tick come from: Camera.onPreCull and
    /// onPostRender (or the render pipeline's), Camera.onPreRender, and Canvas.willRenderCanvases.
    /// Unity 4 has none of them; the legacy host's Seams/Host.Render.cs gets the same calls from
    /// a component on each camera.
    /// </summary>
    public sealed partial class Host
    {
        private PipelineLoop _rounds;

        private void HookRender()
        {
            Camera.CameraCallback preCullBefore = Camera.onPreCull;
            if (Pipelines.DrawsAfterItsEnd(CameraRig.RenderPipelineName(), PipelineLoop.Exists))
            {
                RenderPipelineHelper.RegisterCallbacks(BeforeCameraRender, _ => { });
                _rounds = PipelineLoop.Watch(AfterRound);
                return;
            }
            RenderPipelineHelper.RegisterCallbacks(BeforeCameraRender, AfterCameraRender);
            if (!RenderPipelineHelper.IsSRP) OrderPreCull(preCullBefore);
        }

        private void AfterRound(ICollection<Camera> cameras)
        {
            foreach (Camera c in cameras) AfterCameraRender(c);
        }

        private void UnhookRender()
        {
            _rounds?.Dispose();
            _rounds = null;
            RenderPipelineHelper.UnregisterCallbacks();
        }

        private void HookFrameTick() => Canvas.willRenderCanvases += OnWillRenderCanvases;

        private void UnhookFrameTick() => Canvas.willRenderCanvases -= OnWillRenderCanvases;

        private void HookFollowsAfterCull()
        {
            Camera.onPreRender += CarryFollowsAfterCull;
            Camera.onPostRender += DropFollowsAfterCull;
        }

        private void UnhookFollowsAfterCull()
        {
            Camera.onPreRender -= CarryFollowsAfterCull;
            Camera.onPostRender -= DropFollowsAfterCull;
        }

        // Camera.onPreCull runs its callbacks in the order they were added, so those a game adds
        // before the backend is injected run ahead of the pose and read the clean camera. With
        // [apply] pose_first the pose goes on ahead of them. The camera's own scripts' OnPreCull
        // runs before every Camera.onPreCull callback either way.
        private void OrderPreCull(Camera.CameraCallback before)
        {
            try
            {
                Delegate first = CallbackOrder.PutAddedFirst(before, Camera.onPreCull, out Delegate[] others);
                var names = new List<string>();
                foreach (Delegate d in others)
                {
                    if (d.Method.DeclaringType == null || d.Method.DeclaringType.Assembly != typeof(Host).Assembly) names.Add(CallbackOrder.Describe(d));
                }
                if (_profile.Apply.PoseFirst)
                {
                    Camera.onPreCull = (Camera.CameraCallback)first;
                    if (names.Count > 0) Log.Line("render: the pose goes on ahead of the game's Camera.onPreCull callbacks: " + string.Join(", ", names.ToArray()));
                }
                else if (names.Count > 0)
                {
                    Log.Line("render: the game's Camera.onPreCull callbacks run before the pose and read the clean camera: " + string.Join(", ", names.ToArray()));
                }
            }
            catch
            {
                RenderPipelineHelper.UnregisterCallbacks();
                throw;
            }
        }
    }
}
