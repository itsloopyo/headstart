// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Whether the head pose is held off this frame, and why. The engine's own gates (the
    /// cursor, a stopped clock, a menu scene) need no profile; a profile adds the game's state
    /// by path, with the kinds and "unreadable" rules of native/unreal's profile gates.
    /// </summary>
    public sealed class Gates
    {
        private const float CmPerM = 100f;

        private readonly Profile _profile;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly SaidOnce<string> _logged = new SaidOnce<string>();
        private readonly Func<string> _sceneName;
        // The last scene gate's reason, kept so a menu scene does not build it again each frame.
        private string _gatedScene;
        private string _gatedReason;

        /// <summary>Whether a VR headset has the player's head this frame: a gate marked flat_only stands aside then, and one marked cutscene holds.</summary>
        public bool InHeadset;

        public Gates(Profile profile, TypeIndex types, IPathRoots roots)
        {
            _profile = profile;
            _types = types;
            _roots = roots;
            _sceneName = Engine.SceneName();
            if (_sceneName == null && profile.Scenes.Count > 0)
                throw new InvalidOperationException("the profile holds the pose in scenes, and this Unity names its scene through neither SceneManager nor Application.loadedLevelName");
        }

        /// <summary>
        /// The reason the pose, or with <paramref name="firstPerson"/> first person, is held off, or null.
        /// The two take a gate marked cutscene differently (Check); <paramref name="marked"/> is set when
        /// one held, so the other's answer may differ.
        /// </summary>
        public string Blocked(Transform view, bool firstPerson, ref bool marked)
        {
            if (_profile.PausedGate && Time.timeScale <= 0f) return "game paused";
            if (_profile.CursorGate && Engine.CursorVisible && !Engine.CursorLocked && !AllTruthy(_profile.CursorUnless))
                return "cursor is up";
            string scene = GatedScene();
            if (scene != null)
            {
                if (scene != _gatedScene)
                {
                    _gatedScene = scene;
                    _gatedReason = "scene " + scene;
                }
                return _gatedReason;
            }
            foreach (Gate g in _profile.Gates)
            {
                if (g.PerPlayer) continue;
                string reason = Check(g, view, firstPerson, ref marked);
                if (reason != null) return reason;
            }
            return null;
        }

        // The scene now loaded, when its name holds one of the profile's scene patterns; else null.
        private string GatedScene()
        {
            if (_profile.Scenes.Count == 0) return null;
            string scene = _sceneName();
            foreach (string pattern in _profile.Scenes)
            {
                if (scene.IndexOf(pattern, StringComparison.OrdinalIgnoreCase) >= 0) return scene;
            }
            return null;
        }

        /// <summary>
        /// The reason one player's view is held off by the gates read on its [players] item, or null;
        /// the caller has set $item to that player's item. <paramref name="firstPerson"/> and
        /// <paramref name="marked"/> as for Blocked.
        /// </summary>
        public string BlockedOnItem(bool firstPerson, ref bool marked)
        {
            foreach (Gate g in _profile.Gates)
            {
                if (!g.PerPlayer) continue;
                string reason = Check(g, null, firstPerson, ref marked);
                if (reason != null) return reason;
            }
            return null;
        }

        /// <summary>Whether a gate's condition holds now: its reason would hold the pose off.</summary>
        public bool Holds(Gate g, Transform view)
        {
            bool marked = false;
            return Check(g, view, false, ref marked) != null;
        }

        private string Check(Gate g, Transform view, bool firstPerson, ref bool marked)
        {
            if (GateValue.StandsAside(g, InHeadset)) return null;
            if (g.Unless.Count > 0 && AllTruthy(g.Unless)) return null;
            foreach (MemberPath p in g.UnlessAny)
            {
                PathValue u = p.Evaluate(_roots, _types);
                if (u.Ok && Truthy(u.Value)) return null;
            }
            PathValue v = g.Path.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_logged.Add(g.Path.ToString(), v.Detail)) Log.Line("gate: " + g.Path + " unreadable: " + v.Detail);
                switch (g.Unreadable)
                {
                    case Unreadable.Pass: return null;
                    case Unreadable.PassIfMissing: return v.Status == PathStatus.Missing ? null : g.Reason;
                    default: return g.Reason;
                }
            }
            object value = v.Value;
            // No target or no camera to measure from is no value to judge, as an unreadable path.
            if (g.Kind == GateKind.ViewNear && (TransformOf(value) == null || view == null)) return g.Reason;
            string held = ValueHolds(g, value, view);
            // A value that reads can pass a cutscene gate's hold over; an unreadable one keeps its
            // rule above. The pose passes it over as GateValue.CutscenePasses has it; first person only for
            // a conversation, since a cutscene's camera is never swapped for the character's eyes.
            if (held == null || !g.Cutscene) return held;
            marked = true;
            if (firstPerson) return g.Conversation ? null : held;
            return GateValue.CutscenePasses(g, Settings.CutscenesTracked, InHeadset) ? null : held;
        }

        private static string ValueHolds(Gate g, object value, Transform view)
        {
            switch (g.Kind)
            {
                case GateKind.WhileTrue: return Truthy(value) ? g.Reason : null;
                case GateKind.WhileFalse: return Truthy(value) ? null : g.Reason;
                case GateKind.WhileEquals: return GateValue.IsAnyOf(g, value) ? g.Reason : null;
                case GateKind.UnlessEquals: return GateValue.IsAnyOf(g, value) ? null : g.Reason;
                case GateKind.WhileAbove: return Number(value) > g.Number ? g.Reason : null;
                case GateKind.WhileBelow: return Number(value) < g.Number ? g.Reason : null;
                case GateKind.Class: return GateValue.ClassHolds(g, value) ? g.Reason : null;
                case GateKind.ViewNear: return Near(g, view, TransformOf(value)) ? null : g.Reason;
            }
            return null;
        }

        private static bool Near(Gate g, Transform view, Transform target)
        {
            float metres = Vector3.Distance(view.position, target.position);
            float degrees = Vector3.Angle(view.forward, target.forward);
            return metres * CmPerM <= g.MaxCm && degrees <= g.MaxDeg;
        }

        internal bool AllTruthy(List<MemberPath> paths)
        {
            if (paths.Count == 0) return false;
            foreach (MemberPath p in paths)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (!v.Ok || !Truthy(v.Value)) return false;
            }
            return true;
        }

        public static bool Truthy(object value) => GateValue.Truthy(value);

        public static double Number(object value) => GateValue.Number(value);

        public static Transform TransformOf(object value)
        {
            switch (value)
            {
                case Transform t: return t;
                case Component c: return c.transform;
                case GameObject go: return go.transform;
            }
            return null;
        }
    }
}
