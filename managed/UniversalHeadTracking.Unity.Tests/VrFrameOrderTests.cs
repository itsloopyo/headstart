// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class VrFrameOrderTests
    {
        private static string SourcePath([CallerFilePath] string here = "") =>
            Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", "Host.Vr.cs"));

        private static string Source() => File.ReadAllText(SourcePath());

        // Handing a picture over moves the HUD's panel to where the next frame has it (native/common/src/unity_vr_frames.cpp,
        // Queue). With hold = "frame" the camera keeps the panel's view until the host's next LateUpdate, and what the game's
        // scripts put on the HUD before that was off by as far as the panel swings in a frame when the view was held first.
        [Fact]
        public void TheHudsViewIsHeldOnlyOnceThePictureHasGoneOut()
        {
            Match draw = Regex.Match(Source(), @"void DrawVr\(\)\s*\{(.*?)\n        \}", RegexOptions.Singleline);
            Assert.True(draw.Success, "Host.Vr.cs has no DrawVr");
            string body = draw.Groups[1].Value;
            int shown = body.IndexOf("_vr.ShowWorld(", StringComparison.Ordinal);
            Assert.True(shown >= 0, "DrawVr hands no picture over");
            Assert.True(body.IndexOf("_rig.Hold()", StringComparison.Ordinal) > shown, "DrawVr holds the view before the picture has gone out");
        }

        // [vr] eye_offset_m moves the player's eyes and not the aim: the shot leaves from the game's camera.
        [Fact]
        public void AnEyeOffsetLeavesTheAimOnTheGamesCamera()
        {
            string host = Source();
            Assert.Contains("_rig.Clean(out Vector3 from, out Quaternion rotation);", host);
            Assert.Contains("_aim.VrPoint(from, rotation * Vector3.forward, scale)", host);
            Assert.Contains("new Vr.Glass { From = from,", host);
            Assert.Contains("_vr.SightOf(hud, from + level * _vrRest,", host);
            string eyes = Read("..", "UniversalHeadTracking.Unity", "Seams", "Vr.cs");
            Assert.Contains("Place(eye, ref from, ref level, ref lean, scale, out _placed[eye])", eyes);
            Assert.Contains("lean += rest;", eyes);
        }

        // How much higher the player has their eyes is stopped by itself, before the lean, and what is left of it is what the
        // HUD's panel goes by. A low ceiling took a lean to the side with it when one clamp had both.
        [Fact]
        public void TheRaiseIsStoppedBeforeTheLeanAndSaidBeforeTheEyesAreDrawn()
        {
            string host = Source();
            int stopped = host.IndexOf("one.Lean.Collide(lean, ref _vrRest, ref raise,", StringComparison.Ordinal);
            int said = host.IndexOf("Vr.RaisedBy(raise / scale);", StringComparison.Ordinal);
            int drawn = host.IndexOf("_vr.DrawEyes(", StringComparison.Ordinal);
            Assert.True(stopped > 0 && said > stopped && drawn > said);
            string lean = Read("..", "UniversalHeadTracking.Unity", "Runtime", "LeanCollision.cs");
            int raise = lean.IndexOf("Stopped(_raise, eye + rise,", StringComparison.Ordinal), then = lean.IndexOf("Stopped(_clamp, stands,", StringComparison.Ordinal);
            Assert.True(raise > 0 && then > raise);
        }

        // Unity 4's frame tick is inside its camera loop, where a camera that has just been turned on does not draw. The one
        // that clears never did, and the headset's HUD was the last frame 3D had left on the screen (Tesla Effect, 2026-12-30).
        [Fact]
        public void TheScreenIsClearedWhereTheClearingCameraComesTooLate()
        {
            Assert.Contains("TickBeforeCameras => false;", Read("..", "UniversalHeadTracking.Unity.Legacy", "Seams", "Engine.cs"));
            Match clear = Regex.Match(Read("..", "UniversalHeadTracking.Unity", "Seams", "ScreenCameras.cs"), @"void ClearAt\(.*?\n        \}", RegexOptions.Singleline);
            Assert.True(clear.Success, "ScreenCameras.cs has no ClearAt");
            Assert.Contains("if (!Engine.TickBeforeCameras) RenderTextures.ClearScreen();", clear.Value);
        }

        // In a headset the cameras stay clean until the eyes are drawn, so `drawing` is false and the rig's DeltaRotation is no
        // turn at all. What turns the character's head went by those, and in PEAK it stayed still in VR (2026-12-30).
        [Fact]
        public void TheCharactersHeadTurnsInAHeadset()
        {
            string frame = File.ReadAllText(Path.Combine(Path.GetDirectoryName(SourcePath()), "Host.Frame.cs"));
            Assert.Contains("bool headTurns = drawing || (_rig.Inside && !_vrFlat);", frame);
            Assert.Contains("_body.TurnHead(headTurns);", frame);
            Assert.Contains("_online?.Update(headTurns);", frame);
            Assert.Contains("m.LateUpdate(headTurns, head);", frame);

            string rig = Read("..", "UniversalHeadTracking.Unity", "Runtime", "CameraRig.cs");
            Match turn = Regex.Match(rig, @"public Quaternion HeadTurn\s*\{(.*?)\n        \}", RegexOptions.Singleline);
            Assert.True(turn.Success, "CameraRig.cs has no HeadTurn");
            Assert.Contains("if (!Inside || DrawsEye) return DeltaRotation;", turn.Groups[1].Value);
            Assert.Contains("Quaternion looks = SeenInside(false).Turn;", turn.Groups[1].Value);
            Assert.Contains("return looks * Quaternion.Inverse(clean);", turn.Groups[1].Value);
            Assert.Contains("SeenInside(false).Turn * Quaternion.Inverse(LeanBasis());", rig);
            Assert.True(frame.IndexOf("bool nearEye = ", StringComparison.Ordinal) < frame.IndexOf("_body.TurnHead(headTurns);", StringComparison.Ordinal), "the head's turn moves the swoop on before the head's size is settled");

            Assert.Contains("Scale(h.PitchesWithView ? _rig.HeadTurn : _rig.HeadTurnFromLevel, (float)h.Multiplier)", Read("..", "UniversalHeadTracking.Unity", "Runtime", "Body.cs"));
            Assert.Contains("_rig.HeadTurn * clean", Read("..", "UniversalHeadTracking.Unity", "Runtime", "Online.cs"));
            Assert.Contains("Scale(Context.Rig.HeadTurn, _multiplier)", Read("..", "UniversalHeadTracking.Unity", "Runtime", Path.Combine("Modules", "PhotonHeads.cs")));
        }

        [Fact]
        public void TheCharactersHeadTurnsInAHeadsetInAnIl2cppGame()
        {
            string backend = File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(SourcePath()), "..", "..", "native", "unity-il2cpp", "src", "backend.cpp")));
            Match inside = Regex.Match(backend, @"\n        if \(inside_\.Now\(\)\) \{(.*?)\n        \}", RegexOptions.Singleline);
            Assert.True(inside.Success, "backend.cpp has no branch for a player who is inside");
            Assert.Contains("vr_->SightOf(false, cleanPosition_, level, scale).at.rotation, Inverse(cleanRotation_)", inside.Groups[1].Value);
            Assert.Contains("body_->TurnHead(cam, animator, known, turn);", inside.Groups[1].Value);
        }

        private static string Read(string up, string project, string folder, string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), up, project, folder, file)));
    }
}
