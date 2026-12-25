// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>A component's enabled, or isActive and SetActive of a renderer feature of URP.</summary>
    internal sealed class Switch : ISwitch
    {
        private readonly UnityEngine.Object _thing;
        private readonly PropertyInfo _isActive;
        private readonly MethodInfo _setActive;

        private Switch(UnityEngine.Object thing, PropertyInfo isActive, MethodInfo setActive)
        {
            _thing = thing;
            _isActive = isActive;
            _setActive = setActive;
        }

        /// <summary>Null where it has none.</summary>
        public static ISwitch Of(object value)
        {
            if (value is Behaviour) return new Switch((Behaviour)value, null, null);
            Type type = value.GetType();
            PropertyInfo isActive = type.GetProperty("isActive", typeof(bool));
            MethodInfo setActive = type.GetMethod("SetActive", new[] { typeof(bool) });
            return value is ScriptableObject && isActive != null && setActive != null ? new Switch((ScriptableObject)value, isActive, setActive) : null;
        }

        public object Thing => _thing;

        public string Name => _thing.name;

        public bool OnlyAFlag => _isActive != null;

        public bool On
        {
            get => _isActive == null ? ((Behaviour)_thing).enabled : (bool)_isActive.GetValue(_thing, null);
            set
            {
                if (_isActive == null) ((Behaviour)_thing).enabled = value;
                else _setActive.Invoke(_thing, new object[] { value });
            }
        }
    }
}
