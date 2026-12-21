/*
    NEO SSHFS-Win installer custom actions
    Copyright (C) 2026  The NEO SSHFS-Win authors

    This program can be distributed under the terms of the GNU GPL
    (version 2 or later).  See License.txt.

    Written for the C# 5 compiler of the .NET Framework 4 (csc.exe in
    %WINDIR%\Microsoft.NET\Framework64\v4.0.30319), so that the build
    needs nothing beyond Windows and the WiX Toolset 3.
*/

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Management;
using System.Text;
using Microsoft.Deployment.WindowsInstaller;
using Microsoft.Win32;

namespace NeoSshfsWin
{
    public static class CustomActions
    {
        class Proc
        {
            public int Pid;
            public string Name;
            public string Path;
            public string CommandLine;
        }

        /* Folders whose programs belong to SSHFS-Win or NEO SSHFS-Win */
        static List<string> BinDirs(string installDir)
        {
            List<string> dirs = new List<string>();
            AddBinDir(dirs, installDir);
            AddBinDir(dirs, ReadInstallDir(RegistryView.Registry64));
            AddBinDir(dirs, ReadInstallDir(RegistryView.Registry32));
            AddBinDir(dirs, Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "SSHFS-Win"));
            string x86 = Environment.GetEnvironmentVariable("ProgramFiles(x86)");
            if (!String.IsNullOrEmpty(x86))
                AddBinDir(dirs, Path.Combine(x86, "SSHFS-Win"));
            return dirs;
        }

        static void AddBinDir(List<string> dirs, string dir)
        {
            if (String.IsNullOrEmpty(dir))
                return;
            try
            {
                string bin = Path.GetFullPath(Path.Combine(dir, "bin")).TrimEnd('\\') + "\\";
                foreach (string d in dirs)
                    if (String.Equals(d, bin, StringComparison.OrdinalIgnoreCase))
                        return;
                dirs.Add(bin);
            }
            catch (Exception)
            {
            }
        }

