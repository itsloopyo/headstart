// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The canvases that lie over the screen, which URP and HDRP draw into the scene's own picture
    /// since Unity 2021.2 (SupportedRenderingFeatures.rendersUIOverlay). Told not to, Unity draws them
    /// once the pipeline is done, as it always did, and 3D gets them by themselves.
    /// </summary>
    internal sealed class PipelineUi
    {
        private readonly PropertyInfo _active;
        // Null where the pipeline has never drawn them.
        private readonly PropertyInfo _draws;
        private bool _took;

        public PipelineUi()
        {
            Type features = typeof(Camera).Assembly.GetType("UnityEngine.Rendering.SupportedRenderingFeatures");
            _active = features?.GetProperty("active", BindingFlags.Public | BindingFlags.Static);
            _draws = features?.GetProperty("rendersUIOverlay");
        }

        /// <summary>Before each camera draws as well: URP takes them back every time it is asked to render.</summary>
        public void Take()
        {
            if (_draws == null) return;
            object active = _active.GetValue(null, null);
            if (!(bool)_draws.GetValue(active, null)) return;
            _draws.SetValue(active, false, null);
            _took = true;
        }

        public void GiveBack()
        {
            if (!_took) return;
            _took = false;
            _draws.SetValue(_active.GetValue(null, null), true, null);
        }
    }
}
