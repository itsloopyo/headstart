// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// The crosshair's depth through a portal (superliminal-headtracking Aim/AimTrace.cs:153-216,
    /// Game/GameReflection.cs:381-415). The grab ray and the forced-perspective resize run from
    /// the clean camera, so the head moves the view and not what the player picks up; the
    /// crosshair is moved to where that clean aim lands in the tracked view, and the depth of
    /// the point it marks is the whole size of that move. A portal's PortalHitTest collider
    /// stops the aim ray on the doorway, while the player sees through it to a wall beyond. The
    /// ray is carried through the portal by the game's PortalHelper.TransformRay, stepped 0.1 off
    /// the far side and cast again against the aim mask, one portal deep (the game's resize ray
    /// goes one portal deep too); the far leg is divided by the portal's scale to be a depth on
    /// this side. Nothing beyond is a miss.
    /// </summary>
    [Module("unity.superliminal.portal_aim")]
    public sealed class SuperliminalPortalAim : Module
    {
        private const float StepOff = 0.1f;
        private const float Reach = 1000f;
        private const float NoDirectionSqr = 1e-8f;

        private Type _link;
        private FieldInfo _linkPortal;
        private PropertyInfo _canProjectThrough;
        private MethodInfo _transformRay;
        private MethodInfo _fromToScale;
        private readonly object[] _rayArguments = new object[2];
        private readonly object[] _scaleArguments = new object[1];

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.superliminal.portal_aim", "name");
            _link = GameType("PortalHitTestLink");
            Type portal = GameType("Portal");
            Type helper = GameType("PortalHelper");
            const BindingFlags instance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
            _linkPortal = _link.GetField("Portal", instance) ?? throw new MissingFieldException("PortalHitTestLink", "Portal");
            _canProjectThrough = portal.GetProperty("CanProjectThroughMe", instance) ?? throw new MissingMemberException("Portal", "CanProjectThroughMe");
            _transformRay = helper.GetMethod("TransformRay", BindingFlags.Public | BindingFlags.Static, null, new[] { portal, typeof(Ray) }, null)
                ?? throw new MissingMethodException("PortalHelper", "TransformRay(Portal, Ray)");
            _fromToScale = helper.GetMethod("CalculateFromToPortalScale", BindingFlags.Public | BindingFlags.Static, null, new[] { portal }, null)
                ?? throw new MissingMethodException("PortalHelper", "CalculateFromToPortalScale(Portal)");
            Context.Host.Aim.Onward = Onward;
        }

        public override void Dispose() => Context.Host.Aim.Onward = null;

        private bool Onward(RaycastHit hit, Vector3 direction, ref float distance)
        {
            Component link = hit.collider == null ? null : hit.collider.GetComponent(_link);
            if (link == null) return true;
            object portal = _linkPortal.GetValue(link);
            if (MemberPath.IsNull(portal) || !(bool)_canProjectThrough.GetValue(portal, null)) return true;
            _rayArguments[0] = portal;
            _rayArguments[1] = new Ray(hit.point, direction);
            var onward = (Ray)_transformRay.Invoke(null, _rayArguments);
            _rayArguments[0] = null;
            // A portal with no destination gives back a default ray.
            if (onward.direction.sqrMagnitude < NoDirectionSqr) return true;
            _scaleArguments[0] = portal;
            float scale = (float)_fromToScale.Invoke(null, _scaleArguments);
            _scaleArguments[0] = null;
            if (!(scale > 0f)) return true;
            AimSection a = Context.Profile.Aim;
            int mask = Context.Host.Aim.Mask(a.Mask, a.Layers, a.ExcludeLayers, "aim");
            if (!Physics.Raycast(onward.origin + onward.direction * StepOff, onward.direction, out RaycastHit far, Reach, mask, QueryTriggerInteraction.Ignore))
                return false;
            distance += (StepOff + far.distance) / scale;
            return true;
        }
    }
}
