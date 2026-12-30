// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Config;
using CameraUnlock.Core.Data;
using CameraUnlock.Core.Processing;
using CameraUnlock.Core.Protocol;
using CameraUnlock.Core.Tracking;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The player's options for this game: UniversalHeadTracking.&lt;exe stem&gt;.ini beside the
    /// backend, over Defaults.ini, with the same rows as native/common's config.cpp so the Headstart
    /// app reads and writes it as it does every other backend's. What the profile gives (aim mode,
    /// keys, LightMultiplier, lean limits) is the game's own default for that row. Headstart writes
    /// [Network] UdpPort before it injects.
    /// </summary>
    public sealed class Settings : HeadTrackingConfigData
    {
        public AimMode AimMode => AimModes.Decode(TrueFreeLook, FreeLookMarker, StockSights);

        public static ConfigTable<Settings> Table(Profile profile)
        {
            var concepts = new List<ConceptDescriptor>
            {
                    ConfigConcepts.UdpPort,
                    ConfigConcepts.EnableOnStartup,
                    ConfigConcepts.WorldSpaceYaw,
                    ConfigConcepts.RotationEnabled,
                    ConfigConcepts.DataFreshnessMs,
                    ConfigConcepts.LocalSmoothing,
                    ConfigConcepts.RemoteSmoothing,
                    ConfigConcepts.Accela,
                    ConfigConcepts.AccelaPlayers,
                    ConfigConcepts.PositionEnabled,
                    ConfigConcepts.TrueFreeLook,
                    ConfigConcepts.FreeLookMarker,
                    ConfigConcepts.StockSights,
                    ConfigConcepts.PositionLimitX,
                    ConfigConcepts.PositionLimitY,
                    ConfigConcepts.PositionLimitYDown,
                    ConfigConcepts.PositionLimitZ,
                    ConfigConcepts.PositionLimitZBack,
                    ConfigConcepts.CollisionEnabled,
                    ConfigConcepts.CollisionReleaseSmoothing,
                    ConfigConcepts.ToggleKey,
                    ConfigConcepts.CycleTrackingModeKey,
                    ConfigConcepts.YawModeKey,
                    ConfigConcepts.TrueFreeLookKey,
                    ConfigConcepts.LightMultiplier,
                    ConfigConcepts.GameFov,
            };
            // Only a game with a first-person view has its key in its file.
            if (profile.FirstPerson != null) concepts.Add(ConfigConcepts.FirstPersonKey);
            // Only a game with a gate marked cutscene has CutsceneTracking in its file.
            if (HasCutsceneGate(profile)) concepts.Add(ConfigConcepts.CutsceneTracking);
            // Only a game whose profile names its own bars has Widescreen in its file.
            if (profile.Widescreen != null) concepts.Add(ConfigConcepts.Widescreen);
            ConfigTable<Settings> table = HeadTrackingConfigTable.Create<Settings>(concepts.ToArray())
                .Select(ConfigConcepts.WorldSpaceYaw).Writable()
                .Select(ConfigConcepts.RotationEnabled).Writable()
                .Select(ConfigConcepts.PositionEnabled).Writable()
                .Select(ConfigConcepts.TrueFreeLook).Writable()
                .Select(ConfigConcepts.FreeLookMarker).Writable()
                .Select(ConfigConcepts.StockSights).Writable();
            foreach (ProfileDefault d in ProfileDefaults(profile)) table.Select(d.Row).PerGame(d.Value);
            return table;
        }

        private struct ProfileDefault
        {
            public ConceptDescriptor Row;
            public string Value;
        }

        // The rows this game's profile gives a default of its own, in the order they are logged.
        private static List<ProfileDefault> ProfileDefaults(Profile profile)
        {
            var rows = new List<ProfileDefault>();
            AddKey(rows, ConfigConcepts.ToggleKey, profile.Hotkeys.Toggle);
            AddKey(rows, ConfigConcepts.CycleTrackingModeKey, profile.Hotkeys.CycleTrackingMode);
            AddKey(rows, ConfigConcepts.YawModeKey, profile.Hotkeys.YawMode);
            AddKey(rows, ConfigConcepts.FirstPersonKey, profile.Hotkeys.FirstPerson);
            AddNumber(rows, ConfigConcepts.LightMultiplier, profile.LightMultiplier);
            AddNumber(rows, ConfigConcepts.PositionLimitX, profile.Limits.X);
            AddNumber(rows, ConfigConcepts.PositionLimitY, profile.Limits.Up);
            AddNumber(rows, ConfigConcepts.PositionLimitYDown, profile.Limits.Down);
            AddNumber(rows, ConfigConcepts.PositionLimitZ, profile.Limits.Forward);
            AddNumber(rows, ConfigConcepts.PositionLimitZBack, profile.Limits.Back);
            return rows;
        }

        private static void AddKey(List<ProfileDefault> rows, ConceptDescriptor row, string keys)
        {
            if (keys.Length > 0) rows.Add(new ProfileDefault { Row = row, Value = keys });
        }

        private static void AddNumber(List<ProfileDefault> rows, ConceptDescriptor row, double? value)
        {
            if (value.HasValue) rows.Add(new ProfileDefault { Row = row, Value = value.Value.ToString("R", CultureInfo.InvariantCulture) });
        }

        private static bool HasCutsceneGate(Profile profile) => profile.Gates.Exists(g => g.Cutscene);

        // CutsceneTracking as the last applied read found it, for the gates.
        private static volatile bool _cutscenesTracked;
        // Whether the game's file carries CutsceneTracking, for the value lines.
        private static bool _cutscenesRow;

        /// <summary>
        /// Whether CutsceneTracking is on in the file as last read: the gates marked cutscene let the
        /// pose through. False until the file is loaded, and in a game whose file does not carry the row.
        /// </summary>
        public static bool CutscenesTracked => _cutscenesTracked;

        private static ConfigOwner<Settings> _owner;
        private static Settings _loaded;
        // The last read's values, for what a reread changed.
        private static Settings _lastRead;
        // UdpPort as the last read found it in the file, so a change to it is logged once.
        private static int _portInFile;

        /// <summary>
        /// Where Headstart writes Defaults.ini: %AppData%\CameraUnlock\Defaults.ini. Under Wine on a
        /// Linux host, Headstart runs natively and writes $XDG_CONFIG_HOME/CameraUnlock/Defaults.ini
        /// (normally ~/.config), the file the core reads first there, as Wine maps it.
        /// </summary>
        internal static string HeadstartDefaults =>
            Path.Combine(Path.Combine(WineHostConfig() ?? Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "CameraUnlock"), "Defaults.ini");

        [DllImport("ntdll.dll", EntryPoint = "wine_get_host_version", CallingConvention = CallingConvention.Cdecl)]
        private static extern void WineGetHostVersion(out IntPtr sysname, out IntPtr release);

        [DllImport("kernel32.dll", EntryPoint = "wine_get_dos_file_name", CallingConvention = CallingConvention.Cdecl)]
        private static extern IntPtr WineGetDosFileName(byte[] unixPath);

        private static bool _wineHostRead;
        private static string _wineHostConfig;

        /// <summary>
        /// Under Wine on Linux, the host's config folder as a path in this prefix, the way
        /// native/common/src/wine_host.cpp finds it; null on Windows, on another host, or where no
        /// drive maps it.
        /// </summary>
        private static string WineHostConfig()
        {
            if (_wineHostRead) return _wineHostConfig;
            _wineHostRead = true;
            try
            {
                IntPtr sysname, release;
                WineGetHostVersion(out sysname, out release);
                if (sysname == IntPtr.Zero || Marshal.PtrToStringAnsi(sysname) != "Linux") return null;
                string unix = Environment.GetEnvironmentVariable("WINE_HOST_XDG_CONFIG_HOME");
                if (string.IsNullOrEmpty(unix) || unix[0] != '/')
                {
                    string home = Environment.GetEnvironmentVariable("WINE_HOST_HOME");
                    if (string.IsNullOrEmpty(home) || home[0] != '/') return null;
                    unix = home.TrimEnd('/') + "/.config";
                }
                byte[] bytes = Encoding.UTF8.GetBytes(unix.TrimEnd('/') + "\0");
                IntPtr dos = WineGetDosFileName(bytes);
                if (dos == IntPtr.Zero) return null;
                // Wine's HeapAlloc'd copy is left: this runs once.
                string path = Marshal.PtrToStringUni(dos);
                if (path == null || path.Length < 3 || path[1] != ':' || path[2] != '\\') return null;
                _wineHostConfig = path;
            }
            catch (EntryPointNotFoundException)
            {
                // Windows, or a Wine that hides its exports.
            }
            catch (DllNotFoundException)
            {
            }
            return _wineHostConfig;
        }

        // The two files as the last reread found them. The owner's FileChanged compares write
        // times only, and Windows stamps a write with the clock's current tick: two writes inside
        // one tick (about 0.5 to 15.6 ms, whatever timer resolution the machine runs at) carry the
        // same time, so a slider's last value written in the tick of the reread before it looked
        // unchanged and never reached the game. Headstart writes a new temporary and renames it over
        // the file, so each write leaves a file with a new file ID: the ID, the change time and the
        // size are compared too. They are read from the folder's listing, never by opening the
        // file: Headstart's MoveFileExW fails while any handle is open on the file it replaces, and
        // does not retry.
        private sealed class FileKey
        {
            // The Win32 error listing the folder, 0 when listed. A folder that stays unlistable
            // compares equal to itself, so it settles instead of being read again every frame.
            public int Error;
            public bool Present;
            public long Id, WriteTime, ChangeTime, Size;

            public bool Same(FileKey o) =>
                Error == o.Error && Present == o.Present && Id == o.Id && WriteTime == o.WriteTime && ChangeTime == o.ChangeTime && Size == o.Size;

            // The last listing error logged for each file, so one that persists is logged once.
            private static readonly Dictionary<string, int> Logged = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);

            public static FileKey Of(string path)
            {
                string full = Path.GetFullPath(path);
                var key = new FileKey();
                IntPtr dir = CreateFileW(Path.GetDirectoryName(full), ListDirectory, ShareAll, IntPtr.Zero, OpenExisting, BackupSemantics, IntPtr.Zero);
                if (dir == Invalid)
                {
                    key.Error = Marshal.GetLastWin32Error();
                    // A folder that is not there holds no file: the owner counts that as a missing file too.
                    if (key.Error == FileNotFound || key.Error == PathNotFound) key.Error = 0;
                }
                else
                {
                    try
                    {
                        key.FindIn(dir, Path.GetFileName(full));
                    }
                    finally
                    {
                        CloseHandle(dir);
                    }
                }
                LogListingErrorOnce(full, key.Error);
                return key;
            }

            private void FindIn(IntPtr dir, string name)
            {
                IntPtr buffer = Marshal.AllocHGlobal(BufferSize);
                try
                {
                    int info = IdBothDirectoryRestartInfo;
                    while (!Present)
                    {
                        if (!GetFileInformationByHandleEx(dir, info, buffer, BufferSize))
                        {
                            int error = Marshal.GetLastWin32Error();
                            if (error != NoMoreFiles) Error = error;
                            break;
                        }
                        info = IdBothDirectoryInfo;
                        ReadEntries(buffer, name);
                    }
                }
                finally
                {
                    Marshal.FreeHGlobal(buffer);
                }
            }

            // One buffer of FILE_ID_BOTH_DIR_INFO entries, each giving the offset of the next and the last giving 0.
            private void ReadEntries(IntPtr buffer, string name)
            {
                for (int at = 0; ;)
                {
                    IntPtr entry = new IntPtr(buffer.ToInt64() + at);
                    int next = Marshal.ReadInt32(entry, NextEntryOffset);
                    int length = Marshal.ReadInt32(entry, FileNameLengthOffset) / sizeof(char);
                    string entryName = Marshal.PtrToStringUni(new IntPtr(entry.ToInt64() + FileNameOffset), length);
                    if (string.Equals(entryName, name, StringComparison.OrdinalIgnoreCase))
                    {
                        Present = true;
                        WriteTime = Marshal.ReadInt64(entry, LastWriteTimeOffset);
                        ChangeTime = Marshal.ReadInt64(entry, ChangeTimeOffset);
                        Size = Marshal.ReadInt64(entry, EndOfFileOffset);
                        Id = Marshal.ReadInt64(entry, FileIdOffset);
                    }
                    if (next == 0) break;
                    at += next;
                }
            }

            private static void LogListingErrorOnce(string full, int error)
            {
                Logged.TryGetValue(full, out int logged);
                if (error != 0 && error != logged)
                    Log.Line("config: listing the folder of " + full + " failed with Windows error " + error +
                             ", so an edit made in the same clock tick as the one before it may wait for the next edit");
                Logged[full] = error;
            }

            // Where FILE_ID_BOTH_DIR_INFO keeps each field, in bytes from the entry's start. FileNameLength is in bytes.
            private const int NextEntryOffset = 0, LastWriteTimeOffset = 24, ChangeTimeOffset = 32, EndOfFileOffset = 40,
                FileNameLengthOffset = 60, FileIdOffset = 96, FileNameOffset = 104;
            private const int BufferSize = 16 * 1024;
            private const int IdBothDirectoryInfo = 10, IdBothDirectoryRestartInfo = 11;
            private const uint ListDirectory = 0x1, ShareAll = 0x7, OpenExisting = 3, BackupSemantics = 0x02000000;
            private const int FileNotFound = 2, PathNotFound = 3, NoMoreFiles = 18;
            private static readonly IntPtr Invalid = new IntPtr(-1);

            [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
            private static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr security, uint disposition, uint flags, IntPtr template);

            [DllImport("kernel32.dll", SetLastError = true)]
            private static extern bool GetFileInformationByHandleEx(IntPtr file, int infoClass, IntPtr buffer, int size);

            [DllImport("kernel32.dll", SetLastError = true)]
            private static extern bool CloseHandle(IntPtr handle);
        }

        // How many times a reread reads again when a file changed while Reload read it, before it
        // leaves the rest to the next frame's check.
        private const int MaxRereads = 8;

        private static string _path;
        private static string _defaultsPath;
        private static FileKey _seenGame;
        private static FileKey _seenDefaults;

        /// <param name="headstartDefaults">The Defaults.ini Headstart writes (<see cref="HeadstartDefaults"/>),
        /// compared by its file ID, change time and size between rereads.</param>
        public static Settings LoadAt(string path, Profile profile, DefaultsFile defaults, string headstartDefaults)
        {
            // Read before Load reads them, so an edit landing during Load differs at the first
            // reread. Where Load creates or rewrites a file, that reread finds the owner's own
            // bytes and applies nothing.
            _path = path;
            _defaultsPath = headstartDefaults;
            _seenGame = FileKey.Of(path);
            // Before Load too: where Load creates Defaults.ini, the first check finds the owner's
            // own file and applies nothing.
            _seenDefaults = FileKey.Of(headstartDefaults);
            _owner = new ConfigOwner<Settings>(new ConfigOwnerOptions<Settings>
            {
                Path = path,
                Table = Table(profile),
                Header = new RenderHeader("Universal Head Tracking"),
                Defaults = defaults,
                StatusSink = m => Log.Line("config: " + m),
            });
            LogGameDefaults(profile);
            _cutscenesRow = HasCutsceneGate(profile);
            ConfigLoadResult<Settings> result = _owner.Load();
            foreach (string line in result.Log) Log.Line("config: " + line);
            if (!string.IsNullOrEmpty(result.Reason)) Log.Line("config: " + result.Reason);
            Log.Line("config: " + result.Status);
            ReadSmoothedPlayers(result.Config);
            LogValues(result.Config, null);
            _loaded = result.Config;
            _lastRead = result.Config;
            _cutscenesTracked = result.Config.CutsceneTracking;
            _portInFile = result.Config.UdpPort;
            _rereadLog = new List<string>();
            return result.Config;
        }

        /// <summary>The file or Defaults.ini differs from what was last read: its write time, file ID, change time or size.</summary>
        public static bool FileChanged() => _owner.FileChanged() || !FileKey.Of(_path).Same(_seenGame) || !FileKey.Of(_defaultsPath).Same(_seenDefaults);

        // Reload, again while the files change under it, so the seen files are the ones the result
        // was read from: listed before and after, the same means Reload read those. Where they
        // never settle, the seen files stay the ones from before the last Reload, which differ from the
        // file's, so the next frame's check reads again. The result is the last Applied one, as an
        // Unchanged or Unreadable read after it leaves the settings it gave.
        private static ConfigReloadResult<Settings> ReloadSettled()
        {
            ConfigReloadResult<Settings> applied = null;
            ConfigReloadResult<Settings> last = null;
            for (int i = 0; i < MaxRereads; i++)
            {
                FileKey game = FileKey.Of(_path);
                FileKey defaults = FileKey.Of(_defaultsPath);
                last = _owner.Reload();
                if (last.Status == ConfigReloadStatus.Applied) applied = last;
                _seenGame = game;
                _seenDefaults = defaults;
                if (FileKey.Of(_path).Same(game) && FileKey.Of(_defaultsPath).Same(defaults)) break;
            }
            return applied ?? last;
        }

        // The lines the last reread logged: a slider dragged in Headstart writes about 30 times a
        // second, and each reread logs only what differs from the one before.
        private static List<string> _rereadLog = new List<string>();

        /// <summary>
        /// The options again when the file or Defaults.ini changed since they were last read, else
        /// null. UdpPort keeps the value read at load; a change to it is logged.
        /// </summary>
        public static Settings Reread()
        {
            if (!FileChanged()) return null;
            ConfigReloadResult<Settings> result = ReloadSettled();
            bool applied = result.Status == ConfigReloadStatus.Applied;
            var lines = new List<string>();
            foreach (string line in result.Log) lines.Add("config: " + line);
            if (applied)
            {
                ReadSmoothedPlayers(result.Config);
                lines.AddRange(ValueLines(result.Config, _lastRead));
                Log.Line("config: read again after an edit");
            }
            LogNewLines(lines);
            if (!applied) return null;
            Settings c = result.Config;
            KeepLoadedPort(c);
            _lastRead = c;
            _cutscenesTracked = c.CutsceneTracking;
            return c;
        }

        private static void LogNewLines(List<string> lines)
        {
            foreach (string line in lines)
                if (!_rereadLog.Contains(line)) Log.Line(line);
            _rereadLog = lines;
        }

        private static void KeepLoadedPort(Settings c)
        {
            if (c.UdpPort != _portInFile && c.UdpPort != _loaded.UdpPort)
                Log.Line("config: UdpPort is now " + c.UdpPort + ", and the tracker stays on port " + _loaded.UdpPort +
                         " until the game next starts: HeadStart gives every copy of a game its own port through this one file, " +
                         "so a running copy keeps the one it started with");
            _portInFile = c.UdpPort;
            // The port in effect is the one read at load, whatever the file says now.
            c.UdpPort = _loaded.UdpPort;
        }

        private static void LogGameDefaults(Profile profile)
        {
            Log.Feature("cutscenes", HasCutsceneGate(profile) ? null
                : profile.Gates.Count == 0 ? "the profile names no [[gate]], so nothing tells a cutscene apart"
                : "none of the profile's [[gate]]s is marked cutscene, so cutscenes stay held with the other gates");
            foreach (ProfileDefault d in ProfileDefaults(profile))
                Log.Line("config: this game's profile defaults " + d.Row.Key + " to " + d.Value);
        }

        private static void LogValues(Settings c, Settings before)
        {
            foreach (string line in ValueLines(c, before)) Log.Line(line);
        }

        private static List<string> ValueLines(Settings c, Settings before)
        {
            var lines = new List<string>();
            lines.Add("config: udpPort=" + c.UdpPort + " enable=" + (c.EnableOnStartup ? 1 : 0) + " rotation=" + (c.RotationEnabled ? 1 : 0) +
                      " position=" + (c.PositionEnabled ? 1 : 0) + " yaw=" + (c.WorldSpaceYaw ? "world" : "local") +
                      " freshness=" + c.DataFreshnessMs + " ms");
            lines.AddRange(SmoothingLines(c, before));
            lines.Add("config: " + AimModes.Label(c.AimMode) + "; lean limits x " + M(c.Position.LimitX) + " up " + M(c.Position.LimitY) +
                      " down " + M(c.Position.LimitYDown) + " forward " + M(c.Position.LimitZ) + " back " + M(c.Position.LimitZBack) +
                      " m; collision " + (c.CollisionEnabled ? "on" : "off") + ", release " + M(c.CollisionReleaseSmoothing) +
                      "; light " + M(c.Light.Multiplier) + "x");
            if (_cutscenesRow)
                lines.Add(c.CutsceneTracking ? "config: CutsceneTracking on, so the gates marked cutscene let the pose through, but in a VR headset only those marked conversation too"
                                             : "config: CutsceneTracking off, so cutscenes hold the pose with the other gates");
            return lines;
        }

        private static string M(float v) => v.ToString("0.00", CultureInfo.InvariantCulture);

        /// <summary>
        /// Bit n for player n + 1: <see cref="HeadTrackingConfigData.AccelaPlayers"/> as read once
        /// when the file is, so nothing parses the text on the game's thread after.
        /// </summary>
        public int SmoothedPlayers { get; private set; }

        // AccelaPlayers lists players 1 to 8.
        private const int MaxPlayers = 8;

        /// <summary>Whether AccelaPlayers lists the player at <paramref name="index"/>, 0 for player one.</summary>
        public bool Smooths(int index) => index >= 0 && index < MaxPlayers && (SmoothedPlayers & (1 << index)) != 0;

        /// <summary>
        /// Sets <see cref="SmoothedPlayers"/> from AccelaPlayers with core's PlayerListCodec. The
        /// table has already read the row with that codec, so a list it refuses here is a bug:
        /// logged and thrown.
        /// </summary>
        /// <exception cref="InvalidOperationException">AccelaPlayers is not a player list.</exception>
        public static void ReadSmoothedPlayers(Settings c)
        {
            c.SmoothedPlayers = 0;
            if (!new PlayerListCodec().TryParse(Encoding.UTF8.GetBytes(c.AccelaPlayers), out string canonical, out string error))
            {
                string why = "smoothing: AccelaPlayers '" + c.AccelaPlayers + "' is not a player list (" + error + ")";
                Log.Line(why);
                throw new InvalidOperationException(why);
            }
            // The canonical text is single digits 1 to 8 joined by ", ".
            foreach (char d in canonical)
                if (d >= '1' && d <= '8') c.SmoothedPlayers |= 1 << (d - '1');
        }

        /// <summary>
        /// The lines LogValues writes about smoothing: at load <paramref name="before"/> is null; after
        /// an edit it is the last read, and the line on LocalSmoothing and RemoteSmoothing comes only
        /// when the edit changed one of them.
        /// </summary>
        public static List<string> SmoothingLines(Settings c, Settings before)
        {
            var lines = new List<string>();
            var builtIn = new Settings();
            bool changed = before == null || c.LocalSmoothing != before.LocalSmoothing || c.RemoteSmoothing != before.RemoteSmoothing;
            if (changed && (c.LocalSmoothing != builtIn.LocalSmoothing || c.RemoteSmoothing != builtIn.RemoteSmoothing))
                lines.Add("smoothing: LocalSmoothing and RemoteSmoothing are not applied, from Defaults.ini or this game's file; smoothing is set in HeadStart, on its Tracker page");
            lines.Add(c.SmoothedPlayers == 0
                ? "smoothing: none of this game's trackers are smoothed"
                : "smoothing: Accela " + M(c.Accela) + " on players " + c.AccelaPlayers + ", set by HeadStart");
            return lines;
        }

        /// <summary>
        /// The line naming the players AccelaPlayers lists past the first <paramref name="trackers"/>,
        /// which this game has no tracker for; null when it lists none.
        /// </summary>
        public static string UntrackedSmoothingLine(Settings c, int trackers)
        {
            var players = new List<string>();
            for (int i = trackers; i < MaxPlayers; i++)
                if (c.Smooths(i)) players.Add((i + 1).ToString(CultureInfo.InvariantCulture));
            if (players.Count == 0) return null;
            return "smoothing: " + (players.Count == 1 ? "player " : "players ") + string.Join(", ", players.ToArray()) +
                   (players.Count == 1 ? " has" : " have") + " no tracker in this game; HeadStart's list is for every game";
        }

        /// <summary>
        /// What player <paramref name="index"/>'s session (0 for player one) takes from these
        /// options: the lean limits at smoothing 0, and the Accela stage on at Accela when
        /// AccelaPlayers lists that player. LocalSmoothing and RemoteSmoothing are not applied.
        /// </summary>
        public PlayerTuning TuningFor(int index)
        {
            PositionSettings l = Position;
            // The processor's +z is backward.
            return new PlayerTuning(
                new PositionSettings(1f, 1f, 1f, l.LimitX, l.LimitY, l.LimitYDown, l.LimitZ, l.LimitZBack, 0f, 0f),
                Smooths(index), Accela);
        }

        /// <summary>Saves a value a hotkey has just applied; a failed save is logged and the session keeps it.</summary>
        public static void Save(string rows, Action<Settings> change)
        {
            ConfigSaveResult saved = _owner.Save(change);
            if (saved.Status != ConfigSaveStatus.Saved) Log.Line("config: " + rows + " " + saved.Status + ": " + saved.Reason);
            foreach (string line in saved.Log) Log.Line("config: " + line);
        }

        public static void SaveAimMode(AimMode mode)
        {
            AimModes.Encode(mode, out bool trueFreeLook, out bool freeLookMarker, out bool stockSights);
            Save("[Position] TrueFreeLook, FreeLookMarker and StockSights", s =>
            {
                s.TrueFreeLook = trueFreeLook;
                s.FreeLookMarker = freeLookMarker;
                s.StockSights = stockSights;
            });
        }
    }

    /// <summary>The tracking half of Host.Tune and Host.Apply, for a player's session.</summary>
    public static class PlayerSessions
    {
        /// <summary>
        /// A new session for player <paramref name="index"/> over its processors, the rotation one
        /// put at smoothing 0 first, since the session takes its smoothing from it.
        /// </summary>
        public static HeadTrackingSession Make(ITrackingDataSource source, TrackingProcessor rotation, PositionProcessor position,
            Settings settings, int index, TrackingMode mode, Action<string> log)
        {
            rotation.LocalSmoothing = 0f;
            rotation.RemoteSmoothing = 0f;
            rotation.Sensitivity = new SensitivitySettings(1f, 1f, 1f);
            var session = new HeadTrackingSession(source, rotation, position) { Log = log, Mode = mode };
            settings.TuningFor(index).ApplyTo(session);
            return session;
        }

        /// <summary>An edit's lean limits, Accela stage and mode on the session the player already has.</summary>
        public static void Retune(HeadTrackingSession session, Settings settings, int index, TrackingMode mode)
        {
            settings.TuningFor(index).ApplyTo(session);
            session.Mode = mode;
        }
    }

    /// <summary>What <see cref="Settings.TuningFor"/> gives a player's session.</summary>
    public readonly struct PlayerTuning
    {
        public readonly PositionSettings Position;
        public readonly bool AccelaOn;
        public readonly float AccelaAmount;

        public PlayerTuning(PositionSettings position, bool accelaOn, float accelaAmount)
        {
            Position = position;
            AccelaOn = accelaOn;
            AccelaAmount = accelaAmount;
        }

        /// <summary>
        /// Puts this on <paramref name="session"/> in place, so an edit keeps the Accela stage's
        /// and the interpolators' state. Call on the thread that calls its Update.
        /// </summary>
        public void ApplyTo(HeadTrackingSession session)
        {
            session.PositionSettings = Position;
            session.AccelaAmount = AccelaAmount;
            session.AccelaOn = AccelaOn;
        }
    }
}
