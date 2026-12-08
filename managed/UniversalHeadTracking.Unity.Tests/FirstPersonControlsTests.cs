// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class FirstPersonControlsTests
    {
        private const string Body = "schema = 1\n[first_person]\nbody = \"a.b\"\n";
        private const string Controls = "[first_person.controls]\ncontrol = \"Game.Control\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\n";

        private static FirstPersonControlsSection Parse(string extra = "") =>
            Profile.Parse(Body + Controls + extra, "controls.toml").FirstPerson.Controls;

        [Fact]
        public void The_mouse_turns_the_view_right_for_a_positive_axis_at_once()
        {
            Assert.Equal(15f, FirstPersonTurn.Turn(10f, 10f, 0.5, 0f, 150, 0.016f), 4);
            Assert.Equal(-5f, FirstPersonTurn.Turn(10f, -30f, 0.5, 0f, 150, 0.016f), 4);
        }

        [Fact]
        public void The_stick_turns_the_view_at_its_rate_over_the_frame()
        {
            Assert.Equal(15f, FirstPersonTurn.Turn(0f, 0f, 0.5, 1f, 150, 0.1f), 3);
            Assert.Equal(-7.5f, FirstPersonTurn.Turn(0f, 0f, 0.5, -0.5f, 150, 0.1f), 3);
        }

        [Fact]
        public void The_yaw_wraps_the_short_way_round()
        {
            Assert.Equal(-175f, FirstPersonTurn.Turn(175f, 10f, 1, 0f, 0, 0f), 3);
            Assert.Equal(170f, FirstPersonTurn.Turn(-175f, -15f, 1, 0f, 0, 0f), 3);
            Assert.Equal(-180f, FirstPersonTurn.Wrap(180f), 4);
        }

        [Fact]
        public void The_pitch_looks_up_for_a_positive_axis_by_the_mouse_at_once_and_the_stick_at_its_rate()
        {
            Assert.Equal(15f, FirstPersonTurn.Pitch(10f, 10f, 0.5, 0f, 150, 0.016f, 85f), 4);
            Assert.Equal(-5f, FirstPersonTurn.Pitch(10f, -30f, 0.5, 0f, 150, 0.016f, 85f), 4);
            Assert.Equal(15f, FirstPersonTurn.Pitch(0f, 0f, 0.5, 1f, 150, 0.1f, 85f), 3);
            Assert.Equal(-7.5f, FirstPersonTurn.Pitch(0f, 0f, 0.5, -0.5f, 150, 0.1f, 85f), 3);
        }

        [Fact]
        public void The_pitch_stops_at_its_limit_up_and_down_and_comes_back_at_once()
        {
            Assert.Equal(85f, FirstPersonTurn.Pitch(80f, 100f, 0.5, 1f, 150, 0.1f, 85f));
            Assert.Equal(-85f, FirstPersonTurn.Pitch(-80f, -100f, 0.5, -1f, 150, 0.1f, 85f));
            Assert.Equal(80f, FirstPersonTurn.Pitch(85f, -10f, 0.5, 0f, 150, 0.1f, 85f), 4);
        }

        [Fact]
        public void A_push_is_measured_from_straight_ahead_in_the_view_either_way_round()
        {
            Assert.Equal(0f, FirstPersonTurn.OffAheadDeg(0f, 1f), 3);
            Assert.Equal(45f, FirstPersonTurn.OffAheadDeg(0.7071f, 0.7071f), 2);
            Assert.Equal(45f, FirstPersonTurn.OffAheadDeg(-0.7071f, 0.7071f), 2);
            Assert.Equal(90f, FirstPersonTurn.OffAheadDeg(-0.3f, 0f), 3);
            Assert.Equal(135f, FirstPersonTurn.OffAheadDeg(1f, -1f), 3);
            Assert.Equal(180f, FirstPersonTurn.OffAheadDeg(0f, -0.5f), 3);
        }

        [Fact]
        public void A_push_counts_past_the_line_and_keeps_counting_until_the_margin_inside_it()
        {
            Assert.False(FirstPersonTurn.PushedPast(22f, 22.5, 5, false));
            Assert.True(FirstPersonTurn.PushedPast(23f, 22.5, 5, false));
            Assert.True(FirstPersonTurn.PushedPast(18f, 22.5, 5, true));
            Assert.False(FirstPersonTurn.PushedPast(17f, 22.5, 5, true));
            Assert.False(FirstPersonTurn.PushedPast(-1f, 22.5, 5, true));
            Assert.False(FirstPersonTurn.PushedPast(-1f, 2, 5, true));
            Assert.False(FirstPersonTurn.PushedPast(0f, 0, 5, true));
        }

        [Fact]
        public void The_keys_give_a_full_push_along_the_view_and_cancel_out()
        {
            Assert.True(FirstPersonTurn.Keys(true, false, false, false, out float across, out float along));
            Assert.Equal(0f, across);
            Assert.Equal(1f, along);
            Assert.True(FirstPersonTurn.Keys(true, false, true, false, out across, out along));
            Assert.Equal(-0.7071f, across, 3);
            Assert.Equal(0.7071f, along, 3);
            Assert.True(FirstPersonTurn.Keys(false, true, false, true, out across, out along));
            Assert.Equal(0.7071f, across, 3);
            Assert.Equal(-0.7071f, along, 3);
            Assert.False(FirstPersonTurn.Keys(true, true, false, false, out _, out _));
            Assert.False(FirstPersonTurn.Keys(false, false, true, true, out _, out _));
            Assert.False(FirstPersonTurn.Keys(false, false, false, false, out _, out _));
        }

        [Fact]
        public void The_section_reads_its_control_camera_and_mouse()
        {
            FirstPersonControlsSection c = Parse();
            Assert.Equal("Game.Control", c.ControlType);
            Assert.Equal("Update", c.Method);
            Assert.Equal("cam", c.CameraField);
            Assert.Null(c.Move);
            Assert.Equal("Mouse X", c.MouseAxis);
            Assert.Equal(0.5, c.DegreesPerUnit);
            Assert.Null(c.StickAxis);
            Assert.Null(c.MousePitchAxis);
            Assert.Null(c.StickPitchAxis);
            Assert.Null(Profile.Parse(Body, "none.toml").FirstPerson.Controls);
        }

        [Fact]
        public void The_section_reads_move_and_stick()
        {
            FirstPersonControlsSection c = Parse("method = \"Tick\"\nmove = \"state.move\"\n" +
                                                 "mouse_axis = \"MouseAxis1\"\nstick_axis = \"P1_RightX\"\nstick_degrees_per_second = 150\n");
            Assert.Equal("Tick", c.Method);
            Assert.Equal(new[] { "state", "move" }, c.Move);
            Assert.Equal("MouseAxis1", c.MouseAxis);
            Assert.Equal("P1_RightX", c.StickAxis);
            Assert.Equal(150, c.StickDegreesPerSecond);
        }

        [Fact]
        public void The_section_reads_the_pitch_axes()
        {
            FirstPersonControlsSection c = Parse("mouse_pitch_axis = \"Mouse Y\"\n");
            Assert.Equal("Mouse Y", c.MousePitchAxis);
            Assert.Null(c.StickPitchAxis);
            c = Parse("stick_axis = \"P1_RightX\"\nstick_degrees_per_second = 150\nstick_pitch_axis = \"P1_RightY\"\n");
            Assert.Null(c.MousePitchAxis);
            Assert.Equal("P1_RightY", c.StickPitchAxis);
        }

        [Theory]
        [InlineData("[first_person.controls]\ncamera = \"cam\"\ndegrees_per_unit = 0.5\n", "needs control")]
        [InlineData("[first_person.controls]\ncontrol = \"Game..C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\n", "needs control")]
        [InlineData("[first_person.controls]\ncontrol = \"Game.C.\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\n", "needs control")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ndegrees_per_unit = 0.5\n", "needs camera")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\n", "needs degrees_per_unit")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = -1\n", "needs degrees_per_unit")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nmove = \"state..move\"\n", "move must be field names")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nface = \"Game.T.flag\"\n", "unknown key 'face'")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nstick_axis = \"R\"\n", "stick_axis needs")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nstick_degrees_per_second = 90\n", "needs stick_axis")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\npitch = true\n", "unknown key 'pitch'")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nmouse_pitch_axis = \"\"\n", "mouse_pitch_axis must name")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nstick_axis = \"R\"\nstick_degrees_per_second = 90\nstick_pitch_axis = \"\"\n", "stick_pitch_axis must name")]
        [InlineData("[first_person.controls]\ncontrol = \"C\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\nstick_pitch_axis = \"RY\"\n", "stick_pitch_axis needs stick_axis")]
        public void A_bad_section_fails_naming_what_is_wrong(string section, string expected)
        {
            var e = Assert.Throws<ProfileException>(() => Profile.Parse(Body + section, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void The_controls_refuse_what_steers_the_eye_another_way()
        {
            Assert.Contains("facing is not read",
                Assert.Throws<ProfileException>(() => Profile.Parse(Body + "facing = \"camera\"\n" + Controls, "f.toml")).Message);
            Assert.Contains("up = \"body\" is not read",
                Assert.Throws<ProfileException>(() => Profile.Parse(Body + "up = \"body\"\n" + Controls, "u.toml")).Message);
            Assert.Contains("a body on $item",
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[players]\ncameras = \"find_all(Cam)\"\nindex = \"$item.Id()\"\ncount = 2\n" +
                                                                    "[first_person]\nbody = \"$item.Character()\"\n" + Controls, "i.toml")).Message);
            Assert.Contains("unity.goose.first_person",
                Assert.Throws<ProfileException>(() => Profile.Parse(Body + Controls + "[[module]]\nname = \"unity.goose.first_person\"\n", "g.toml")).Message);
            Assert.Contains("eye = \"game\" has none",
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[first_person]\neye = \"game\"\n" + Controls +
                                                                    "[[module]]\nname = \"unity.vrising.camera\"\nlook_at_up_m = 1.05\n", "e.toml")).Message);
        }
    }
}
