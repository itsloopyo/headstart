// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UnityEngine;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Image effects that a game has on its HUD's camera and that are over the whole picture there. While the eyes are drawn
    /// the HUD is on a layer of its own, so the scene's camera gets one of each too.
    /// </summary>
    internal sealed class SceneEffects
    {
        private readonly List<string> _names;
        private readonly TypeIndex _types;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly List<MonoBehaviour> _put = new List<MonoBehaviour>();
        private Camera _on;

        public SceneEffects(List<string> names, TypeIndex types)
        {
            _names = names;
            _types = types;
        }

        /// <summary>Every frame that the eyes are drawn: `scene` has them, and the camera before it no longer does.</summary>
        public void PutOn(Camera scene)
        {
            if (_names.Count == 0 || (_on != null && _on == scene)) return;
            TakeOff();
            if (scene == null) return;
            _on = scene;
            foreach (string name in _names)
            {
                Type type = _types.Find(name);
                string why = type == null ? "there is no such type"
                    : !typeof(MonoBehaviour).IsAssignableFrom(type) ? "it is not a MonoBehaviour"
                    : scene.GetComponent(type) != null ? "the camera has its own"
                    : null;
                if (why == null) _put.Add((MonoBehaviour)scene.gameObject.AddComponent(type));
                if (_said.Add(name, scene.name)) Log.Line("stereo: [stereo] scene_effects " + name + (why == null ? " put on camera " : " not put on camera ") + scene.name + (why == null ? "" : ": " + why));
            }
        }

        public void TakeOff()
        {
            foreach (MonoBehaviour c in _put)
            {
                if (c == null) continue;
                // It goes at the end of the frame, and the HUD's camera draws with its own before that.
                c.enabled = false;
                UnityEngine.Object.Destroy(c);
            }
            _put.Clear();
            _on = null;
        }
    }
}
