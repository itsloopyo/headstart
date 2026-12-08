// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class QuitTests
    {
        private static string RepoDir([CallerFilePath] string here = "") => Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", ".."));

        // Everything the Unity hosts compile: their own sources and cameraunlock-core's C#.
        private static IEnumerable<string> HostSources()
        {
            string repo = RepoDir();
            string[] dirs =
            {
                Path.Combine(repo, "managed", "UniversalHeadTracking.Unity"),
                Path.Combine(repo, "managed", "UniversalHeadTracking.Unity.Legacy"),
                Path.Combine(repo, "cameraunlock-core", "csharp", "src", "CameraUnlock.Core"),
                Path.Combine(repo, "cameraunlock-core", "csharp", "src", "CameraUnlock.Core.Unity"),
            };
            string sep = Path.DirectorySeparatorChar.ToString();
            return dirs.SelectMany(d => Directory.EnumerateFiles(d, "*.cs", SearchOption.AllDirectories))
                .Where(f => !f.Contains(sep + "obj" + sep) && !f.Contains(sep + "bin" + sep));
        }

        private static readonly Regex Plain = new Regex(
            @"(?<![\w.])(WaitForSingleObject|WaitForMultipleObjects|Sleep|MsgWaitForMultipleObjects|MsgWaitForMultipleObjectsEx|SignalObjectAndWait)\s*\(");

        // A call to an Ex wait, its arguments in group 3; group 1 marks a declaration.
        private static readonly Regex Ex = new Regex(
            @"(\bextern\s+\w+\s+)?\b(WaitForSingleObjectEx|WaitForMultipleObjectsEx|SleepEx)\s*\(([^;{]*?)\)\s*[;{=!<>)&|]");

        private static IEnumerable<string> Unalertable(string code) =>
            Plain.Matches(code).Cast<Match>()
                .Concat(Ex.Matches(code).Cast<Match>()
                    .Where(m => !m.Groups[1].Success && m.Groups[3].Value.Split(',').Last().Trim() != "true"))
                .Select(m => m.Value);

        private static string WithoutComments(string source) =>
            Regex.Replace(source, @"/\*.*?\*/|//[^\n]*", "", RegexOptions.Singleline);

        // Unity's quit waits in mono_thread_suspend_all_other_threads until every managed thread is
        // suspended, and a thread parked in a native wait that is not alertable never is: Gone Home
        // hung on exit with its window up (2026-11-25) while EditWatch sat in
        // WaitForMultipleObjects(INFINITE). A managed wait (WaitHandle.WaitAny) or an alertable
        // native one both let the quit through.
        [Fact]
        public void No_host_thread_parks_in_a_native_wait_that_Unitys_quit_cannot_suspend()
        {
            var found = new List<string>();
            foreach (string file in HostSources())
                found.AddRange(Unalertable(WithoutComments(File.ReadAllText(file))).Select(w => Path.GetFileName(file) + ": " + w));
            Assert.True(found.Count == 0, "native waits Unity's quit cannot suspend:\n" + string.Join("\n", found));
        }

        [Theory]
        [InlineData("uint w = WaitForMultipleObjects(2, h, false, Infinite);")]
        [InlineData("if (WaitForSingleObjectEx(h, Infinite, false) != 0) return;")]
        [InlineData("var r = WaitForMultipleObjectsEx(n, w, false,\n    ReturnMs, false);")]
        [InlineData("[DllImport(\"kernel32.dll\")] static extern uint WaitForSingleObject(IntPtr h, uint ms);")]
        [InlineData("SleepEx(100, false);")]
        public void The_scan_catches_a_wait_that_is_not_alertable(string code) => Assert.NotEmpty(Unalertable(code));

        [Theory]
        [InlineData("uint woke = WaitForMultipleObjectsEx((uint)waits.Length, waits, false, ReturnMs, true);")]
        [InlineData("private static extern uint WaitForMultipleObjectsEx(uint count, IntPtr[] handles, bool waitAll, uint milliseconds, bool alertable);")]
        [InlineData("Thread.Sleep(100);")]
        [InlineData("woke = WaitHandle.WaitAny(waits);")]
        public void The_scan_passes_an_alertable_wait_and_managed_sleeps(string code) => Assert.Empty(Unalertable(code));
    }
}
