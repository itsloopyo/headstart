// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;

namespace UniversalHeadTracking.Unity.Tests
{
    // A backend's shipped profiles are in this repository's native/<backend>/profiles and in the
    // private headstart-prerelease repository's, cloned beside the main checkout, as
    // crates/headstart-core/src/shipped.rs finds it. Only CI and a build that sets
    // HEADSTART_NO_PRERELEASE go without it.
    internal static class ShippedProfileDirs
    {
        private static readonly Lazy<string> PrereleaseNative = new Lazy<string>(FindPrereleaseNative);

        private static string Repo([CallerFilePath] string here = "") =>
            Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", ".."));

        private static string FindPrereleaseNative()
        {
            string named = Environment.GetEnvironmentVariable("HEADSTART_PRERELEASE");
            if (named != null)
            {
                if (!Path.IsPathRooted(named) || !Directory.Exists(Path.Combine(named, "native")))
                    throw new InvalidOperationException("HEADSTART_PRERELEASE must be the absolute path of a headstart-prerelease checkout, and '" +
                                                        named + "' has no native folder");
                return Path.Combine(named, "native");
            }
            var git = new ProcessStartInfo("git", "rev-parse --path-format=absolute --git-common-dir")
            {
                WorkingDirectory = Repo(),
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
            };
            using Process p = Process.Start(git);
            string common = p.StandardOutput.ReadToEnd().Trim();
            string error = p.StandardError.ReadToEnd();
            p.WaitForExit();
            if (p.ExitCode != 0) throw new InvalidOperationException("git rev-parse --git-common-dir: " + error);
            string dir = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(common))), "headstart-prerelease");
            if (Directory.Exists(Path.Combine(dir, ".git"))) return Path.Combine(dir, "native");
            if (Environment.GetEnvironmentVariable("CI") != null || Environment.GetEnvironmentVariable("HEADSTART_NO_PRERELEASE") != null)
                return null;
            throw new InvalidOperationException("the pre-release games' repository is missing: clone itsloopyo/headstart-prerelease to " + dir +
                                                ", or set HEADSTART_NO_PRERELEASE=1 to build without them");
        }

        public static List<string> For(string backend)
        {
            var dirs = new List<string>();
            string here = Path.Combine(Repo(), "native", backend, "profiles");
            if (Directory.Exists(here)) dirs.Add(here);
            if (PrereleaseNative.Value != null)
            {
                string there = Path.Combine(PrereleaseNative.Value, backend, "profiles");
                if (Directory.Exists(there)) dirs.Add(there);
            }
            return dirs;
        }

        public static List<string> Files(string backend)
        {
            var files = new List<string>();
            foreach (string dir in For(backend)) files.AddRange(Directory.GetFiles(dir, "*.toml"));
            return files;
        }

        // The shipped profile `file` of a backend, or null when neither folder holds it, which
        // without headstart-prerelease is every one that repository holds.
        public static string Find(string backend, string file)
        {
            foreach (string dir in For(backend))
                if (File.Exists(Path.Combine(dir, file))) return Path.Combine(dir, file);
            return null;
        }
    }
}
