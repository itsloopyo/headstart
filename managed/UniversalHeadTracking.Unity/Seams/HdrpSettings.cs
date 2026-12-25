// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// What HDRP draws for each of its cameras, by the settings it keeps on the camera itself, for a camera that draws
    /// an eye of a VR headset. What a camera's lens does to a flat picture, and what is worked out from the frame
    /// before, is off (TemporalEffects says why).
    /// </summary>
    internal sealed class HdrpSettings
    {
        private const string Namespace = "UnityEngine.Rendering.HighDefinition.";
        private const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;

        private static readonly string[] Off =
        {
            "MotionBlur", "DepthOfField", "LensDistortion", "ChromaticAberration", "Vignette", "FilmGrain", "PaniniProjection",
            // Fog mixed with that of the frame before, which is the other eye's.
            "ReprojectionForVolumetrics",
        };

        private sealed class Held
        {
            public Component Data;
            // As the game has them, while it draws like an eye.
            public bool Eye, Custom;
            public object Mask, Frame;
            public bool History;
        }

        private readonly Type _data;
        private readonly FieldInfo _custom, _history, _mask, _maskBits, _frame, _frameBits, _low, _high;
        // The bits that are ours for an eye, and which of those are on.
        private readonly FrameSettingsBits _ours, _on;
        private readonly List<Held> _held = new List<Held>();
        private readonly Action<int, int> _resize;

        /// <summary>What this HDRP lacks, for the log; null when a camera can draw an eye.</summary>
        public readonly string Missing;

        public HdrpSettings(TypeIndex types)
        {
            _data = types.Find(Namespace + "HDAdditionalCameraData");
            Type fields = types.Find(Namespace + "FrameSettingsField");
            if (_data == null || fields == null)
            {
                Missing = "HDAdditionalCameraData and FrameSettingsField";
                return;
            }
            var missing = new List<string>();
            _custom = Field(_data, "customRenderingSettings", missing);
            _history = Field(_data, "hasPersistentHistory", missing);
            _mask = Field(_data, "renderingPathCustomFrameSettingsOverrideMask", missing);
            _maskBits = Field(_mask?.FieldType, "mask", missing);
            _frame = Field(_data, "m_RenderingPathCustomFrameSettings", missing);
            _frameBits = Field(_frame?.FieldType, "bitDatas", missing);
            _low = Field(_maskBits?.FieldType, "data1", missing);
            _high = Field(_maskBits?.FieldType, "data2", missing);
            // HDRP takes a lens to look straight ahead unless it is told that it is lopsided, as an eye's is. An older
            // one sees that for itself.
            if (Enum.IsDefined(fields, "AsymmetricProjection"))
            {
                int lopsided = Bit(fields, "AsymmetricProjection");
                _ours.Set(lopsided);
                _on.Set(lopsided);
            }
            else if (types.Find(Namespace + "HDUtils")?.GetMethod("IsProjectionMatrixAsymmetric", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static) == null)
                missing.Add("AsymmetricProjection");
            foreach (string name in Off)
            {
                if (Enum.IsDefined(fields, name)) _ours.Set(Bit(fields, name));
                else missing.Add(name);
            }
            MethodInfo resize = types.Find("UnityEngine.Rendering.RTHandles")?.GetMethod("ResetReferenceSize", new[] { typeof(int), typeof(int) });
            if (resize != null) _resize = (Action<int, int>)Delegate.CreateDelegate(typeof(Action<int, int>), resize);
            if (missing.Count > 0) Missing = string.Join(", ", missing.ToArray());
        }

        private static FieldInfo Field(Type on, string name, List<string> missing)
        {
            FieldInfo f = on?.GetField(name, Any);
            if (on != null && f == null) missing.Add(on.Name + "." + name);
            return f;
        }

        private static int Bit(Type fields, string name)
        {
            int bit = Convert.ToInt32(Enum.Parse(fields, name));
            if (bit < 0 || bit >= 128) throw new InvalidOperationException("HDRP's FrameSettingsField." + name + " is " + bit + ", and no bit of 128");
            return bit;
        }

        /// <summary>Whether `cam` has settings of its own, which the two below need.</summary>
        public bool Has(Camera cam) => cam.GetComponent(_data) != null;

        /// <summary>
        /// HDRP drops what it knows of the frames before for a camera that is off while it draws another. Held on, it
        /// does not. From before the game's own frame until Release, as is the rest from LikeAnEye.
        /// </summary>
        public void KeepHistory(Camera cam)
        {
            Held h = Hold(cam);
            if ((bool)_history.GetValue(h.Data)) return;
            _history.SetValue(h.Data, true);
            h.History = true;
        }

        public void LikeAnEye(Camera cam)
        {
            Held h = Hold(cam);
            if (h.Eye) return;
            h.Custom = (bool)_custom.GetValue(h.Data);
            h.Mask = _mask.GetValue(h.Data);
            h.Frame = _frame.GetValue(h.Data);
            h.Eye = true;
            FrameSettingsBits mask = Read(_maskBits, h.Mask), bits = Read(_frameBits, h.Frame);
            FrameSettingsBits.WithOurs(h.Custom, _ours, _on, ref mask, ref bits);
            Write(_mask, _maskBits, h.Data, mask);
            Write(_frame, _frameBits, h.Data, bits);
            _custom.SetValue(h.Data, true);
        }

        private FrameSettingsBits Read(FieldInfo bits, object from)
        {
            object both = bits.GetValue(from);
            return new FrameSettingsBits { Low = (ulong)_low.GetValue(both), High = (ulong)_high.GetValue(both) };
        }

        // Each is a struct inside another, and reading one out of an object copies it.
        private void Write(FieldInfo of, FieldInfo bits, Component data, FrameSettingsBits to)
        {
            object outer = of.GetValue(data), both = bits.GetValue(outer);
            _low.SetValue(both, to.Low);
            _high.SetValue(both, to.High);
            bits.SetValue(outer, both);
            of.SetValue(data, outer);
        }

        private Held Hold(Camera cam)
        {
            Component data = cam.GetComponent(_data);
            if (data == null) throw new InvalidOperationException("camera " + cam.name + " has no settings of HDRP's own, which an eye's lens needs");
            foreach (Held h in _held)
            {
                if (ReferenceEquals(h.Data, data)) return h;
            }
            var held = new Held { Data = data };
            _held.Add(held);
            return held;
        }

        /// <summary>
        /// Outside a camera's drawing: gives the textures HDRP draws in that size. They only grow by themselves, and a
        /// game's own pass over the picture may take all of one for what was drawn in it.
        /// </summary>
        public void Fit(int width, int height) => _resize?.Invoke(width, height);

        public void Release()
        {
            foreach (Held h in _held)
            {
                if (h.Data == null) continue;
                if (h.Eye)
                {
                    _custom.SetValue(h.Data, h.Custom);
                    _mask.SetValue(h.Data, h.Mask);
                    _frame.SetValue(h.Data, h.Frame);
                }
                if (h.History) _history.SetValue(h.Data, false);
            }
            _held.Clear();
        }
    }
}
