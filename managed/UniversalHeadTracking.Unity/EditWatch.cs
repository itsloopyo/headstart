// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32.SafeHandles;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Wakes when Windows says a file in the game's settings folder or in Defaults.ini's folder
    /// was written, created or renamed over (Headstart writes a temporary and renames it over the
    /// file), and raises a flag the host takes once per frame. So an edit made in Headstart applies
    /// on the next frame, and nothing is read from disk while nothing changes. The game's folder
    /// holds every game's file, so a flag may be for another game's: Settings.Reread then finds
    /// nothing changed in ours.
    /// The thread waits in WaitHandle.WaitAny, which the game's Mono runtime can break into. Gone
    /// Home's runtime stops every other managed thread as the game closes
    /// (mono_thread_suspend_all_other_threads) and waits without end for each one to stop; a
    /// thread blocked in a P/Invoke'd WaitForMultipleObjects never does, and the game froze on
    /// close (2026-11-25). native/unity's uht_unity_mono_exit_tests makes that call in installed
    /// games' runtimes, MonoBleedingEdge ones too.
    /// </summary>
    internal static class EditWatch
    {
        private static volatile bool _edited;
        private static Thread _thread;
        private static ManualResetEvent _stop;

        /// <summary>Starts watching, once per run of the game. Throws when a folder cannot be watched.</summary>
        public static void Start(string settingsPath)
        {
            if (_thread != null) return;
            IntPtr[] handles = Watch(FoldersToWatch(settingsPath));
            ManualResetEvent stop = new ManualResetEvent(false);
            _stop = stop;
            _thread = new Thread(() => Run(handles, stop)) { IsBackground = true, Name = "UHT settings watch" };
            _thread.Start();
            Log.Line("config: watching for edits, applied as they land");
        }

        private static List<string> FoldersToWatch(string settingsPath)
        {
            var folders = new List<string> { Path.GetDirectoryName(Path.GetFullPath(settingsPath)) };
            // Where Headstart writes Defaults.ini. Under Wine the core may read one from the host's
            // config folder instead, which Headstart never writes; an edit made there by hand is
            // read at the next edit of this game's file or the next start.
            string defaults = Path.GetDirectoryName(Settings.HeadstartDefaults);
            if (Directory.Exists(defaults)) folders.Add(defaults);
            else Log.Line("config: " + defaults + " does not exist, so only this game's file is watched for edits");
            return folders;
        }

        private static IntPtr[] Watch(List<string> folders)
        {
            var handles = new IntPtr[folders.Count];
            for (int i = 0; i < folders.Count; i++)
            {
                handles[i] = FindFirstChangeNotificationW(folders[i], false, FileName | LastWrite | Size);
                if (handles[i] == Invalid)
                {
                    int error = Marshal.GetLastWin32Error();
                    for (int j = 0; j < i; j++) FindCloseChangeNotification(handles[j]);
                    throw NotWatched("watching " + folders[i] + " failed with Windows error " + error);
                }
            }
            return handles;
        }

        private static InvalidOperationException NotWatched(string because)
        {
            string why = "config: edits are not watched, so a change made in Headstart waits for the next start: " + because;
            Log.Line(why);
            return new InvalidOperationException(why);
        }

        /// <summary>True once for each wake since the last call: the host reads the settings again.</summary>
        public static bool TakeEdit()
        {
            if (!_edited) return false;
            _edited = false;
            return true;
        }

        /// <summary>Ends the watch and waits for its thread, for a test; Start may then run again.</summary>
        internal static void Stop()
        {
            if (_thread == null) throw new InvalidOperationException("EditWatch.Stop with no watch running");
            _stop.Set();
            _thread.Join();
            _stop.Close();
            _thread = null;
            _stop = null;
            _edited = false;
        }

        /// <summary>Raises the flag again, for a read that found the file changed but could not read it.</summary>
        public static void Again() => _edited = true;

        private static void Run(IntPtr[] handles, ManualResetEvent stop)
        {
            var waits = new WaitHandle[handles.Length + 1];
            for (int i = 0; i < handles.Length; i++) waits[i] = new ChangeNotification(handles[i]);
            waits[handles.Length] = stop;
            for (;;)
            {
                int woke;
                try
                {
                    woke = WaitHandle.WaitAny(waits);
                }
                catch (Exception e)
                {
                    Log.Line("config: watching for edits stopped: the wait threw " + e.GetType().Name + ": " + e.Message);
                    break;
                }
                // Nothing signalled: the wait was broken into (an APC, or the runtime stopping
                // the thread), so it is made again.
                if (woke == WaitHandle.WaitTimeout || woke == WaitIoCompletion) continue;
                if (woke == handles.Length) break;
                if (woke < 0 || woke > handles.Length)
                {
                    Log.Line("config: watching for edits stopped: the wait answered " + woke);
                    break;
                }
                // Asked again before the flag goes up, so an edit landing during the read raises it again.
                if (!FindNextChangeNotification(handles[woke]))
                {
                    Log.Line("config: watching for edits stopped: re-arming failed with Windows error " + Marshal.GetLastWin32Error());
                    break;
                }
                _edited = true;
            }
            foreach (IntPtr h in handles) FindCloseChangeNotification(h);
        }

        private const uint FileName = 0x1, Size = 0x8, LastWrite = 0x10;
        private const int WaitIoCompletion = 0xC0;
        private static readonly IntPtr Invalid = new IntPtr(-1);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr FindFirstChangeNotificationW(string path, bool subtree, uint filter);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool FindNextChangeNotification(IntPtr handle);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool FindCloseChangeNotification(IntPtr handle);

        /// <summary>A change notification handle as a WaitHandle. FindCloseChangeNotification closes it.</summary>
        private sealed class ChangeNotification : WaitHandle
        {
            public ChangeNotification(IntPtr handle)
            {
                SafeWaitHandle = new SafeWaitHandle(handle, false);
            }
        }
    }
}
