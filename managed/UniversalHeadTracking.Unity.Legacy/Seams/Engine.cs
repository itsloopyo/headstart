// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The shared host's engine calls done with what Unity 4 has. The Unity host's Seams/Engine.cs
    /// makes each straight through to the Unity 5 and later API it is named for.
    /// </summary>
    internal static class Engine
    {
        private static int _frame = -1;
        private static float _now;
        private static float _before;

        // Unity 4.3 has no Time.unscaledTime: the real time at the frame's first read stands for
        // the whole frame. The host reads it every frame (Host.Frame), so the delta is about one
        // frame's; it is taken where the frame first reads it, not at the frame's start.
        private static void Latch()
        {
            int frame = Time.frameCount;
            if (frame == _frame) return;
            float now = Time.realtimeSinceStartup;
            _before = _frame < 0 ? now : _now;
            _now = now;
            _frame = frame;
        }

        public static float UnscaledTime
        {
            get
            {
                Latch();
                return _now;
            }
        }

        public static float UnscaledDeltaTime
        {
            get
            {
                Latch();
                return _now - _before;
            }
        }

        public static bool ActiveAndEnabled(Behaviour b) => b.enabled && b.gameObject.activeInHierarchy;

        // Unity 4 has the one window.
        public static bool OnOtherDisplay(Camera c) => false;

        // The tick is the first camera's OnPreCull (Host.Render.cs), and by then Unity has its list of the cameras that draw.
        public static bool TickBeforeCameras => false;

        // GetComponentInParent<T>() as Unity 5 has it: the nearest on an active GameObject, itself first.
        public static T InParent<T>(Component c) where T : Component
        {
            for (Transform t = c.transform; t != null; t = t.parent)
            {
                if (!t.gameObject.activeInHierarchy) continue;
                T found = t.GetComponent<T>();
                if (found != null) return found;
            }
            return null;
        }

        /// <summary>Parents <paramref name="child"/> keeping its local position, rotation and scale.</summary>
        public static void ParentKeepingLocal(Transform child, Transform parent)
        {
            Vector3 position = child.localPosition;
            Quaternion rotation = child.localRotation;
            Vector3 scale = child.localScale;
            child.parent = parent;
            child.localPosition = position;
            child.localRotation = rotation;
            child.localScale = scale;
        }

        public static void CastNoShadows(Renderer r) => r.castShadows = false;

        // Renderer.shadowCastingMode came in Unity 5.
        public static bool CanCastOnlyShadows => false;

        public static bool CastsShadows(Renderer r) => r.castShadows;

        public static void CastOnlyShadows(Renderer r) =>
            throw new NotSupportedException("a renderer that only casts a shadow needs Renderer.shadowCastingMode, which Unity 4.3 does not have");

        // Unity 4.3's casts allocate and cannot be told to leave triggers out, so those are taken
        // out here. A cast that may hit triggers is Unity's own, so it hits them as the game's own
        // casts do, by the game's physics settings, not always as QueryTriggerInteraction.Collide
        // does.
        public static int Raycast(Vector3 origin, Vector3 direction, RaycastHit[] hits, float distance, int mask, bool triggers) =>
            Keep(Physics.RaycastAll(origin, direction, distance, mask), hits, triggers);

        public static int SphereCastSolid(Vector3 origin, float radius, Vector3 direction, RaycastHit[] hits, float distance, int mask) =>
            Keep(Physics.SphereCastAll(origin, radius, direction, distance, mask), hits, triggers: false);

        public static int OverlapSphereSolid(Vector3 at, float reach, Collider[] results, int mask)
        {
            int n = 0;
            foreach (Collider c in Physics.OverlapSphere(at, reach, mask))
            {
                if (n == results.Length) break;
                if (c.isTrigger) continue;
                results[n++] = c;
            }
            return n;
        }

        private static int Keep(RaycastHit[] all, RaycastHit[] hits, bool triggers)
        {
            int n = 0;
            foreach (RaycastHit h in all)
            {
                if (n == hits.Length) break;
                if (!triggers && h.collider.isTrigger) continue;
                hits[n++] = h;
            }
            return n;
        }

        // Unity 4's cursor is Screen.showCursor and Screen.lockCursor; there is no confined mode.
        public static bool CursorVisible
        {
            get => Screen.showCursor;
            set => Screen.showCursor = value;
        }

        public static bool CursorLocked => Screen.lockCursor;

        /// <summary>Locks the cursor; returns how it was, for <see cref="RestoreCursorLock"/>.</summary>
        public static int LockCursor()
        {
            int was = Screen.lockCursor ? 1 : 0;
            Screen.lockCursor = true;
            return was;
        }

        public static void RestoreCursorLock(int was) => Screen.lockCursor = was != 0;

        // Unity 4 has no SceneManager; the loaded level is Application's.
        public static Func<string> SceneName() => () => Application.loadedLevelName;
    }
}
