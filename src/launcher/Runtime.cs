// Windows .NET Framework 4.8, no NuGet or system-wide installation.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Web.Script.Serialization;

namespace SyPlay {
    internal static class AppFiles {
        public static readonly string Home = AppDomain.CurrentDomain.BaseDirectory;
        public static readonly bool Packaged = Directory.Exists(Path.Combine(Home,"runtime"));
        public static readonly string Bin = Packaged ? Path.Combine(Home,"runtime") : Home;
        public static readonly string Data = DataFolder(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData));
        // Match captures() in core/paths.cpp, including pre-0.2 installs.
        internal static string DataFolder(string root) {
            var current=Path.Combine(root,"SyPlay3D");
            var earlier=Path.Combine(root,"SyPlay 3D");
            return !Directory.Exists(current) && Directory.Exists(earlier) ? earlier : current;
        }
        public static readonly string Engine = Path.Combine(Bin, "sj3d_engine.exe");
        public static readonly string Source = Path.Combine(Bin, "sj3d_source.exe");
        public static readonly string Plugin = Path.Combine(Bin, Packaged ? Addon.Name : "sylc_jeux3d.addon64");
        public static readonly string Library = Path.Combine(Data,"Library.json");
        public static readonly string Settings = Path.Combine(Data, "Cyberpunk2077.json");
        public static readonly string Root = Packaged ? Bin : Path.GetFullPath(Path.Combine(Bin, @"..\.."));
        public static readonly string ReShade = Path.Combine(Root, Packaged ? "ReShade64.dll" : @"third_party\reshade\ReShade64.dll");
        public static readonly string ReShade69 = Path.Combine(Root, Packaged ? "ReShade64-6.9.0.dll" : @"third_party\reshade\ReShade64-6.9.0.dll");
        public static readonly string Captures = Path.Combine(Packaged ? Data : Root,"captures");
        public static readonly string Log = Path.Combine(Captures,"engine.log");
        public static readonly string Learned = Path.Combine(Captures,"AutoCalibrate");
        public static readonly string Profiles = Path.Combine(Root,"profiles");
        public static bool Complete() {
            return RendererReady() && File.Exists(Plugin);
        }
        public static bool RendererReady() {
            return File.Exists(Engine) && File.Exists(Source)
                && new[]{"autocorrect","colour","embedded_hud","framegen","interface","layers","markers","pack","relief","scene"}.All(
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
        public string ReviewedExe { get; set; }
        public string Target { get; set; }
        public string Format { get; set; }
        public string Language { get; set; }
        public int Strength { get; set; }
        public bool Markers { get; set; }
        public bool AutoCalibrate { get; set; }
        public string RetrainExe { get; set; }
        public bool FrameGeneration { get; set; }
        // The receipt identifies the installed mode. Only a stable, matching
        // session can change this separate record of what actually worked.
        public string VerifiedReShade { get; set; }
        public string VerifiedReShadeExe { get; set; }

        internal CaptureMode? WorkingMode {
            get {
                if(!String.IsNullOrEmpty(Game) && Games.Same(Game,VerifiedReShadeExe))
                    foreach(CaptureMode mode in Enum.GetValues(typeof(CaptureMode)))
                        if(VerifiedReShade==mode.ToString()) return mode;
                return null;
            }
        }

        internal bool RememberMode(string producer,CaptureMode mode) {
            if(WorkingMode==mode || String.IsNullOrEmpty(Game) || !Games.Same(Game,producer)) return false;
            try {
                var state=Addon.Inspect(Game);
                if(state!=Check.Installed && state!=Check.Legacy) return false;
                var owned=Addon.Owned(Path.GetDirectoryName(Game));
                if(owned==null || owned.Mode!=mode) return false;
            } catch(IOException) { return false; }
              catch(UnauthorizedAccessException) { return false; }
            VerifiedReShade=mode.ToString();
            VerifiedReShadeExe=Game;
            return true;
        }

        public Preferences() {
            Language = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "fr" ? "fr" : "en";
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
        public void Save(string path) { Write(path,this); }
        internal static void Write(string path,object value) {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try {
                File.WriteAllText(temp, new JavaScriptSerializer().Serialize(value));
                if (File.Exists(path)) File.Replace(temp, path, null);
                else File.Move(temp, path);
            } finally { if (File.Exists(temp)) File.Delete(temp); }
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
                if ((a.Length!=10 && a.Length!=11 && a.Length!=13) ||
                    !UInt64.TryParse(a[1],out id) || id==0) continue;
                var o=new Output { Id=id.ToString(), Caption=(Locale.Text("Display ",fr))+a[0]+"   ·   "+a[3]+" × "+a[4]+"   ·   "+a[5]+" Hz" };
                if (a.Length>=11 && a[10]=="1" && (a[2]=="0" || a[2]=="1")) {
                    o.Caption="LeiaSR "+a[0]+"  ·  "+a[3]+" × "+a[4]+"  ·  "+a[5]+" Hz";
                    o.Formats.Add("leiasr");
                    outputs.Add(o);
                    continue; // never offer projector timings on an SR panel
                }
                if (a[2]!="0") continue;
                if (a[6]=="1") o.Formats.Add("fp1080:24");
                // Keep 50 if the driver has no 60 Hz timing for that format.
                // Never infer 720p frame packing from a 1080p desktop mode.
                if (a.Length==13 && a[11]=="1") o.Formats.Add("fp720:60");
                else if (a[7]=="1") o.Formats.Add("fp720:50");
                string fast=a.Length==13 && a[12]=="1"?"60":a[9]=="1"?"50":null;
                foreach (string hz in new[]{a[8]=="1"?"24":null,fast}) {
                    if (hz==null) continue;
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
        // A 60 Hz output always requires an explicit selection. Do not
        // silently upgrade a profile saved at 50 Hz on a wireless link.
        public int Selection(string previous) {
            return String.IsNullOrEmpty(previous) ?
                Formats.FindIndex(f=>!f.EndsWith(":60",StringComparison.Ordinal)) : Formats.IndexOf(previous);
        }
        public static List<Output> Read(bool fr) {
            // A stalled or incompatible vendor service must not prevent
            // opening the launcher for a projector or anaglyph session.
            foreach (string args in new[]{"--outputs","--outputs --no-leiasr"}) {
                var info=AppFiles.Hidden(AppFiles.Engine,args);
                info.RedirectStandardOutput=true;
                using (var p=Process.Start(info)) {
                    var data=p.StandardOutput.ReadToEndAsync();
                    if (!p.WaitForExit(4000)) {
                        // Our own read-only inventory child has no display loan.
                        try { p.Kill(); } catch (InvalidOperationException) {}
                        continue;
                    }
                    if (p.ExitCode==0) return Parse(data.Result,fr);
                }
            }
            throw new InvalidOperationException();
        }
        public string Arguments(Preferences p,bool demo,int owner,bool retrain=false) {
            if (p.Target!=Id || !Formats.Contains(p.Format) || p.Strength<1 || p.Strength>40)
                throw new InvalidOperationException();
            var parts=p.Format.Split(':');
            if(!demo && !Games.Candidate(p.Game)) throw new InvalidOperationException();
            string exe=demo?"sj3d_source.exe":Path.GetFileName(p.Game);
            if(exe.IndexOfAny(Path.GetInvalidFileNameChars())>=0) throw new InvalidOperationException();
            if(exe.Contains(" ")) exe="\""+exe+"\"";
            return "--session "+exe+" --wait "+(demo?"20":"180")+
                " --owner "+owner+" --signal "+parts[0]+(Id=="window"?"":" --monitor "+Id+
                (p.Format=="leiasr"?"":" --hz "+parts[1]))+
                " --relief "+(p.Strength/1000.0).ToString("0.000",CultureInfo.InvariantCulture)+
                (p.Markers?"":" --no-markers")+
                (demo?"":p.AutoCalibrate?" --autocalibrate":" --no-autocalibrate")+
                (!demo && p.AutoCalibrate && retrain && Games.Same(p.Game,p.RetrainExe)?" --retrain":"")+
                (!demo && p.FrameGeneration?" --framegen":"")+
                (p.Language=="fr"?" --fr":"")+" --stats";
        }
    }
}
