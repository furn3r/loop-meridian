using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.Win32;

namespace LoopMeridian.Setup
{
    public sealed class InstallPaths
    {
        public string AppPath { get; set; }
        public string VstPath { get; set; }
        public string SamplesPath { get; set; }
        public List<string> AppFiles { get; set; }
        public List<string> BridgeFiles { get; set; }
        public string Version { get; set; }
    }

    internal static class InstallEngine
    {
        internal const string Desktop = "Loop Meridian.exe";
        internal const string Bridge = "Loop Meridian Bridge.vst3";
        internal const string Maintenance = "Loop Meridian Maintenance.exe";
        private const string RootKey = @"SOFTWARE\Loop Meridian";
        private const string UninstallKey = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LoopMeridian";
        private const string BridgeComponent = "ABCDEF019182FAEB5674616B56746B31";

        private static string Special(Environment.SpecialFolder folder) { return Environment.GetFolderPath(folder); }
        private static string CommonVst { get { return Path.Combine(Special(Environment.SpecialFolder.CommonProgramFiles), "VST3"); } }
        private static IEnumerable<string> ShortcutPaths
        {
            get
            {
                yield return Path.Combine(Special(Environment.SpecialFolder.CommonPrograms), "Loop Meridian.lnk");
                yield return Path.Combine(Special(Environment.SpecialFolder.CommonDesktopDirectory), "Loop Meridian.lnk");
            }
        }

        internal static bool IsStandardVstFolder(string path)
        {
            return String.Equals(path, CommonVst, StringComparison.OrdinalIgnoreCase) ||
                String.Equals(path, Path.Combine(Special(Environment.SpecialFolder.ProgramFiles), "VST3"), StringComparison.OrdinalIgnoreCase);
        }

