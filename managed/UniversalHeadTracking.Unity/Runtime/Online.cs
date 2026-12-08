// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [online]: the head's look, written at the profile's rate into a member the game already
    /// sends to the other players, so a stock client turns this player's head with it. The
    /// game's own value goes back when the pose comes off.
    /// </summary>
    public sealed class Online
    {
        private const BindingFlags Instance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
        // The sent look is logged again once it has turned this far, and no sooner than this long after the last.
        private const float LogTurnDeg = 2f;
        private const float LogIntervalS = 1f;

        private readonly OnlineSection _section;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly CameraRig _rig;
        private readonly SaidOnce<string> _logged = new SaidOnce<string>();

        private Transform _target;
        // Where the target was put, and what the member held before.
        private object _holder;
        private MemberInfo _member;
        private object _own;
        private float _next;
        private bool _refused;
        private Vector3 _loggedDir;
        private float _loggedAt = -1f;

        public Online(OnlineSection section, TypeIndex types, IPathRoots roots, CameraRig rig)
        {
            _section = section;
            _types = types;
            _roots = roots;
            _rig = rig;
        }

        /// <summary>LateUpdate: at the profile's rate while the pose is on; the game's value back once it is off.</summary>
        public void Update(bool applying)
        {
            if (!applying)
            {
                GiveBack();
                return;
            }
            if (_refused || Engine.UnscaledTime < _next) return;
            _next = Engine.UnscaledTime + (float)(1.0 / _section.RateHz);

            PathValue v = _section.Owner.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_logged.Add("owner", v.Detail)) Log.Line("online: " + _section.Owner + " unreadable: " + v.Detail);
                GiveBack();
                return;
            }
            if (!ReferenceEquals(v.Value, _holder))
            {
                GiveBack();
                if (!Take(v.Value)) return;
            }
            if (!Look(out Vector3 origin, out Vector3 dir)) return;
            _target.position = origin + dir * (float)_section.DistanceM;
            if (!ReferenceEquals(Read(), _target))
            {
                // The game put its own value there since the last write; it is the one to give back.
                _own = Read();
                Write(_target);
            }
            LogLook(dir);
        }

        private bool Take(object holder)
        {
            MemberInfo m = _types.FieldOrProperty(holder.GetType(), _section.Member, Instance);
            Type type = m is FieldInfo f ? f.FieldType : m is PropertyInfo p && p.CanWrite ? p.PropertyType : null;
            if (type == null || !type.IsAssignableFrom(typeof(Transform)))
            {
                Log.Line("online: " + holder.GetType().FullName + "." + _section.Member + " is not a writable Transform member, so nothing is sent to the other players");
                _refused = true;
                return false;
            }
            if (_target == null)
            {
                var go = new GameObject("Headstart look target");
                go.hideFlags = HideFlags.HideAndDontSave;
                UnityEngine.Object.DontDestroyOnLoad(go);
                _target = go.transform;
            }
            _holder = holder;
            _member = m;
            _own = Read();
            Write(_target);
            Log.Line("online: " + _section.Path + " carries the head's look at " + _section.RateHz.ToString(CultureInfo.InvariantCulture) + " Hz" +
                     (_own == null ? "" : ", in place of the game's " + _own));
            return true;
        }

        private void GiveBack()
        {
            if (_holder == null) return;
            object holder = _holder;
            _holder = null;
            if (MemberPath.IsNull(holder)) return;
            if (!ReferenceEquals(Get(holder), _target)) return;
            Set(holder, _own);
            Log.Line("online: " + _section.Path + " given back to the game");
        }

        // The look: from the profile's transform, turned by the head as the view is turned from
        // the clean camera; without one, the tracked camera's own.
        private bool Look(out Vector3 origin, out Vector3 dir)
        {
            _rig.Clean(out Vector3 eye, out Quaternion clean);
            Quaternion tracked = _rig.DeltaRotation * clean;
            origin = eye;
            dir = tracked * Vector3.forward;
            if (_section.From == null) return true;
            PathValue v = _section.From.Evaluate(_roots, _types);
            Transform from = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (from == null)
            {
                if (_logged.Add("from", v.Detail)) Log.Line("online: from " + _section.From + " unreadable: " + (v.Ok ? "not a transform" : v.Detail));
                return false;
            }
            origin = from.position;
            dir = from.rotation * (Quaternion.Inverse(clean) * tracked) * Vector3.forward;
            return true;
        }

        private void LogLook(Vector3 dir)
        {
            if (_loggedAt >= 0 && (Vector3.Angle(dir, _loggedDir) < LogTurnDeg || Engine.UnscaledTime - _loggedAt < LogIntervalS)) return;
            _loggedDir = dir;
            _loggedAt = Engine.UnscaledTime;
            Vector3 e = Quaternion.LookRotation(dir).eulerAngles;
            Log.Line(string.Format(CultureInfo.InvariantCulture, "online: sent look yaw {0:0.0} pitch {1:0.0} (world), target {2}",
                e.y > 180 ? e.y - 360 : e.y, e.x > 180 ? 360 - e.x : -e.x, _target.position));
        }

        private object Read() => Get(_holder);

        private void Write(object value) => Set(_holder, value);

        private object Get(object holder) =>
            _member is FieldInfo f ? f.GetValue(holder) : ((PropertyInfo)_member).GetValue(holder, null);

        private void Set(object holder, object value)
        {
            if (_member is FieldInfo f) f.SetValue(holder, value);
            else ((PropertyInfo)_member).SetValue(holder, value, null);
        }

        public void Dispose()
        {
            GiveBack();
            if (_target != null) UnityEngine.Object.Destroy(_target.gameObject);
        }
    }
}
