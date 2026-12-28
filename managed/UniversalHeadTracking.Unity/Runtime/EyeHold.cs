// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// One entry of [stereo] hold: a field of a component that has another value while the component's own method runs.
    /// Outside of that run the field is the game's, so what the game sets in it in the middle of VR is never lost.
    /// </summary>
    internal sealed class EyeHold
    {
        private const BindingFlags Declared = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly;

        private readonly Type _type;
        private readonly FieldInfo _field;
        private readonly object _held;

        /// <summary>The method in whose run the field is held.</summary>
        public MethodInfo During { get; }

        private EyeHold(Type type, FieldInfo field, object held, MethodInfo during)
        {
            _type = type;
            _field = field;
            _held = held;
            During = during;
        }

        /// <summary>Null with a reason where the game has no such field or method, or the field cannot have the value.</summary>
        public static EyeHold Of(StereoHold hold, Func<string, Type> find, out string refused)
        {
            refused = null;
            Type type = find(hold.Type);
            if (type == null) { refused = "the game has no type " + hold.Type + ", or more than one"; return null; }
            if (type.IsValueType) { refused = type.FullName + " is a struct, and no component"; return null; }
            FieldInfo field = null;
            for (Type t = type; t != null && field == null; t = t.BaseType) field = t.GetField(hold.Member, Declared);
            if (field == null) { refused = type.FullName + " has no field " + hold.Member; return null; }
            object held = Value(hold.Value, field.FieldType);
            if (held == null) { refused = hold.Member + " is a " + field.FieldType.Name + ", which cannot be " + Convert.ToString(hold.Value, CultureInfo.InvariantCulture); return null; }
            MethodInfo during = null;
            for (Type t = type; t != null && during == null; t = t.BaseType)
            {
                foreach (MethodInfo m in t.GetMethods(Declared))
                {
                    if (m.Name != hold.During) continue;
                    if (during != null) { refused = t.FullName + " has more than one " + hold.During; return null; }
                    during = m;
                }
            }
            if (during == null || during.IsAbstract || during.ContainsGenericParameters) { refused = type.FullName + " has no method " + hold.During + " that can be followed"; return null; }
            // Such a method's body runs after it has returned, when the field is the game's again.
            bool later = typeof(IEnumerator).IsAssignableFrom(during.ReturnType) || typeof(IEnumerable).IsAssignableFrom(during.ReturnType);
            foreach (object a in during.GetCustomAttributes(false)) later |= a.GetType().Name == "AsyncStateMachineAttribute";
            if (later) { refused = hold.During + " goes on after it has returned, so the field cannot be held while it runs"; return null; }
            return new EyeHold(type, field, held, during);
        }

        private static object Value(object value, Type type)
        {
            if (type == typeof(bool)) return value as bool?;
            if (type.IsEnum) return value is string name && Enum.IsDefined(type, name) ? Enum.Parse(type, name) : null;
            if (!(value is long) && !(value is double)) return null;
            double number = Convert.ToDouble(value, CultureInfo.InvariantCulture);
            if (type == typeof(float)) return (float)number;
            if (type == typeof(double)) return number;
            return type == typeof(int) && value is long whole && whole >= int.MinValue && whole <= int.MaxValue ? (object)(int)whole : null;
        }

        /// <summary>A method that all of `holds` have as their During is about to run on `on`. Answers what PutBack takes.</summary>
        public static object[] TakeOn(List<EyeHold> holds, object on)
        {
            var own = new object[holds.Count];
            for (int i = 0; i < own.Length; i++) own[i] = holds[i].TakeOn(on);
            return own;
        }

        /// <summary>The method ran, or threw.</summary>
        public static void PutBack(List<EyeHold> holds, object on, object[] own)
        {
            // The last first: two may be of one field, under two names of its type.
            for (int i = own.Length - 1; i >= 0; i--) holds[i].PutBack(on, own[i]);
        }

        // Null where `on` is of another type that has the method from the same one.
        private object TakeOn(object on)
        {
            if (!_type.IsInstanceOfType(on)) return null;
            object own = _field.GetValue(on);
            _field.SetValue(on, _held);
            return own;
        }

        // A value that the method set itself is the game's own now, and stays, unless it is the held one.
        private void PutBack(object on, object own)
        {
            if (own != null && Equals(_field.GetValue(on), _held)) _field.SetValue(on, own);
        }
    }
}
