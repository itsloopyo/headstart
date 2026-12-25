// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The canvases of cameras that a game has draw its HUD into the picture of the player's camera, as a custom pass of
    /// HDRP's can. Raised, Unity itself draws them over the screen, and the eyes' pictures are without them.
    /// </summary>
    internal sealed class HudCanvases
    {
        private readonly LoadedCanvases _loaded = new LoadedCanvases();
        private readonly List<Canvas> _raised = new List<Canvas>();

        public void Raise(List<Camera> cameras)
        {
            if (cameras.Count == 0) return;
            foreach (Canvas c in _loaded.Now())
            {
                if (c == null || c.renderMode != RenderMode.ScreenSpaceCamera || !cameras.Contains(c.worldCamera)) continue;
                c.renderMode = RenderMode.ScreenSpaceOverlay;
                _raised.Add(c);
            }
        }

        public void GiveBack()
        {
            foreach (Canvas c in _raised)
            {
                if (c != null) c.renderMode = RenderMode.ScreenSpaceCamera;
            }
            _raised.Clear();
        }
    }
}