        internal static InstallPaths Defaults()
        {
            return Read() ?? new InstallPaths {
                AppPath = Path.Combine(Special(Environment.SpecialFolder.ProgramFiles), "Loop Meridian"),
                VstPath = CommonVst,
                SamplesPath = Directory.Exists(@"F:\")
                    ? @"F:\Loop Meridian\Samples"
                    : Path.Combine(Special(Environment.SpecialFolder.CommonDocuments), "Loop Meridian", "Samples")
            };
        }

        internal static InstallPaths Read()
        {
            using (var key = Registry.LocalMachine.OpenSubKey(RootKey))
            {
                var json = key == null ? null : key.GetValue("Receipt") as string;
                return String.IsNullOrEmpty(json) ? null : new JavaScriptSerializer().Deserialize<InstallPaths>(json);
            }
        }

        private static string Absolute(string value)
        {
            value = (value ?? "").Trim().Trim('"');
            var root = Path.GetPathRoot(value);
            if (String.IsNullOrEmpty(root) || root.Length <= 2 || !Directory.Exists(root))
                throw new IOException("Укажите полный путь на подключённом диске.");
            var full = Path.GetFullPath(value);
            return full.Length == root.Length ? full : full.TrimEnd(Path.DirectorySeparatorChar);
        }

        private static bool Inside(string path, string folder)
        {
            return String.Equals(path, folder, StringComparison.OrdinalIgnoreCase) ||
                path.StartsWith(folder.TrimEnd('\\') + "\\", StringComparison.OrdinalIgnoreCase);
        }

        private static string FileIn(string folder, string relative)
        {
            if (Path.IsPathRooted(relative)) throw new InvalidDataException("Недопустимый путь в пакете.");
            var path = Path.GetFullPath(Path.Combine(folder, relative.Replace('/', '\\')));
            if (String.Equals(path, folder, StringComparison.OrdinalIgnoreCase) || !Inside(path, folder))
                throw new InvalidDataException("Недопустимый путь в пакете.");
            return path;
        }

        internal static void Validate(InstallPaths paths)
        {
            paths.AppPath = Absolute(paths.AppPath);
            paths.VstPath = Absolute(paths.VstPath);
            paths.SamplesPath = Absolute(paths.SamplesPath);
            if (Inside(paths.AppPath, paths.SamplesPath) ||
                Inside(paths.SamplesPath, Path.Combine(paths.AppPath, "Bank")) ||
                Inside(paths.SamplesPath, Path.Combine(paths.VstPath, Bridge)))
                throw new IOException("Выберите отдельную папку для личных сэмплов.");
        }

        private static void RequireClosed()
        {
            foreach (var name in new[] { "Loop Meridian", "FL64", "FL" })
            {
                var processes = Process.GetProcessesByName(name);
                foreach (var process in processes) process.Dispose();
                if (processes.Length != 0)
                    throw new IOException("Сохраните проект и закройте FL Studio и Loop Meridian. Затем повторите операцию.");
            }
        }

        private static void Write(InstallPaths paths)
        {
            if (paths == null)
            {
                Registry.LocalMachine.DeleteSubKeyTree(RootKey, false);
                Registry.LocalMachine.DeleteSubKeyTree(UninstallKey, false);
                return;
            }
            using (var key = Registry.LocalMachine.CreateSubKey(RootKey))
            {
                key.SetValue("AppPath", paths.AppPath);
                key.SetValue("VstPath", paths.VstPath);
                key.SetValue("SamplesPath", paths.SamplesPath);
                key.SetValue("Receipt", new JavaScriptSerializer().Serialize(paths));
            }
            using (var key = Registry.LocalMachine.CreateSubKey(UninstallKey))
            {
                key.SetValue("DisplayName", "Loop Meridian");
                key.SetValue("Publisher", "Loop Meridian");
                key.SetValue("DisplayVersion", paths.Version);
                key.SetValue("DisplayIcon", Path.Combine(paths.AppPath, Desktop));
                key.SetValue("InstallLocation", paths.AppPath);
                key.SetValue("UninstallString", "\"" + Path.Combine(paths.AppPath, Maintenance) + "\" --uninstall");
                key.SetValue("NoModify", 1, RegistryValueKind.DWord);
                key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
            }
        }

        private static void Commit(InstallPaths paths, InstallPaths previous, FileChanges changes)
        {
            try { Write(paths); }
            catch { Write(previous); throw; }
            changes.Commit();
        }

        private static void MakeShortcuts(FileChanges changes, InstallPaths paths)
        {
            var shellType = Type.GetTypeFromProgID("WScript.Shell");
            if (shellType == null) return;
            var temporary = Path.Combine(Path.GetTempPath(), "LoopMeridian-" + Guid.NewGuid().ToString("N") + ".lnk");
            try
            {
                dynamic shell = Activator.CreateInstance(shellType);
                dynamic shortcut = shell.CreateShortcut(temporary);
                shortcut.TargetPath = Path.Combine(paths.AppPath, Desktop);
                shortcut.IconLocation = Path.Combine(paths.AppPath, Desktop) + ",0";
                shortcut.WorkingDirectory = paths.AppPath;
                shortcut.Description = "Loop Meridian";
                shortcut.Save();
                foreach (var target in ShortcutPaths)
                    using (var source = File.OpenRead(temporary)) changes.Put(target, source);
            }
            finally { File.Delete(temporary); }
        }

        private static IEnumerable<string> Owned(InstallPaths paths)
        {
            if (paths == null) yield break;
            foreach (var relative in paths.AppFiles) yield return FileIn(paths.AppPath, relative);
            foreach (var relative in paths.BridgeFiles) yield return FileIn(Path.Combine(paths.VstPath, Bridge), relative);
        }

        private static void RetireLegacy(FileChanges changes, string vstRoot)
        {
            var oldBundle = Path.Combine(vstRoot, "V Takt.vst3");
            var metadata = Path.Combine(oldBundle, "Contents", "Resources", "moduleinfo.json");
            if (!File.Exists(metadata) || !File.ReadAllText(metadata).Contains(BridgeComponent)) return;
            changes.Remove(Path.Combine(oldBundle, "Contents", "x86_64-win", "V Takt.vst3"));
            changes.Remove(metadata);
        }

        private static void RemoveEmpty(string folder)
        {
            try { if (Directory.Exists(folder) && !Directory.EnumerateFileSystemEntries(folder).Any()) Directory.Delete(folder); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        private static void PruneBundle(string bundle)
        {
            foreach (var child in new[] { @"Contents\x86_64-win", @"Contents\Resources", "Contents" })
                RemoveEmpty(Path.Combine(bundle, child));
            RemoveEmpty(bundle);
        }

        internal static void Install(InstallPaths paths, IProgress<string> progress)
        {
            Validate(paths);
            RequireClosed();
            var previous = Read();
            var created = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            paths.AppFiles = new List<string>();
            paths.BridgeFiles = new List<string>();
            using (var payload = Assembly.GetExecutingAssembly().GetManifestResourceStream("LoopMeridian.Payload"))
            using (var zip = new ZipArchive(payload, ZipArchiveMode.Read))
            using (var changes = new FileChanges())
            {
                Directory.CreateDirectory(paths.SamplesPath);
                foreach (var entry in zip.Entries)
                {
                    if (String.IsNullOrEmpty(entry.Name)) continue;
                    var appFile = entry.FullName.StartsWith("app/", StringComparison.Ordinal);
                    var pluginFile = entry.FullName.StartsWith("bridge/", StringComparison.Ordinal);
                    if (!appFile && !pluginFile) throw new InvalidDataException("Неизвестный компонент в пакете.");
                    var relative = entry.FullName.Substring(appFile ? 4 : 7);
                    var target = FileIn(appFile ? paths.AppPath : Path.Combine(paths.VstPath, Bridge), relative);
                    if (!created.Add(target)) throw new IOException("Выбранные папки приводят к совпадению файлов.");
                    if (appFile) paths.AppFiles.Add(relative); else paths.BridgeFiles.Add(relative);
                    var phase = pluginFile ? "Установка Loop Meridian Bridge…" :
                        relative.StartsWith("Bank/", StringComparison.Ordinal) ? "Установка встроенного банка…" : "Установка Loop Meridian…";
                    progress.Report(phase);
                    using (var source = entry.Open()) changes.Put(target, source);
                }
                foreach (var oldFile in Owned(previous))
                    if (!created.Contains(oldFile)) changes.Remove(oldFile);
                foreach (var vstRoot in new[] { CommonVst, paths.VstPath }.Distinct(StringComparer.OrdinalIgnoreCase))
                    RetireLegacy(changes, vstRoot);
                var oldDesktop = Path.Combine(Special(Environment.SpecialFolder.ProgramFiles), "V Takt", Desktop);
                if (!created.Contains(oldDesktop) && File.Exists(oldDesktop) &&
                    FileVersionInfo.GetVersionInfo(oldDesktop).ProductName == "Loop Meridian") changes.Remove(oldDesktop);
                MakeShortcuts(changes, paths);
                Commit(paths, previous, changes);
            }
            foreach (var root in new[] { CommonVst, paths.VstPath }.Distinct(StringComparer.OrdinalIgnoreCase))
                PruneBundle(Path.Combine(root, "V Takt.vst3"));
            if (previous != null && !String.Equals(paths.VstPath, previous.VstPath, StringComparison.OrdinalIgnoreCase))
                PruneBundle(Path.Combine(previous.VstPath, Bridge));
        }

        internal static void Uninstall(IProgress<string> progress)
        {
            RequireClosed();
            var previous = Read();
            if (previous == null) return;
            using (var changes = new FileChanges())
            {
                progress.Report("Удаление Loop Meridian и моста…");
                foreach (var file in Owned(previous)) changes.Remove(file);
                foreach (var shortcut in ShortcutPaths) changes.Remove(shortcut);
                Commit(null, previous, changes);
            }
            PruneBundle(Path.Combine(previous.VstPath, Bridge));
        }

        private sealed class FileChanges : IDisposable
        {
            private readonly List<KeyValuePair<string, string>> changes = new List<KeyValuePair<string, string>>();
            private bool committed;

            private static string TempBeside(string path)
            {
                return Path.Combine(Path.GetDirectoryName(path), ".LoopMeridian-" + Guid.NewGuid().ToString("N"));
            }

            internal void Put(string target, Stream input)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(target));
                var temp = TempBeside(target);
                try
                {
                    using (var output = File.Create(temp)) input.CopyTo(output);
                    if (File.Exists(target)) Remove(target);
                    else changes.Add(new KeyValuePair<string, string>(target, null));
                    File.Move(temp, target);
                }
                finally { File.Delete(temp); }
            }

            internal void Remove(string target)
            {
                if (!File.Exists(target)) return;
                var old = TempBeside(target);
                File.Move(target, old);
                changes.Add(new KeyValuePair<string, string>(target, old));
            }

            internal void Commit() { committed = true; }

            public void Dispose()
            {
                if (!committed)
                {
                    for (int i = changes.Count - 1; i >= 0; --i)
                    {
                        var entry = changes[i];
                        File.Delete(entry.Key);
                        if (entry.Value != null) File.Move(entry.Value, entry.Key);
                    }
                    return;
                }
                foreach (var change in changes)
                {
                    if (change.Value == null) continue;
                    try { File.Delete(change.Value); }
                    catch (IOException) { }
                    catch (UnauthorizedAccessException) { }
                }
            }
        }
    }
}
