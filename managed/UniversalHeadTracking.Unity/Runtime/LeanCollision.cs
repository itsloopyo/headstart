// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using CameraUnlock.Core.Data;
using CameraUnlock.Core.Processing;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [collision] for one player's camera: the lean stops short of what is in its way, a sphere
    /// and a centre ray from the clean eye along the lean, so a lean never puts the eye, or a
    /// corner of the near plane, inside a wall.
    /// </summary>
    internal sealed class LeanCollision
    {
        private const float CutMetres = 1f;
        private const float CutGapSeconds = 0.25f;
        /// <summary>How often the layers and the player's own colliders are read again.</summary>
        private const float MaskRefreshSeconds = 1f;
        // The steepest approach the centre ray allows for, so it reaches past the lean far enough
        // to see the surface the eye is about to rest against (LeanTrace.cs:28).
        private const float MinApproachCosine = 0.25f;

        private readonly Profile _profile;
        private readonly CameraRig _rig;
        private Aim _aim;
        // Every named layer [collision] solid_to passes through; ~0 with no solid_to.
        private int _solidMask = ~0;
        private readonly LeanClamp _clamp = new LeanClamp();
        // [vr] eye_offset_m, up and ahead apart: a wall ahead must not take the eyes back down.
        private readonly LeanClamp _rise = new LeanClamp(), _ahead = new LeanClamp();
        // How much higher the player has their eyes set. It stops a little further off than a lean does, for the lean that is
        // swept from there not to start against the ceiling.
        private readonly LeanClamp _raise = new LeanClamp();
        private const float RaiseSkinMetres = 0.01f;
        private readonly RaycastHit[] _hits = new RaycastHit[16];
        private readonly Collider[] _near = new Collider[64];

        private Vector3 _lastEye;
        private float _maskReadAt = -10f;
        private int _mask;
        private Transform _skip;
        // Made once and handed to the clamp each frame; the standoff it traces with is this frame's.
        private readonly LeanQuery _trace;
        private float _radius;

        public LeanCollision(Profile profile, CameraRig rig, float releaseSmoothing)
        {
            _profile = profile;
            _rig = rig;
            _clamp.Settings = _rise.Settings = _ahead.Settings = _raise.Settings = new LeanClampSettings { Skin = (float)(profile.Collision.RadiusCm / 100.0), ReleaseSmoothing = releaseSmoothing };
            _trace = (start, dir, max) => Trace(new Vector3(start.X, start.Y, start.Z), new Vector3(dir.X, dir.Y, dir.Z), max, _radius);
        }

        /// <summary>
        /// Before the first Collide: player one's aim, which reads the layers and the skip root for
        /// every player, and SolidMask's answer where the profile has solid_to. The host makes its
        /// players before its aim, and a camera change resets the clamp from then on.
        /// </summary>
        public void Use(Aim aim, int solidMask)
        {
            _aim = aim;
            _solidMask = solidMask;
        }

        public float ReleaseSmoothing
        {
            set
            {
                foreach (LeanClamp clamp in new[] { _clamp, _rise, _ahead, _raise })
                {
                    LeanClampSettings settings = clamp.Settings;
                    settings.ReleaseSmoothing = value;
                    clamp.Settings = settings;
                }
            }
        }

        public void Reset()
        {
            _clamp.Reset();
            _rise.Reset();
            _ahead.Reset();
            _raise.Reset();
        }

        /// <summary>The pose with its lean stopped short of what is in the way.</summary>
        public HeadPose Collide(HeadPose head, Camera cam, float dt)
        {
            Vector3 none = Vector3.zero;
            float level = 0f;
            return Collide(head, ref none, ref level, cam, dt);
        }

        /// <summary>
        /// The same for a head that leans from `rest`, which is as far from the clean eye as the player's eyes are with no
        /// lean and is stopped first, with `raise` straight up on top of it. The lean comes back without them.
        /// </summary>
        public HeadPose Collide(HeadPose head, ref Vector3 rest, ref float raise, Camera cam, float dt)
        {
            CollisionSection c = _profile.Collision;
            if (!c.Enabled || (head.X == 0 && head.Y == 0 && head.Z == 0 && rest == Vector3.zero && raise == 0f)) return head;
            _rig.Clean(out Vector3 eye, out Quaternion _);
            if (dt > CutGapSeconds || (eye - _lastEye).sqrMagnitude > CutMetres * CutMetres) Reset();
            _lastEye = eye;
            if (Engine.UnscaledTime - _maskReadAt > MaskRefreshSeconds)
            {
                _maskReadAt = Engine.UnscaledTime;
                _mask = _aim.Mask(c.Mask, c.Layers, c.ExcludeLayers, "collision") & _solidMask;
                Transform own = _rig.FirstPersonView ? _rig.FirstPerson.Body : cam.transform;
                _skip = _aim.SkipRoot(c.Skip) ?? (own != null && Host.Root(own) != cam.transform ? Host.Root(own) : null);
            }
            float cornerPerNear = CornerPerNear(cam);
            float radius = Standoff(cornerPerNear);
            _radius = radius;
            Quaternion basis = _rig.LeanBasis();
            Vector3 rise = Stopped(_rise, eye, basis * new Vector3(rest.x, rest.y, 0f), dt);
            Vector3 raised = Stopped(_raise, eye + rise, basis * new Vector3(0f, raise, 0f), dt, RaiseSkinMetres * (_rig.Inside ? _rig.InsideScale : 1f));
            Vector3 stands = eye + rise + raised + Stopped(_ahead, eye + rise + raised, basis * new Vector3(0f, 0f, rest.z), dt);
            Vector3 lean = Stopped(_clamp, stands, basis * new Vector3(head.X, head.Y, head.Z), dt);
            FitNearClip(cam, stands + lean, radius, cornerPerNear);
            rest = Quaternion.Inverse(basis) * (stands - raised - eye);
            raise = (Quaternion.Inverse(basis) * raised).y;
            Vector3 local = Quaternion.Inverse(basis) * lean;
            head.X = local.x;
            head.Y = local.y;
            head.Z = local.z;
            return head;
        }

        private Vector3 Stopped(LeanClamp clamp, Vector3 from, Vector3 way, float dt, float skin = 0f)
        {
            LeanClampSettings settings = clamp.Settings;
            settings.Skin = _radius + skin;
            clamp.Settings = settings;
            Vec3 to = clamp.Apply(new Vec3(from.x, from.y, from.z), new Vec3(way.x, way.y, way.z), dt, _trace);
            return new Vector3(to.X, to.Y, to.Z);
        }

        /// <summary>
        /// The lean stops on what stops `solid` and on nothing else: every named layer Unity's layer
        /// collision matrix keeps apart from it is left out. The matrix is project data, read once.
        /// </summary>
        public static int SolidMask(string solid)
        {
            int layer = LayerMask.NameToLayer(solid);
            if (layer < 0) throw new InvalidOperationException("[collision] solid_to: the game has no layer named " + solid);
            // Not in the stubs the host builds against.
            MethodInfo ignored = typeof(Physics).GetMethod("GetIgnoreLayerCollision", BindingFlags.Public | BindingFlags.Static, null, new[] { typeof(int), typeof(int) }, null)
                ?? throw new MissingMethodException("Physics", "GetIgnoreLayerCollision(int, int)");
            int mask = ~0;
            var through = new List<string>();
            for (int other = 0; other < 32; other++)
            {
                string name = LayerMask.LayerToName(other);
                if (string.IsNullOrEmpty(name) || !(bool)ignored.Invoke(null, new object[] { layer, other })) continue;
                mask &= ~(1 << other);
                through.Add(name);
            }
            Log.Line("collision: the lean passes through what " + solid + " passes through: " +
                     (through.Count == 0 ? "no layer" : string.Join(", ", through.ToArray())));
            return mask;
        }

        // How far a corner of the near clip plane is from the eye, per metre of near clip.
        private float CornerPerNear(Camera cam)
        {
            if (_rig.Inside) return _rig.InsideCorner;
            if (_rig.FirstPersonView && _rig.FirstPerson.Section.Fov > 0)
            {
                float tanV = Mathf.Tan(_rig.GameFovDrawn((float)_rig.FirstPerson.Section.Fov) * 0.5f * Mathf.Deg2Rad);
                return LeanStandoff.CornerPerNear(tanV * cam.aspect, tanV);
            }
            if (cam.orthographic) return LeanStandoff.CornerPerNear(0f, 0f);
            // m00 and m11 are 1 / tan of the horizontal and vertical half angles, at GameFov.
            Matrix4x4 projection = _rig.DrawnProjection(cam);
            return LeanStandoff.CornerPerNear(1f / projection.m00, 1f / projection.m11);
        }

        // The eye keeps the profile's radius from what is in its way, about where a head would
        // touch it; more only where the near clip cannot come in far enough to fit inside that.
        private float Standoff(float cornerPerNear)
        {
            // The swoop draws at the eye's near clip as first person does (CameraRig.Apply).
            float floor = _rig.FirstPersonView || _rig.Flying ? (float)_rig.FirstPerson.Section.NearClipM : (float)_profile.Camera.MinNearClip;
            if (_rig.LeanNearRefused) floor = Mathf.Max(floor, _rig.Camera.nearClipPlane);
            float radius = (float)(_profile.Collision.RadiusCm / 100.0);
            return LeanStandoff.Standoff(_rig.Inside ? radius * _rig.InsideScale : radius, floor, cornerPerNear);
        }

        // With the eye leaned to within the game's own near plane of something, the drawn near clip
        // comes in so that every corner of it stays inside the standoff; elsewhere the game's stays.
        private void FitNearClip(Camera cam, Vector3 leanedEye, float standoff, float cornerPerNear)
        {
            if (_rig.FirstPersonView || _rig.Flying || cam.orthographic) return;
            // Inside a headset the lean is the middle of the head's, and the eyes are to its sides.
            float aside = _rig.Inside ? CameraRig.EyeAside * _rig.InsideScale : 0f;
            standoff -= aside;
            float near = Mathf.Max(cam.nearClipPlane, (float)_profile.Camera.MinNearClip);
            if (_rig.LeanNearClip > 0f) near = Mathf.Min(near, _rig.LeanNearClip);
            float reach = LeanStandoff.Reach(near, cornerPerNear);
            if (reach <= standoff || !Near(leanedEye, reach + aside)) return;
            _rig.LeanNearClip = LeanStandoff.FitNear(standoff, cornerPerNear);
            _rig.LeanNearFrom = cam.nearClipPlane;
        }

        // Anything of the world's within `reach` of `at`, the player's own colliders left out.
        private bool Near(Vector3 at, float reach)
        {
            int n = Engine.OverlapSphereSolid(at, reach, _near, _mask);
            // A full buffer may have left the wall out behind the player's own colliders.
            if (n == _near.Length) return true;
            for (int i = 0; i < n; i++)
            {
                Transform t = _near[i].transform;
                if (_skip != null && t.IsChildOf(_skip)) continue;
                return true;
            }
            return false;
        }

        // The clamp asks how far the eye may go along `along` (the lean plus the standoff) and
        // takes the standoff back off what this returns.
        private LeanObstruction Trace(Vector3 origin, Vector3 along, float max, float radius)
        {
            float lean = max - radius;
            float travel = lean;
            // The swept hit's distance is where the sphere's centre stopped, already one radius
            // off the surface, so it is the eye's travel as it stands.
            int n = Engine.SphereCastSolid(origin, radius, along, _hits, lean, _mask);
            for (int i = 0; i < n; i++)
            {
                RaycastHit h = _hits[i];
                if (Skipped(h)) continue;
                if (h.distance < travel) travel = h.distance;
            }
            n = Engine.Raycast(origin, along, _hits, lean + radius / MinApproachCosine, _mask, triggers: false);
            for (int i = 0; i < n; i++)
            {
                RaycastHit h = _hits[i];
                if (Skipped(h)) continue;
                float cosine = Mathf.Max(Mathf.Abs(Vector3.Dot(along, h.normal)), MinApproachCosine);
                float lineTravel = h.distance - radius / cosine;
                if (lineTravel < travel) travel = lineTravel;
            }
            return travel >= lean ? LeanObstruction.Clear : LeanObstruction.Hit(Mathf.Max(travel, 0f) + radius);
        }

        private bool Skipped(RaycastHit h)
        {
            if (_skip != null && h.transform != null && h.transform.IsChildOf(_skip)) return true;
            // A collider the cast starts inside (a car's cab around the driver) comes back at
            // distance 0 with no point; it is the eye's surroundings, not a wall in the lean's way.
            return h.distance <= 0f && h.point == Vector3.zero;
        }
    }
}
