// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Profiles
{
    public sealed partial class Profile
    {
        public static Profile Parse(string text, string source)
        {
            TomlTable doc;
            try
            {
                doc = Toml.Parse(text);
            }
            catch (TomlException e)
            {
                throw new ProfileException(source, e.Message);
            }
            var r = new Reader(source);
            r.OnlyKeys(doc, "the file", "schema", "game", "gates", "gate", "camera", "apply", "aim", "reticle", "collision", "zoom",
                "follow", "ads", "weapon", "absent", "position", "axes", "hotkeys", "head", "scope", "hide", "put_away", "widescreen", "first_person", "view", "module", "scale", "camera_yaw", "players", "online", "backdrop", "stereo", "vr");
            if (!(doc["schema"] is long schema) || schema != 1) r.Fail("schema must be 1");

            var p = new Profile { Source = source };
            ParseView(r, doc, p);
            ParseGame(r, doc, p);
            ParseBuiltInGates(r, doc, p);
            ParseGates(r, doc, p);
            ParseScales(r, doc, p);
            ParseCameraYaw(r, doc, p);
            ParsePlayers(r, doc, p);
            ParseCamera(r, doc, p);
            ParseApply(r, doc, p);
            ParseAim(r, doc, p);
            ParseReticle(r, doc, p);
            ParseCollision(r, doc, p);
            ParseZoom(r, doc, p);
            ParseFollows(r, doc, p);
            ParseAds(r, doc, p);
            ParseWeapon(r, doc, p);
            ParseAbsent(r, doc, p);
            ParsePosition(r, doc, p);
            ParseAxes(r, doc, p);
            ParseHotkeys(r, doc, p);
            ParseHead(r, doc, p);
            ParseScopes(r, doc, p);
            ParseHide(r, doc, p);
            ParsePutAway(r, doc, p);
            ParseWidescreen(r, doc, p);
            ParseStereo(r, doc, p);
            ParseVr(r, doc, p);
            ParseFirstPerson(r, doc, p);
            TomlTable online = r.Table(doc, "online");
            if (online != null) p.Online = ParseOnline(r, online);
            ParseBackdrop(r, doc, p);
            if (p.FirstPerson == null && p.Hotkeys.FirstPerson.Length > 0) r.Fail("[hotkeys] first_person needs a [first_person] section");
            ParseModules(r, doc, p);
            CheckAcrossSections(r, p);
            return p;
        }

        private static void ParseView(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "view");
            if (t == null) return;
            r.OnlyKeys(t, "[view]", "yaw_mode", "keep_game_fov");
            string yaw = r.String(t, "yaw_mode", null);
            if (yaw != null && yaw != "camera" && yaw != "world") r.Fail("[view] yaw_mode must be camera or world, not " + yaw);
            if (yaw != null) p.WorldSpaceYaw = yaw == "world";
            p.KeepGameFov = r.String(t, "keep_game_fov", null);
            if (p.KeepGameFov != null && p.KeepGameFov.Trim().Length == 0)
                r.Fail("[view] keep_game_fov must say why the game's own field of view is kept");
        }

        private static void ParseGame(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "game");
            if (t == null) return;
            // The store ids, gamesdb and [game.direct_start] are Headstart's, for starting the game and
            // finding its box art, local_players is Headstart's account of the players on one PC
            // (crates/headstart-core/src/catalog/declaration.rs), seated keeps the height a player sets for VR from the game,
            // seen_in has the Games page list the game with 3D
            // or VR on, stereo_args is what Play starts it with then, and online_warning, online_advice and online_mode are the warning
            // Headstart shows before it loads (src-tauri/src/online.rs); the backend has no use for
            // them, and Headstart checks the table's keys.
            r.OnlyKeys(t, "[game]", "name", "exe", "also_exe", "product", "files", "engine", "anticheat", "no_anticheat", "crosshair", "culling", "weapon", "prerelease", "steam", "epic",
                "gog", "microsoft", "ubisoft", "gamesdb", "direct_start", "local_players", "seated", "seen_in", "stereo_args", "steam_flat_option", "online_warning", "online_advice", "online_mode");
            string prerelease = r.String(t, "prerelease", null);
            if (prerelease != null && prerelease.Trim().Length == 0)
                r.Fail("[game] prerelease must say what is still wrong with the profile");
            // What becomes of a crosshair no [reticle] places; Headstart's tests read it
            // (crates/headstart-core/src/catalog.rs parse_crosshair), the backend checks its form.
            string crosshair = r.String(t, "crosshair", null);
            if (crosshair != null && !CrosshairDeclarationValid(crosshair))
                r.Fail("[game] crosshair must be \"none: <why the game has no crosshair>\" or \"backend: <source file>: <how the backend moves it>\", not \"" + crosshair + "\"");
            // How nothing the head turns to is culled; Headstart's tests read it
            // (crates/headstart-core/src/catalog.rs parse_culling), the backend checks its form.
            string culling = r.String(t, "culling", null);
            if (culling != null && !CullingDeclarationValid(culling))
                r.Fail("[game] culling must be \"backend: <source file>: <how the pose reaches what decides visibility>\", \"proven: <captures at head yaw +-60 and pitch +45>\" or \"unproven: <what is known>\", not \"" + culling + "\"");
            // How the held gun and arms are drawn; Headstart's tests read it
            // (crates/headstart-core/src/catalog.rs parse_weapon), the backend checks its form.
            string weapon = r.String(t, "weapon", null);
            if (weapon != null && !WeaponDeclarationValid(weapon))
                r.Fail("[game] weapon must be \"none: <why no held gun or arms are in view>\", \"world: <evidence the gun is drawn with the world's projection>\" or \"backend: <source file>: <how the backend corrects the gun>\", not \"" + weapon + "\"");
            string engine = r.String(t, "engine", Engine);
            if (engine != Engine) r.Fail("[game] engine is " + engine + ", and this is the " + Engine + " backend");
            p.Name = r.String(t, "name", "");
            string exe = r.String(t, "exe", null);
            if (exe != null) p.Exes.Add(exe);
            p.Exes.AddRange(r.Strings(t, "also_exe"));
            p.Product = r.String(t, "product", "");
            p.Files = r.Strings(t, "files");
            foreach (string f in p.Files)
            {
                if (!FilesPathValid(f))
                    r.Fail("[game] files entry '" + f + "' is not a path from the executable's folder (names separated by /, with any '..' first)");
            }
            if (t.Contains("anticheat"))
            {
                p.AntiCheat = r.Strings(t, "anticheat");
                for (int i = 0; i < p.AntiCheat.Count; i++)
                {
                    string name = p.AntiCheat[i];
                    if (Array.IndexOf(AntiCheats, name) < 0)
                        r.Fail("[game] anticheat '" + name + "' is not one of " + string.Join(", ", AntiCheats) + " (an empty list is none)");
                    if (p.AntiCheat.IndexOf(name) < i) r.Fail("[game] anticheat names '" + name + "' twice");
                }
            }
        }

        private static void ParseBuiltInGates(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "gates");
            if (t == null) return;
            r.OnlyKeys(t, "[gates]", "cursor", "cursor_unless", "paused", "scenes");
            p.CursorGate = r.Bool(t, "cursor", true);
            p.CursorUnless = r.Paths(t, "cursor_unless");
            p.PausedGate = r.Bool(t, "paused", true);
            if (t.Contains("scenes")) p.Scenes = r.Strings(t, "scenes");
        }

        private static void ParseGates(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable g in r.TableArray(doc, "gate"))
            {
                Gate gate = ParseGate(r, g, "[[gate]]", "pvp", "cutscene", "conversation", "flat_only");
                gate.Pvp = r.Bool(g, "pvp", false);
                gate.Cutscene = r.Bool(g, "cutscene", false);
                gate.Conversation = r.Bool(g, "conversation", false);
                gate.FlatOnly = r.Bool(g, "flat_only", false);
                if (gate.Pvp && gate.FlatOnly) r.Fail("a [[gate]] marked pvp holds where another player could be fought, in a headset too, so it is not marked flat_only too");
                if (gate.Conversation && !gate.Cutscene) r.Fail("a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too");
                if (gate.Pvp && gate.Cutscene) r.Fail("a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too");
                p.Gates.Add(gate);
            }
            if (!p.PvpGatesHold) p.PvpGatesLifted = p.Gates.RemoveAll(gate => gate.Pvp);
        }

        private static void ParseScales(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable g in r.TableArray(doc, "scale"))
            {
                var s = new PoseScale { When = ParseGate(r, g, "[[scale]]", "factor") };
                if (!g.Contains("factor")) r.Fail("a [[scale]] needs a factor");
                s.Factor = r.Number(g, "factor", 1);
                if (!(s.Factor >= 0 && s.Factor < 1)) r.Fail("[[scale]] factor must be 0 or above and below 1");
                p.Scales.Add(s);
            }
        }

        // native/unity-il2cpp/src/profile.cpp ReadCameraYaw refuses the same.
        private static void ParseCameraYaw(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable t in r.TableArray(doc, "camera_yaw"))
            {
                Gate g = ParseGate(r, t, "[[camera_yaw]]", "pvp", "cutscene", "conversation");
                bool pvp = r.Bool(t, "pvp", false);
                bool cutscene = r.Bool(t, "cutscene", false);
                if (r.Bool(t, "conversation", false) && !cutscene) r.Fail("a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too");
                if (pvp && cutscene) r.Fail("a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too");
                if (pvp || cutscene) r.Fail("[[camera_yaw]] " + g.Path + ": pvp and cutscene mark what holds the pose, which camera yaw does not");
                bool item = ReadsItem(g.Path) || g.Unless.Exists(ReadsItem) || g.UnlessAny.Exists(ReadsItem);
                if (item) r.Fail("[[camera_yaw]] " + g.Path + ": $item is a [players] item, which camera yaw does not read");
                p.CameraYaw.Add(g);
            }
        }

        private static void ParsePlayers(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "players");
            if (t == null) return;
            r.OnlyKeys(t, "[players]", "cameras", "index", "count", "camera", "first", "reticle");
            p.Players = new PlayersSection
            {
                Cameras = r.Path(t, "cameras"),
                Index = r.Path(t, "index"),
                Camera = r.PathOrPaths(t, "camera"),
                Reticle = r.Path(t, "reticle"),
            };
            if (p.Players.Cameras == null || p.Players.Index == null) r.Fail("[players] needs cameras and index");
            if (t["camera"] != null && p.Players.Camera.Count == 0) r.Fail("[players] camera is an empty list: give one path or several, or leave it out to take the item as the camera");
            double count = r.Number(t, "count", 0);
            if (!(count >= 2 && count <= 8) || count != Math.Floor(count)) r.Fail("[players] count must be a whole number from 2 to 8");
            p.Players.Count = (int)count;
            double first = r.Number(t, "first", 0);
            if (!(first == 0 || first == 1)) r.Fail("[players] first must be 0 or 1, the index player one reads");
            p.Players.First = (int)first;
        }

        private static void ParseCamera(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "camera");
            if (t == null) return;
            r.OnlyKeys(t, "[camera]", "path", "else_main", "mirror", "mirror_local", "mirror_turn", "children", "min_near_clip_m");
            p.Camera.Path = r.PathOrPaths(t, "path");
            if (t["path"] != null && p.Camera.Path.Count == 0) r.Fail("[camera] path is an empty list: give one path or several, or leave it out to track Camera.main");
            p.Camera.ElseMain = r.Bool(t, "else_main", false);
            if (p.Camera.ElseMain && p.Camera.Path.Count == 0) r.Fail("[camera] else_main needs a path to fall back from");
            p.Camera.Mirror = r.Paths(t, "mirror");
            p.Camera.MirrorLocal = r.Paths(t, "mirror_local");
            p.Camera.MirrorTurn = r.Paths(t, "mirror_turn");
            p.Camera.Children = r.Bool(t, "children", false);
            p.Camera.MinNearClip = r.Number(t, "min_near_clip_m", 0);
            if (p.Camera.MinNearClip < 0) r.Fail("[camera] min_near_clip_m must not be below 0");
        }

        private static void ParseApply(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "apply");
            if (t == null) return;
            r.OnlyKeys(t, "[apply]", "mode", "hold", "pose_first");
            p.Apply.PoseFirst = r.Bool(t, "pose_first", false);
            string mode = r.String(t, "mode", null);
            string hold = r.String(t, "hold", "render");
            if (hold != "render" && hold != "frame" && hold != "tick") r.Fail("[apply] hold must be render, frame or tick, not " + hold);
            p.Apply.HoldFrame = hold == "frame";
            p.Apply.HoldTick = hold == "tick";
            if (p.Apply.HoldFrame && mode != "view_matrix") r.Fail("[apply] hold = \"frame\" needs mode = \"view_matrix\": a held transform would move the aim");
            if (p.Apply.HoldTick && mode != "transform" && mode != "transform_relative") r.Fail("[apply] hold = \"tick\" needs mode = \"transform\" or \"transform_relative\": it says when the transform pose goes on");
            switch (mode)
            {
                case null: break;
                case "view_matrix": p.Apply.Mode = ApplyMode.ViewMatrix; break;
                case "transform": p.Apply.Mode = ApplyMode.Transform; break;
                case "transform_relative": p.Apply.Mode = ApplyMode.TransformRelative; break;
                default: r.Fail("[apply] mode must be view_matrix, transform or transform_relative, not " + mode); break;
            }
        }

        private static void ParseAim(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "aim");
            if (t == null) return;
            r.OnlyKeys(t, "[aim]", "layers", "exclude_layers", "mask", "triggers", "trigger_layers", "min_distance_m", "max_distance_m", "skip", "target");
            p.Aim.Layers = r.Strings(t, "layers");
            p.Aim.ExcludeLayers = r.Strings(t, "exclude_layers");
            p.Aim.Mask = r.PathOrPaths(t, "mask");
            if (p.Aim.Mask.Count > 0 && p.Aim.Layers.Count > 0) r.Fail("[aim] takes layers or mask, not both");
            p.Aim.Triggers = r.Bool(t, "triggers", false);
            p.Aim.TriggerLayers = r.Strings(t, "trigger_layers");
            if (p.Aim.Triggers && p.Aim.TriggerLayers.Count > 0) r.Fail("[aim] takes triggers = true (every trigger) or trigger_layers, not both");
            p.Aim.MinDistanceM = r.Number(t, "min_distance_m", p.Aim.MinDistanceM);
            p.Aim.MaxDistanceM = r.Number(t, "max_distance_m", p.Aim.MaxDistanceM);
            if (!(p.Aim.MinDistanceM >= 0) || !(p.Aim.MaxDistanceM > p.Aim.MinDistanceM))
                r.Fail("[aim] needs 0 <= min_distance_m < max_distance_m");
            p.Aim.Skip = r.Path(t, "skip");
            p.Aim.Target = r.Path(t, "target");
            if (p.Players?.Reticle != null && (p.Aim.Skip != null || p.Aim.Target != null))
                r.Fail("[aim] skip and target read player one's state, so they cannot aim the other players' [players] reticle");
        }

        private static void ParseReticle(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "reticle");
            if (t == null) return;
            r.OnlyKeys(t, "[reticle]", "elements", "hide", "dot", "distance_m", "pointer", "pointer_method", "ui_camera", "placed", "imgui", "keep_between_frames");
            p.Reticle = new ReticleSection
            {
                Elements = r.Paths(t, "elements"),
                Placed = r.Paths(t, "placed"),
                Hide = r.Paths(t, "hide"),
                Imgui = r.Strings(t, "imgui"),
                Dot = r.Bool(t, "dot", false),
                DistanceM = r.Number(t, "distance_m", 100),
            };
            string uiCamera = r.String(t, "ui_camera", null);
            if (uiCamera != null) p.Reticle.UiCamera = r.ParsePath(uiCamera, "[reticle] ui_camera");
            if (!(p.Reticle.DistanceM > 0)) r.Fail("[reticle] distance_m must be above 0");
            foreach (string m in p.Reticle.Imgui)
            {
                int at = m.LastIndexOf('.');
                if (at <= 0 || at == m.Length - 1) r.Fail("[reticle] imgui " + m + " must be Type.Method, a method that draws the crosshair in OnGUI");
            }
            string pointer = r.String(t, "pointer", null);
            string pointerMethod = r.String(t, "pointer_method", null);
            if (pointer != null || pointerMethod != null)
            {
                int dot = pointer == null ? -1 : pointer.LastIndexOf('.');
                if (dot <= 0 || dot == pointer.Length - 1)
                    r.Fail("[reticle] pointer must be Type.field, the field the game draws its pointer from");
                if (string.IsNullOrEmpty(pointerMethod) || pointerMethod.IndexOf('.') >= 0)
                    r.Fail("[reticle] pointer needs pointer_method, the name of the method on its type that draws the pointer");
                p.Reticle.PointerType = pointer.Substring(0, dot);
                p.Reticle.PointerField = pointer.Substring(dot + 1);
                p.Reticle.PointerMethod = pointerMethod;
            }
            if (p.Reticle.UiCamera != null && p.Reticle.Elements.Count == 0 && p.Reticle.Placed.Count == 0)
                r.Fail("[reticle] ui_camera is the camera that draws the elements, so it needs elements or placed");
            if (p.Reticle.Elements.Count == 0 && p.Reticle.Placed.Count == 0 && p.Reticle.Imgui.Count == 0 && !p.Reticle.Dot && p.Reticle.PointerType == null)
                r.Fail("[reticle] needs elements, placed, imgui, a pointer, or dot = true");
            p.Reticle.KeepBetweenFrames = r.Bool(t, "keep_between_frames", false);
            if (p.Reticle.KeepBetweenFrames)
            {
                if (p.Reticle.Elements.Count == 0) r.Fail("[reticle] keep_between_frames keeps the elements' move between frames, so it needs elements");
                if (p.Reticle.Placed.Count > 0) r.Fail("[reticle] keep_between_frames cannot go with placed: the game places those parts under unmoved parents, so the elements go back after each frame");
                if (p.Reticle.UiCamera != null) r.Fail("[reticle] keep_between_frames is for uGUI elements, not ones drawn by a ui_camera");
            }
        }

        private static void ParseCollision(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "collision");
            if (t == null) return;
            r.OnlyKeys(t, "[collision]", "enabled", "radius_cm", "layers", "exclude_layers", "mask", "skip", "solid_to");
            CollisionSection c = p.Collision;
            c.Enabled = r.Bool(t, "enabled", c.Enabled);
            c.RadiusCm = r.Number(t, "radius_cm", c.RadiusCm);
            if (!(c.RadiusCm > 0)) r.Fail("[collision] radius_cm must be above 0");
            c.Layers = r.Strings(t, "layers");
            c.ExcludeLayers = r.Strings(t, "exclude_layers");
            c.Mask = r.PathOrPaths(t, "mask");
            if (c.Mask.Count > 0 && c.Layers.Count > 0) r.Fail("[collision] takes layers or mask, not both");
            c.Skip = r.Path(t, "skip");
            c.SolidTo = r.String(t, "solid_to", null);
            if (c.SolidTo == "") r.Fail("[collision] solid_to must name a layer");
        }

        private static void ParseZoom(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "zoom");
            if (t == null) return;
            r.OnlyKeys(t, "[zoom]", "enabled", "base");
            p.Zoom.Enabled = r.Bool(t, "enabled", true);
            p.Zoom.Base = r.Path(t, "base");
        }

        private static void ParseFollows(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable f in r.TableArray(doc, "follow"))
            {
                r.OnlyKeys(f, "[[follow]]", "component", "multiplier", "stage", "light");
                var follow = new Follow { Component = r.Path(f, "component"), Light = r.Bool(f, "light", true) };
                string stage = r.String(f, "stage", "pre_cull");
                if (stage == "pre_render") follow.AfterCull = true;
                else if (stage != "pre_cull") r.Fail("[[follow]] stage must be pre_cull or pre_render, not " + stage);
                if (follow.Component == null) r.Fail("[[follow]] needs a component path");
                if (!follow.Light && f.Contains("multiplier"))
                    r.Fail("a [[follow]] with light = false turns with the view and takes no multiplier");
                if (f.Contains("multiplier"))
                {
                    double m = r.Number(f, "multiplier", 0);
                    if (!(m >= 0) || m > 5) r.Fail("[[follow]] multiplier must be 0 to 5, as LightMultiplier is");
                    if (p.LightMultiplier.HasValue && p.LightMultiplier.Value != m)
                        r.Fail("every [[follow]] multiplier is the game's one LightMultiplier default, so they must agree");
                    p.LightMultiplier = m;
                }
                p.Follows.Add(follow);
            }
        }

        private static void ParseAds(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "ads");
            if (t == null) return;
            r.OnlyKeys(t, "[ads]", "aiming");
            p.Ads = new AdsSection { Aiming = r.PathOrPaths(t, "aiming") };
            if (p.Ads.Aiming.Count == 0) r.Fail("[ads] needs aiming");
        }

        private static void ParseWeapon(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "weapon");
            if (t == null) return;
            r.OnlyKeys(t, "[weapon]", "cameras", "pass");
            p.Weapon = new WeaponSection { Cameras = r.PathOrPaths(t, "cameras"), Pass = r.String(t, "pass", null) };
            if ((p.Weapon.Cameras.Count == 0) == (p.Weapon.Pass == null)) r.Fail("[weapon] needs cameras or pass, one of the two");
            if (p.Weapon.Pass != null)
            {
                int dot = p.Weapon.Pass.LastIndexOf('.');
                if (dot <= 0 || dot == p.Weapon.Pass.Length - 1) r.Fail("[weapon] pass must be Type.Method");
            }
        }

        private static void ParseAbsent(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "absent");
            if (t == null) return;
            r.OnlyKeys(t, "[absent]", "ads");
            p.AdsAbsent = r.String(t, "ads", null);
            if (p.AdsAbsent != null && p.AdsAbsent.Trim().Length == 0) r.Fail("[absent] ads must say what the game does not have");
            if (p.AdsAbsent != null && p.Ads != null) r.Fail("[absent] ads says the game has no sights, and the profile has [ads]");
        }

        private static void ParsePosition(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "position");
            if (t == null) return;
            r.OnlyKeys(t, "[position]", "basis", "limit_x_m", "limit_up_m", "limit_down_m", "limit_forward_m", "limit_back_m");
            string basis = r.String(t, "basis", "horizon");
            if (basis != "horizon" && basis != "view") r.Fail("[position] basis must be horizon or view, not " + basis);
            p.PositionOnHorizon = basis == "horizon";
            p.Limits.X = Limit(r, t, "limit_x_m");
            p.Limits.Up = Limit(r, t, "limit_up_m");
            p.Limits.Down = Limit(r, t, "limit_down_m");
            p.Limits.Forward = Limit(r, t, "limit_forward_m");
            p.Limits.Back = Limit(r, t, "limit_back_m");
        }

        private static void ParseAxes(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "axes");
            if (t == null) return;
            r.OnlyKeys(t, "[axes]", "pivot_forward_m");
            p.Axes.PivotForwardM = r.Number(t, "pivot_forward_m", 0);
        }

        private static void ParseHotkeys(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "hotkeys");
            if (t == null) return;
            r.OnlyKeys(t, "[hotkeys]", "toggle", "cycle_tracking_mode", "yaw_mode", "first_person");
            p.Hotkeys.Toggle = r.String(t, "toggle", "");
            p.Hotkeys.CycleTrackingMode = r.String(t, "cycle_tracking_mode", "");
            p.Hotkeys.YawMode = r.String(t, "yaw_mode", "");
            p.Hotkeys.FirstPerson = r.String(t, "first_person", "");
        }

        private static void ParseHead(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "head");
            if (t == null) return;
            r.OnlyKeys(t, "[head]", "enabled", "animator", "bone", "multiplier", "pitches_with_view", "unless");
            HeadSection h = p.Head;
            h.Enabled = r.Bool(t, "enabled", true);
            h.Animator = r.Path(t, "animator");
            string bone = r.String(t, "bone", "Head");
            if (bone.IndexOf('.') >= 0 || bone.StartsWith("$", StringComparison.Ordinal))
            {
                h.BonePath = r.ParsePath(bone, "[head] bone");
                h.Bone = null;
            }
            else
            {
                h.Bone = bone;
            }
            h.Multiplier = r.Number(t, "multiplier", 1);
            h.PitchesWithView = r.Bool(t, "pitches_with_view", true);
            h.Unless = r.Paths(t, "unless");
        }

        private static void ParseScopes(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable s in r.TableArray(doc, "scope"))
            {
                r.OnlyKeys(s, "[[scope]]", "method", "view", "unless", "from", "each_eye", "fills_view", "on_hud");
                string method = r.String(s, "method", null);
                int dot = method == null ? -1 : method.LastIndexOf('.');
                if (dot <= 0 || dot == method.Length - 1) r.Fail("[[scope]] method must be Type.Method");
                string view = r.String(s, "view", null);
                ScopeView v;
                if (view == "clean") v = ScopeView.Clean;
                else if (view == "tracked") v = ScopeView.Tracked;
                else if (view == "drawn") v = ScopeView.Drawn;
                else if (view == "head_direction") v = ScopeView.HeadDirection;
                else if (view == "eye") v = ScopeView.Eye;
                else if (view == "skipped") v = ScopeView.Skipped;
                else if (view == "after_eyes") v = ScopeView.AfterEyes;
                else
                {
                    r.Fail("[[scope]] view must be clean, tracked, drawn, head_direction, eye, skipped or after_eyes");
                    v = ScopeView.Clean;
                }
                var scope = new Scope { Type = method.Substring(0, dot), Method = method.Substring(dot + 1), View = v, Unless = r.Paths(s, "unless") };
                if (scope.Unless.Count > 0 && v != ScopeView.HeadDirection) r.Fail("[[scope]] unless is for view = \"head_direction\"");
                scope.From = r.Path(s, "from");
                if (scope.From != null && v != ScopeView.Eye) r.Fail("[[scope]] from is for view = \"eye\"");
                scope.EachEye = r.Bool(s, "each_eye", false);
                if (scope.EachEye && v != ScopeView.Tracked && v != ScopeView.Drawn) r.Fail("[[scope]] each_eye is for view = \"tracked\" or \"drawn\"");
                scope.FillsView = r.Bool(s, "fills_view", false);
                if (scope.FillsView && !scope.EachEye) r.Fail("[[scope]] fills_view goes with each_eye = true");
                scope.OnHud = r.Bool(s, "on_hud", false);
                if (scope.OnHud && (scope.EachEye || (v != ScopeView.Clean && v != ScopeView.Tracked && v != ScopeView.Drawn))) r.Fail("[[scope]] on_hud is for view = \"clean\", \"tracked\" or \"drawn\", without each_eye");
                p.Scopes.Add(scope);
            }
        }

        private static void ParseHide(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "hide");
            if (t == null) return;
            r.OnlyKeys(t, "[hide]", "under", "names");
            p.Hide = new HideSection { Under = r.PathOrPaths(t, "under"), Names = r.Strings(t, "names") };
            if (p.Hide.Under.Count == 0) r.Fail("[hide] needs under: the path the meshes are under, or a list of them");
            if (t.Contains("names") && p.Hide.Names.Count == 0) r.Fail("[hide] names is an empty list: name the meshes, or leave it out to hide every one under the paths");
        }

        private static void ParsePutAway(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable t in r.TableArray(doc, "put_away"))
            {
                var a = new PutAwaySection { While = ParseGate(r, t, "[[put_away]]", "under"), Under = r.Path(t, "under") };
                if (a.Under == null) r.Fail("a [[put_away]] needs under: the path to what is put away");
                p.PutAway.Add(a);
            }
        }

        private static void ParseWidescreen(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "widescreen");
            if (t == null) return;
            r.OnlyKeys(t, "[widescreen]", "bars");
            p.Widescreen = new WidescreenSection { Bars = r.PathOrPaths(t, "bars") };
            if (p.Widescreen.Bars.Count == 0) r.Fail("[widescreen] needs bars: the path to the game's own bars, or a list of them");
        }

        private static void ParseStereo(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "stereo");
            if (t == null) return;
            r.OnlyKeys(t, "[stereo]", "screen_m", "screen_at", "off", "without", "hud_cameras", "scene_effects", "per_eye", "per_eye_textures", "per_eye_restart", "hold");
            p.Stereo.ScreenM = r.Number(t, "screen_m", p.Stereo.ScreenM);
            if (!(p.Stereo.ScreenM > 0)) r.Fail("[stereo] screen_m must be above 0");
            p.Stereo.ScreenAtPath = r.Path(t, "screen_at");
            p.Stereo.Off = r.String(t, "off", null);
            if (p.Stereo.Off != null && p.Stereo.Off.Trim().Length == 0) r.Fail("[stereo] off must say why 3D is not drawn in this game");
            p.Stereo.Without = r.Paths(t, "without");
            p.Stereo.HudCameras = r.Paths(t, "hud_cameras");
            p.Stereo.SceneEffects = r.Strings(t, "scene_effects");
            p.Stereo.PerEye = r.Strings(t, "per_eye");
            TypeFields(r, p.Stereo.PerEye, "[stereo] per_eye");
            p.Stereo.PerEyeTextures = r.Strings(t, "per_eye_textures");
            if (p.Stereo.PerEyeTextures.Exists(n => !IsMemberName(n))) r.Fail("[stereo] per_eye_textures must be names of shader textures, as \"_LastClouds\"");
            p.Stereo.PerEyeRestart = r.Strings(t, "per_eye_restart");
            TypeFields(r, p.Stereo.PerEyeRestart, "[stereo] per_eye_restart");
            foreach (string field in p.Stereo.PerEyeRestart)
            {
                string type = field.Substring(0, field.LastIndexOf('.') + 1);
                if (!p.Stereo.PerEye.Exists(f => f.LastIndexOf('.') == type.Length - 1 && f.StartsWith(type, StringComparison.Ordinal))) r.Fail("[stereo] per_eye_restart \"" + field + "\" is of a type with no field in per_eye");
            }
            if (p.Stereo.PerEyeTextures.Count > 0 && p.Stereo.PerEye.Count == 0) r.Fail("[stereo] per_eye_textures is for the components in per_eye, and there are none");
            if (t.Contains("hold") && !(t["hold"] is List<object> holds && holds.TrueForAll(h => h is TomlTable)))
                r.Fail("[stereo] hold must be a list of tables, hold = [ { field = \"Type.field\", value = 0, during = \"Update\" } ]");
            foreach (TomlTable h in r.TableArray(t, "hold"))
            {
                r.OnlyKeys(h, "[stereo] hold", "field", "value", "during");
                string field = r.String(h, "field", ""), during = r.String(h, "during", "");
                int dot = field.LastIndexOf('.');
                if (dot <= 0 || !IsTypeName(field.Substring(0, dot)) || !IsMemberName(field.Substring(dot + 1))) r.Fail("[stereo] hold field must be <component type>.<field>, not \"" + field + "\"");
                if (!IsMemberName(during)) r.Fail("[stereo] hold " + field + ": during must name the component's method that reads the field, such as \"Update\"");
                object value = h["value"];
                if (!(value is bool) && !(value is long) && !(value is double) && !(value is string s && IsMemberName(s)))
                    r.Fail("[stereo] hold " + field + ": value must be true or false, a number, or the name of one of an enum field's values");
                var hold = new StereoHold { Type = field.Substring(0, dot), Member = field.Substring(dot + 1), Value = value, During = during };
                if (p.Stereo.Holds.Exists(o => o.Type == hold.Type && o.Member == hold.Member)) r.Fail("[stereo] hold " + field + " is given twice");
                p.Stereo.Holds.Add(hold);
            }
            if (p.Players != null && (p.Stereo.ScreenAtPath != null || p.Stereo.SceneEffects.Count > 0)) r.Fail("[stereo] screen_at and scene_effects are for player one's camera, and [players] has a camera for each player");
        }

        private static void TypeFields(Reader r, List<string> fields, string key)
        {
            foreach (string field in fields)
            {
                int dot = field.LastIndexOf('.');
                if (dot <= 0 || dot == field.Length - 1) r.Fail(key + " \"" + field + "\" must be a type and its field, as \"Clouds.lastPicture\"");
            }
        }

        private static void ParseVr(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "vr");
            if (t == null) return;
            r.OnlyKeys(t, "[vr]", "scale", "eye_offset_m", "near_clip_m", "min_reticle_m", "up", "centred", "flat_detail", "glass", "glass_fields", "under_glass", "without", "carried", "ground");
            if (t["scale"] is string) p.Vr.ScalePath = r.Path(t, "scale");
            else p.Vr.Scale = r.Number(t, "scale", p.Vr.Scale);
            if (!(p.Vr.Scale > 0)) r.Fail("[vr] scale must be above 0");
            if (t.Contains("eye_offset_m")) p.Vr.EyeOffsetM = Metres(r, t, "[vr]");
            p.Vr.NearClipM = r.Number(t, "near_clip_m", 0);
            if (t.Contains("near_clip_m") && !(p.Vr.NearClipM > 0)) r.Fail("[vr] near_clip_m must be above 0, or left out to keep the game's");
            string up = r.String(t, "up", null);
            p.Vr.Up = up == null || up == "world" ? VrUp.World : up == "camera" ? VrUp.Camera : VrUp.Path;
            if (p.Vr.Up == VrUp.Path) p.Vr.UpPath = r.Path(t, "up");
            p.Vr.UpGiven = up != null;
            p.Vr.Centred = r.Bool(t, "centred", false);
            p.Vr.MinReticleM = r.Number(t, "min_reticle_m", 0);
            if (!(p.Vr.MinReticleM >= 0 && p.Vr.MinReticleM <= 100)) r.Fail("[vr] min_reticle_m must be between 0 and 100");
            p.Vr.FlatDetail = r.Bool(t, "flat_detail", false);
            p.Vr.Glass = r.Paths(t, "glass");
            p.Vr.GlassFields = r.Strings(t, "glass_fields");
            TypeFields(r, p.Vr.GlassFields, "[vr] glass_fields");
            if (p.Vr.GlassFields.Count > 0 && p.Vr.Glass.Count == 0) r.Fail("[vr] glass_fields is for a game with a glass");
            foreach (string field in p.Vr.GlassFields)
            {
                if (p.Stereo.PerEye.Contains(field)) r.Fail("[vr] glass_fields \"" + field + "\" is in [stereo] per_eye, which gives the glass its own as well");
            }
            foreach (TomlTable u in r.TableArray(t, "under_glass"))
            {
                r.OnlyKeys(u, "[vr] under_glass", "path", "top");
                var part = new UnderGlassSection { Path = r.Path(u, "path"), Top = r.Number(u, "top", -1) };
                if (part.Path == null) r.Fail("[vr] under_glass needs a path");
                if (!(part.Top >= 0 && part.Top <= 0.5)) r.Fail("[vr] under_glass needs a top from 0, the middle of the screen, to 0.5, its lower edge");
                if (p.Vr.Glass.Count == 0) r.Fail("[vr] under_glass is for a game with a glass");
                p.Vr.UnderGlass.Add(part);
            }
            p.Vr.Without = r.Paths(t, "without");
            p.Vr.Carried = r.Paths(t, "carried");
            p.Vr.Ground = r.Path(t, "ground");
        }

        private static double[] Metres(Reader r, TomlTable t, string where)
        {
            List<object> o = t["eye_offset_m"] as List<object>;
            if (o == null || o.Count != 3) r.Fail(where + " eye_offset_m must be [right, up, forward] in metres");
            var metres = new double[3];
            for (int i = 0; i < 3; i++)
            {
                if (o[i] is long l) metres[i] = l;
                else if (o[i] is double d) metres[i] = d;
                else r.Fail(where + " eye_offset_m must be [right, up, forward] in metres");
            }
            return metres;
        }

        private static void ParseFirstPerson(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "first_person");
            if (t == null) return;
            r.OnlyKeys(t, "[first_person]", "eye", "body", "bone", "bone_child", "eye_offset_m", "fov", "near_clip_m", "far_clip_m", "start_on", "shrink_head",
                "facing", "up", "smoothing_s", "upright", "limp_smoothing_s", "limp_hides_body", "look_behind", "controls", "hold");
            var f = new FirstPersonSection { Body = r.Path(t, "body") };
            string eye = r.String(t, "eye", "bone");
            if (eye != "bone" && eye != "game") r.Fail("[first_person] eye must be \"bone\" or \"game\"");
            f.GameEye = eye == "game";
            if (f.GameEye && (f.Body != null || t.Contains("bone") || t.Contains("eye_offset_m")))
                r.Fail("[first_person] eye = \"game\" takes the eye from the game's own camera, so body, bone and eye_offset_m are not read");
            if (!f.GameEye && f.Body == null) r.Fail("[first_person] needs body, the path to the character");
            f.BoneChild = r.String(t, "bone_child", null);
            if (f.BoneChild != null && (f.BoneChild.Length == 0 || t.Contains("bone") || f.GameEye))
                r.Fail("[first_person] bone_child names a transform under the body, in place of bone");
            string bone = r.String(t, "bone", "Head");
            if (f.BoneChild != null)
            {
                f.Bone = null;
            }
            else if (bone.IndexOf('.') >= 0 || bone.StartsWith("$", StringComparison.Ordinal))
            {
                f.BonePath = r.ParsePath(bone, "[first_person] bone");
                f.Bone = null;
            }
            else
            {
                f.Bone = bone;
            }
            if (t.Contains("eye_offset_m")) f.EyeOffsetM = Metres(r, t, "[first_person]");
            f.Fov = r.Number(t, "fov", 0);
            if (f.Fov < 0 || f.Fov >= 180) r.Fail("[first_person] fov must be above 0 and below 180, or left out to keep the game's");
            f.NearClipM = r.Number(t, "near_clip_m", f.NearClipM);
            if (!(f.NearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
            f.FarClipM = r.Number(t, "far_clip_m", 0);
            if (t.Contains("far_clip_m") && !(f.FarClipM > f.NearClipM)) r.Fail("[first_person] far_clip_m must be beyond near_clip_m, or left out to keep the game's");
            f.StartOn = r.Bool(t, "start_on", true);
            f.ShrinkHead = r.Bool(t, "shrink_head", !f.GameEye);
            if (f.GameEye && f.ShrinkHead) r.Fail("[first_person] shrink_head needs the eye on a bone, not eye = \"game\"");
            string facing = r.String(t, "facing", "body");
            if (facing == "body") f.Facing = FirstPersonFacing.Body;
            else if (facing == "camera") f.Facing = FirstPersonFacing.Camera;
            else r.Fail("[first_person] facing must be \"body\" or \"camera\"");
            if (t.Contains("facing") && r.TableArray(doc, "module").Exists(m => m["name"] as string == "unity.goose.first_person"))
                r.Fail("[first_person] facing: [[module]] unity.goose.first_person steers the eye itself, so facing is not read");
            if (f.GameEye && t.Contains("facing")) r.Fail("[first_person] eye = \"game\" faces the way the game's camera does, so facing is not read");
            string up = r.String(t, "up", "world");
            if (up != "world" && up != "body") r.Fail("[first_person] up must be \"world\" or \"body\"");
            f.UpFromBody = up == "body";
            if (t.Contains("up") && (f.GameEye || r.TableArray(doc, "module").Exists(m => m["name"] as string == "unity.goose.first_person")))
                r.Fail("[first_person] up levels the eye on the bone, which eye = \"game\" and [[module]] unity.goose.first_person do not use");
            f.SmoothingS = r.Number(t, "smoothing_s", 0);
            if (!(f.SmoothingS >= 0 && f.SmoothingS <= 1)) r.Fail("[first_person] smoothing_s must be 0 to 1 seconds");
            f.Upright = r.Path(t, "upright");
            f.LimpSmoothingS = r.Number(t, "limp_smoothing_s", 0);
            if ((f.Upright == null) != !t.Contains("limp_smoothing_s")) r.Fail("[first_person] upright and limp_smoothing_s are given together");
            if (!(f.LimpSmoothingS >= 0 && f.LimpSmoothingS <= 1)) r.Fail("[first_person] limp_smoothing_s must be 0 to 1 seconds");
            if (f.GameEye && (t.Contains("smoothing_s") || f.Upright != null)) r.Fail("[first_person] eye = \"game\" has no bone to smooth, so smoothing_s and upright are not read");
            f.OnItem = ReadsItem(f.Body);
            f.LookBehind = r.Path(t, "look_behind");
            if (f.GameEye && f.LookBehind != null) r.Fail("[first_person] eye = \"game\" faces the way the game's camera does, so look_behind is not read");
            if (!f.OnItem && (ReadsItem(f.BonePath) || ReadsItem(f.Upright) || ReadsItem(f.LookBehind)))
                r.Fail("[first_person] bone, upright and look_behind read $item only when body does");
            f.LimpHidesBody = r.Bool(t, "limp_hides_body", false);
            if (f.LimpHidesBody && (f.Upright == null || !f.ShrinkHead || !f.OnItem))
                r.Fail("[first_person] limp_hides_body needs upright, shrink_head and a body on $item: the body is turned off only while that player's own camera renders");
            TomlTable ct = r.Table(t, "controls");
            if (ct != null)
            {
                f.Controls = ParseFirstPersonControls(r, ct);
                if (f.GameEye) r.Fail("[first_person.controls] turns the eye on the body, and eye = \"game\" has none");
                if (f.OnItem) r.Fail("[first_person.controls] are player one's, and a body on $item gives every player a first person");
                if (f.Facing != FirstPersonFacing.Body) r.Fail("[first_person.controls] turn the view themselves, so facing is not read");
                if (f.UpFromBody) r.Fail("[first_person.controls] level the view about the world's up, so up = \"body\" is not read");
                if (r.TableArray(doc, "module").Exists(m => m["name"] as string == "unity.goose.first_person"))
                    r.Fail("[first_person.controls]: [[module]] unity.goose.first_person steers the eye itself");
            }
            if (t.Contains("hold") && !(t["hold"] is List<object> holds && holds.TrueForAll(h => h is TomlTable)))
                r.Fail("[first_person] hold must be a list of tables, hold = [ { field = \"Type.field\", value = true } ]");
            foreach (TomlTable h in r.TableArray(t, "hold"))
            {
                FirstPersonHold hold = ParseFirstPersonHold(r, h);
                if (f.Holds.Exists(o => o.Type == hold.Type && o.Member == hold.Member))
                    r.Fail("[first_person] hold names " + hold.Type + "." + hold.Member + " twice");
                f.Holds.Add(hold);
            }
            if (f.Holds.Exists(h => h.PushedOffAheadDeg >= 0) && (f.Controls == null || f.Controls.Move == null))
                r.Fail("[first_person] hold pushed_off_ahead_deg needs [first_person.controls] with move, which is where the push is read");
            if (f.Holds.Exists(h => h.AlongPushS > 0) && (f.Controls == null || f.Controls.Move == null))
                r.Fail("[first_person] hold along_push_s needs [first_person.controls] with move, which is where the push is read");
            if (f.Holds.Count > 0 && f.GameEye) r.Fail("[first_person] hold is held on the body's own component, and eye = \"game\" has no body");
            if (f.OnItem && f.Holds.Exists(h => !h.IsMethod || h.Scale > 0 || h.Unless.Count > 0))
                r.Fail("[first_person] hold with a body on $item answers a method of each player's own item, so it takes method and value alone");
            p.FirstPerson = f;
        }

        private static FirstPersonHold ParseFirstPersonHold(Reader r, TomlTable t)
        {
            const string where = "[first_person] hold";
            r.OnlyKeys(t, where, "field", "method", "value", "scale", "max_speed_mps", "unless", "pushed_off_ahead_deg", "world_while_held", "along_push_s", "fade_out_s");
            string field = r.String(t, "field", null);
            string method = r.String(t, "method", null);
            if ((field == null) == (method == null)) r.Fail(where + " needs one of field or method, as <component type>.<member>");
            string member = field ?? method;
            int dot = member.LastIndexOf('.');
            if (dot <= 0 || !IsTypeName(member.Substring(0, dot)) || !IsMemberName(member.Substring(dot + 1)))
                r.Fail(where + " " + (field != null ? "field" : "method") + " must be <component type>.<member>, not " + member);
            var h = new FirstPersonHold { Type = member.Substring(0, dot), Member = member.Substring(dot + 1), IsMethod = method != null, Value = t["value"] };
            if (t.Contains("scale"))
            {
                if (!h.IsMethod) r.Fail(where + " " + member + ": scale multiplies a method's first argument, so it needs method, not field");
                if (t.Contains("along_push_s"))
                {
                    h.AlongPushS = r.Number(t, "along_push_s", 0);
                    if (!(h.AlongPushS > 0 && h.AlongPushS <= 2)) r.Fail(where + " " + member + ": along_push_s must be above 0 and at most 2");
                }
                if (t.Contains("fade_out_s"))
                {
                    h.FadeOutS = r.Number(t, "fade_out_s", 0);
                    if (!(h.FadeOutS > 0 && h.FadeOutS <= 2)) r.Fail(where + " " + member + ": fade_out_s must be above 0 and at most 2");
                    if (!t.Contains("pushed_off_ahead_deg")) r.Fail(where + " " + member + ": fade_out_s eases the step back when the push comes inside pushed_off_ahead_deg, so it needs pushed_off_ahead_deg");
                }
                if (h.Value != null) r.Fail(where + " " + member + ": a scaled method is not answered, so it takes scale or value, not both");
                h.Scale = r.Number(t, "scale", 0);
                if (!(h.Scale > 0)) r.Fail(where + " " + member + ": scale must be above 0");
                if (t.Contains("max_speed_mps"))
                {
                    h.MaxSpeedMps = r.Number(t, "max_speed_mps", 0);
                    if (!(h.MaxSpeedMps > 0)) r.Fail(where + " " + member + ": max_speed_mps must be above 0");
                }
            }
            else if (t.Contains("max_speed_mps")) r.Fail(where + " " + member + ": max_speed_mps caps a scaled step, so it needs scale");
            else if (t.Contains("along_push_s")) r.Fail(where + " " + member + ": along_push_s turns a scaled step, so it needs scale");
            else if (t.Contains("fade_out_s")) r.Fail(where + " " + member + ": fade_out_s eases a scaled step back, so it needs scale");
            else if (h.IsMethod && !(h.Value is bool)) r.Fail(where + " " + member + ": a method is answered true or false, so value must be one of them");
            if (!h.IsMethod && !(h.Value is bool) && !(h.Value is string s && IsMemberName(s)))
                r.Fail(where + " " + member + ": value must be true or false, or the name of one of an enum field's values");
            h.Unless = r.Paths(t, "unless");
            if (t.Contains("world_while_held"))
            {
                if (h.IsMethod) r.Fail(where + " " + member + ": world_while_held turns fields of the component whose mode the field holds, so it needs field, not method");
                if (!(t["world_while_held"] is List<object>)) r.Fail(where + " " + member + ": world_while_held must be an array of field names");
                h.WorldWhileHeld = r.Strings(t, "world_while_held");
                if (h.WorldWhileHeld.Count == 0) r.Fail(where + " " + member + ": world_while_held must name at least one Vector3 field");
                foreach (string v in h.WorldWhileHeld)
                    if (!IsMemberName(v)) r.Fail(where + " " + member + ": world_while_held names fields of the same component, as a bare field name, not " + v);
                if (new HashSet<string>(h.WorldWhileHeld).Count != h.WorldWhileHeld.Count) r.Fail(where + " " + member + ": world_while_held names a field twice");
            }
            if (t.Contains("pushed_off_ahead_deg"))
            {
                h.PushedOffAheadDeg = r.Number(t, "pushed_off_ahead_deg", -1);
                if (!(h.PushedOffAheadDeg >= 0 && h.PushedOffAheadDeg < 180)) r.Fail(where + " " + member + ": pushed_off_ahead_deg must be 0 or more and below 180");
            }
            return h;
        }

        private static void ParseBackdrop(Reader r, TomlTable doc, Profile p)
        {
            TomlTable t = r.Table(doc, "backdrop");
            if (t == null) return;
            r.OnlyKeys(t, "[backdrop]", "clear_color", "meshes", "fold_deg", "far_clip_m");
            p.Backdrop = new BackdropSection { ClearColor = r.Path(t, "clear_color"), Meshes = r.Path(t, "meshes") };
            if (p.Backdrop.ClearColor == null && p.Backdrop.Meshes == null)
                r.Fail("[backdrop] needs clear_color, the sky's colour past the backdrop, or meshes, the backdrop's objects to fold copies of");
            if (t.Contains("fold_deg") && p.Backdrop.Meshes == null) r.Fail("[backdrop] fold_deg is how far the copies of meshes fold, so it needs meshes");
            p.Backdrop.FoldDeg = r.Number(t, "fold_deg", p.Backdrop.FoldDeg);
            if (!(p.Backdrop.FoldDeg > 0 && p.Backdrop.FoldDeg < 180)) r.Fail("[backdrop] fold_deg must be above 0 and below 180");
            p.Backdrop.FarClipM = r.Number(t, "far_clip_m", 0);
            if (t.Contains("far_clip_m") && !(p.Backdrop.FarClipM > 0)) r.Fail("[backdrop] far_clip_m must be above 0, or left out to keep the game's");
        }

        private static void ParseModules(Reader r, TomlTable doc, Profile p)
        {
            foreach (TomlTable m in r.TableArray(doc, "module"))
            {
                string name = r.String(m, "name", null);
                if (string.IsNullOrEmpty(name)) r.Fail("[[module]] needs a name");
                if (name == "unity.vrising.camera")
                {
                    if (p.Modules.Exists(e => e.Name == name)) r.Fail("[[module]] " + name + " is given twice");
                    r.OnlyKeys(m, "[[module]] " + name, "name", "look_at_up_m", "look_at_forward_m");
                    double up = r.Number(m, "look_at_up_m", 1.05), forward = r.Number(m, "look_at_forward_m", 1.65);
                    if (!(up >= 0 && up <= 3)) r.Fail("[[module]] " + name + " look_at_up_m must be 0 to 3 metres");
                    if (!(forward >= 0 && forward <= 3)) r.Fail("[[module]] " + name + " look_at_forward_m must be 0 to 3");
                }
                if (name == "unity.trailmakers.camera")
                {
                    if (p.Modules.Exists(e => e.Name == name)) r.Fail("[[module]] " + name + " is given twice");
                    r.OnlyKeys(m, "[[module]] " + name, "name", "eye_up_m", "eye_forward_m");
                    double up = r.Number(m, "eye_up_m", 0.03), forward = r.Number(m, "eye_forward_m", 0.1);
                    if (!(up >= -0.5 && up <= 0.5)) r.Fail("[[module]] " + name + " eye_up_m must be -0.5 to 0.5 metres");
                    if (!(forward >= 0 && forward <= 0.5)) r.Fail("[[module]] " + name + " eye_forward_m must be 0 to 0.5 metres");
                }
                p.Modules.Add(new ModuleEntry { Name = name, Settings = m });
            }
        }

        private static void CheckAcrossSections(Reader r, Profile p)
        {
            // Two IL2CPP backend modules are the eye of [first_person] eye = "game", and nothing else is.
            List<ModuleEntry> gameEyes = p.Modules.FindAll(m => m.Name == "unity.vrising.camera" || m.Name == "unity.trailmakers.camera");
            if (gameEyes.Count > 1) r.Fail("[[module]] unity.vrising.camera and unity.trailmakers.camera are each one game's eye, so a profile has one of them");
            if (p.FirstPerson != null && p.FirstPerson.GameEye && gameEyes.Count == 0)
                r.Fail("[first_person] eye = \"game\" needs a [[module]] that moves the game's camera to the eye (unity.vrising.camera or unity.trailmakers.camera)");
            foreach (Scope sc in p.Scopes)
            {
                if (sc.View != ScopeView.Eye) continue;
                if (p.FirstPerson == null) r.Fail("[[scope]] " + sc.Type + "." + sc.Method + ": view = \"eye\" is the [first_person] eye, so it needs that section");
                if (p.FirstPerson.GameEye) r.Fail("[[scope]] " + sc.Type + "." + sc.Method + ": view = \"eye\" moves the camera to a bone's eye, and [first_person] eye = \"game\" has none");
                if (p.Players != null) r.Fail("[[scope]] " + sc.Type + "." + sc.Method + ": view = \"eye\" is player one's eye, and [players] has a camera for each player");
                if (sc.From == null) r.Fail("[[scope]] " + sc.Type + "." + sc.Method + ": view = \"eye\" needs from, a point inside the character the eye's ray is kept on this side of walls from");
            }
            if (gameEyes.Count > 0 && !(p.FirstPerson != null && p.FirstPerson.GameEye))
                r.Fail("[[module]] " + gameEyes[0].Name + " is the eye of [first_person] eye = \"game\", so it needs that section");
            if (p.Players != null && p.Camera.Path.Count > 0) r.Fail("[players] picks each player's camera, so [camera] path must not be set");
            bool spaceMirrors = p.Camera.MirrorLocal.Count > 0 || p.Camera.MirrorTurn.Count > 0;
            if (spaceMirrors && p.Apply.Mode == ApplyMode.TransformRelative)
                r.Fail("[camera] mirror_local and mirror_turn are put back where they stood, which [apply] mode = \"transform_relative\" does not do");
            if (p.FirstPerson != null && p.FirstPerson.OnItem && (p.Camera.Mirror.Count > 0 || spaceMirrors))
                r.Fail("[first_person] body on $item shrinks each player's head for its own camera, which [camera] mirror cameras are not");
            if (p.FirstPerson != null && p.FirstPerson.OnItem && p.Players == null) r.Fail("[first_person] body reads $item, a [players] item, so it needs [players]");
            if (p.FirstPerson != null && p.FirstPerson.OnItem && p.Players != null && p.Players.Count > 4)
                r.Fail("[first_person] body on $item flies a swoop for each player, and there are flights for 4 players, not " + p.Players.Count);
            if (p.FirstPerson != null && p.FirstPerson.OnItem && p.Modules.Count > 0)
                r.Fail("[first_person] body on $item gives each player a first person, and a [[module]] works with player one's alone");
            foreach (Gate g in p.Gates)
            {
                g.PerPlayer = ReadsItem(g.Path);
                if (g.FlatOnly && p.Players != null) r.Fail("[[gate]] " + g.Path + ": flat_only is not for a game with [players]: its other players' heads are on the flat screen while the headset is on");
                var unless = new List<MemberPath>(g.Unless);
                unless.AddRange(g.UnlessAny);
                foreach (MemberPath m in unless)
                    if (ReadsItem(m) && !g.PerPlayer) r.Fail("[[gate]] " + g.Path + ": unless " + m + " reads a [players] item, which only a gate whose path starts at $item has");
                if (!g.PerPlayer) continue;
                if (p.Players == null) r.Fail("[[gate]] " + g.Path + ": $item is a [players] item, so a gate on it needs [players]");
                if (g.Kind == GateKind.ViewNear) r.Fail("[[gate]] " + g.Path + ": a view_near gate measures player one's view, not one on $item");
            }
            foreach (PoseScale sc in p.Scales)
                if (ReadsItem(sc.When.Path)) r.Fail("[[scale]] " + sc.When.Path + ": a scale eases every player's pose, so it cannot read a [players] item");
            if (p.Aim.Target != null && p.Reticle == null && p.Ads == null) r.Fail("[aim] target needs [reticle] or [ads]: the aim is traced only for them");
        }

        /// <summary>A [game] crosshair value: "none: <why>" or "backend: <source file>: <how>", the rule of
        /// crates/headstart-core/src/catalog.rs parse_crosshair.</summary>
        internal static bool CrosshairDeclarationValid(string value)
        {
            if (value.StartsWith("none:", StringComparison.Ordinal)) return value.Substring(5).Trim(' ', '\t').Length > 0;
            return BackendDeclarationValid(value);
        }

        /// <summary>A [game] culling value: "backend: <source file>: <how>", "proven: <captures, naming head yaw
        /// and pitch>" or "unproven: <what is known>", the rule of crates/headstart-core/src/catalog.rs parse_culling.</summary>
        internal static bool CullingDeclarationValid(string value)
        {
            if (value.StartsWith("unproven:", StringComparison.Ordinal)) return value.Substring(9).Trim(' ', '\t').Length > 0;
            if (value.StartsWith("proven:", StringComparison.Ordinal))
            {
                string evidence = value.Substring(7).ToLowerInvariant();
                return evidence.Contains("yaw") && evidence.Contains("pitch") && evidence.Contains("60") && evidence.Contains("45");
            }
            return BackendDeclarationValid(value);
        }

        /// <summary>A [game] weapon value: "none: <why>", "world: <evidence>" or "backend: <source file>: <how>", the rule of
        /// crates/headstart-core/src/catalog.rs parse_weapon.</summary>
        internal static bool WeaponDeclarationValid(string value)
        {
            if (value.StartsWith("none:", StringComparison.Ordinal)) return value.Substring(5).Trim(' ', '\t').Length > 0;
            if (value.StartsWith("world:", StringComparison.Ordinal)) return value.Substring(6).Trim(' ', '\t').Length > 0;
            return BackendDeclarationValid(value);
        }

        static bool BackendDeclarationValid(string value)
        {
            if (!value.StartsWith("backend:", StringComparison.Ordinal)) return false;
            string rest = value.Substring(8);
            int colon = rest.IndexOf(':');
            if (colon < 0) return false;
            string file = rest.Substring(0, colon).Trim(' ', '\t');
            return file.Length > 0 && file.IndexOfAny(new[] { ' ', '\t' }) < 0 && rest.Substring(colon + 1).Trim(' ', '\t').Length > 0;
        }

        /// <summary>A [game] files entry: names from the exe's folder split by '/', any '..' first.</summary>
        static bool FilesPathValid(string path)
        {
            string[] parts = SplitFilesPath(path);
            int ups = 0;
            while (ups < parts.Length && parts[ups] == "..") ups++;
            if (ups == parts.Length) return false;
            for (int i = ups; i < parts.Length; i++)
            {
                if (parts[i].Length == 0 || parts[i] == "." || parts[i] == ".." || parts[i].IndexOf(':') >= 0) return false;
            }
            return true;
        }

        /// <summary>Whether a path starts at $item, the [players] item being read.</summary>
        public static bool ReadsItem(MemberPath m)
        {
            if (m == null) return false;
            string s = m.ToString();
            return s == "$item" || s.StartsWith("$item.", StringComparison.Ordinal);
        }

        private static double? Limit(Reader r, TomlTable t, string key)
        {
            if (!t.Contains(key)) return null;
            double v = r.Number(t, key, 0);
            if (!(v >= 0)) r.Fail("[position] " + key + " must be 0 or above");
            return v;
        }

        private static Gate ParseGate(Reader r, TomlTable t, string where, params string[] extra)
        {
            var keys = new List<string> { "kind", "path", "reason", "value", "forbid", "require", "unreadable", "max_cm", "max_deg", "unless", "unless_any" };
            keys.AddRange(extra);
            r.OnlyKeys(t, where, keys.ToArray());
            var g = new Gate();
            string kind = r.String(t, "kind", "");
            switch (kind)
            {
                case "while_true": g.Kind = GateKind.WhileTrue; break;
                case "while_false": g.Kind = GateKind.WhileFalse; break;
                case "while_equals": g.Kind = GateKind.WhileEquals; break;
                case "unless_equals": g.Kind = GateKind.UnlessEquals; break;
                case "while_above": g.Kind = GateKind.WhileAbove; break;
                case "while_below": g.Kind = GateKind.WhileBelow; break;
                case "class": g.Kind = GateKind.Class; break;
                case "view_near": g.Kind = GateKind.ViewNear; break;
                default:
                    r.Fail("gate kind '" + kind +
                           "' is not one of while_true, while_false, while_equals, unless_equals, while_above, while_below, class, view_near");
                    break;
            }
            string path = r.String(t, "path", null);
            if (path == null) r.Fail("a " + kind + " gate needs a path");
            g.Path = r.ParsePath(path, "[[gate]] path");
            g.Reason = r.String(t, "reason", path);
            g.Unless = r.Paths(t, "unless");
            g.UnlessAny = r.Paths(t, "unless_any");
            object value = t["value"];
            bool equals = g.Kind == GateKind.WhileEquals || g.Kind == GateKind.UnlessEquals;
            if (equals)
            {
                var values = value as List<object> ?? (value == null ? new List<object>() : new List<object> { value });
                foreach (object v in values)
                {
                    if (v is long l) g.Values.Add((double)l);
                    else if (v is double d) g.Values.Add(d);
                    else if (v is string s) g.Values.Add(s);
                    else r.Fail("a " + kind + " gate needs a value: a number or an enum member's name, or a list of them");
                }
                if (g.Values.Count == 0) r.Fail("a " + kind + " gate needs a value: a number or an enum member's name, or a list of them");
            }
            else if (g.Kind == GateKind.WhileAbove || g.Kind == GateKind.WhileBelow)
            {
                if (value is long l) g.Number = l;
                else if (value is double d) g.Number = d;
                else r.Fail("a " + kind + " gate needs a number value");
            }
            else if (value != null)
            {
                r.Fail("a " + kind + " gate takes no value");
            }
            g.MaxCm = r.Number(t, "max_cm", g.MaxCm);
            g.MaxDeg = r.Number(t, "max_deg", g.MaxDeg);
            if (!(g.MaxCm > 0) || !(g.MaxDeg > 0)) r.Fail("max_cm and max_deg must be above 0");
            g.Require = r.Strings(t, "require");
            g.Forbid = r.Strings(t, "forbid");
            if (g.Kind == GateKind.Class && g.Require.Count == 0 && g.Forbid.Count == 0) r.Fail("a class gate needs forbid or require");
            string unreadable = r.String(t, "unreadable", "block");
            if (unreadable == "block") g.Unreadable = Unreadable.Block;
            else if (unreadable == "pass") g.Unreadable = Unreadable.Pass;
            else if (unreadable == "pass_if_missing") g.Unreadable = Unreadable.PassIfMissing;
            else r.Fail("unreadable must be block, pass or pass_if_missing, not " + unreadable);
            return g;
        }

        private static FirstPersonControlsSection ParseFirstPersonControls(Reader r, TomlTable t)
        {
            const string where = "[first_person.controls]";
            r.OnlyKeys(t, where, "control", "method", "camera", "move", "mouse_axis", "degrees_per_unit", "stick_axis", "stick_degrees_per_second",
                       "mouse_pitch_axis", "stick_pitch_axis");
            var c = new FirstPersonControlsSection
            {
                ControlType = r.String(t, "control", null),
                CameraField = r.String(t, "camera", null),
            };
            if (!IsTypeName(c.ControlType)) r.Fail(where + " needs control, the full name of the game's component on the body that turns the move input into a world direction");
            c.Method = r.String(t, "method", c.Method);
            if (!IsMemberName(c.Method)) r.Fail(where + " method must be a method name");
            if (!IsMemberName(c.CameraField)) r.Fail(where + " needs camera, the Transform field the method reads the camera from");
            string move = r.String(t, "move", null);
            if (move != null)
            {
                c.Move = new List<string>(move.Split('.'));
                if (!c.Move.TrueForAll(IsMemberName)) r.Fail(where + " move must be field names joined by '.', down to the world Vector3 the method leaves the move in");
            }
            c.MouseAxis = r.String(t, "mouse_axis", c.MouseAxis);
            if (c.MouseAxis.Length == 0) r.Fail(where + " mouse_axis must name a legacy Input axis");
            c.DegreesPerUnit = r.Number(t, "degrees_per_unit", 0);
            if (!(c.DegreesPerUnit > 0 && c.DegreesPerUnit <= 10)) r.Fail(where + " needs degrees_per_unit, above 0 and at most 10: how far one unit of mouse_axis turns the view");
            c.StickAxis = r.String(t, "stick_axis", null);
            c.StickDegreesPerSecond = r.Number(t, "stick_degrees_per_second", 0);
            if (c.StickAxis != null && (c.StickAxis.Length == 0 || !(c.StickDegreesPerSecond > 0 && c.StickDegreesPerSecond <= 720)))
                r.Fail(where + " stick_axis needs stick_degrees_per_second, above 0 and at most 720");
            if (c.StickAxis == null && t.Contains("stick_degrees_per_second")) r.Fail(where + " stick_degrees_per_second needs stick_axis");
            c.MousePitchAxis = r.String(t, "mouse_pitch_axis", null);
            if (c.MousePitchAxis != null && c.MousePitchAxis.Length == 0) r.Fail(where + " mouse_pitch_axis must name a legacy Input axis");
            c.StickPitchAxis = r.String(t, "stick_pitch_axis", null);
            if (c.StickPitchAxis != null && c.StickPitchAxis.Length == 0) r.Fail(where + " stick_pitch_axis must name a legacy Input axis");
            if (c.StickPitchAxis != null && c.StickAxis == null) r.Fail(where + " stick_pitch_axis needs stick_axis, whose stick_degrees_per_second it turns at");
            return c;
        }

        private static bool IsMemberName(string s) => !string.IsNullOrEmpty(s) && IsName(s);

        private static bool IsTypeName(string s) => s != null && Array.TrueForAll(s.Split('.'), IsMemberName);

        private static OnlineSection ParseOnline(Reader r, TomlTable t)
        {
            r.OnlyKeys(t, "[online]", "path", "value", "from", "distance_m", "rate_hz");
            var o = new OnlineSection { Path = r.String(t, "path", null) };
            int dot = o.Path == null ? -1 : o.Path.LastIndexOf('.');
            o.Member = dot < 0 ? "" : o.Path.Substring(dot + 1);
            if (dot <= 0 || o.Member.Length == 0 || !IsName(o.Member))
                r.Fail("[online] path must end in the member to write, as Type.member or $root.member, not " + (o.Path ?? "nothing"));
            o.Owner = r.ParsePath(o.Path.Substring(0, dot), "[online] path");
            string value = r.String(t, "value", null);
            if (value == "look_target") o.Value = OnlineValue.LookTarget;
            else r.Fail("[online] value must be look_target, not " + (value ?? "nothing"));
            o.From = r.Path(t, "from");
            o.DistanceM = r.Number(t, "distance_m", o.DistanceM);
            if (!(o.DistanceM > 0)) r.Fail("[online] distance_m must be above 0");
            o.RateHz = r.Number(t, "rate_hz", o.RateHz);
            if (!(o.RateHz > 0 && o.RateHz <= OnlineSection.MaxRateHz))
                r.Fail("[online] rate_hz must be above 0 and at most " + OnlineSection.MaxRateHz + ", so the value is not sent every frame");
            return o;
        }

        private static bool IsName(string s)
        {
            if (!(char.IsLetter(s[0]) || s[0] == '_')) return false;
            foreach (char c in s)
            {
                if (!(char.IsLetterOrDigit(c) || c == '_')) return false;
            }
            return true;
        }
    }
}
