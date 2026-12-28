// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    // The player stands inside the game with a VR headset on: the pose is an eye's place in the world, and the
    // lens that eye's of the headset.
    public sealed partial class CameraRig
    {
        // Not in the stubs the host builds against; there since Unity 2017.1. Before it nothing else than the projection culls.
        private static readonly PropertyInfo Culling = typeof(Camera).GetProperty("cullingMatrix");
        private static readonly Func<Camera, Matrix4x4> GetCulling = Culling == null ? null
            : (Func<Camera, Matrix4x4>)Delegate.CreateDelegate(typeof(Func<Camera, Matrix4x4>), Culling.GetGetMethod());
        private static readonly Action<Camera, Matrix4x4> SetCulling = Culling == null ? null
            : (Action<Camera, Matrix4x4>)Delegate.CreateDelegate(typeof(Action<Camera, Matrix4x4>), Culling.GetSetMethod());
        private static readonly Action<Camera> ResetCulling = Culling == null ? null
            : (Action<Camera>)Delegate.CreateDelegate(typeof(Action<Camera>), typeof(Camera).GetMethod("ResetCullingMatrix"));

        private struct OwnLens
        {
            public Camera Camera;
            public float Field;
            public Rect Part;
            public Matrix4x4 Projection, NonJittered, Culling;
            // Set by the game, where the others follow from the camera's field of view and place.
            public bool Projects, Culls;
        }

        private static readonly Rect Whole = new Rect(0f, 0f, 1f, 1f);
        private readonly List<OwnLens> _ownLenses = new List<OwnLens>();
        // Cameras the game draws inside an eye's picture that are to see through its lens.
        private readonly List<Camera> _within = new List<Camera>();
        private Func<float, float, Matrix4x4> _eyeLens;
        private float _eyeField;
        private Vector3 _eyeAt, _headAt;
        private Quaternion _eyeTurn, _headTurn;

        /// <summary>
        /// Set by the host each frame: the scene is drawn for each of the player's eyes once the frame is done, and
        /// neither the head pose nor GameFov is put on the cameras before that.
        /// </summary>
        public bool Inside
        {
            get => _inside;
            set
            {
                if (_inside && !value) ReleaseSight();
                _inside = value;
            }
        }

        private bool _inside;

        /// <summary>Inside, the way that is up in the player's own room, or null where that is the game camera's own up.</summary>
        public Vector3? InsideUp = Vector3.up;

        /// <summary>The game is turning the camera itself (<c>[vr] carried</c>), so the aim has no room of its own in the view.</summary>
        public bool InsideCarried;

        /// <summary>Inside, the game's units to a metre.</summary>
        public float InsideScale = 1f;
        /// <summary>Inside, how far a corner of an eye's picture is from the eye, per metre of near clip.</summary>
        public float InsideCorner;
        /// <summary>Inside, how far the eyes are from the middle of the head, in metres.</summary>
        public const float EyeAside = 0.036f;

        /// <summary>From where in the world something is seen, and through which lens.</summary>
        public struct Sight
        {
            public Vector3 At;
            public Quaternion Turn;
            /// <summary>What is seen between two clip distances, and the vertical field of view that holds all of it.</summary>
            public Func<float, float, Matrix4x4> Lens;
            public float Field;
        }

        /// <summary>
        /// Set by the host. Inside, before the eyes are drawn: how the player sees the HUD's panel, whose edges are
        /// those of the picture then (true), or all that both eyes see (false).
        /// </summary>
        public Func<bool, Sight> SeenInside;

        private readonly List<Camera> _scoped = new List<Camera>();

        /// <summary>What takes a point of the world to where the HUD has to have it for the player to see it there.</summary>
        public Matrix4x4 OnHud(Camera cam)
        {
            if (!Inside) return DrawnProjection(cam) * TrackedView();
            Sight s = SeenInside(true);
            return s.Lens(cam.nearClipPlane, cam.farClipPlane) * ViewOf(s);
        }

        private readonly float[] _row1 = new float[4], _row3 = new float[4], _from3 = new float[3], _to3 = new float[3], _up3 = new float[3];

        /// <summary>UnderGlass.RimOnHud for the glass over what is `away` along the aim.</summary>
        public float GlassRimOnHud(float away)
        {
            // This reads the game's camera anew, for Clean as well.
            Sight s = SeenInside(true);
            Clean(out Vector3 from, out Quaternion rotation);
            Matrix4x4 m = s.Lens(1f, 2f) * ViewOf(s);
            _row1[0] = m.m10; _row1[1] = m.m11; _row1[2] = m.m12; _row1[3] = m.m13;
            _row3[0] = m.m30; _row3[1] = m.m31; _row3[2] = m.m32; _row3[3] = m.m33;
            Fill(_from3, s.At);
            Fill(_to3, (from + rotation * Vector3.forward * away - s.At).normalized);
            Fill(_up3, rotation * Vector3.up);
            return UnderGlass.RimOnHud(_row1, _row3, _from3, _to3, _up3);
        }

        private static void Fill(float[] to, Vector3 v)
        {
            to[0] = v.x;
            to[1] = v.y;
            to[2] = v.z;
        }

        private static Matrix4x4 ViewOf(Sight s) => Matrix4x4.Scale(new Vector3(1f, 1f, -1f)) * Matrix4x4.TRS(s.At, s.Turn, Vector3.one).inverse;

        // hold = "frame", inside: what the game projects through the camera between the frame's end and the next goes on
        // the HUD, and what it picks under the cursor is what the player sees behind that. No camera draws with it.
        private void HoldSight()
        {
            ReleaseSight();
            Sight s = SeenInside(true);
            _camera.worldToCameraMatrix = ViewOf(s);
            PutLens(_camera, s.Lens(_camera.nearClipPlane, _camera.farClipPlane));
            _held.Add(_camera);
            _fovHeld.Add(_camera);
            if (_heldViews.Lifted) _heldAgain.Add(_camera);
        }

        private void ReleaseSight()
        {
            ReleaseHeld();
            ReleaseFovHolds();
        }

        private void PutHeadOn(Sight s, OnTransform onTransform)
        {
            _scoped.Clear();
            _scoped.Add(_camera);
            BeginEyes(_scoped);
            See(s, s.At, s.Turn);
            Apply(_camera, onTransform, atTick: false);
            if (!_camera.orthographic) PutLensOfEyeOn(_camera);
        }

        private void TakeHeadOff(bool holds)
        {
            EndEyes();
            // The game's own camera code may not have run yet in this frame.
            CameraMoved();
            if (holds && !MemberPath.IsNull(_camera)) HoldSight();
        }

        /// <summary>An eye is being drawn, or a [[scope]] has the camera where the head is.</summary>
        public bool DrawsEye => _eyeLens != null;

        /// <summary>How far the furthest corner of a lens' picture is, per metre of near clip.</summary>
        public static float CornerOf(Matrix4x4 lens) => LeanStandoff.CornerPerNear((1f + Mathf.Abs(lens.m02)) / lens.m00, (1f + Mathf.Abs(lens.m12)) / lens.m11);

        /// <summary>The scene's cameras are on again for the eyes, and the rig's goes back to the game's own view and lens.</summary>
        public void AsTheGameHasThem()
        {
            ReleaseSight();
            SceneIsOn();
        }

        /// <summary>Which cameras are posed with the rig's was read while the scene's were off, and is read again.</summary>
        public void SceneIsOn() => _mirrorsFrame = -1;

        /// <summary>Before the first eye, with the cameras as the game has them.</summary>
        public void BeginEyes(List<Camera> cameras)
        {
            AsTheGameHasThem();
            _ownLenses.Clear();
            foreach (Camera c in cameras)
            {
                var own = new OwnLens { Camera = c, Field = c.fieldOfView, Part = c.rect, Projection = c.projectionMatrix };
                if (GetNonJittered != null) own.NonJittered = GetNonJittered(c);
                if (GetCulling != null) own.Culling = GetCulling(c);
                c.ResetProjectionMatrix();
                own.Projects = c.projectionMatrix != own.Projection;
                if (ResetCulling != null)
                {
                    if (own.Projects) c.projectionMatrix = own.Projection;
                    ResetCulling(c);
                    own.Culls = GetCulling(c) != own.Culling;
                }
                _ownLenses.Add(own);
            }
            // Black bars are for the shape of a monitor.
            Rect bars = _camera.rect;
            foreach (Camera c in cameras)
            {
                if (c.targetTexture == null && Same(c.rect, bars)) c.rect = Whole;
            }
        }

        /// <summary>
        /// Puts the rig's camera at an eye, until EndEye. What the head carries goes with the middle of the head, so
        /// that each eye sees it from its own side.
        /// </summary>
        public void LookFrom(Sight eye, Vector3 head, Quaternion turn)
        {
            See(eye, head, turn);
            PutEyeOn(_camera);
        }

        private void See(Sight s, Vector3 head, Quaternion turn)
        {
            _headAt = head;
            _headTurn = turn;
            _eyeAt = s.At;
            _eyeTurn = s.Turn;
            _eyeLens = s.Lens;
            _eyeField = s.Field;
            _deltaFrame = -1;
            _active = true;
        }

        /// <summary>What the eye that is being drawn sees between two clip distances.</summary>
        public Matrix4x4 LensOfEye(float near, float far) => _eyeLens(near, far);

        /// <summary>
        /// For a camera the game has just placed by the rig's camera, whose picture is laid over the eye's: it sees
        /// through the eye's lens until EndEye.
        /// </summary>
        public void SeeThroughEye(Camera cam)
        {
            if (!_within.Contains(cam)) _within.Add(cam);
            PutLensOfEyeOn(cam);
        }

        /// <summary>
        /// The camera hangs under the rig's, as one that draws the sky behind its picture does: it is taken to the eye
        /// with it, but is left with a lens of its own.
        /// </summary>
        public bool Carries(Camera cam) => !cam.orthographic && !Tracks(cam) && cam.transform.IsChildOf(_camera.transform);

        /// <summary>GlassCameras.Draws, for a camera of the game's.</summary>
        public bool InGlass(Camera cam) => GlassCameras.Draws(cam.orthographic, _weapons.Contains(cam), Tracks(cam) || Carries(cam), cam == _camera, cam.depth, _camera.depth);

        /// <summary>
        /// The rig's camera sees through a lens that is centred where it looks and holds all the eye sees, for what the
        /// game lays across its whole picture. Until EyeLens.
        /// </summary>
        public void CentreLens()
        {
            PutLens(_camera, Matrix4x4.Perspective(_eyeField, _camera.aspect, _camera.nearClipPlane, _camera.farClipPlane));
        }

        public void EyeLens() => PutLensOfEyeOn(_camera);

        /// <summary>Before BeginEyes: the game's own vertical field of view, in degrees, without what the sights zoom.</summary>
        public double UnzoomedField => FirstPersonView && FirstPerson.Section.Fov > 0 ? FirstPerson.Section.Fov
            : EyeDetail.GameField(_camera.fieldOfView, SettingFovBase, Fov == null ? 0 : Fov.LastBase, FovAiming);

        public void EndEye()
        {
            _keepsView = false;
            foreach (Camera c in AppliedCameras()) Undo(c);
            foreach (Camera c in _within)
            {
                if (!MemberPath.IsNull(c)) ResetProjection(c);
            }
            _within.Clear();
            _eyeLens = null;
            _deltaFrame = -1;
            _active = false;
        }

        /// <summary>After the last eye, with the cameras drawing to where the game has them draw again.</summary>
        public void EndEyes()
        {
            if (DrawsEye) EndEye();
            foreach (OwnLens own in _ownLenses)
            {
                Camera c = own.Camera;
                if (MemberPath.IsNull(c)) continue;
                c.rect = own.Part;
                c.fieldOfView = own.Field;
                c.ResetProjectionMatrix();
                if (own.Projects) c.projectionMatrix = own.Projection;
                if (SetNonJittered != null && GetNonJittered(c) != own.NonJittered) SetNonJittered(c, own.NonJittered);
                ResetCulling?.Invoke(c);
                if (own.Culls) SetCulling(c, own.Culling);
            }
            _ownLenses.Clear();
        }

        private static bool Same(Rect a, Rect b) => a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;

        // What the camera culls by follows its place and its lens. Given to it, even as the same matrix, Unity leaves
        // out the shadows of what the eye itself does not see: a forest lost the shade of every tree beside
        // and behind the player.
        private void PutEyeOn(Camera cam)
        {
            Apply(cam);
            if (cam.orthographic) return;
            PutLensOfEyeOn(cam);
            ResetCulling?.Invoke(cam);
        }

        private void PutLensOfEyeOn(Camera cam)
        {
            cam.fieldOfView = _eyeField;
            PutLens(cam, _eyeLens(cam.nearClipPlane, cam.farClipPlane));
        }

        private static void PutLens(Camera cam, Matrix4x4 lens)
        {
            cam.projectionMatrix = lens;
            // It follows the projection until something has set it by itself.
            if (SetNonJittered != null && GetNonJittered(cam) != lens) SetNonJittered(cam, lens);
        }

        // A camera is about to draw for an eye. Its own scripts have run, and post-processing's puts the
        // projection back to what the field of view says.
        internal void BeforeEyeDraws(Camera cam)
        {
            if (Tracks(cam)) PutEyeOn(cam);
            else if (_within.Contains(cam)) PutLensOfEyeOn(cam);
        }
    }
}
