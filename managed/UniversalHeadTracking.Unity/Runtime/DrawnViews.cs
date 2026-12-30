// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// What each camera drew its last picture with, from the end of its render to the start of its next one, and
    /// that put on the camera again for the image effects that Unity runs on the picture after the pose is off.
    /// </summary>
    internal sealed class DrawnViews<TCamera, TView> where TCamera : class
    {
        /// <summary>An effect that is running, and how its camera was before it.</summary>
        public sealed class Shown
        {
            internal TCamera Camera;
            internal TView Before, Drew;
        }

        private readonly Dictionary<TCamera, TView> _drawn = new Dictionary<TCamera, TView>();
        private readonly Func<TCamera, TView> _read;
        private readonly Func<TCamera, TView> _readBefore;
        private readonly Action<TCamera, TView> _show;
        private readonly Action<TCamera, TView> _restore;
        private Shown _on;

        /// <param name="read">What a camera has just drawn with.</param>
        /// <param name="readBefore">What `restore` needs, off a camera the pose is off.</param>
        /// <param name="show">Puts what a camera drew with on it.</param>
        /// <param name="restore">Puts back what was read off it before that.</param>
        public DrawnViews(Func<TCamera, TView> read, Func<TCamera, TView> readBefore, Action<TCamera, TView> show, Action<TCamera, TView> restore)
        {
            _read = read;
            _readBefore = readBefore;
            _show = show;
            _restore = restore;
        }

        /// <summary>
        /// The camera starts to draw, so what it drew last is no longer what is on the picture. An effect Unity runs
        /// in the middle of a render ([ImageEffectOpaque]) finds the pose on the camera's view matrix, but a forward
        /// camera's transform stays clean for it.
        /// </summary>
        public void Starts(TCamera camera) => _drawn.Remove(camera);

        public void Ends(TCamera camera) => _drawn[camera] = _read(camera);

        /// <summary>The camera has its drawn view on for an effect.</summary>
        public bool On(TCamera camera) => _on != null && ReferenceEquals(_on.Camera, camera);

        /// <summary>For TakeOff; null where the effect is to see the camera as it is, as inside another one's.</summary>
        public Shown PutOn(TCamera camera)
        {
            if (_on != null || !_drawn.TryGetValue(camera, out TView drew)) return null;
            var shown = new Shown { Camera = camera, Before = _readBefore(camera), Drew = drew };
            PutBack(shown);
            return shown;
        }

        public void TakeOff(Shown shown)
        {
            _on = null;
            _restore(shown.Camera, shown.Before);
        }

        /// <summary>Takes it off for game code in the effect that wants the clean camera; null when none is on.</summary>
        public Shown Lift()
        {
            Shown on = _on;
            if (on != null) TakeOff(on);
            return on;
        }

        public void PutBack(Shown lifted)
        {
            _on = lifted;
            try
            {
                _show(lifted.Camera, lifted.Drew);
            }
            catch
            {
                TakeOff(lifted);
                throw;
            }
        }

        public void Forget(Predicate<TCamera> gone)
        {
            foreach (TCamera c in new List<TCamera>(_drawn.Keys))
            {
                if (gone(c)) _drawn.Remove(c);
            }
        }
    }
}
