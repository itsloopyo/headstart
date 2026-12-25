// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Globalization;
using System.Reflection;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// uGUI, which Unity 4 does not have: a crosshair that is a RectTransform under a canvas. The
    /// legacy host's Seams/Canvases.cs says no transform is one.
    /// </summary>
    internal static class Canvases
    {
        public static bool OnCanvas(Transform t) => t is RectTransform;

        /// <summary>A RectTransform under a canvas, which an element moved on the canvas carries with it.</summary>
        public static bool UnderCanvas(GameObject g) => g.transform is RectTransform && g.GetComponentInParent<Canvas>() != null;

        public static Vector2 Anchored(Transform t) => ((RectTransform)t).anchoredPosition;

        public static void SetAnchored(Transform t, Vector2 v) => ((RectTransform)t).anchoredPosition = v;

        /// <summary>The topmost canvas over <paramref name="t"/>, whose render mode and scale factor a nested one takes; null under none.</summary>
        public static Canvas RootCanvas(Transform t)
        {
            Canvas root = null;
            for (Transform up = t; up != null; up = up.parent)
            {
                Canvas c = up.GetComponent<Canvas>();
                if (c != null) root = c;
            }
            return root;
        }

        /// <summary>As the overload below, under the root canvas over <paramref name="t"/>, a RectTransform.</summary>
        public static string ParentOffset(Transform t, Camera cam, Vector2 ndc, out float x, out float y)
        {
            x = 0f;
            y = 0f;
            Canvas root = RootCanvas(t);
            return root == null ? "is a RectTransform under no canvas" : ParentOffset((RectTransform)t, root, cam, ndc, out x, out y);
        }

        /// <summary>
        /// The move in <paramref name="rect"/>'s parent's units (anchoredPosition's) that carries it
        /// from where the game draws it to <paramref name="ndc"/>, a point in <paramref name="cam"/>'s
        /// view: across the camera's share of the root canvas (ScreenOffset.CameraShare), then from
        /// the canvas's lossy scale into the parent's. Null when it moves, else why it cannot.
        /// </summary>
        public static string ParentOffset(RectTransform rect, Canvas root, Camera cam, Vector2 ndc, out float x, out float y)
        {
            x = 0f;
            y = 0f;
            if (root.renderMode == RenderMode.WorldSpace) return "is on a world-space canvas, which has no place on the screen to move it to";
            Rect area = ((RectTransform)root.transform).rect;
            RenderTexture texture = cam.targetTexture;
            float textureW = 0f, textureH = 0f;
            if (texture != null)
            {
                textureW = CameraPixels.TextureWidth(texture);
                textureH = CameraPixels.TextureHeight(texture);
            }
            if (!ScreenOffset.CameraShare(CameraPixels.Width(cam), CameraPixels.Height(cam), textureW, textureH,
                    root.renderMode == RenderMode.ScreenSpaceCamera && root.worldCamera == cam, area.width, area.height, root.scaleFactor, out float shareX, out float shareY))
                return "has a canvas or camera texture with no pixels";
            Vector3 canvasScale = root.transform.lossyScale;
            Vector3 parentScale = rect.parent == null ? canvasScale : rect.parent.lossyScale;
            if (!ScreenOffset.OnCanvas(ndc.x * shareX, ndc.y * shareY, area.width, area.height, canvasScale.x, canvasScale.y, parentScale.x,
                    parentScale.y, out x, out y))
                return "has a parent scaled to nothing";
            return null;
        }
    }

    /// <summary>
    /// Camera.pixelWidth and pixelHeight and a RenderTexture's size, read off the game's own
    /// UnityEngine: the stubs the host builds against have none of them.
    /// </summary>
    internal static class CameraPixels
    {
        private static Func<Camera, int> _width, _height;
        private static Func<RenderTexture, int> _textureWidth, _textureHeight;

        public static int Width(Camera c) => (_width ?? (_width = Getter<Camera>("pixelWidth")))(c);

        public static int Height(Camera c) => (_height ?? (_height = Getter<Camera>("pixelHeight")))(c);

        public static int TextureWidth(RenderTexture t) => (_textureWidth ?? (_textureWidth = Getter<RenderTexture>("width")))(t);

        public static int TextureHeight(RenderTexture t) => (_textureHeight ?? (_textureHeight = Getter<RenderTexture>("height")))(t);

        private static Func<T, int> Getter<T>(string name)
        {
            MethodInfo get = typeof(T).GetProperty(name, BindingFlags.Public | BindingFlags.Instance, null, typeof(int), Type.EmptyTypes, null)?.GetGetMethod();
            if (get == null) throw new MissingMemberException("UnityEngine." + typeof(T).Name + " has no " + name + " in this Unity build");
            return (Func<T, int>)Delegate.CreateDelegate(typeof(Func<T, int>), get);
        }
    }

    /// <summary>
    /// A uGUI element moved by the aim's point in normalized device coordinates, across the
    /// camera's share of its root canvas (a nested canvas's rect is only a part of the screen), into
    /// the units of the element's parent. On a world-space canvas it moves within its parent's
    /// plane, from the point the camera that draws the canvas shows at the view's centre (where
    /// the game lays it out) to the point it shows at the aim. That camera is the player's own, or
    /// one the head pose does not move that draws over the same part of the screen (a HUD
    /// camera), whose picture is taken to be shown over the player's picture edge to edge. Put
    /// back where the game had it whenever it is not moved, and after each frame is drawn
    /// (Aim.AfterFrame) unless the profile holds it between frames ([reticle] keep_between_frames).
    /// </summary>
    internal sealed class CanvasElement
    {
        private readonly Func<GameObject> _resolve;
        private readonly CameraRig _rig;
        private readonly Action<string> _log;
        private GameObject _target;
        private RectTransform _rect;
        private Canvas _root;
        private Camera _drawnBy;
        private int _camerasAtPick = -1;
        private int _pickedAt;
        private bool _drawerPosed;
        private const int RepickFrames = 30;
        private readonly ElementOffset _offset = new ElementOffset();
        private PlacementLog _placement = new PlacementLog();
        private bool _saidMovedBetween, _saidMovedAtDraw;
        private readonly float[] _viewProjection = new float[16];
        private readonly float[] _planePoint = new float[3];
        private readonly float[] _planeNormal = new float[3];
        private readonly float[] _hit = new float[3];

        public CanvasElement(Func<GameObject> resolve, CameraRig rig, Action<string> log)
        {
            _resolve = resolve;
            _rig = rig;
            _log = log;
        }

        public void ApplyNdcOffset(Vector2 ndc, Camera cam)
        {
            GameObject target = _resolve();
            if (target != _target)
            {
                Restore();
                _target = target;
                _rect = target == null ? null : target.transform as RectTransform;
                _root = _rect == null ? null : Canvases.RootCanvas(_rect);
                _drawnBy = null;
                _camerasAtPick = -1;
                _placement = new PlacementLog();
                _saidMovedBetween = false;
                _saidMovedAtDraw = false;
                if (target != null && _rect == null) _log("reticle: " + target.name + " is not on a RectTransform");
                else if (_rect != null && _root == null) _log("reticle: " + target.name + " is under no Canvas");
            }
            if (_rect == null || _root == null) return;
            float x, y;
            string not = _root.renderMode == RenderMode.WorldSpace ? WorldOffset(cam, ndc, out x, out y) : Canvases.ParentOffset(_rect, _root, cam, ndc, out x, out y);
            if (not != null)
            {
                _log("reticle: " + _target.name + " " + not + ", so the game's position stands");
                Restore();
                return;
            }
            Vector2 live = _rect.anchoredPosition;
            if (!_saidMovedBetween && _offset.MovedSince(live.x, live.y))
            {
                _saidMovedBetween = true;
                Log.Line(string.Format(CultureInfo.InvariantCulture,
                    "reticle: {0} was moved to {1:0.0} {2:0.0} after the aim put it at {3:0.0} {4:0.0}; the aim takes that as the game's own place",
                    _target.name, live.x, live.y, _offset.WrittenX, _offset.WrittenY));
            }
            _offset.Offset(live.x, live.y, x, y, out float toX, out float toY);
            _rect.anchoredPosition = new Vector2(toX, toY);
            Vector2 written = _rect.anchoredPosition;
            _offset.Written(written.x, written.y);
            if (_placement.ShouldLog(_offset.MovedX, _offset.MovedY, Engine.UnscaledTime))
                Log.Line(string.Format(CultureInfo.InvariantCulture,
                    "reticle: {0} put {1:0.0} {2:0.0} from the game's place, at {3:0.0} {4:0.0}, on canvas {5} ({6}, scale {7:0.###})",
                    _target.name, _offset.MovedX, _offset.MovedY, written.x, written.y, _root.name, _root.renderMode, _root.scaleFactor));
        }

        /// <summary>
        /// Once the frame is drawn: says once if the element stands somewhere other than where the
        /// aim last put it, then takes the offset off (Restore) when <paramref name="putBack"/>.
        /// </summary>
        public void AfterFrame(bool putBack)
        {
            if (_rect != null && !_saidMovedAtDraw)
            {
                Vector2 live = _rect.anchoredPosition;
                if (_offset.MovedSince(live.x, live.y))
                {
                    _saidMovedAtDraw = true;
                    Log.Line(string.Format(CultureInfo.InvariantCulture,
                        "reticle: {0} stood at {1:0.0} {2:0.0} at the end of the frame, after the draw, not at {3:0.0} {4:0.0} where the aim last put it",
                        _target.name, live.x, live.y, _offset.WrittenX, _offset.WrittenY));
                }
            }
            if (putBack) Restore();
        }

        // The move in the parent's units from where the drawing camera shows the view's centre on
        // the element's plane to where it shows the aim. Null when it moves, else why it cannot.
        private string WorldOffset(Camera cam, Vector2 ndc, out float x, out float y)
        {
            x = 0f;
            y = 0f;
            Transform plane = _rect.parent;
            if (plane == null) return "is a world-space canvas itself, with no parent to move it in";
            Camera drawer = DrawingCamera(cam);
            if (drawer == null) return "is on a world-space canvas that no camera drawing over the player's view shows";
            Matrix4x4 laidOut, drawn;
            if (drawer == cam)
            {
                Matrix4x4 projection = _rig.DrawnProjection(cam);
                if (_root.transform.IsChildOf(cam.transform) && _rig.PosesTransform(cam))
                {
                    // The canvas is carried with the camera's transform when the render moves it,
                    // so it is drawn where the unmoved camera sees it now.
                    Transform t = cam.transform;
                    laidOut = projection * (Matrix4x4.Scale(new Vector3(1, 1, -1)) * Matrix4x4.TRS(t.position, t.rotation, Vector3.one).inverse);
                    drawn = laidOut;
                }
                else
                {
                    _rig.Clean(out Vector3 eye, out Quaternion rotation);
                    laidOut = projection * (Matrix4x4.Scale(new Vector3(1, 1, -1)) * Matrix4x4.TRS(eye, rotation, Vector3.one).inverse);
                    drawn = projection * _rig.TrackedView();
                }
            }
            else
            {
                if (_drawerPosed) return "is on a world-space canvas drawn by camera " + drawer.name + ", which the head pose moves as well";
                laidOut = drawer.projectionMatrix * drawer.worldToCameraMatrix;
                drawn = laidOut;
            }
            Vector3 point = _rect.position;
            Vector3 normal = plane.forward;
            _planePoint[0] = point.x;
            _planePoint[1] = point.y;
            _planePoint[2] = point.z;
            _planeNormal[0] = normal.x;
            _planeNormal[1] = normal.y;
            _planeNormal[2] = normal.z;
            if (!PointOnPlane(laidOut, 0f, 0f, out Vector3 from) || !PointOnPlane(drawn, ndc.x, ndc.y, out Vector3 to))
                return "is on a world-space canvas seen edge on or behind camera " + drawer.name;
            Vector3 a = plane.InverseTransformPoint(from);
            Vector3 b = plane.InverseTransformPoint(to);
            x = b.x - a.x;
            y = b.y - a.y;
            return null;
        }

        private bool PointOnPlane(Matrix4x4 m, float ndcX, float ndcY, out Vector3 point)
        {
            _viewProjection[0] = m.m00; _viewProjection[1] = m.m01; _viewProjection[2] = m.m02; _viewProjection[3] = m.m03;
            _viewProjection[4] = m.m10; _viewProjection[5] = m.m11; _viewProjection[6] = m.m12; _viewProjection[7] = m.m13;
            _viewProjection[8] = m.m20; _viewProjection[9] = m.m21; _viewProjection[10] = m.m22; _viewProjection[11] = m.m23;
            _viewProjection[12] = m.m30; _viewProjection[13] = m.m31; _viewProjection[14] = m.m32; _viewProjection[15] = m.m33;
            bool on = WorldCanvas.PointAt(_viewProjection, ndcX, ndcY, _planePoint, _planeNormal, _hit);
            point = new Vector3(_hit[0], _hit[1], _hit[2]);
            return on;
        }

        // The camera that draws the canvas over the player's view: of the enabled ones whose culling
        // mask holds its layer, that cover the same part of the screen as the player's camera and
        // have the element in view, the one drawn last (highest depth), on top. Looked for again
        // when the number of enabled cameras changes, the one found is destroyed, disabled or stops
        // drawing the layer, and every RepickFrames frames while none is found.
        private Camera DrawingCamera(Camera cam)
        {
            int bit = 1 << _root.gameObject.layer;
            int count = Camera.allCamerasCount;
            bool keep = ReferenceEquals(_drawnBy, null)
                ? count == _camerasAtPick && Time.frameCount - _pickedAt < RepickFrames
                : count == _camerasAtPick && _drawnBy != null && _drawnBy.isActiveAndEnabled && (_drawnBy.cullingMask & bit) != 0;
            if (keep) return ReferenceEquals(_drawnBy, null) ? null : _drawnBy;
            // Where the game has it: the aim may have it out of every camera's view.
            Restore();
            _camerasAtPick = count;
            _pickedAt = Time.frameCount;
            Camera was = _drawnBy;
            _drawnBy = null;
            Vector3 at = _rect.position;
            Rect view = cam.rect;
            foreach (Camera c in Camera.allCameras)
            {
                Rect r = c.rect;
                if ((c.cullingMask & bit) == 0 || r.x != view.x || r.y != view.y || r.width != view.width || r.height != view.height) continue;
                Vector3 v = c.WorldToViewportPoint(at);
                if (v.z < c.nearClipPlane || v.z > c.farClipPlane || v.x < 0f || v.x > 1f || v.y < 0f || v.y > 1f) continue;
                if (ReferenceEquals(_drawnBy, null) || c.depth > _drawnBy.depth) _drawnBy = c;
            }
            if (ReferenceEquals(_drawnBy, null)) return null;
            // Read once here: Tracks collects the rig's posed cameras for the frame, which the
            // rig otherwise does at the tick or the render.
            _drawerPosed = _drawnBy != cam && _rig.Tracks(_drawnBy);
            if (!ReferenceEquals(_drawnBy, was))
                _log("reticle: " + _target.name + " is on world-space canvas " + _root.name + ", drawn by camera " + _drawnBy.name + ", so it moves on that canvas through that camera's view");
            return _drawnBy;
        }

        public void Restore()
        {
            if (!_offset.On) return;
            if (_rect == null)
            {
                _offset.Drop();
                return;
            }
            Vector2 live = _rect.anchoredPosition;
            if (_offset.TakeOff(live.x, live.y, out float x, out float y)) _rect.anchoredPosition = new Vector2(x, y);
        }
    }
}
