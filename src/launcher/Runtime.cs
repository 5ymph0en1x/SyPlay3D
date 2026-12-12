// Windows .NET Framework 4.8, no NuGet or system-wide installation.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using Microsoft.Win32;

namespace SyPlay {
    internal static class AppFiles {
        public static readonly string Home = AppDomain.CurrentDomain.BaseDirectory;
        public static readonly bool Packaged = Directory.Exists(Path.Combine(Home,"runtime"));
        public static readonly string Bin = Packaged ? Path.Combine(Home,"runtime") : Home;
        public static readonly string Data = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "SyPlay 3D");
        public static readonly string Engine = Path.Combine(Bin, "sj3d_engine.exe");
        public static readonly string Source = Path.Combine(Bin, "sj3d_source.exe");
        public static readonly string Plugin = Path.Combine(Bin, Packaged ? Addon.Name : "sylc_jeux3d.addon64");
        public static readonly string Settings = Path.Combine(Data, "Cyberpunk2077.json");
        public static readonly string Root = Packaged ? Bin : Path.GetFullPath(Path.Combine(Bin, @"..\.."));
        public static readonly string Log = Path.Combine(Packaged ? Data : Root,"captures","engine.log");
        public static bool Complete() {
            return RendererReady() && File.Exists(Plugin);
        }
        public static bool RendererReady() {
            return File.Exists(Engine) && File.Exists(Source)
                && File.Exists(Path.Combine(Root, "profiles", "Cyberpunk2077.ini"))
                && new[]{"colour","interface","markers","pack","relief","scene"}.All(
                    s=>File.Exists(Path.Combine(Root,"shaders",s+".hlsl")));
        }
        public static ProcessStartInfo Hidden(string exe, string args) {
            return new ProcessStartInfo(exe,args) {
                WorkingDirectory=Bin, UseShellExecute=false, CreateNoWindow=true
            };
        }
    }

    public sealed class Preferences {
        public string Game { get; set; }
        public string Target { get; set; }
        public string Format { get; set; }
        public string Language { get; set; }
        public int Strength { get; set; }
        public bool Markers { get; set; }

        public Preferences() {
            Language = "en";
            Markers = true;
            Strength = 15;
        }
        public static Preferences Load(string path) {
            if (File.Exists(path)) {
                try {
                    var p = new JavaScriptSerializer().Deserialize<Preferences>(File.ReadAllText(path));
                    if (p != null && p.Strength >= 1 && p.Strength <= 40 &&
                        (p.Language=="fr" || p.Language=="en")) return p;
                } catch (ArgumentException) {} catch (InvalidOperationException) {}
            }
            return new Preferences();
        }
        public void Save(string path) {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try {
                File.WriteAllText(temp, new JavaScriptSerializer().Serialize(this));
                if (File.Exists(path)) File.Replace(temp, path, null);
                else File.Move(temp, path);
            } finally { if (File.Exists(temp)) File.Delete(temp); }
        }
    }

    internal static class Games {
        public const string Exe = "Cyberpunk2077.exe";
        public const string SteamUri = "steam://rungameid/1091500";
        static readonly string Relative = Path.Combine("bin","x64",Exe);
        public static bool IsGame(string path) {
            return !String.IsNullOrEmpty(path) && File.Exists(path) && Path.IsPathRooted(path)
                && path.EndsWith(@"\" + Relative, StringComparison.OrdinalIgnoreCase);
        }
        public static string SteamIn(string root) {
            if (String.IsNullOrWhiteSpace(root)) return null;
            var roots = new List<string>{root};
            string libraries = Path.Combine(root,"steamapps","libraryfolders.vdf");
            if (File.Exists(libraries)) {
                foreach (Match m in Regex.Matches(File.ReadAllText(libraries), @"""path""\s+""([^""]+)"""))
                    roots.Add(m.Groups[1].Value.Replace(@"\\",@"\"));
            }
            foreach (string dir in roots) {
                string manifest = Path.Combine(dir,"steamapps","appmanifest_1091500.acf");
                if (!File.Exists(manifest)) continue;
                var m = Regex.Match(File.ReadAllText(manifest), @"""installdir""\s+""([^""]+)""");
                if (!m.Success || Path.GetFileName(m.Groups[1].Value)!=m.Groups[1].Value) continue;
                string path = Path.Combine(dir,"steamapps","common",m.Groups[1].Value,Relative);
                if (IsGame(path)) return path;
            }
            return null;
        }
        static string ReadRegistry(string key, string name) {
            try { return Registry.GetValue(key,name,null) as string; }
            catch (System.Security.SecurityException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
            catch (IOException) { return null; }
        }
        public static string Steam() {
            var root = ReadRegistry(@"HKEY_CURRENT_USER\Software\Valve\Steam","SteamPath");
            return SteamIn(root == null ? Path.Combine(Environment.GetFolderPath(
                Environment.SpecialFolder.ProgramFilesX86),"Steam") : root.Replace('/','\\'));
        }
        public static string Other() {
            var gog = ReadRegistry(@"HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\GOG.com\Games\1423049311","path");
            if (gog != null && IsGame(Path.Combine(gog,Relative))) return Path.Combine(gog,Relative);
            string epic = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
                                       @"Epic\EpicGamesLauncher\Data\Manifests");
            if (Directory.Exists(epic)) {
                foreach (string file in Directory.EnumerateFiles(epic,"*.item")) {
                    string json = File.ReadAllText(file);
                    if (json.IndexOf("Cyberpunk 2077", StringComparison.OrdinalIgnoreCase)<0) continue;
                    var match = Regex.Match(json, @"""InstallLocation""\s*:\s*""([^""]+)""");
                    string path = Path.Combine(match.Groups[1].Value.Replace(@"\\",@"\"),Relative);
                    if (IsGame(path)) return path;
                }
            }
            return null;
        }
    }

    internal enum Check { MissingGame, MissingReShade, Conflict, CanInstall, Installed, Legacy, Blocked }

    internal static class Addon {
        // Only accept the tested official 6.8.0 x64 full add-on build.
        public const string Full = "0CEE63F9C9F13F3AC909C5B4903F4DBB4B719A7AB3B4F13B0DEAF83C814B94F7";
        public const string V9 = "4B7EC47DEABFDDBEBC3A5068CC83ACA842001A224EA6FEAED736A1582E6F944C";
        public const string Name = "SyPlay3D.addon64";
        const string Receipt = "SyPlay3D.install";
        public static string Hash(string path) {
            using (var stream = File.OpenRead(path))
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-","");
        }
        public static Check Inspect(string game, string plugin) {
            if (!Games.IsGame(game)) return Check.MissingGame;
            string folder = Path.GetDirectoryName(game);
            Func<string,string> at = name => Path.Combine(folder,name);
            if (new[]{"d3d11.dll","d3d12.dll","dxgi.ini"}.Any(s=>File.Exists(at(s)))) return Check.Conflict;
            if (!File.Exists(at("dxgi.dll"))) return Check.MissingReShade;
            if (Hash(at("dxgi.dll")) != Full) return Check.Conflict;
            if (File.Exists(at("ReShade.ini"))) {
                string ini = File.ReadAllText(at("ReShade.ini"));
                if (Regex.IsMatch(ini,@"(?im)^\s*DisabledAddons\s*=.*(SyPlay|SyLC Jeux 3D|sylc_jeux3d)") ||
                    Regex.IsMatch(ini,@"(?im)^\s*Bridge\s*=(?![ \t]*main\s*$).+")) return Check.Blocked;
            }
            string legacy = at("sylc_jeux3d.addon64");
            if (File.Exists(legacy)) {
                if (File.Exists(at(Name)) || File.Exists(at(Receipt))) return Check.Conflict;
                string hash = Hash(legacy);
                return hash == V9 || hash == Hash(plugin) ? Check.Legacy : Check.Conflict;
            }
            if (!File.Exists(at(Name)) && !File.Exists(at(Receipt))) return Check.CanInstall;
            return Owned(folder,plugin) ? Check.Installed : Check.Conflict;
        }
        public static bool Owned(string folder,string plugin) {
            string receipt=Path.Combine(folder,Receipt), addon=Path.Combine(folder,Name);
            if (!File.Exists(receipt) || !File.Exists(addon) || !File.Exists(plugin)) return false;
            string expected=Hash(plugin);
            return File.ReadAllText(receipt)=="SyPlay 3D v1 "+expected && Hash(addon)==expected;
        }
        // Only this one file is ours. ReShade is installed and managed separately.
        public static void Install(string game,string plugin) {
            if (Inspect(game,plugin)!=Check.CanInstall) throw new InvalidOperationException();
            CopyNew(Path.GetDirectoryName(game),plugin);
        }
        internal static void CopyNew(string folder,string plugin) {
            string addon=Path.Combine(folder,Name), receipt=Path.Combine(folder,Receipt);
            string proof="SyPlay 3D v1 "+Hash(plugin);
            using (var stream=new FileStream(receipt,FileMode.CreateNew,FileAccess.Write)) {
                try {
                    using (var writer=new StreamWriter(stream,Encoding.ASCII,1024,true)) writer.Write(proof);
                    File.Copy(plugin,addon,false);
                } catch {
                    stream.Dispose();
                    File.Delete(receipt);
                    throw;
                }
            }
        }
        public static void Remove(string folder,string plugin) {
            if (!Owned(folder,plugin)) throw new InvalidOperationException();
            File.Delete(Path.Combine(folder,Name));
            File.Delete(Path.Combine(folder,Receipt));
        }
    }

    internal class Output {
        public string Id, Caption;
        public List<string> Formats = new List<string>();
        public override string ToString() { return Caption; }
        public static List<Output> Parse(string data,bool fr) {
            var outputs = new List<Output>();
            foreach (string line in data.Split('\n')) {
                var a=line.Trim().Split(' ');
                ulong id;
                if (a.Length!=10 || a[2]!="0" || !UInt64.TryParse(a[1],out id) || id==0) continue;
                var o=new Output { Id=id.ToString(), Caption=Locale.Text("Display ",fr)+a[0]+"   ·   "+a[3]+" × "+a[4]+"   ·   "+a[5]+" Hz" };
                if (a[6]=="1") o.Formats.Add("fp1080:24");
                if (a[7]=="1") o.Formats.Add("fp720:50");
                foreach (string hz in new[]{"24","50"}) {
                    if (a[hz=="24"?8:9]!="1") continue;
                    o.Formats.Add("sbs1080:"+hz);
                    o.Formats.Add("tab1080:"+hz);
                }
                if (o.Formats.Count>0) outputs.Add(o);
            }
            outputs=outputs.Where(o=>outputs.Count(t=>t.Id==o.Id)==1).ToList();
            var preview=new Output{Id="window",Caption=Locale.Text("Desktop window",fr)};
            preview.Formats.Add("anaglyph");
            outputs.Add(preview);
            return outputs;
        }
        public static List<Output> Read(bool fr) {
            var info=AppFiles.Hidden(AppFiles.Engine,"--outputs");
            info.RedirectStandardOutput=true;
            using (var p=Process.Start(info)) {
                string data=p.StandardOutput.ReadToEnd();
                p.WaitForExit();
                if (p.ExitCode!=0) throw new InvalidOperationException();
                return Parse(data,fr);
            }
        }
        public string Arguments(Preferences p,bool demo,int owner) {
            if (p.Target!=Id || !Formats.Contains(p.Format) || p.Strength<1 || p.Strength>40)
                throw new InvalidOperationException();
            var parts=p.Format.Split(':');
            return "--session "+(demo?"sj3d_source.exe":Games.Exe)+" --wait "+(demo?"20":"180")+
                " --owner "+owner+" --signal "+parts[0]+(Id=="window"?"":" --monitor "+Id+" --hz "+parts[1])+
                " --relief "+(p.Strength/1000.0).ToString("0.000",CultureInfo.InvariantCulture)+
                (p.Markers?"":" --no-markers")+" --stats";
        }
    }
}
