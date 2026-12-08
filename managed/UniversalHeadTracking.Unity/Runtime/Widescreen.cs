// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.Globalization;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [widescreen]: the bars a game draws itself to hold its picture to one aspect, turned off so
    /// the picture fills a wider screen. Unity's Camera.fieldOfView is vertical, so a camera that
    /// draws the whole screen is wider at the same height. A camera held to a part of the screen
    /// leaves the rest undrawn under the bars, so they stay on until the player's camera draws it all.
    /// </summary>
    public sealed class Widescreen
    {
        private readonly WidescreenSection _section;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly List<Behaviour> _off = new List<Behaviour>();
        private Camera _saidCamera;
        private int _saidScreenW, _saidScreenH, _saidCameraW, _saidCameraH;
        private bool _saidTexture;
        private bool _saidNoCamera;
        // The last decision, kept while the screen reads too small to judge.
        private bool _fills;
        private bool _on;

        /// <summary>The feature line's reason while the Widescreen setting is off.</summary>
        public const string OffInSettings = "Widescreen is off for this game, so the game's bars stay";

        /// <param name="on">The Widescreen setting at start.</param>
        public Widescreen(WidescreenSection section, TypeIndex types, IPathRoots roots, bool on)
        {
            _section = section;
            _types = types;
            _roots = roots;
            _on = on;
        }

        /// <summary>
        /// Every frame, with the Widescreen setting as last read: while it is on and the player's
        /// camera draws the whole screen, turns off each bar that reads on; otherwise turns back on
        /// those it turned off. Logs what the camera draws of the screen whenever that changes.
        /// </summary>
        public void Frame(Camera camera, bool on)
        {
            if (on != _on)
            {
                _on = on;
                Log.Feature("widescreen", on ? null : OffInSettings);
            }
            if (!on || !Fills(camera))
            {
                Restore();
                return;
            }
            foreach (MemberPath path in _section.Bars) TurnOff(path);
        }

        /// <summary>Turns back on every bar Frame turned off that is still there.</summary>
        public void Restore()
        {
            int on = 0;
            foreach (Behaviour b in _off)
            {
                if (MemberPath.IsNull(b)) continue;
                b.enabled = true;
                on++;
            }
            _off.Clear();
            if (on > 0) Log.Line("widescreen: " + on + " of the game's bars turned back on");
        }

        private void TurnOff(MemberPath path)
        {
            PathValue v = path.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_said.Add(path.ToString(), v.Detail)) Log.Line("widescreen: bars " + path + " unreadable: " + v.Detail);
                return;
            }
            if (!(v.Value is Behaviour bar))
            {
                if (_said.Add("not a Behaviour", path.ToString()))
                    Log.Line("widescreen: bars " + path + " reads a " + v.Value.GetType().FullName + ", not a Behaviour, so it is left as it is");
                return;
            }
            if (!bar.enabled) return;
            bar.enabled = false;
            if (_off.Contains(bar)) return;
            _off.Add(bar);
            Log.Line("widescreen: " + bar.GetType().FullName + " on " + bar.name + " turned off (bars " + path + "), so the picture fills the screen");
        }

        private bool Fills(Camera camera)
        {
            if (camera == null)
            {
                if (!_saidNoCamera)
                {
                    _saidNoCamera = true;
                    _saidCamera = null;
                    Log.Line("widescreen: the game's bars stay on until the player's camera is found and draws the whole screen");
                }
                return _fills = false;
            }
            _saidNoCamera = false;
            int screenW = Screen.width, screenH = Screen.height;
            if (screenW < 2 || screenH < 2) return _fills;
            // The part of the screen the viewport rect covers, clipped to the screen as Unity draws it.
            Rect rect = camera.rect;
            int cameraW = Mathf.RoundToInt((Mathf.Clamp01(rect.xMax) - Mathf.Clamp01(rect.xMin)) * screenW);
            int cameraH = Mathf.RoundToInt((Mathf.Clamp01(rect.yMax) - Mathf.Clamp01(rect.yMin)) * screenH);
            bool texture = camera.targetTexture != null;
            _fills = WholeScreen.Drawn(screenW, screenH, cameraW, cameraH, texture);
            if (camera == _saidCamera && screenW == _saidScreenW && screenH == _saidScreenH && cameraW == _saidCameraW && cameraH == _saidCameraH &&
                texture == _saidTexture)
                return _fills;
            _saidCamera = camera;
            _saidScreenW = screenW;
            _saidScreenH = screenH;
            _saidCameraW = cameraW;
            _saidCameraH = cameraH;
            _saidTexture = texture;
            CultureInfo c = CultureInfo.InvariantCulture;
            string angles = camera.orthographic
                ? ""
                : string.Format(c, ", at its own field of view {0:F1} degrees high and so {1:F1} wide", camera.fieldOfView,
                    DrawnFieldOfView.Horizontal(camera.fieldOfView, camera.aspect));
            string screen = string.Format(c, "widescreen: the screen is {0}x{1} ({2:F2}:1) and camera {3}", screenW, screenH, (double)screenW / screenH,
                camera.name);
            if (_fills)
                Log.Line(screen + " draws all of it" + angles + ", so the game's bars go");
            else
                Log.Line(screen + string.Format(c, " draws {0}x{1} ({2:F2}:1)", cameraW, cameraH, camera.aspect) + (texture ? " into a texture" : "") +
                    angles + ", so the game's bars stay on: they cover what the camera leaves undrawn");
            return _fills;
        }
    }
}
