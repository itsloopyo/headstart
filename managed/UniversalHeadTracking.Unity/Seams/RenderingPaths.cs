// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Cameras under HDRP that have a rendering path of their own, taken off it while Camera.Render draws them
    /// (StereoLayers.DrawsAside says why).
    /// </summary>
    internal sealed class RenderingPaths
    {
        private static readonly PropertyInfo Path = typeof(Camera).GetProperty("renderingPath");

        private readonly List<KeyValuePair<Camera, object>> _held = new List<KeyValuePair<Camera, object>>();

        public void DrawToTarget(Camera c)
        {
            object path = Path.GetValue(c, null);
            if (!StereoLayers.DrawsAside(Convert.ToInt32(path))) return;
            _held.Add(new KeyValuePair<Camera, object>(c, path));
            Path.SetValue(c, Enum.ToObject(Path.PropertyType, StereoLayers.PlayerSettings), null);
        }

        public void GiveBack()
        {
            foreach (KeyValuePair<Camera, object> p in _held)
            {
                if (p.Key != null) Path.SetValue(p.Key, p.Value, null);
            }
            _held.Clear();
        }
    }
}
