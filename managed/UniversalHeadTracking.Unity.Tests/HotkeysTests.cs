// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using CameraUnlock.Core.Config;
using CameraUnlock.Core.Input;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class HotkeysTests
    {
        // Core's key table is internal; it is read by reflection so a key core adds is checked here
        // without a hand copy. A key the host cannot map makes the Binding throw and the host not start.
        private static IEnumerable<(string Name, int VirtualKey, int UnityKeyCode)> CoreKeys()
        {
            Type keyNames = typeof(KeyBindings).Assembly.GetType("CameraUnlock.Core.Input.KeyNames", true);
            var keys = (Array)keyNames.GetField("Keys", BindingFlags.Static | BindingFlags.NonPublic).GetValue(null);
            Type key = keys.GetType().GetElementType();
            FieldInfo name = key.GetField("Name", BindingFlags.Instance | BindingFlags.NonPublic);
            FieldInfo vk = key.GetField("VirtualKey", BindingFlags.Instance | BindingFlags.NonPublic);
            FieldInfo unity = key.GetField("UnityKeyCode", BindingFlags.Instance | BindingFlags.NonPublic);
            foreach (object k in keys) yield return ((string)name.GetValue(k), (int)vk.GetValue(k), (int)unity.GetValue(k));
        }

        [Fact]
        public void EveryKeyAHotkeyCanNameMapsToCoresWindowsKey()
        {
            var wrong = new List<string>();
            var checkedKeys = new List<string>();
            foreach (var k in CoreKeys())
            {
                if (k.VirtualKey == 0 || k.UnityKeyCode == 0) continue;
                if (!KeyBindings.TryParse(k.Name, out KeyBinding[] bindings, out string _)) continue;
                checkedKeys.Add(k.Name);
                int mapped = Hotkeys.VirtualKey(bindings[0].UnityKeyCode);
                if (mapped != k.VirtualKey) wrong.Add(k.Name + " maps to 0x" + mapped.ToString("X") + ", core says 0x" + k.VirtualKey.ToString("X"));
            }
            Assert.Contains("ScrollLock", checkedKeys);
            Assert.Empty(wrong);
        }

        [Fact]
        public void EveryDefaultHotkeyListBinds()
        {
            ConceptDescriptor[] lists =
            {
                ConfigConcepts.ToggleKey, ConfigConcepts.CycleTrackingModeKey, ConfigConcepts.YawModeKey,
                ConfigConcepts.TrueFreeLookKey, ConfigConcepts.FirstPersonKey,
            };
            foreach (ConceptDescriptor list in lists)
            {
                Assert.True(KeyBindings.TryParse(list.CanonicalDefault, out KeyBinding[] bindings, out string error), list.Key + ": " + error);
                foreach (KeyBinding b in bindings)
                    Assert.True(Hotkeys.VirtualKey(b.UnityKeyCode) != 0, list.Key + "=" + list.CanonicalDefault + ": key code " + b.UnityKeyCode + " has no Windows key");
            }
        }
    }
}
