// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class GateValueTests
    {
        private enum Mode { Off = 0, Menu = 2 }

        private class Screen { }

        private sealed class PauseScreen : Screen { }

        [Fact]
        public void In_a_headset_a_cutscene_holds_with_CutsceneTracking_on_and_a_conversation_does_not()
        {
            var cutscene = new Gate { Cutscene = true };
            var talk = new Gate { Cutscene = true, Conversation = true };
            Assert.False(GateValue.CutscenePasses(cutscene, tracked: true, inHeadset: true));
            Assert.True(GateValue.CutscenePasses(cutscene, tracked: true, inHeadset: false));
            Assert.True(GateValue.CutscenePasses(talk, tracked: true, inHeadset: true));
            Assert.False(GateValue.CutscenePasses(talk, tracked: false, inHeadset: true) || GateValue.CutscenePasses(cutscene, tracked: false, inHeadset: false));
        }

        [Fact]
        public void Only_a_flat_only_gate_stands_aside_and_only_in_a_headset()
        {
            Assert.True(GateValue.StandsAside(new Gate { FlatOnly = true }, true));
            Assert.False(GateValue.StandsAside(new Gate { FlatOnly = true }, false));
            Assert.False(GateValue.StandsAside(new Gate(), true));
        }

        [Fact]
        public void Null_false_zero_and_empty_are_not_truthy()
        {
            Assert.False(GateValue.Truthy(null));
            Assert.False(GateValue.Truthy(false));
            Assert.False(GateValue.Truthy(""));
            Assert.False(GateValue.Truthy(Mode.Off));
            Assert.False(GateValue.Truthy(new List<int>()));
            Assert.False(GateValue.Truthy(0));
            Assert.False(GateValue.Truthy(0f));
            Assert.False(GateValue.Truthy((byte)0));
        }

        [Fact]
        public void Anything_else_is_truthy()
        {
            Assert.True(GateValue.Truthy(true));
            Assert.True(GateValue.Truthy("a"));
            Assert.True(GateValue.Truthy(Mode.Menu));
            Assert.True(GateValue.Truthy(new[] { 0 }));
            Assert.True(GateValue.Truthy(-1));
            Assert.True(GateValue.Truthy(0.25));
            Assert.True(GateValue.Truthy(new object()));
        }

        [Fact]
        public void A_zero_that_is_not_a_primitive_is_an_object_and_so_truthy()
        {
            Assert.True(GateValue.Truthy(0m));
        }

        [Fact]
        public void A_number_is_read_from_bools_enums_counts_and_convertibles()
        {
            Assert.Equal(1.0, GateValue.Number(true));
            Assert.Equal(0.0, GateValue.Number(false));
            Assert.Equal(2.0, GateValue.Number(Mode.Menu));
            Assert.Equal(3.0, GateValue.Number(new[] { 7, 8, 9 }));
            Assert.Equal(4.0, GateValue.Number(4));
            Assert.Equal(2.5, GateValue.Number(2.5f));
            Assert.Equal(1.5, GateValue.Number("1.5"));
        }

        [Fact]
        public void An_object_is_not_a_number()
        {
            var e = Assert.Throws<InvalidOperationException>(() => GateValue.Number(new object()));
            Assert.Equal("a Object is not a number", e.Message);
        }

        [Fact]
        public void A_value_matches_any_of_the_gates_numbers()
        {
            var g = new Gate { Values = { 1.0, 3.0 } };
            Assert.True(GateValue.IsAnyOf(g, 3));
            Assert.True(GateValue.IsAnyOf(g, true));
            Assert.False(GateValue.IsAnyOf(g, 2));
            Assert.False(GateValue.IsAnyOf(g, Mode.Menu));
        }

        [Fact]
        public void A_name_matches_an_enum_member_or_a_string_exactly()
        {
            var g = new Gate { Values = { "Menu" } };
            Assert.True(GateValue.IsAnyOf(g, Mode.Menu));
            Assert.False(GateValue.IsAnyOf(g, Mode.Off));
            Assert.True(GateValue.IsAnyOf(g, "Menu"));
            Assert.False(GateValue.IsAnyOf(g, "menu"));
        }

        [Fact]
        public void A_name_cannot_be_compared_with_a_number()
        {
            var g = new Gate { Values = { "Menu" } };
            var e = Assert.Throws<InvalidOperationException>(() => GateValue.IsAnyOf(g, 2));
            Assert.EndsWith(" reads a Int32, which a name cannot be compared with", e.Message);
        }

        [Fact]
        public void A_gate_with_no_values_matches_nothing()
        {
            Assert.False(GateValue.IsAnyOf(new Gate(), 1));
        }

        [Fact]
        public void A_forbidden_class_holds_by_its_name_its_full_name_or_a_base()
        {
            Assert.True(GateValue.ClassHolds(new Gate { Forbid = { "PauseScreen" } }, new PauseScreen()));
            Assert.True(GateValue.ClassHolds(new Gate { Forbid = { typeof(PauseScreen).FullName } }, new PauseScreen()));
            Assert.True(GateValue.ClassHolds(new Gate { Forbid = { "Screen" } }, new PauseScreen()));
            Assert.False(GateValue.ClassHolds(new Gate { Forbid = { "PauseScreen" } }, new Screen()));
        }

        [Fact]
        public void A_required_class_holds_when_the_value_is_not_one()
        {
            Assert.False(GateValue.ClassHolds(new Gate { Require = { "Screen" } }, new PauseScreen()));
            Assert.True(GateValue.ClassHolds(new Gate { Require = { "PauseScreen" } }, new Screen()));
        }

        [Fact]
        public void A_class_gate_that_names_nothing_never_holds()
        {
            Assert.False(GateValue.ClassHolds(new Gate(), new object()));
        }

        [Fact]
        public void A_forbidden_base_holds_even_when_the_class_is_required()
        {
            Assert.True(GateValue.ClassHolds(new Gate { Require = { "PauseScreen" }, Forbid = { "Screen" } }, new PauseScreen()));
        }
    }
}
