// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Globalization;
using System.IO;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Config;
using CameraUnlock.Core.Processing;
using CameraUnlock.Core.Protocol;
using CameraUnlock.Core.Tracking;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class SettingsTests : IDisposable
    {
        private readonly string _dir = Path.Combine(Path.GetTempPath(), "uht-unity-settings-" + Guid.NewGuid().ToString("N"));

        public SettingsTests()
        {
            Directory.CreateDirectory(_dir);
        }

        public void Dispose()
        {
            Directory.Delete(_dir, true);
        }

        private static string Fixtures([CallerFilePath] string here = "") =>
            Path.Combine(Path.GetDirectoryName(here), "..", "..", "crates", "headstart-core", "tests", "fixtures");

        [Fact]
        public void The_profile_beats_defaults_ini_and_the_game_file_beats_the_profile()
        {
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "[Position]\r\nTrueFreeLook=true\r\nFreeLookMarker=true\r\nPositionLimitZ=0.35\r\n[Light]\r\nLightMultiplier=3\r\n");
            string game = Path.Combine(_dir, "UniversalHeadTracking.G.ini");
            Profile profile = Profile.Parse(
                "schema = 1\n[ads]\naiming = \"a.b\"\n[position]\nlimit_forward_m = 0.2\n[[follow]]\ncomponent = \"c.d\"\nmultiplier = 1\n",
                "g.toml");

            // The aim mode is never the profile's: it stays Defaults.ini's.
            Settings s = Settings.LoadAt(game, profile, DefaultsFile.At(defaults), defaults);
            Assert.Equal(AimMode.FreeLookMarker, s.AimMode);
            Assert.Equal(0.2f, s.Position.LimitZ, 4);
            Assert.Equal(1f, s.Light.Multiplier);

            Settings.SaveAimMode(AimMode.TrueFreeLook);
            s = Settings.LoadAt(game, profile, DefaultsFile.At(defaults), defaults);
            Assert.Equal(AimMode.TrueFreeLook, s.AimMode);

            s = Settings.LoadAt(Path.Combine(_dir, "UniversalHeadTracking.H.ini"), Profile.Parse("schema = 1\n", "h.toml"), DefaultsFile.At(defaults), defaults);
            Assert.Equal(AimMode.FreeLookMarker, s.AimMode);
            Assert.Equal(0.35f, s.Position.LimitZ, 4);
            Assert.Equal(3f, s.Light.Multiplier);
        }

        [Theory]
        [InlineData("tr-TR")]
        [InlineData("ru-RU")]
        [InlineData("th-TH")]
        [InlineData("de-DE")]
        [InlineData("zh-CN")]
        [InlineData("ar-SA")]
        public void Settings_and_profiles_read_the_same_in_any_culture_and_folder(string culture)
        {
            CultureInfo was = CultureInfo.CurrentCulture;
            CultureInfo.CurrentCulture = new CultureInfo(culture);
            try
            {
                string dir = Path.Combine(_dir, "游戏 игра ゲーム 게임 เกม ığİ");
                Directory.CreateDirectory(dir);
                string defaults = Path.Combine(dir, "Defaults.ini");
                File.WriteAllText(defaults, "[Position]\r\nPositionLimitX=0.25\r\nFREELOOKMARKER=true\r\n[Light]\r\nLightMultiplier=2.5\r\n");
                File.WriteAllText(Path.Combine(dir, "İgame.toml"), "schema = 1\n[game]\nexe = \"GAME*.EXE\"\n[position]\nlimit_forward_m = 0.125\n");
                Profile profile = Profile.Load(dir, "gameişı.exe", () => new Profile.ExeFacts { Directory = dir, Product = "" });
                string file = Path.Combine(dir, "UniversalHeadTracking.игра.ini");
                Settings s = Settings.LoadAt(file, profile, DefaultsFile.At(defaults), defaults);
                Assert.Equal(0.125f, s.Position.LimitZ);
                Assert.Equal(0.25f, s.Position.LimitX);
                Assert.Equal(2.5f, s.Light.Multiplier);

                File.WriteAllText(file, File.ReadAllText(file).Replace("LightMultiplier=default", "LightMultiplier=1.75"));
                Assert.Equal(1.75f, Settings.LoadAt(file, profile, DefaultsFile.At(defaults), defaults).Light.Multiplier);
            }
            finally
            {
                CultureInfo.CurrentCulture = was;
            }
        }

        [Fact]
        public void An_edit_is_read_again()
        {
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "");
            string game = Path.Combine(_dir, "UniversalHeadTracking.G.ini");
            Settings.LoadAt(game, Profile.Parse("schema = 1\n", "g.toml"), DefaultsFile.At(defaults), defaults);
            Assert.Null(Settings.Reread());
            File.WriteAllText(game, File.ReadAllText(game).Replace("StockSights=default", "StockSights=true"));
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(1));
            Settings again = Settings.Reread();
            Assert.NotNull(again);
            Assert.Equal(AimMode.StockSights, again.AimMode);
        }

        [Fact]
        public void Widescreen_is_in_the_file_only_of_a_game_that_names_its_bars_and_an_edit_to_it_is_read_again()
        {
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "");
            string plain = Path.Combine(_dir, "UniversalHeadTracking.H.ini");
            Assert.True(Settings.LoadAt(plain, Profile.Parse("schema = 1\n", "h.toml"), DefaultsFile.At(defaults), defaults).Widescreen);
            Assert.DoesNotContain("Widescreen", File.ReadAllText(plain));

            string game = Path.Combine(_dir, "UniversalHeadTracking.G.ini");
            Profile bars = Profile.Parse("schema = 1\n[widescreen]\nbars = \"find(GameBars)\"\n", "g.toml");
            Assert.True(Settings.LoadAt(game, bars, DefaultsFile.At(defaults), defaults).Widescreen);
            Assert.Contains("Widescreen=default", File.ReadAllText(game));
            File.WriteAllText(game, File.ReadAllText(game).Replace("Widescreen=default", "Widescreen=false"));
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(1));
            Settings again = Settings.Reread();
            Assert.NotNull(again);
            Assert.False(again.Widescreen);
        }

        // Headstart writes a temporary and renames it over the game's file.
        private static void WriteLikeHeadstart(string path, string text)
        {
            File.WriteAllText(path + ".tmp-test", text);
            RenameLikeHeadstart(path + ".tmp-test", path);
        }

        // As Headstart's write_checked renames: a rename refused because the file is held open for a
        // moment (a virus scanner looking at the file just renamed into place) is tried again for
        // up to a second.
        private static void RenameLikeHeadstart(string tmp, string path)
        {
            for (int waited = 0; ; waited += 10)
            {
                if (MoveFileExW(tmp, path, ReplaceExisting | WriteThrough)) return;
                int error = Marshal.GetLastWin32Error();
                Assert.True((error == 5 || error == 32) && waited < 1000, "MoveFileExW failed with Windows error " + error);
                System.Threading.Thread.Sleep(10);
            }
        }

        private const uint ReplaceExisting = 0x1, WriteThrough = 0x8;

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool MoveFileExW(string from, string to, uint flags);

        [Fact]
        public void An_edit_wakes_the_watch_at_once_and_the_udp_port_stays_as_loaded()
        {
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "");
            string game = Path.Combine(_dir, "UniversalHeadTracking.G.ini");
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=6100\r\n");
            Settings s = Settings.LoadAt(game, Profile.Parse("schema = 1\n", "g.toml"), DefaultsFile.At(defaults), defaults);
            Assert.Equal(6100, s.UdpPort);
            EditWatch.Start(game);
            try
            {
                Assert.False(EditWatch.TakeEdit());
                var clock = System.Diagnostics.Stopwatch.StartNew();
                WriteLikeHeadstart(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=6200\r\n[Light]\r\nLightMultiplier=2.5\r\n");
                while (!EditWatch.TakeEdit())
                {
                    Assert.True(clock.ElapsedMilliseconds < 2000, "no change notification within 2 s");
                    System.Threading.Thread.Sleep(1);
                }
                // The old host polled every 500 ms; the notification comes far inside that.
                Assert.True(clock.ElapsedMilliseconds < 400, "the edit took " + clock.ElapsedMilliseconds + " ms to be seen");
                Settings again = Settings.Reread();
                Assert.NotNull(again);
                Assert.Equal(2.5f, again.Light.Multiplier);
                Assert.Equal(6100, again.UdpPort);
            }
            finally
            {
                EditWatch.Stop();
            }
        }

        // A write landing in the same clock tick as the one before it carries the same write time.
        private static void WriteInSameTick(string path, string text)
        {
            DateTime before = File.GetLastWriteTimeUtc(path);
            File.WriteAllText(path + ".tmp-test", text);
            File.SetLastWriteTimeUtc(path + ".tmp-test", before);
            RenameLikeHeadstart(path + ".tmp-test", path);
            Assert.Equal(before, File.GetLastWriteTimeUtc(path));
        }

        [Fact]
        public void A_slider_value_written_in_the_tick_of_the_one_before_is_read_all_the_same()
        {
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "");
            string game = Path.Combine(_dir, "UniversalHeadTracking.G.ini");
            string head = "[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=6100\r\n";
            File.WriteAllText(game, head);
            Settings.LoadAt(game, Profile.Parse("schema = 1\n", "g.toml"), DefaultsFile.At(defaults), defaults);
            Assert.Null(Settings.Reread());
            Assert.False(Settings.FileChanged());

            WriteInSameTick(game, head + "[Light]\r\nLightMultiplier=2.4\r\n");
            Assert.True(Settings.FileChanged());
            Assert.Equal(2.4f, Settings.Reread().Light.Multiplier);
            Assert.False(Settings.FileChanged());
            Assert.Null(Settings.Reread());

            WriteInSameTick(game, head + "[Light]\r\nLightMultiplier=2.5\r\n");
            Assert.Equal(2.5f, Settings.Reread().Light.Multiplier);

            // Defaults.ini the same: a row the game's file leaves alone follows it.
            WriteInSameTick(defaults, "[Position]\r\nCollisionEnabled=true\r\n");
            Assert.True(Settings.FileChanged());
            Assert.True(Settings.Reread().CollisionEnabled);
            Assert.Null(Settings.Reread());
        }

        // The files the Headstart app writes (crates/headstart-core/tests/fixtures) read as the app meant.
        [Fact]
        public void The_options_files_headstart_writes_read_as_written()
        {
            string defaults = Path.Combine(_dir, "defaults-options.ini");
            string game = Path.Combine(_dir, "game-options.ini");
            File.Copy(Path.Combine(Fixtures(), "defaults-options.ini"), defaults);
            File.Copy(Path.Combine(Fixtures(), "game-options.ini"), game);
            Profile none = Profile.Parse("schema = 1\n", "g.toml");

            Settings s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(50123, s.UdpPort);
            Assert.Equal(AimMode.StockSights, s.AimMode);
            Assert.Equal(0.25f, s.Position.LimitX, 4);
            Assert.Equal("F9", s.ToggleKeyName);
            Assert.Equal(2f, s.Light.Multiplier);
            Assert.Equal(0.3f, s.RemoteSmoothing, 4);

            File.Delete(game);
            s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(AimMode.FreeLookMarker, s.AimMode);
            Assert.Equal(0.3f, s.RemoteSmoothing, 4);
            Assert.Equal(4242, s.UdpPort);
        }

        private const string NotApplied =
            "smoothing: LocalSmoothing and RemoteSmoothing are not applied, from Defaults.ini or this game's file; smoothing is set in HeadStart, on its Tracker page";

        private static HeadTrackingSession Make(Settings s, int index) =>
            PlayerSessions.Make(new OpenTrackReceiver(), new TrackingProcessor(), new PositionProcessor(), s, index,
                TrackingMode.RotationAndPosition, m => { });

        // Headstart writes Accela and AccelaPlayers into the game's file; each player's session runs
        // at smoothing 0 whatever LocalSmoothing and RemoteSmoothing say, with the Accela stage on
        // the players listed, and an edit reaches the session it already has, as Host.Tune and
        // Host.Apply do it.
        [Fact]
        public void Accela_runs_on_the_players_headstart_lists_and_an_edit_reaches_the_same_session()
        {
            string game = Path.Combine(_dir, "UniversalHeadTracking.g.ini");
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "[Smoothing]\r\nLocalSmoothing=0.6\r\nRemoteSmoothing=0.7\r\n");
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccela=0.5\r\nAccelaPlayers=2,5\r\n");
            Profile none = Profile.Parse("schema = 1\n", "g.toml");

            Settings s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(0.6f, s.LocalSmoothing, 4);
            Assert.Equal("2, 5", s.AccelaPlayers);
            Assert.False(s.Smooths(0));
            Assert.True(s.Smooths(1));
            Assert.False(s.Smooths(2));
            Assert.True(s.Smooths(4));
            Assert.False(s.Smooths(8));

            PlayerTuning two = s.TuningFor(1);
            Assert.True(two.AccelaOn);
            Assert.Equal(0.5f, two.AccelaAmount, 4);
            Assert.Equal(s.Position.LimitX, two.Position.LimitX);

            HeadTrackingSession p1 = Make(s, 0);
            HeadTrackingSession p2 = Make(s, 1);
            Assert.False(p1.AccelaOn);
            Assert.True(p2.AccelaOn);
            Assert.Equal(0.5, p2.AccelaAmount, 4);
            Assert.Equal(0f, p2.LocalSmoothing);
            Assert.Equal(0f, p2.RemoteSmoothing);
            Assert.Equal(0f, p2.PositionSettings.LocalSmoothing);
            Assert.Equal(0f, p2.PositionSettings.RemoteSmoothing);

            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccela=0.25\r\nAccelaPlayers=1, 2\r\n[Position]\r\nPositionLimitX=0.11\r\n");
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(1));
            Settings edited = Settings.Reread();
            Assert.NotNull(edited);
            PlayerSessions.Retune(p1, edited, 0, TrackingMode.RotationOnly);
            PlayerSessions.Retune(p2, edited, 1, TrackingMode.RotationOnly);
            Assert.True(p1.AccelaOn);
            Assert.Equal(0.25, p1.AccelaAmount, 4);
            Assert.True(p2.AccelaOn);
            Assert.Equal(0.25, p2.AccelaAmount, 4);
            Assert.Equal(0.11f, p1.PositionSettings.LimitX, 4);
            Assert.Equal(TrackingMode.RotationOnly, p2.Mode);
            Assert.Equal(0f, p1.LocalSmoothing);
            Assert.Equal(0f, p1.RemoteSmoothing);

            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccela=0.25\r\nAccelaPlayers=\r\n");
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(2));
            edited = Settings.Reread();
            Assert.NotNull(edited);
            PlayerSessions.Retune(p1, edited, 0, TrackingMode.RotationAndPosition);
            PlayerSessions.Retune(p2, edited, 1, TrackingMode.RotationAndPosition);
            Assert.False(p1.AccelaOn);
            Assert.False(p2.AccelaOn);

            File.Delete(game);
            s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(0.75f, s.Accela, 4);
            Assert.False(s.Smooths(0));
        }

        [Fact]
        public void The_smoothing_lines_say_what_is_applied()
        {
            string game = Path.Combine(_dir, "UniversalHeadTracking.g.ini");
            string defaults = Path.Combine(_dir, "Defaults.ini");
            Profile none = Profile.Parse("schema = 1\n", "g.toml");

            File.WriteAllText(defaults, "[Smoothing]\r\nLocalSmoothing=0.6\r\n");
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccela=0.5\r\nAccelaPlayers=2, 5\r\n");
            Settings s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(new[] { NotApplied, "smoothing: Accela 0.50 on players 2, 5, set by HeadStart" }, Settings.SmoothingLines(s, null));

            // A reread that leaves both as they were says nothing more about them; one that changes
            // either says it again.
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccela=0.4\r\nAccelaPlayers=2, 5\r\n");
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(1));
            Settings same = Settings.Reread();
            Assert.Equal(new[] { "smoothing: Accela 0.40 on players 2, 5, set by HeadStart" }, Settings.SmoothingLines(same, s));
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nRemoteSmoothing=0.4\r\nAccela=0.4\r\nAccelaPlayers=2, 5\r\n");
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(2));
            Settings changed = Settings.Reread();
            Assert.Equal(new[] { NotApplied, "smoothing: Accela 0.40 on players 2, 5, set by HeadStart" }, Settings.SmoothingLines(changed, same));

            // Set in the game's own file, not Defaults.ini: still not applied, and still said.
            File.WriteAllText(defaults, "");
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nRemoteSmoothing=0.4\r\n");
            s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(new[] { NotApplied, "smoothing: none of this game's trackers are smoothed" }, Settings.SmoothingLines(s, null));

            // Both at their defaults: nothing to say about them.
            File.WriteAllText(defaults, "[Smoothing]\r\nLocalSmoothing=0\r\n");
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nRemoteSmoothing=0.15\r\nAccelaPlayers=1\r\n");
            s = Settings.LoadAt(game, none, DefaultsFile.At(defaults), defaults);
            Assert.Equal(new[] { "smoothing: Accela 0.75 on players 1, set by HeadStart" }, Settings.SmoothingLines(s, null));
        }

        [Fact]
        public void Players_this_game_has_no_tracker_for_are_named()
        {
            var s = new Settings { AccelaPlayers = "2, 5" };
            Settings.ReadSmoothedPlayers(s);
            Assert.Equal("smoothing: player 5 has no tracker in this game; HeadStart's list is for every game", Settings.UntrackedSmoothingLine(s, 4));
            Assert.Equal("smoothing: players 2, 5 have no tracker in this game; HeadStart's list is for every game", Settings.UntrackedSmoothingLine(s, 1));
            Assert.Null(Settings.UntrackedSmoothingLine(s, 8));
        }

        // A list edited by hand that the codec refuses is the table's to handle, at load and at a
        // reread: neither throws.
        [Fact]
        public void A_bad_list_in_the_file_reads_as_no_player()
        {
            string game = Path.Combine(_dir, "UniversalHeadTracking.g.ini");
            string defaults = Path.Combine(_dir, "Defaults.ini");
            File.WriteAllText(defaults, "");
            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccelaPlayers=9\r\n");
            Settings s = Settings.LoadAt(game, Profile.Parse("schema = 1\n", "g.toml"), DefaultsFile.At(defaults), defaults);
            Assert.Equal("", s.AccelaPlayers);
            Assert.Equal(0, s.SmoothedPlayers);

            File.WriteAllText(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nAccelaPlayers=2,2\r\n");
            File.SetLastWriteTimeUtc(game, DateTime.UtcNow.AddMinutes(1));
            Settings again = Settings.Reread();
            Assert.NotNull(again);
            Assert.Equal("", again.AccelaPlayers);
            Assert.Equal(0, again.SmoothedPlayers);
        }

        // The table reads AccelaPlayers with the codec, so a list it refuses here is a bug: thrown.
        [Fact]
        public void A_list_the_codec_refuses_is_a_bug_and_throws()
        {
            var s = new Settings { AccelaPlayers = "2, 9" };
            var e = Assert.Throws<InvalidOperationException>(() => Settings.ReadSmoothedPlayers(s));
            Assert.Equal("smoothing: AccelaPlayers '2, 9' is not a player list ('9' is not a player number from 1 to 8)", e.Message);
        }
    }
}
