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
            if (value is Behaviour || value is Renderer) return new Switch((UnityEngine.Object)value, null, null);
            Type type = value.GetType();
            PropertyInfo isActive = type.GetProperty("isActive", typeof(bool));
            MethodInfo setActive = type.GetMethod("SetActive", new[] { typeof(bool) });
            return value is ScriptableObject && isActive != null && setActive != null ? new Switch((ScriptableObject)value, isActive, setActive) : null;
        }

        public object Thing => _thing;

        public string Name => _thing.name;

        public bool OnlyAFlag => !(_thing is Behaviour);

        public bool On
        {
            get => _thing is Behaviour ? ((Behaviour)_thing).enabled : _thing is Renderer ? ((Renderer)_thing).enabled : (bool)_isActive.GetValue(_thing, null);
            set
            {
                if (_thing is Behaviour) ((Behaviour)_thing).enabled = value;
                else if (_thing is Renderer) ((Renderer)_thing).enabled = value;
                else _setActive.Invoke(_thing, new object[] { value });
            }
        }
    }
}
