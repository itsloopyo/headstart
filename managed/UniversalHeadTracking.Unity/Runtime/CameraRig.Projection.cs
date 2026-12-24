// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    // The near clip written into a projection the game set itself.
    public sealed partial class CameraRig
    {
        // Two clip distances this close, as a share of the distance, are the same plane.
        private const float ClipTolerance = 1e-3f;

        // A projection the game set itself before our onPreCull (temporal antialiasing's jitter)
        // stays as set when the near clip changes, so the near plane would cut what the near clip
        // was brought in for. Where it is a plain perspective at the game's near clip, the new
        // near clip is written into it, and into the unjittered one transparent geometry and
        // motion vectors are drawn with; any other the game built for its own reasons is left.
        // Whether the drawn near plane is `near`.
        private bool KeepNearInProjection(Camera cam, Matrix4x4 own, float near, ref AppliedState a)
        {
            if (Mathf.Abs(ProjectionNear(cam.projectionMatrix) - near) <= near * ClipTolerance) return true;
            if (Mathf.Abs(ProjectionNear(own) - a.Near) > a.Near * ClipTolerance)
            {
                if (_loggedFor.Add("own projection", cam.GetInstanceID()))
                    Log.Line("view: camera " + cam.name + " draws through a projection of the game's own whose near plane is not its near clip, so a lean holds the eye a whole near plane off walls there");
                return false;
            }
            a.Projection = own;
            a.ProjectionKept = true;
            a.Written = WithNear(own, near);
            cam.projectionMatrix = a.Written;
            if (SetNonJittered != null)
            {
                a.NonJittered = GetNonJittered(cam);
                SetNonJittered(cam, WithNear(a.NonJittered, near));
            }
            return true;
        }

        // The near and far planes of an OpenGL-style perspective projection, which
        // Camera.projectionMatrix is.
        internal static float ProjectionNear(Matrix4x4 p) => p.m23 / (p.m22 - 1f);
        internal static float ProjectionFar(Matrix4x4 p) => p.m23 / (p.m22 + 1f);

        // The projection with its near plane at `near` and its own far plane.
        private static Matrix4x4 WithNear(Matrix4x4 p, float near)
        {
            float far = ProjectionFar(p);
            p.m22 = -(far + near) / (far - near);
            p.m23 = -2f * far * near / (far - near);
            return p;
        }

        // The non-jittered projection follows the projection until something sets it, and from then on is not reset with it.
        private static void ResetProjection(Camera cam)
        {
            cam.ResetProjectionMatrix();
            if (SetNonJittered != null && GetNonJittered(cam) != cam.projectionMatrix) SetNonJittered(cam, cam.projectionMatrix);
        }
    }
}
