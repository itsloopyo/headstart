// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // The calls into Unity that these files cannot make here, read in the source.
    public class ImageEffectsWiringTests
    {
        [Fact]
        public void The_host_reads_the_drawn_view_before_anything_comes_off_the_camera()
        {
            string body = Method("Host.cs", "void AfterCameraRender(Camera cam)");
            int read = body.IndexOf("ImageEffects.Ends(cam)", StringComparison.Ordinal);
            Assert.True(read >= 0, "AfterCameraRender does not keep what the camera drew with");
            Assert.True(body.IndexOf("InStereo(", StringComparison.Ordinal) > read, "3D takes its move off first");
            Assert.True(body.IndexOf("OnPostRender(", StringComparison.Ordinal) > read, "the pose comes off first");
        }

        // A camera destroyed as it drew left the pose on itself and on every camera after it.
        [Fact]
        public void What_reading_a_camera_throws_does_not_keep_the_pose_on()
        {
            string body = Method("Host.cs", "void AfterCameraRender(Camera cam)");
            Assert.Matches(@"^\s*(//[^\n]*\n\s*)*try\s*\{[^}]*!MemberPath\.IsNull\(cam\)[^}]*ImageEffects\.Ends\(cam\);\s*\}\s*\}\s*catch \(Exception e\)\s*\{\s*LogFirst\([^;]*;\s*\}", body);
        }

        [Fact]
        public void The_host_looks_for_effects_as_the_game_goes()
        {
            string body = Method("Host.Frame.cs", "void Tick()");
            Assert.Matches(@"if \(_imageEffects\.LookNow\(\)\)\s*\{\s*foreach \(Player p in _players\) _imageEffects\.Look\(p\.Rig\);", body);
        }

        [Fact]
        public void An_effect_runs_with_the_drawn_view_on()
        {
            Assert.Matches(@"__state = Drawn\.PutOn\(cam\);", Method("Runtime/ImageEffects.cs", "void Prefix("));
            Assert.Matches(@"Drawn\.TakeOff\(__state\);", Method("Runtime/ImageEffects.cs", "Exception Finalizer("));
        }

        // One that Harmony cannot rewrite stopped the rest of the frame's work, every second.
        [Fact]
        public void An_effect_that_cannot_be_patched_is_left_out()
        {
            Assert.Matches(@"try\s*\{\s*_harmony\.Patch\([^}]*\}\s*catch \(Exception e\)\s*\{[^}]*Log\.Line\([^}]*continue;\s*\}", Method("Runtime/ImageEffects.cs", "void Patch(Type effect)"));
        }

        [Fact]
        public void An_effect_that_compares_pictures_is_left_out() =>
            Assert.Matches(@"if \(PictureHistory\.KeptBy\(type\)\)\s*\{[^}]*continue;\s*\}", Method("Runtime/ImageEffects.cs", "void Patch(Type effect)"));

        [Fact]
        public void A_scope_in_an_effect_does_not_put_the_head_on_twice()
        {
            Assert.Contains("|| ImageEffects.On(cam)) return null;", Method("Runtime/CameraRig.Scope.cs", "ScopePose ApplyScope("));
            string prefix = Method("Runtime/Scopes.cs", "void Prefix(");
            Assert.True(prefix.IndexOf("ImageEffects.Lift()", StringComparison.Ordinal) is int lift && lift >= 0
                && lift < prefix.IndexOf("rig.LiftSight()", StringComparison.Ordinal), "a clean scope sees the turned camera");
            string finalizer = Method("Runtime/Scopes.cs", "Exception Finalizer(");
            Assert.True(finalizer.IndexOf("ImageEffects.PutBack(__state.Effect)", StringComparison.Ordinal)
                > finalizer.IndexOf("rig.Reapply(", StringComparison.Ordinal), "the effect goes on without the drawn view");
        }

        [Fact]
        public void Haze_is_drawn_through_the_eyes_own_lens_in_a_headset()
        {
            Assert.Matches(@"if \(vr\) Patch\(harmony, haze, nameof\(HazeOfEye\), before: true\);", Method("Seams/TemporalEffects.cs", "public TemporalEffects("));
            string body = Method("Seams/TemporalEffects.cs", "void HazeOfEye(");
            Assert.StartsWith("if (!EyeDrawing.Inside) return;", body.TrimStart());
            Assert.Contains("Matrix4x4 lens = cam.projectionMatrix;", body);
        }

        // The Forest's fog was worked out for a centred lens in a headset, whose lenses are off centre.
        [Fact]
        public void Fog_goes_by_the_eyes_own_lens_and_a_centred_one_is_left_to_the_game()
        {
            Assert.Contains("EyeLenses.Patch(types);", Method("Seams/TemporalEffects.cs", "public TemporalEffects("));
            Assert.Matches(@"else if \(CameraOf\(from\) is Camera cam && OffCentre\(cam\)\) value = Corners\(cam\);",
                Method("Seams/EyeLenses.cs", "void SetMatrix(Material material, int id"));
            Assert.Contains("(lens.m02 != 0f || lens.m12 != 0f)", Method("Seams/EyeLenses.cs", "bool OffCentre("));
        }

        // A wall beside the player was shaded as though it leaned, the other way in each eye.
        [Fact]
        public void Ambient_shadows_go_by_the_eyes_own_lens_and_a_centred_one_is_left_to_the_game()
        {
            string body = Method("Seams/EyeLenses.cs", "Vector4 View(int id, Vector4 value");
            Assert.StartsWith("if (!EyeDrawing.Any ||", body.TrimStart());
            Assert.Contains("!OffCentre(cam)) return value;", body);
            Assert.Contains("_drawing = cam;", Method("Seams/EyeLenses.cs", "void BeforeCamera("));
            // Kept past VR, it was a camera that a level load had destroyed.
            Assert.Contains("EyeLenses.Release();", Method("Seams/TemporalEffects.cs", "void Release()"));
        }

        // Firewatch works its fog out before the eyes are drawn.
        [Fact]
        public void Fog_worked_out_ahead_is_told_of_each_eye_as_it_draws()
        {
            string host = Method("Host.cs", "void BeforeCameraRender(Camera cam)");
            Assert.True(host.IndexOf("r.OnPreRender(c)", StringComparison.Ordinal) is int eye && eye >= 0
                && eye < host.IndexOf("h._vr.BeforeCamera(c), cam", StringComparison.Ordinal), "the eye's lens is not on yet");
            Assert.Contains("EyeLenses.BeforeCamera(cam);", Method("Seams/Vr.cs", "void BeforeCamera(Camera cam)"));
            Assert.Contains("if (!EyeDrawing.Any) Early.Add(material);", Method("Seams/EyeLenses.cs", "void SetMatrix(Material material, int id"));
            // Not only for a lens that is off centre: a scope's glass is drawn after the eyes and had the right eye's fog.
            Assert.Contains("if (Early.Count == 0 || !EyeDrawing.Any || cam.orthographic) return;", Method("Seams/EyeLenses.cs", "void BeforeCamera("));
        }

        [Fact]
        public void The_dirt_on_a_lens_is_off_in_a_headset()
        {
            Assert.Matches(@"if \(vr\) Patch\(harmony, types\.Find\(""UnityEngine\.PostProcessing\.BloomComponent""\)\?\.GetMethod\(""Prepare"", new\[\] \{ typeof\(RenderTexture\), typeof\(Material\), typeof\(Texture\) \}\), nameof\(CleanLens\)\);", Method("Seams/TemporalEffects.cs", "public TemporalEffects("));
            Assert.Contains("if (EyeDrawing.Inside) __1.SetFloat(\"_Bloom_DirtIntensity\", 0f);", Method("Seams/TemporalEffects.cs", "void CleanLens("));
            // The second stack's (Green Hell, Risk of Rain 2).
            string made = Method("Seams/TemporalEffects.cs", "public TemporalEffects(");
            Assert.Contains("if (vr) _dirt = LensDirt.Of(types.Find(\"UnityEngine.Rendering.PostProcessing.Bloom\"), \"dirtIntensity\");", made);
            Assert.Contains("Patch(harmony, bloom, nameof(DirtOff), before: true);", made);
            Assert.Contains("Patch(harmony, bloom, nameof(DirtBack));", made);
            string off = Method("Seams/TemporalEffects.cs", "void DirtOff(");
            Assert.StartsWith("if (!EyeDrawing.Inside) return;", off.TrimStart());
            Assert.Contains("__state = _dirt.Get(bloom);", off);
            Assert.Contains("_dirt.Set(bloom, 0f);", off);
            Assert.Contains("if (EyeDrawing.Inside) _dirt.Set(Settings(__instance), __state);", Method("Seams/TemporalEffects.cs", "void DirtBack("));
            // URP's (PEAK), HDRP's (Shipbreaker) and Painscreek's own.
            Assert.Contains("foreach (string name in vr ? DirtInVolumes : new string[0]) AddDirt(volumes, types.Find(name), \"dirtIntensity\");", made);
            Assert.Contains("DirtInVolumes = { \"UnityEngine.Rendering.Universal.Bloom\", \"UnityEngine.Rendering.HighDefinition.Bloom\" };", Source("Seams/TemporalEffects.cs"));
            Assert.Contains("if (vr) AddDirt(_cameras, types.Find(\"SENaturalBloomAndDirtyLens\"), \"lensDirtIntensity\");", made);
            Assert.Contains("value is float strength ? strength > 0f :", Source("Seams/TemporalEffects.cs"));
        }

        // Painscreek has two of Scion's on its camera, both off at first, and setting the depth of field of one that was
        // never on throws. That ended VR for the run.
        [Fact]
        public void An_effect_that_is_off_is_left_alone() =>
            Assert.Matches(@"if \(on is Behaviour part && !part\.enabled\) return;\s*object was = m\.Get\(on\);", Method("Seams/TemporalEffects.cs", "private void Hold(Member m, UnityEngine.Object on)"));

        [Fact]
        public void Dark_edges_and_coloured_outlines_are_off_in_a_headset_only()
        {
            string made = Method("Seams/TemporalEffects.cs", "public TemporalEffects(");
            Assert.Contains("foreach (MethodInfo pass in vr ? LensPasses.In(types.Find) : new List<MethodInfo>()) Patch(harmony, pass, nameof(NoLensPass), before: true);", made);
            Assert.Contains("bool NoLensPass(RenderTexture __0, RenderTexture __1) => !EyeDrawing.Inside || GoesOnAsItCame(__0, __1);", Source("Seams/TemporalEffects.cs"));
            Assert.Contains("bool NoBlur(RenderTexture __0, RenderTexture __1) => !EyeDrawing.Any || GoesOnAsItCame(__0, __1);", Source("Seams/TemporalEffects.cs"));
            Assert.Matches(@"RenderTextures\.Copy\(from, to\);\s*return false;", Method("Seams/TemporalEffects.cs", "bool GoesOnAsItCame("));
            // Scion's switches.
            Assert.Contains("for (int i = 0; vr && i < LensOnCamera.GetLength(0); i++) Add(_cameras, types.Find(LensOnCamera[i, 0]), LensOnCamera[i, 1], \"lens\");", made);
            foreach (string scion in new[] { "ScionPostProcess", "ScionPostProcessNoTonemap" })
            {
                Assert.Contains("{ \"ScionEngine." + scion + "\", \"vignette\" },", Source("Seams/TemporalEffects.cs"));
                Assert.Contains("{ \"ScionEngine." + scion + "\", \"chromaticAberration\" },", Source("Seams/TemporalEffects.cs"));
                Assert.Contains("{ \"ScionEngine." + scion + "\", \"depthOfField\" },", Source("Seams/TemporalEffects.cs"));
            }
        }

        // Zeepkist's sky had a faint box in each eye (2026-12-28). In 3D on a screen as well. With the effect's own switch
        // off instead, it drew its light onto the screen: over the HUD, and the results' buttons lost their text (2026-12-31).
        [Fact]
        public void Volumetric_light_is_not_mixed_with_the_other_eyes()
        {
            string effects = Source("Seams/TemporalEffects.cs");
            Assert.DoesNotContain("TemporalSampling", effects);
            Assert.Contains("Patch(harmony, _light?.Before, nameof(LightAnew), before: true);", Method("Seams/TemporalEffects.cs", "public TemporalEffects("));
            Assert.Contains("if (EyeDrawing.Any) _light.Restart(__instance);", effects);
        }

        [Fact]
        public void A_cameras_own_anti_aliasing_is_taken_off()
        {
            Assert.Contains("for (int i = 0; i < OnCamera.GetLength(0); i++) Add(_cameras, types.Find(OnCamera[i, 0]), OnCamera[i, 1], \"anti-aliasing\");",
                Method("Seams/TemporalEffects.cs", "public TemporalEffects("));
        }

        // YAPYAP's, in 3D on a screen as the game has them.
        [Fact]
        public void The_dark_edges_of_Beautify_are_off_while_a_headsets_eyes_are_drawn()
        {
            string made = Method("Seams/TemporalEffects.cs", "public TemporalEffects(");
            Assert.Contains("if (vr) _edges = BeautifyEdges.Of(types.Find);", made);
            Assert.Contains("Patch(harmony, reader, nameof(EdgesOff), before: true);", made);
            Assert.Contains("Patch(harmony, reader, nameof(EdgesBack), always: true);", made);
            Assert.Contains("finalizer: always ? ours : null);", Source("Seams/TemporalEffects.cs"));
            Assert.Contains("void EdgesOff(ref BeautifyEdges.Taken __state) => __state = EyeDrawing.Inside ? _edges.TakeOff() : null;", Source("Seams/TemporalEffects.cs"));
            Assert.Contains("void EdgesBack(BeautifyEdges.Taken __state) => _edges.PutBack(__state);", Source("Seams/TemporalEffects.cs"));
        }

        // Below Zero's craft stood up to 42 degrees to the left of the view (2026-12-27).
        [Fact]
        public void The_view_turns_all_the_way_with_a_camera_that_the_game_turns_itself()
        {
            string draws = Method("Host.Vr.cs", "void DrawVr(");
            int carried = draws.IndexOf("_rig.InsideCarried = _carriedHold.Holds(VrCarried(), Time.time);", StringComparison.Ordinal);
            Assert.True(carried >= 0 && carried < draws.IndexOf("_rig.LeanBasis()", StringComparison.Ordinal), "the eyes are drawn before it is known");
            Assert.Contains("_profile.Reticle != null && !InsideCarried)", Method("Runtime/CameraRig.cs", "Quaternion LeanBasis("));
            Assert.Contains("catch (Exception e)", Method("Host.Vr.cs", "bool VrCarried("));
            Assert.Contains("_rig.InsideCarried = _rig.Inside && _carriedHold.Holds(VrCarried(), Time.time);", Method("Host.Frame.cs", "void Frame("));
            Assert.Contains("_carriedHold = new CarriedHold(1f);", Source("Host.Vr.cs"));
            Assert.Contains("if (_profile.Vr.Ground != null) Vr.StandOn(_rig.Inside ? VrGround() : null);", Method("Host.Frame.cs", "void Frame("));
            // In a jump there is no ground, which is no fault to log.
            Assert.Contains("if (v.Status == PathStatus.Null) return null;", Method("Host.Vr.cs", "Transform VrGround("));
        }

        // Zooming Outer Wilds' signalscope put the player out of the game and onto the flat screen (2026-12-28).
        [Fact]
        public void A_flat_only_gate_stands_aside_in_a_headset_and_a_scope_in_the_glass_looks_along_the_aim()
        {
            string frame = Method("Host.Frame.cs", "void Frame(");
            int said = frame.IndexOf("_gates.InHeadset = _vr.KnowsHead;", StringComparison.Ordinal);
            Assert.True(said >= 0 && said < frame.IndexOf("SharedHolds(cam,", StringComparison.Ordinal), "the gates are read before they know of the headset");
            Assert.StartsWith("if (GateValue.StandsAside(g, InHeadset)) return null;", Method("Runtime/Gates.cs", "string Check(").TrimStart());
            Assert.Contains("return GateValue.CutscenePasses(g, Settings.CutscenesTracked, InHeadset) ? null : held;", Method("Runtime/Gates.cs", "string Check("));
            Assert.Contains("if (self._rig.Inside && self.LooksThroughGlass()) return;", Method("Runtime/Scopes.cs", "void DirectionPostfix("));
            Assert.Contains("LooksThroughGlass = () => _gates.AllTruthy(_profile.Vr.Glass),", Source("Host.cs"));
        }

        // Painscreek's eye adaptation made its meshes again for the glass and for the eyes, in every frame (2026-12-28).
        [Fact]
        public void The_glass_gets_the_fields_of_its_own_and_gives_them_back()
        {
            Assert.Contains("new PerEye(_profile.Stereo.PerEye, _profile.Stereo.PerEyeTextures, _profile.Stereo.PerEyeRestart, _profile.Vr.GlassFields, _types)", Source("Host.cs"));
            string take = Method("Runtime/PerEye.cs", "void TakeGlass(");
            Assert.Contains("if (Take(_kinds, cameras, _glasses, true,", take);
            Assert.Contains("Take(_glassKinds, cameras, _glasses, false,", take);
            Assert.Contains("_glassTextures?.Take();", take);
            Assert.Matches(@"if \(Take\(_kinds, cameras, _rights, true,.*\)\) _rightTextures\?\.Clear\(\);\s*_rightTextures\?\.Take\(\);", Method("Runtime/PerEye.cs", "void TakeRight("));
            Assert.Contains("&& !sets[i].Fields.Outdated) continue;", Method("Runtime/PerEye.cs", "bool Take("));
            Assert.Contains("new OwnFields(on, kind.Fields, fromLeft, kind.Restart)", Method("Runtime/PerEye.cs", "bool Take("));
            Assert.Contains("_rightTextures?.GiveBack(", Method("Runtime/PerEye.cs", "void GiveBack("));
            Assert.Contains("_glassTextures?.GiveBack(", Method("Runtime/PerEye.cs", "void GiveBack("));
            Assert.Contains("s.Of == kind && ReferenceEquals(s.Fields.On, on)", Source("Runtime/PerEye.cs"));
            Assert.Contains("value is RenderTexture || value is Mesh", Source("Runtime/PerEye.cs"));
            string glass = Method("Seams/Vr.cs", "void DrawGlass(");
            int own = glass.IndexOf("PerEye.TakeGlass(seen);", StringComparison.Ordinal);
            Assert.True(own >= 0 && own < glass.IndexOf("DrawViews(", StringComparison.Ordinal), "the glass is drawn with the eyes' own");
            Assert.Matches(@"finally\s*\{[\s\S]*PerEye\.GiveBack\(\);", Method("Seams/Vr.cs", "bool DrawEyes("));
        }

        [Fact]
        public void The_IL2CPP_backend_treats_a_flat_only_gate_and_the_glass_the_same_way()
        {
            string backend = Source("../../native/unity-il2cpp/src/backend.cpp"), gates = Source("../../native/unity-il2cpp/src/gates.cpp");
            string frame = backend.Substring(backend.IndexOf("    void Frame() {", StringComparison.Ordinal));
            int said = frame.IndexOf("gates_.SayHeadset(vr_->KnowsHead());", StringComparison.Ordinal);
            Assert.True(said >= 0 && said < frame.IndexOf("gates_.GameHeld(", StringComparison.Ordinal), "the gates are read before they know of the headset");
            Assert.Matches(@"std::string Gates::Check\([^{]*\{\s*if \(profile::StandsAside\(g, inHeadset_\)\) return \{\};", gates);
            // By which native/common's CutsceneLifted keeps a player in a headset off a cutscene's camera.
            Assert.Contains("::uht::vr::gHeadsetUp.store(inHeadset,", Source("../../native/unity-il2cpp/src/gates.h"));
            Assert.Contains("if (gates_.AllTruthy(profile_.vr.glass)) return false;", backend);
            // A long look through a scope became the field of view that GameFov measures the hip from.
            Assert.Contains("const bool scoped = vr_->Up() && gates_.AllTruthy(profile_.vr.glass);", backend);
            Assert.Contains("fov_.Draw(fov.deg, flying || !held.empty() || scoped ||", backend);
        }

        // The Forest crashed as it closed from full screen (2026-12-27): native/unity/src/quit.h.
        [Fact]
        public void The_window_is_kept_from_DPI_changes_while_the_game_quits_and_no_longer()
        {
            Assert.Contains("LeaveDpiToWindows();", Method("Host.cs", "void OnApplicationQuit()"));
            Assert.Matches(@"_quitting = true;", Method("Host.cs", "void OnApplicationQuit()"));
            Assert.Matches(@"if \(_quitting\)\s*\{[^}]*_quitting = false;\s*GiveDpiBack\(\);\s*\}", Method("Host.cs", "void Update()"));
        }

        private static string Method(string file, string signature)
        {
            string source = Source(file);
            Match m = Regex.Match(source, Regex.Escape(signature) + @"[^{;]*\{(.*?)\n        \}", RegexOptions.Singleline);
            Assert.True(m.Success, file + " has no " + signature);
            return m.Groups[1].Value;
        }

        private static string Source(string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", file))).Replace("\r\n", "\n");
    }
}
