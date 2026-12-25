// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Subnautica's ping markers (beacons, the lifepod, signals), with the head pose on
    /// (subnautica-headtracking UI/PingCompensation.cs). The game places each ping on its canvas
    /// from the clean camera. Every marker is taken back to the direction it marks, put 30 m out
    /// along it and projected through the clean and the tracked view; it moves by the difference,
    /// so a marker off the middle moves as it should and no head pose moves nothing.
    /// Inside a VR headset the profile's on_hud scope has the game place them for the HUD's panel. It reads the field of
    /// view and no lens, so it takes the panel to be in the middle of what the head sees, and a head that leans has it to
    /// a side: the markers are taken from there to where they are on it, and the arrows at the edge stay.
    /// </summary>
    [Module("unity.subnautica.hud")]
    public sealed class SubnauticaHud : Module
    {
        private const float PingDistance = 30f;
        private const float CanvasLookSeconds = 1f;
        private const float OffScreenWidths = 10f;
        private const float AtEdge = 0.5f;

        private MemberPath _pingCanvasPath;
        private MemberPath _paddingPath;
        private RectTransform _pingCanvas;
        private float _padding;
        private float _nextLook;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.subnautica.hud", "name");
            _pingCanvasPath = MemberPath.Parse("find(uGUI_Pings).pingCanvas");
            _paddingPath = MemberPath.Parse("find(uGUI_Pings).padding");
        }

        public override void Dispose() => Canvas.willRenderCanvases -= OnWillRenderCanvases;

        public override void LateUpdate(bool applying, HeadPose head)
        {
            if (_pingCanvas != null || Time.unscaledTime < _nextLook) return;
            _nextLook = Time.unscaledTime + CanvasLookSeconds;
            PathValue v = _pingCanvasPath.Evaluate(Context.Roots, Context.Types);
            PathValue padding = _paddingPath.Evaluate(Context.Roots, Context.Types);
            if (!v.Ok || !padding.Ok) return;
            _pingCanvas = (RectTransform)v.Value;
            _padding = Convert.ToSingle(padding.Value);
            // Below Zero places its pings in this same event, from a ManagedUpdate that is there once uGUI_Pings is on.
            // Whoever joined the event last is called last.
            Canvas.willRenderCanvases -= OnWillRenderCanvases;
            Canvas.willRenderCanvases += OnWillRenderCanvases;
            Log.Line("subnautica: ping canvas " + _pingCanvas.name + " follows the head pose");
        }

        // Ping positions are written by the game each frame from the clean camera, before the UI
        // is drawn; the pose is on the camera only while it renders, so the rig's matrices are read.
        private void OnWillRenderCanvases()
        {
            CameraRig rig = Context.Rig;
            Camera cam = rig.Camera;
            if (_pingCanvas == null || cam == null || !(rig.Inside || rig.Active)) return;
            Rect rect = _pingCanvas.rect;
            float halfWidth = rect.width * 0.5f;
            float halfHeight = rect.height * 0.5f;
            if (halfWidth <= 0f || halfHeight <= 0f) return;
            if (rig.Inside)
            {
                PlaceOnPanel(rig.SeenInside(true), cam, halfWidth, halfHeight);
                return;
            }

            rig.Clean(out Vector3 eye, out Quaternion rotation);
            Matrix4x4 projection = cam.projectionMatrix;
            Matrix4x4 cleanView = Matrix4x4.Scale(new Vector3(1f, 1f, -1f)) * Matrix4x4.TRS(eye, rotation, Vector3.one).inverse;
            Matrix4x4 clean = projection * cleanView;
            // The pings are where the game's own view puts them; the tracked view is drawn at GameFov.
            Matrix4x4 tracked = rig.OnHud(cam);
            float tanV = Mathf.Tan(cam.fieldOfView * 0.5f * Mathf.Deg2Rad);
            float tanH = tanV * cam.aspect;

            for (int i = 0; i < _pingCanvas.childCount; i++)
            {
                RectTransform ping = _pingCanvas.GetChild(i) as RectTransform;
                if (ping == null || !ping.gameObject.activeInHierarchy) continue;
                Vector2 at = ping.anchoredPosition;
                float ndcX = (at.x - halfWidth) / halfWidth;
                float ndcY = (at.y - halfHeight) / halfHeight;
                Vector3 point = eye + (rotation * new Vector3(ndcX * tanH, ndcY * tanV, 1f)).normalized * PingDistance;
                var p = new Vector4(point.x, point.y, point.z, 1f);
                Vector4 t = tracked * p;
                if (t.w <= 0f)
                {
                    // Behind the turned head: off the screen.
                    ping.anchoredPosition = new Vector2(rect.width * OffScreenWidths, at.y);
                    continue;
                }
                Vector4 c = clean * p;
                ping.anchoredPosition = new Vector2(
                    at.x + (t.x / t.w - c.x / c.w) * halfWidth,
                    at.y + (t.y / t.w - c.y / c.w) * halfHeight);
            }
        }

        private void PlaceOnPanel(CameraRig.Sight sight, Camera cam, float halfWidth, float halfHeight)
        {
            Matrix4x4 lens = sight.Lens(cam.nearClipPlane, cam.farClipPlane);
            float tanV = Mathf.Tan(sight.Field * 0.5f * Mathf.Deg2Rad);
            float tanH = tanV * cam.aspect;
            float right = halfWidth - _padding;
            float top = halfHeight - _padding;
            for (int i = 0; i < _pingCanvas.childCount; i++)
            {
                RectTransform ping = _pingCanvas.GetChild(i) as RectTransform;
                if (ping == null || !ping.gameObject.activeInHierarchy) continue;
                float x = ping.anchoredPosition.x - halfWidth;
                float y = ping.anchoredPosition.y - halfHeight;
                if (Mathf.Abs(x) > right - AtEdge || Mathf.Abs(y) > top - AtEdge) continue;
                x = StereoLayers.FromCentred(x / halfWidth, tanH, lens.m00, lens.m02) * halfWidth;
                y = StereoLayers.FromCentred(y / halfHeight, tanV, lens.m11, lens.m12) * halfHeight;
                ping.anchoredPosition = new Vector2(halfWidth + Mathf.Clamp(x, -right, right), halfHeight + Mathf.Clamp(y, -top, top));
            }
        }
    }

    /// <summary>
    /// While the player dives or rides the Seaglide the eye rises 2.5 cm and moves 2.5 cm
    /// forward, eased in and out, so the turned head does not look into the player's own body
    /// (subnautica-headtracking Camera/CameraRotationApplicator.cs:172-178, SwimDetector.cs).
    /// The mod's comment there says down and forward; the view matrix it builds moves the eye up
    /// and forward, and that is what shipped and what this does.
    /// </summary>
    [Module("unity.subnautica.swim_offset")]
    public sealed class SubnauticaSwimOffset : Module
    {
        private const float OffsetM = 0.025f;
        private const float BlendRate = 5f;
        private const float BlendAtRest = 0.001f;
        // Player.MotorMode: Walk, Dive, Seaglide, Vehicle, Mech, Run.
        private const int Dive = 1;
        private const int Seaglide = 2;

        private MemberPath _motorMode;
        private float _blend;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.subnautica.swim_offset", "name");
            _motorMode = MemberPath.Parse("Player.main.motorMode");
        }

        public override void ShapePose(ref HeadPose head)
        {
            PathValue v = _motorMode.Evaluate(Context.Roots, Context.Types);
            int mode = v.Ok ? Convert.ToInt32(v.Value) : -1;
            float target = mode == Dive || mode == Seaglide ? 1f : 0f;
            _blend = Mathf.Lerp(_blend, target, 1f - Mathf.Exp(-BlendRate * Time.deltaTime));
            if (_blend < BlendAtRest) return;
            // [position] basis = "view": up and forward are the view's own.
            head.Y += OffsetM * _blend;
            head.Z += OffsetM * _blend;
        }
    }
}
