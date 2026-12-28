using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

static class Setup
{
    const string Title = "H3 Artifact Bind";
    const string Dll = "H3.ArtifactBindTrace.dll", Uninstaller = "Uninstall-H3_bind.exe";
    const string Release = "H3_bind.release";
    const string Repo = "https://github.com/Attasik/Attasik-HotA-Plugins";
    const string TempPattern = "H3Bind-Operation-*.exe";
    static readonly string Exe = Application.ExecutablePath;
    static readonly Version Current = new Version(Assembly.GetExecutingAssembly().GetName().Version.ToString(3));
    static readonly Regex Packs = new Regex(@"^(?<key>[ \t]*<Packs>)[ \t]*(?:=[ \t]*(?<list>[^\r\n{]*))?(?<comment>\{[^\r\n]*)?(?=\r?$)",
        RegexOptions.IgnoreCase | RegexOptions.Multiline | RegexOptions.CultureInvariant);
    static readonly Regex Names = new Regex(@"""([^""\r\n]+)""");

    [STAThread]
    static int Main(string[] args)
    {
        string root = null;
        try
        {
#if TEST
            SmokeTest();
#else
            if (args.Length == 2 && args[0] == "--auto")
            {
                root = InstalledRoot();
                CheckUpdate(root, int.Parse(args[1]));
            }
            else if (args.Length == 3 && (args[0] == "--update" || args[0] == "--remove"))
            {
                root = Path.GetFullPath(args[1]);
                Wait(int.Parse(args[2]), 30000);
                if (args[0] == "--update")
                    OperationProgress.Run("Встановлення оновлення " + Current, report => Change(root, true, false, report));
                else
                    Change(root, false, false);
            }
            else if (args.Length != 0)
                throw new ArgumentException("Невідома команда Setup.");
            else if (Path.GetFileName(Exe).Equals(Uninstaller, StringComparison.OrdinalIgnoreCase))
            {
                root = InstalledRoot();
                EnsureClosed();
                if (MessageBox.Show("Видалити плагін?", Title, MessageBoxButtons.YesNo) == DialogResult.Yes)
                {
                    string worker = TempExe();
                    File.Copy(Exe, worker);
                    Start(worker, "--remove", root);
                }
            }
            else
            {
                using (var picker = new FolderBrowserDialog())
                {
                    picker.Description = "Вибери корінь HotA з h3hota.exe або h3hota HD.exe.";
                    picker.ShowNewFolderButton = false;
                    if (ValidRoot(Path.GetDirectoryName(Exe))) picker.SelectedPath = Path.GetDirectoryName(Exe);
                    if (picker.ShowDialog() != DialogResult.OK) return 0;
                    root = picker.SelectedPath;
                    OperationProgress.Run("Встановлення H3 Artifact Bind " + Current, report => Change(root, true, true, report));
                }
                MessageBox.Show("H3 Artifact Bind " + Current + " встановлено.", Title);
            }
#endif
            return 0;
        }
        catch (Exception e)
        {
#if TEST
            Console.Error.WriteLine(e);
#else
            if (root != null && args.Length > 0) Log(root, e.Message);
            if (args.Length == 0 || args[0] == "--remove" || args[0] == "--update")
                MessageBox.Show(e.Message, Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
#endif
            return 1;
        }
    }

    static string Pack(string root) { return Path.Combine(root, @"_HD3_Data\Packs\H3_bind"); }
    static string Ini(string root) { return Path.Combine(root, @"_HD3_Data\Settings\hota.ini"); }
    static bool ValidRoot(string root)
    {
        return File.Exists(Ini(root)) && (File.Exists(Path.Combine(root, "h3hota.exe")) ||
            File.Exists(Path.Combine(root, "h3hota HD.exe")));
    }
    static string InstalledRoot()
    {
        var pack = new DirectoryInfo(Path.GetDirectoryName(Exe));
        var root = pack.Parent == null || pack.Parent.Parent == null ? null : pack.Parent.Parent.Parent;
        if (root == null || !ValidRoot(root.FullName) ||
            !Pack(root.FullName).Equals(pack.FullName, StringComparison.OrdinalIgnoreCase))
            throw new IOException("Запусти файл із папки _HD3_Data\\Packs\\H3_bind.");
        return root.FullName;
    }
    static void EnsureClosed()
    {
        foreach (string name in new[] { "h3hota", "h3hota HD" })
            foreach (Process p in Process.GetProcessesByName(name))
                using (p)
                    if (!p.HasExited) throw new IOException("Закрий HotA і повтори дію.");
    }
    static void Wait(int pid, int timeout)
    {
        Process p;
        try { p = Process.GetProcessById(pid); }
        catch (ArgumentException) { return; }
        using (p)
            if (!p.WaitForExit(timeout)) throw new IOException("Не вдалося дочекатися завершення процесу.");
    }
    static string TempExe() { return Path.Combine(Path.GetTempPath(), "H3Bind-Operation-" + Guid.NewGuid().ToString("N") + ".exe"); }
    static void Start(string executable, string operation, string root)
    {
        string quoted = "\"" + Regex.Replace(root, @"\\+$", m => m.Value + m.Value) + "\"";
        using (Process self = Process.GetCurrentProcess())
        using (Process child = Process.Start(new ProcessStartInfo(executable, operation + " " + quoted + " " + self.Id)
            { UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = root }))
            if (child == null) throw new IOException("Не вдалося запустити інсталятор.");
    }
    static Version Installed(string root)
    {
        string file = Path.Combine(Pack(root), Release);
        Version parsed;
        return File.Exists(file) && Version.TryParse(File.ReadAllText(file).Trim(), out parsed) ? parsed : null;
    }

    static byte[] EditIni(byte[] bytes, bool enable)
    {
        using (var reader = new StreamReader(new MemoryStream(bytes), Encoding.GetEncoding(28591), true))
        {
            string original = reader.ReadToEnd(), updated = original;
            var matches = Packs.Matches(original);
            if (matches.Count > 1 || (matches.Count == 0 && Regex.IsMatch(original, @"(?im)^[ \t]*<Packs>")))
                throw new IOException("Перевір рядок <Packs> у hota.ini.");
            if (matches.Count == 0 && enable)
            {
                string nl = original.Contains("\r\n") || !original.Contains("\n") ? "\r\n" : "\n";
                updated += (original.Length == 0 || original.EndsWith("\n") ? "" : nl) + "<Packs> = \"H3_bind\"" + nl;
            }
            if (matches.Count == 1)
            {
                Match line = matches[0];
                string list = line.Groups["list"].Value;
                if (!Regex.IsMatch(Names.Replace(list, ""), @"\A[\s,]*\z"))
                    throw new IOException("Перевір список плагінів у hota.ini.");
                var names = Names.Matches(list).Cast<Match>().Select(x => x.Groups[1].Value).ToList();
                int existing = names.RemoveAll(x => x.Equals("H3_bind", StringComparison.OrdinalIgnoreCase));
                if (existing != (enable ? 1 : 0))
                {
                    if (enable) names.Add("H3_bind");
                    string replacement = line.Groups["key"].Value + (names.Count == 0 ? "" :
                        " = " + String.Join(", ", names.Select(x => "\"" + x + "\"")));
                    if (line.Groups["comment"].Success) replacement += " " + line.Groups["comment"].Value;
                    updated = original.Substring(0, line.Index) + replacement + original.Substring(line.Index + line.Length);
                }
            }
            return original == updated ? bytes : reader.CurrentEncoding.GetPreamble().Concat(reader.CurrentEncoding.GetBytes(updated)).ToArray();
        }
    }

    static byte[] Resource(string name)
    {
        using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name))
        using (var data = new MemoryStream())
        {
            if (stream == null) throw new IOException("В інсталяторі відсутній " + name);
            stream.CopyTo(data);
            return data.ToArray();
        }
    }
    static string Hash(byte[] bytes)
    {
        using (var sha = SHA256.Create()) return BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-", "");
    }
    static void Put(string path, byte[] bytes)
    {
        if (bytes == null) { File.Delete(path); return; }
        string stage = Path.Combine(Path.GetDirectoryName(path), Path.GetRandomFileName());
        bool created = false;
        try
        {
            using (var file = new FileStream(stage, FileMode.CreateNew, FileAccess.Write))
            {
                created = true;
                file.Write(bytes, 0, bytes.Length);
            }
            if (File.Exists(path)) File.Replace(stage, path, null);
            else File.Move(stage, path);
        }
        finally { if (created) File.Delete(stage); }
    }
    static bool Enter(Mutex gate)
    {
        try { return gate.WaitOne(0); }
        catch (AbandonedMutexException) { return true; }
    }
    static Mutex Gate(string root, string mode)
    {
        return new Mutex(false, @"Local\H3Bind-" + mode + "-" + Hash(Encoding.UTF8.GetBytes(root.ToUpperInvariant())));
    }
    static void Change(string root, bool install, bool interactive, Action<int?> report = null)
    {
        root = new DirectoryInfo(root).FullName;
        if (!ValidRoot(root)) throw new IOException("У вибраній папці не знайдено HotA або hota.ini.");
        using (var gate = Gate(root, "files"))
        {
            if (!Enter(gate)) throw new IOException("Інша операція з плагіном уже виконується.");
            try { EnsureClosed(); Apply(root, install, interactive, report); }
            finally { gate.ReleaseMutex(); }
        }
    }
    static void Apply(string root, bool install, bool interactive, Action<int?> report = null)
    {
        string pack = Pack(root);
        if (!install)
        {
            RemovePack(root);
            return;
        }
        Version old = Installed(root);
        if (old != null && old > Current)
            throw new IOException("Уже встановлено новішу версію H3_bind.");
        if (!interactive && (old == null || old >= Current || !File.Exists(Path.Combine(pack, Dll)))) return;
        var plan = new List<KeyValuePair<string, byte[]>>();
        Action<string, byte[]> add = (path, bytes) => plan.Add(new KeyValuePair<string, byte[]>(path, bytes));
        foreach (string loader in new[] { "version.dll", "verreal.dll" })
            if (!File.Exists(Path.Combine(root, loader))) add(Path.Combine(root, loader), Resource(loader));
        add(Path.Combine(pack, Dll), Resource(Dll));
        add(Path.Combine(pack, Uninstaller), File.ReadAllBytes(Exe));
        add(Path.Combine(pack, Release), Encoding.ASCII.GetBytes(Current.ToString()));
        if (interactive)
            add(Ini(root), EditIni(File.ReadAllBytes(Ini(root)), true));

        Directory.CreateDirectory(pack);
        var undo = new List<KeyValuePair<string, byte[]>>();
        try
        {
            for (int i = 0; i < plan.Count; ++i)
            {
                var change = plan[i];
                if (report != null) report(i * 100 / plan.Count);
                byte[] before = File.Exists(change.Key) ? File.ReadAllBytes(change.Key) : null;
                if (before == null ? change.Value == null : change.Value != null && before.SequenceEqual(change.Value)) continue;
                Put(change.Key, change.Value);
                undo.Add(new KeyValuePair<string, byte[]>(change.Key, before));
            }
        }
        catch (Exception failure)
        {
            var errors = new List<Exception> { failure };
            for (int i = undo.Count - 1; i >= 0; --i)
                try { Put(undo[i].Key, undo[i].Value); } catch (Exception rollback) { errors.Add(rollback); }
            if (errors.Count > 1) throw new AggregateException("Не вдалося повністю відновити файли плагіна.", errors);
            throw;
        }
        if (!interactive) Log(root, "Installed " + Current);
        if (report != null) report(100);
    }

    static void RemovePack(string root)
    {
        var pack = new DirectoryInfo(Pack(root));
        // Reject redirected directories before recursively deleting the plugin folder.
        for (DirectoryInfo dir = pack; dir != null &&
            !dir.FullName.Equals(root, StringComparison.OrdinalIgnoreCase); dir = dir.Parent)
        {
            if (dir.Exists && (dir.Attributes & FileAttributes.ReparsePoint) != 0)
                throw new IOException("Папку плагіна перенаправлено: " + dir.FullName);
        }
        byte[] ini = File.ReadAllBytes(Ini(root));
        byte[] updated = EditIni(ini, false);
        if (!Object.ReferenceEquals(ini, updated)) Put(Ini(root), updated);
        if (!pack.Exists) return;

        try { pack.Delete(true); }
        catch (Exception error)
        {
            if (!(error is IOException) && !(error is UnauthorizedAccessException)) throw;
            string retry = Path.Combine(pack.FullName, Uninstaller);
            if (Directory.Exists(pack.FullName) && !File.Exists(retry))
                File.Copy(Exe, retry, false);
            throw new IOException("Не вдалося повністю видалити " + pack.FullName +
                ". Закрий файли з цієї папки й повтори видалення.", error);
        }
    }

    static Uri ReadManifest(byte[] contents, Version installed, out Version next, out string expected)
    {
        string[] lines = Encoding.UTF8.GetString(contents).TrimStart('\uFEFF').Trim().Split('\n').Select(x => x.Trim()).ToArray();
        if (lines.Length != 3 || !Version.TryParse(lines[0], out next) || next.Build < 0 || next.Revision >= 0 ||
            lines[1] != Repo + "/releases/download/h3-bind-v" + next + "/H3Bind-Setup-" + next + ".exe" ||
            !Regex.IsMatch(lines[2], @"\A[0-9a-fA-F]{64}\z"))
            throw new InvalidDataException("Invalid H3_bind release manifest.");
        expected = lines[2];
        return next > installed ? new Uri(lines[1]) : null;
    }
    static void CheckUpdate(string root, int gamePid)
    {
        using (var gate = Gate(root, "update"))
        {
            if (!Enter(gate))
            {
                Log(root, "Update check already running.");
                return;
            }
            string staged = null;
            bool accepted = false;
            try
            {
                Version installed = Installed(root);
                if (installed == null)
                {
                    Log(root, "Update check skipped because the installed version could not be read.");
                    return;
                }
                Log(root, "Checking for an update to " + installed + ".");
                foreach (string file in Directory.EnumerateFiles(Path.GetTempPath(), TempPattern))
                    if (File.GetLastWriteTimeUtc(file) < DateTime.UtcNow.AddDays(-7))
                        try { File.Delete(file); } catch (IOException) { } catch (UnauthorizedAccessException) { }
                ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
                byte[] manifest = Download(new Uri(UpdateChannel.Feed + "?check=" + Guid.NewGuid().ToString("N")), 8192, true);
                if (manifest == null)
                {
                    Log(root, "Beta update manifest returned HTTP 404.");
                    return;
                }
                string expected;
                Version next;
                Uri asset = ReadManifest(manifest, installed, out next, out expected);
                if (asset == null)
                {
                    Log(root, "Latest offered version is " + next + ". No newer version is available.");
                    return;
                }
                Log(root, "Update " + next + " found. Waiting for HotA to close.");
                Wait(gamePid, Timeout.Infinite);
                EnsureClosed();
                if (Installed(root) != installed || !File.Exists(Path.Combine(Pack(root), Dll)))
                {
                    Log(root, "Installation changed before the update prompt.");
                    return;
                }
                string prompt = "Вийшла нова версія H3 Artifact Bind.\n\nПоточна версія " + installed +
                    "\nДоступна версія " + next + "\n\nЗавантажити та встановити оновлення?";
                Log(root, "Showing update prompt for " + next + ".");
                if (!ConfirmUpdate(prompt))
                {
                    Log(root, "Update declined.");
                    return;
                }
                accepted = true;
                staged = TempExe();
                OperationProgress.Run("Завантаження оновлення " + next, report =>
                {
                    byte[] bytes = Download(asset, 20 * 1024 * 1024, false, report);
                    if (!Hash(bytes).Equals(expected, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Контрольна сума оновлення не збігається.");
                    using (var file = new FileStream(staged, FileMode.CreateNew)) file.Write(bytes, 0, bytes.Length);
                });
                Log(root, "Update downloaded and verified after approval.");
                EnsureClosed();
                Start(staged, "--update", root);
                staged = null;
            }
            catch (Exception error)
            {
                if (!accepted) throw;
                Log(root, error.Message);
                MessageBox.Show("Не вдалося оновити H3 Artifact Bind.\n\n" + error.Message,
                    Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            finally
            {
                if (staged != null) try { File.Delete(staged); } catch (IOException) { } catch (UnauthorizedAccessException) { }
                gate.ReleaseMutex();
            }
        }
    }
    static bool ConfirmUpdate(string prompt)
    {
        using (var owner = new Form
        {
            StartPosition = FormStartPosition.CenterScreen,
            FormBorderStyle = FormBorderStyle.None,
            Width = 1,
            Height = 1,
            Opacity = 0,
            ShowInTaskbar = false,
            TopMost = true
        })
        {
            owner.Show();
            return MessageBox.Show(owner, prompt, Title, MessageBoxButtons.YesNo, MessageBoxIcon.Question,
                MessageBoxDefaultButton.Button2) == DialogResult.Yes;
        }
    }
    static byte[] Download(Uri uri, int limit, bool optional, Action<int?> report = null)
    {
        for (int hop = 0; hop < 5; ++hop)
        {
            if (uri.Scheme != "https" || !uri.IsDefaultPort || uri.UserInfo != "" ||
                !new[] { "github.com", "raw.githubusercontent.com", "release-assets.githubusercontent.com", "objects.githubusercontent.com" }.Contains(uri.Host))
                throw new IOException("Unexpected GitHub address.");
            var request = (HttpWebRequest)WebRequest.Create(uri);
            request.AllowAutoRedirect = false;
            request.UserAgent = "Attasik-H3Bind";
            request.Timeout = request.ReadWriteTimeout = 15000;
            HttpWebResponse response;
            try { response = (HttpWebResponse)request.GetResponse(); }
            catch (WebException e)
            {
                using (var failure = e.Response as HttpWebResponse)
                    if (optional && failure != null && failure.StatusCode == HttpStatusCode.NotFound) return null;
                throw;
            }
            using (response)
            {
                if ((int)response.StatusCode >= 300 && (int)response.StatusCode < 400)
                {
                    uri = new Uri(uri, response.Headers["Location"]);
                    continue;
                }
                if (response.StatusCode != HttpStatusCode.OK || response.ContentLength > limit)
                    throw new IOException("Unexpected GitHub response.");
                long length = response.ContentLength;
                if (report != null) report(length > 0 ? (int?)0 : null);
                using (var result = new MemoryStream())
                using (var stream = response.GetResponseStream())
                {
                    byte[] buffer = new byte[16384];
                    int read;
                    while ((read = stream.Read(buffer, 0, buffer.Length)) != 0)
                    {
                        if (result.Length + read > limit) throw new IOException("Update exceeds download limit.");
                        result.Write(buffer, 0, read);
                        if (report != null && length > 0) report((int)Math.Min(100, result.Length * 100 / length));
                    }
                    return result.ToArray();
                }
            }
        }
        throw new IOException("Too many GitHub redirects.");
    }
    static void Log(string root, string text)
    {
        try { File.AppendAllText(Path.Combine(Pack(root), "ArtifactBindTrace.log"), "\r\nH3_bind Setup: " + text + "\r\n"); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }
#if TEST
    static void SmokeTest()
    {
        string root = Path.Combine(Path.GetTempPath(), "H3Bind-Test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(Path.GetDirectoryName(Ini(root)));
        Directory.CreateDirectory(Pack(root));
        File.WriteAllBytes(Path.Combine(root, "h3hota.exe"), new byte[0]);
        const string log = "Existing diagnostic data";
        byte[] ini = Encoding.Unicode.GetPreamble().Concat(Encoding.Unicode.GetBytes(
            "<Name> = Україна\r\n<Packs> = \"OtherPlugin\" {пояснення}\r\n")).ToArray();
        File.WriteAllBytes(Ini(root), ini);
        File.WriteAllText(Path.Combine(root, "version.dll"), "existing shared loader");
        File.WriteAllText(Path.Combine(Pack(root), Dll), "manual V6");
        File.WriteAllText(Path.Combine(Pack(root), "ArtifactBindTrace.log"), log);

        var progress = new List<int?>();
        Apply(root, true, true, progress.Add);
        Check(progress.Count >= 3 && progress.First() == 0 && progress.Last() == 100 &&
            progress.SequenceEqual(progress.OrderBy(percent => percent)), "installer reports file progress");
        Check(File.ReadAllBytes(Path.Combine(Pack(root), Dll)).SequenceEqual(Resource(Dll)), "manual DLL migrated");
        Check(File.Exists(Path.Combine(Pack(root), Uninstaller)), "uninstaller present");
        Check(File.ReadAllText(Path.Combine(root, "version.dll")) == "existing shared loader", "existing loader preserved");
        Check(File.ReadAllBytes(Path.Combine(root, "verreal.dll")).SequenceEqual(Resource("verreal.dll")), "missing loader installed");
        Check(File.ReadAllText(Ini(root)).Contains("\"OtherPlugin\", \"H3_bind\" {пояснення}"), "activated with existing pack");

        File.WriteAllText(Path.Combine(Pack(root), Release), "5.0.0");
        File.WriteAllBytes(Ini(root), ini);
        progress.Clear();
        Apply(root, true, false, progress.Add);
        Check(progress.Count >= 3 && progress.First() == 0 && progress.Last() == 100,
            "updating installer reports file progress");
        Check(File.ReadAllBytes(Ini(root)).SequenceEqual(ini), "auto-update preserved exact INI");
        Apply(root, true, true);
        Check(File.ReadAllText(Path.Combine(Pack(root), "ArtifactBindTrace.log")) == log + "\r\nH3_bind Setup: Installed " + Current + "\r\n", "log preserved during migration and update");
        File.WriteAllText(Path.Combine(Pack(root), "H3.ArtifactBindTrace.dll.before-V6.bak"), "manual backup");
        string nested = Path.Combine(Pack(root), "OldFiles");
        Directory.CreateDirectory(nested);
        File.WriteAllText(Path.Combine(nested, "manual.txt"), "manual installation");
        string otherPack = Path.Combine(Path.GetDirectoryName(Pack(root)), "OtherPlugin");
        Directory.CreateDirectory(otherPack);
        string neighbor = Path.Combine(otherPack, "keep.txt");
        File.WriteAllText(neighbor, "other pack");
        Apply(root, false, false);
        Check(!Directory.Exists(Pack(root)), "entire H3_bind folder removed");
        Check(File.ReadAllBytes(Ini(root)).SequenceEqual(ini), "only H3_bind removed from INI");
        Check(File.ReadAllText(neighbor) == "other pack", "neighboring pack preserved");
        Check(File.ReadAllText(Path.Combine(root, "version.dll")) == "existing shared loader" &&
            File.ReadAllBytes(Path.Combine(root, "verreal.dll")).SequenceEqual(Resource("verreal.dll")), "shared loaders preserved");
        Apply(root, false, false);

        string next = new Version(Current.Major, Current.Minor, Current.Build + 1).ToString();
        string digest = new string('a', 64), actual;
        Version offered;
        string asset = Repo + "/releases/download/h3-bind-v" + next + "/H3Bind-Setup-" + next + ".exe";
        byte[] manifest = Encoding.ASCII.GetBytes(next + "\r\n" + asset + "\r\n" + digest);
        Check(ReadManifest(manifest, Current, out offered, out actual).AbsoluteUri == asset &&
            offered == new Version(next) && actual == digest, "newer release version displayed correctly");
        Check(ReadManifest(manifest, new Version(next), out offered, out actual) == null, "current release skipped");
        try
        {
            ReadManifest(Encoding.ASCII.GetBytes(next + "\nhttps://example.com/setup.exe\n" + digest), Current, out offered, out actual);
            throw new Exception("Outside repository accepted");
        }
        catch (InvalidDataException) { }
        Console.WriteLine("PASS: manual installation migration, automatic replacement, INI and log preservation, uninstall, release validation.");
    }
    static void Check(bool passed, string description)
    {
        if (!passed) throw new Exception("FAIL: " + description);
    }
#endif
}
