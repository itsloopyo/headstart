// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// One crosshair moved by a point in its player's view: ndc is where the clean aim lands in
    /// the tracked view (±1 at the edges of the player's own viewport), and the element moves by
    /// the share of the view that lies between there and the viewport's centre, where the game
    /// draws it. A uGUI element on a screen-space canvas moves its anchored position across the
    /// camera's share of its root canvas, in its parent's units (Canvases.ParentOffset); anything else (an NGUI widget) moves its transform
    /// through the camera NGUI draws its layer with. A value other than the one written last is
    /// taken as the game's own placement, so a game that nudges the element from where it now is
    /// while the offset is on carries the offset along. Aim.AfterFrame takes the offset off
    /// between frames for an element on a canvas and for a placed part.
    /// </summary>
    public sealed class ScreenElement
    {
        private readonly Func<int, Camera> _uiCamera;
        private readonly Action<string> _logOnce;
        private GameObject _target;
        private Transform _moved;
        private Vector3 _original;
        private Vector3 _written;
        private bool _offset;

        /// <param name="uiCamera">The camera a non-uGUI UI draws a layer with (NGUI's UICamera.FindCameraForLayer), or null when the game has none.</param>
        /// <param name="logOnce">Says a line once per distinct text.</param>
        public ScreenElement(Func<int, Camera> uiCamera, Action<string> logOnce)
        {
            _uiCamera = uiCamera;
            _logOnce = logOnce;
        }

        public void Apply(GameObject target, Camera view, Vector2 ndc)
        {
            if (target == null || view == null)
            {
                Restore();
                if (target == null) _target = null;
                return;
            }
            if (target != _target)
            {
                Restore();
                _target = target;
                _moved = target.transform;
                _offset = false;
            }
            // Where the game keeps it now: a value other than the one written last is the game's own move.
            Vector3 live = Read();
            if (!_offset || live != _written) _original = live;
            if (Canvases.OnCanvas(_moved))
            {
                MoveOnCanvas(target, view, ndc);
                return;
            }
            Rect viewport = view.rect;
            // The offset in screen pixels: the player's share of the screen times the NDC point.
            ScreenOffset.Pixels(viewport.width, viewport.height, Screen.width, Screen.height, ndc.x, ndc.y, out float px, out float py);
            MoveThroughUiCamera(target, px, py);
        }

        private void MoveOnCanvas(GameObject target, Camera view, Vector2 ndc)
        {
            string not = Canvases.ParentOffset(_moved, view, ndc, out float x, out float y);
            if (not != null)
            {
                _logOnce("reticle: " + target.name + " " + not + ", so it is left where the game draws it");
                Restore();
                return;
            }
            Write(_original + new Vector3(x, y, 0f));
        }

        private void MoveThroughUiCamera(GameObject target, float px, float py)
        {
            Camera ui = _uiCamera?.Invoke(_moved.gameObject.layer);
            if (ui == null)
            {
                _logOnce("reticle: no UI camera for " + target.name + " (layer " + _moved.gameObject.layer + "), so it is left where the game draws it");
                Restore();
                return;
            }
            // From the game's own place, through the UI camera, by the pixels.
            _moved.localPosition = _original;
            Vector3 screen = ui.WorldToScreenPoint(_moved.position);
            _moved.position = ui.ScreenToWorldPoint(new Vector3(screen.x + px, screen.y + py, screen.z));
            _written = _moved.localPosition;
            _offset = true;
        }

        /// <summary>Whether the element moved last is a uGUI one on a canvas.</summary>
        public bool OnCanvas => _moved != null && Canvases.OnCanvas(_moved);

        public void Restore()
        {
            if (!_offset) return;
            _offset = false;
            if (_moved == null) return;
            // Put back only what is still ours; a value the game wrote since stands.
            if (Read() == _written) Set(_original);
        }

        private Vector3 Read() => Canvases.OnCanvas(_moved) ? (Vector3)Canvases.Anchored(_moved) : _moved.localPosition;

        private void Set(Vector3 v)
        {
            if (Canvases.OnCanvas(_moved)) Canvases.SetAnchored(_moved, v);
            else _moved.localPosition = v;
        }

        private void Write(Vector3 v)
        {
            Set(v);
            _written = Read();
            _offset = true;
        }
    }
}