        static string ReadInstallDir(RegistryView view)
        {
            try
            {
                using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view))
                using (RegistryKey key = hklm.OpenSubKey(@"Software\SSHFS-Win"))
                    return key == null ? null : key.GetValue("InstallDir") as string;
            }
            catch (Exception)
            {
                return null;
            }
        }

        /*
         * Running sshfs.exe, sshfs-win.exe and ssh.exe whose program lies in
         * one of binDirs.  Without elevation the path of other users'
         * processes is not visible; with unknownPathCounts such sshfs.exe
         * and sshfs-win.exe processes are included (only for display).
         */
        static List<Proc> FindProcesses(List<string> binDirs, bool unknownPathCounts)
        {
            List<Proc> result = new List<Proc>();
            using (ManagementObjectSearcher searcher = new ManagementObjectSearcher(
                "SELECT ProcessId, Name, ExecutablePath, CommandLine FROM Win32_Process " +
                "WHERE Name='sshfs.exe' OR Name='sshfs-win.exe' OR Name='ssh.exe'"))
            using (ManagementObjectCollection found = searcher.Get())
            {
                foreach (ManagementBaseObject mo in found)
                {
                    Proc p = new Proc();
                    p.Pid = Convert.ToInt32(mo["ProcessId"]);
                    p.Name = (mo["Name"] as string) ?? "";
                    p.Path = mo["ExecutablePath"] as string;
                    p.CommandLine = mo["CommandLine"] as string;
                    mo.Dispose();

                    bool ours = false;
                    if (!String.IsNullOrEmpty(p.Path))
                    {
                        string dir = Path.GetDirectoryName(p.Path).TrimEnd('\\') + "\\";
                        foreach (string d in binDirs)
                            if (String.Equals(d, dir, StringComparison.OrdinalIgnoreCase))
                                ours = true;
                    }
                    else if (unknownPathCounts &&
                        !p.Name.Equals("ssh.exe", StringComparison.OrdinalIgnoreCase))
                        ours = true;

                    if (ours)
                        result.Add(p);
                }
            }
            return result;
        }

        static List<string> SplitCommandLine(string s)
        {
            List<string> list = new List<string>();
            StringBuilder cur = new StringBuilder();
            bool quoted = false, any = false;
            foreach (char c in s)
            {
                if (c == '"')
                {
                    quoted = !quoted;
                    any = true;
                }
                else if (Char.IsWhiteSpace(c) && !quoted)
                {
                    if (any)
                    {
                        list.Add(cur.ToString());
                        cur.Length = 0;
                        any = false;
                    }
                }
                else
                {
                    cur.Append(c);
                    any = true;
                }
            }
            if (any)
                list.Add(cur.ToString());
            return list;
        }

        /* "Z:  user@host:/path" or "\\sshfs\user@host (Z:)"; key is what identifies the mount */
        static string Describe(Proc p, out string key)
        {
            List<string> args = SplitCommandLine(p.CommandLine ?? "");
            string drive = null, remote = null, unc = null;
            for (int i = 1; i < args.Count; i++)
            {
                string a = args[i];
                if (a.Length == 2 && a[1] == ':' && Char.IsLetter(a[0]))
                    drive = a.ToUpperInvariant();
                else if (a.StartsWith("--VolumePrefix=", StringComparison.OrdinalIgnoreCase))
                    unc = "\\" + a.Substring("--VolumePrefix=".Length);
                else if (a.StartsWith("\\sshfs", StringComparison.OrdinalIgnoreCase))
                    unc = "\\" + a;
                else if (!a.StartsWith("-") && remote == null && a.IndexOf('@') > 0 && a.IndexOf(':') > 0)
                    remote = a;
            }
            string target = unc ?? remote;
            key = drive ?? target;
            if (drive != null && target != null)
                return unc != null ? unc + " (" + drive + ")" : drive + "  " + remote;
            return key;
        }

        static readonly string[] LauncherClasses = { "sshfs", "sshfs.r", "sshfs.k", "sshfs.kr" };

        /* launchctl of the installed WinFsp, or null */
        static string LaunchCtlPath()
        {
            string dir = null;
            try
            {
                using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32))
                using (RegistryKey key = hklm.OpenSubKey(@"Software\WinFsp"))
                    if (key != null)
                        dir = key.GetValue("InstallDir") as string;
            }
            catch (Exception)
            {
            }
            if (String.IsNullOrEmpty(dir))
                return null;
            string[] names = Environment.Is64BitOperatingSystem ?
                new string[] { "launchctl-x64.exe", "launchctl-a64.exe", "launchctl-x86.exe" } :
                new string[] { "launchctl-x86.exe" };
            foreach (string n in names)
            {
                string p = Path.Combine(Path.Combine(dir, "bin"), n);
                if (File.Exists(p))
                    return p;
            }
            return null;
        }

        static string RunLaunchCtl(string exe, string args)
        {
            ProcessStartInfo si = new ProcessStartInfo(exe, args);
            si.UseShellExecute = false;
            si.CreateNoWindow = true;
            si.RedirectStandardOutput = true;
            si.RedirectStandardError = true;
            using (Process p = Process.Start(si))
            {
                string output = p.StandardOutput.ReadToEnd();
                p.WaitForExit(10000);
                return output;
            }
        }

        /*
         * Instances of the SSHFS launcher classes (\\sshfs\..., \\sshfs.r\... and so on)
         * that the WinFsp launcher runs, as "class", "instance" pairs.  The launcher
         * runs them as LocalSystem; its Security setting lets every user list and stop
         * them, so this works without elevation.
         */
        static List<string[]> LauncherInstances(Session session, string launchctl)
        {
            List<string[]> result = new List<string[]>();
            if (launchctl == null)
                return result;
            string output = RunLaunchCtl(launchctl, "list");
            session.Log("NEO: launchctl list: " + output.Replace("\r", "").Replace("\n", " | "));
            foreach (string raw in output.Split('\n'))
            {
                string line = raw.Trim();
                string[] parts = line.Split(new char[] { ' ', '\t' }, 2, StringSplitOptions.RemoveEmptyEntries);
                if (parts.Length != 2)
                    continue;
                foreach (string c in LauncherClasses)
                    if (String.Equals(parts[0], c, StringComparison.OrdinalIgnoreCase))
                        result.Add(new string[] { c, parts[1].Trim() });
            }
            return result;
        }

        static string LauncherUnc(string[] inst)
        {
            string i = inst[1].TrimStart('\\');
            if (i.StartsWith(inst[0] + "\\", StringComparison.OrdinalIgnoreCase))
                i = i.Substring(inst[0].Length + 1);
            return "\\\\" + inst[0] + "\\" + i;
        }

        static string FoundProductNames(Session session)
        {
            List<string> names = new List<string>();
            string codes = session["SSHFSWIN_FOUND"] + ";" + session["SSHFSWIN_X86_FOUND"];
            foreach (string c in codes.Split(';'))
            {
                string code = c.Trim();
                if (code.Length == 0)
                    continue;
                try
                {
                    ProductInstallation pi = new ProductInstallation(code);
                    names.Add(pi.ProductName + " " + pi.ProductVersion);
                }
                catch (Exception)
                {
                }
            }
            return names.Count > 0 ? String.Join(", ", names.ToArray()) : null;
        }

        /* Immediate, UI sequence: fill NEO_MOUNTS and NEO_SSHFSWIN_NAME for the replace page */
        [CustomAction]
        public static ActionResult DetectMounts(Session session)
        {
            try
            {
                string name = FoundProductNames(session);
                if (name != null)
                    session["NEO_SSHFSWIN_NAME"] = name;

                List<Proc> procs = FindProcesses(BinDirs(session["INSTALLDIR"]), true);
                /* sshfs.exe first: sshfs-win.exe stays behind as a stub for the same mount */
                procs.Sort(delegate(Proc a, Proc b) { return Rank(a).CompareTo(Rank(b)); });

                List<string> lines = new List<string>();
                HashSet<string> seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (Proc p in procs)
                {
                    if (p.Name.Equals("ssh.exe", StringComparison.OrdinalIgnoreCase))
                        continue;
                    string key;
                    string text = Describe(p, out key);
                    if (text == null || !seen.Add(key))
                        continue;
                    lines.Add(text);
                    session.Log("NEO: connected drive: " + text + " (PID " + p.Pid + ")");
                }
                /* \\sshfs\... drives: the launcher runs them, their processes are not visible */
                string all = String.Join("\n", lines.ToArray());
                foreach (string[] inst in LauncherInstances(session, LaunchCtlPath()))
                {
                    string unc = LauncherUnc(inst);
                    if (all.IndexOf(unc, StringComparison.OrdinalIgnoreCase) >= 0 || !seen.Add(unc))
                        continue;
                    lines.Add(unc);
                    session.Log("NEO: connected drive: " + unc + " (WinFsp launcher)");
                }
                lines.Sort(StringComparer.OrdinalIgnoreCase);
                if (lines.Count > 0)
                    session["NEO_MOUNTS"] = String.Join("\r\n", lines.ToArray());
                session["NEO_MOUNTCOUNT"] = lines.Count.ToString();
            }
            catch (Exception e)
            {
                session.Log("NEO: DetectMounts failed: " + e);
            }
            return ActionResult.Success;
        }

        static int Rank(Proc p)
        {
            return p.Name.Equals("sshfs.exe", StringComparison.OrdinalIgnoreCase) ? 0 : 1;
        }

        static void Stop(Session session, List<string> binDirs)
        {
            string launchctl = LaunchCtlPath();
            try
            {
                foreach (string[] inst in LauncherInstances(session, launchctl))
                {
                    string output = RunLaunchCtl(launchctl, "stop " + inst[0] + " \"" + inst[1] + "\"");
                    session.Log("NEO: launchctl stop " + inst[0] + " " + inst[1] + ": " +
                        output.Replace("\r", "").Replace("\n", " "));
                }
            }
            catch (Exception e)
            {
                session.Log("NEO: stopping launcher instances failed: " + e.Message);
            }
            if (launchctl != null)
                System.Threading.Thread.Sleep(1000);

            foreach (Proc p in FindProcesses(binDirs, false))
            {
                try
                {
                    using (Process proc = Process.GetProcessById(p.Pid))
                    {
                        proc.Kill();
                        proc.WaitForExit(5000);
                    }
                    session.Log("NEO: stopped " + p.Name + " (PID " + p.Pid + ")");
                }
                catch (Exception e)
                {
                    session.Log("NEO: could not stop " + p.Name + " (PID " + p.Pid + "): " + e.Message);
                }
            }
        }

        /*
         * Immediate, before InstallValidate: stop the launcher's SSHFS instances and
         * the SSHFS processes this user may end (all of them when elevated).
         * Windows Installer allows no deferred action before RemoveExistingProducts
         * when that runs inside the installation transaction (error 2613), so this
         * is the last point before the old product is removed.
         */
        [CustomAction]
        public static ActionResult StopProcesses(Session session)
        {
            try
            {
                Stop(session, BinDirs(session["INSTALLDIR"]));
            }
            catch (Exception e)
            {
                session.Log("NEO: StopProcesses failed: " + e);
            }
            return ActionResult.Success;
        }

        /* KEEP_SSHFSWIN=1: leave an installed SSHFS-Win alone and end with 1602 */
        [CustomAction]
        public static ActionResult CheckKeep(Session session)
        {
            bool found = !String.IsNullOrEmpty(session["SSHFSWIN_FOUND"]) ||
                !String.IsNullOrEmpty(session["SSHFSWIN_X86_FOUND"]);
            if (found && session["KEEP_SSHFSWIN"] == "1")
            {
                session.Log("NEO: SSHFS-Win is installed and KEEP_SSHFSWIN=1 was given; " +
                    "NEO SSHFS-Win is not installed and nothing is changed.");
                return ActionResult.UserExit;
            }
            return ActionResult.Success;
        }

        /* Only in the rollback test package: fail after the files were installed */
        [CustomAction]
        public static ActionResult FailForTest(Session session)
        {
            session.Log("NEO: rollback test - failing on purpose after InstallFiles.");
            return ActionResult.Failure;
        }
    }
}
