// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// What each camera drew its last picture with, from the end of its render to the start of its next one, for
    /// the image effects that Unity runs on the picture after the pose is off the camera.
    /// </summary>
    internal sealed class DrawnViews<TCamera, TView> where TCamera : class
    {
        private readonly Dictionary<TCamera, TView> _drawn = new Dictionary<TCamera, TView>();
        private TCamera _on;

        /// <summary>The camera starts to draw: an effect that runs in the middle of it finds the pose on the camera.</summary>
        public void Starts(TCamera camera) => _drawn.Remove(camera);

        public void Ends(TCamera camera, TView view) => _drawn[camera] = view;

        /// <summary>The camera has its drawn view on for an effect.</summary>
        public bool On(TCamera camera) => _on != null && ReferenceEquals(_on, camera);

        /// <summary>False where the effect is to see the camera as it is, as inside another one's.</summary>
        public bool Enter(TCamera camera, out TView view)
        {
            if (_on != null)
            {
                view = default(TView);
                return false;
            }
            if (!_drawn.TryGetValue(camera, out view)) return false;
            _on = camera;
            return true;
        }

        public void Leave() => _on = null;

        public void Forget(Predicate<TCamera> gone)
        {
            foreach (TCamera c in new List<TCamera>(_drawn.Keys))
            {
                if (gone(c)) _drawn.Remove(c);
            }
        }
    }
}
