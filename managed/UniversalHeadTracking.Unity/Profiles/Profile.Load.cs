// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.IO;

namespace UniversalHeadTracking.Unity.Profiles
{
    public sealed partial class Profile
    {
        /// <summary>What [game] product and files are checked against.</summary>
        public sealed class ExeFacts
        {
            public string Directory;
            /// <summary>The ProductName in the exe's version resource, empty when it has none.</summary>
            public string Product;
        }

        public static ExeFacts FactsOf(string exePath)
        {
            string product = System.Diagnostics.FileVersionInfo.GetVersionInfo(exePath).ProductName;
            return new ExeFacts { Directory = Path.GetDirectoryName(exePath), Product = product == null ? "" : product.Trim() };
        }

        /// <summary>The profile for the exe at `exePath`; see the overload below.</summary>
        public static Profile Load(string dir, string exePath) => Load(dir, Path.GetFileName(exePath), () => FactsOf(exePath));

        /// <summary>
        /// The profile for `exeName`: dir\&lt;exe stem&gt;.toml, else the file in dir whose [game] exe
        /// or also_exe names it ('*' and '?' as wildcards) with its product matching and its files beside the exe, else the
        /// engine defaults. Two that both name it throw, as they do in Headstart
        /// (crates/headstart-core/src/profiled.rs), and so does any file that does not parse, and the one
        /// chosen when its [game] anticheat names eac or battleye (RefusedAntiCheat). `exe` is
        /// asked only when a profile has product or files.
        /// </summary>
        public static Profile Load(string dir, string exeName, Func<ExeFacts> exe)
        {
            if (!Directory.Exists(dir)) return new Profile { Source = "engine defaults (no profiles folder at " + dir + ", looking for " + exeName + ")" };
            string own = Path.Combine(dir, Path.GetFileNameWithoutExtension(exeName) + ".toml");
            if (File.Exists(own)) return Refused(Parse(File.ReadAllText(own), own));
            ExeFacts facts = null;
            var found = new List<Profile>();
            foreach (string file in Directory.GetFiles(dir, "*.toml"))
            {
                Profile p = Parse(File.ReadAllText(file), file);
                if (!p.Exes.Exists(e => Glob(e, 0, exeName, 0))) continue;
                if ((p.Product.Length > 0 || p.Files.Count > 0) && facts == null) facts = exe();
                if (p.Product.Length > 0 && !string.Equals(p.Product, facts.Product, StringComparison.OrdinalIgnoreCase)) continue;
                if (p.Files.TrueForAll(f => FileBeside(facts.Directory, f))) found.Add(p);
            }
            if (found.Count > 1)
                throw new ProfileException(found[0].Source, "it and " + found[1].Source + " both name " + exeName +
                    "; tell them apart with [game] files or product");
            return found.Count == 1 ? Refused(found[0]) : new Profile { Source = "engine defaults (no profile in " + dir + " names " + exeName + ")" };
        }

        static Profile Refused(Profile p)
        {
            string why = p.RefusedAntiCheat;
            if (why != null) throw new ProfileException(p.Source, why);
            return p;
        }

        static string[] SplitFilesPath(string path) => path.Split('/', '\\');

        static bool FileBeside(string exeDir, string path)
        {
            string[] parts = SplitFilesPath(path);
            string dir = exeDir;
            int at = 0;
            for (; parts[at] == ".."; at++)
            {
                dir = Path.GetDirectoryName(dir);
                if (dir == null) return false;
            }
            return PathUnder(dir, parts, at);
        }

        static bool PathUnder(string dir, string[] names, int at)
        {
            if (!Directory.Exists(dir)) return false;
            foreach (string entry in Directory.GetFileSystemEntries(dir))
            {
                string name = Path.GetFileName(entry);
                if (!Glob(names[at], 0, name, 0)) continue;
                if (at + 1 == names.Length) return true;
                if (Directory.Exists(entry) && PathUnder(entry, names, at + 1)) return true;
            }
            return false;
        }

        // Case-insensitive, '*' for any run and '?' for one character, as Headstart's glob.
        static bool Glob(string pattern, int p, string name, int n)
        {
            if (p == pattern.Length) return n == name.Length;
            if (pattern[p] == '*') return Glob(pattern, p + 1, name, n) || (n < name.Length && Glob(pattern, p, name, n + 1));
            if (n == name.Length) return false;
            if (pattern[p] != '?' && char.ToLowerInvariant(pattern[p]) != char.ToLowerInvariant(name[n])) return false;
            return Glob(pattern, p + 1, name, n + 1);
        }
    }
}
