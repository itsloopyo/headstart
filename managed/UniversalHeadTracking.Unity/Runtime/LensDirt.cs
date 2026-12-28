// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// How strongly a bloom lights up the smudges on a camera's lens. They lie at one place of the picture, which for
    /// the two eyes is two directions: Valheim's stood about 30 degrees apart. In a headset the strength is 0.
    /// </summary>
    internal sealed class LensDirt
    {
        private readonly FieldInfo _strength;
        // Where the strength is a parameter that volumes blend, the number inside it.
        private readonly FieldInfo _field;
        private readonly PropertyInfo _property;

        private LensDirt(FieldInfo strength)
        {
            _strength = strength;
            if (strength.FieldType == typeof(float)) return;
            _field = strength.FieldType.GetField("value");
            _property = strength.FieldType.GetProperty("value");
        }

        /// <summary>Null for a bloom that has no such field.</summary>
        public static LensDirt Of(Type bloom, string strength)
        {
            FieldInfo f = bloom?.GetField(strength);
            return f == null ? null : new LensDirt(f);
        }

        public float Get(object bloom)
        {
            object at = _strength.GetValue(bloom);
            return (float)(_field != null ? _field.GetValue(at) : _property != null ? _property.GetValue(at, null) : at);
        }

        public void Set(object bloom, float strength)
        {
            if (_field != null) _field.SetValue(_strength.GetValue(bloom), strength);
            else if (_property != null) _property.SetValue(_strength.GetValue(bloom), strength, null);
            else _strength.SetValue(bloom, strength);
        }
    }
}
