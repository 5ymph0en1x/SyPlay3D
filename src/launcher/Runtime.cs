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
        // Prepares a Leap Motion for the shutter glasses (src/leap). Absent: the Leap is prepared by other means.
        public static readonly string LeapTool = Path.Combine(Bin, "SyPlayLeap.exe");
        public static readonly string Plugin = Path.Combine(Bin, Packaged ? Addon.Name : "sylc_jeux3d.addon64");
        public static readonly string Library = Path.Combine(Data,"Library.json");
        public static readonly string Settings = Path.Combine(Data, "Cyberpunk2077.json");
        public static readonly string Root = Packaged ? Bin : Path.GetFullPath(Path.Combine(Bin, @"..\.."));
        public static readonly string ReShade = Path.Combine(Root, Packaged ? "ReShade64.dll" : @"third_party\reshade\ReShade64.dll");
        public static readonly string ReShade691 = Path.Combine(Root, Packaged ? "ReShade64-6.9.1.dll" : @"third_party\reshade\ReShade64-6.9.1.dll");
        public static readonly string Captures = Path.Combine(Packaged ? Data : Root,"captures");
        public static readonly string Log = Path.Combine(Captures,"engine.log");
        public static readonly string PreviousLog = Path.Combine(Captures,"engine.previous.log");   // the half before it: core/journal_file.h
        public static readonly string Learned = Path.Combine(Captures,"AutoCalibrate");
        public static readonly string Profiles = Path.Combine(Root,"profiles");
        public static bool Complete() {
            return RendererReady() && File.Exists(Plugin);
        }
        public static bool RendererReady() {
            return File.Exists(Engine) && File.Exists(Source)
                && new[]{"autocorrect","colour","embedded_hud","framegen","interface","interface_lift","layers","markers","pack","relief","scene","side_by_side","steady"}.All(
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
        public string TargetEdid { get; set; }
        public string Format { get; set; }
        public string Language { get; set; }
        public int Strength { get; set; }
        public bool Markers { get; set; }
        public bool AutoCalibrate { get; set; }
        public string RetrainExe { get; set; }
        public bool FrameGeneration { get; set; }
        // The game is started told to draw its own two views (Unreal: -emulatestereo).
        // The engine reads that from the game itself: nothing more is passed to it.
        public bool OwnViews { get; set; }
        // And told to draw them twice the screen's size each way, in a window that
        // stays behind the 3D picture: twice the pixels across and down for each eye.
        public bool OwnViewsDouble { get; set; }
        // Since 0.5.20 those two are written for an earlier SyPlay3D only. The choices are in here (OwnViews.cs),
        // with what the game's program says and what was seen of its two views.
        ViewsRecord views;
        public ViewsRecord Views { get { return views??(views=new ViewsRecord()); } set { views=value; } }
        public LeiaPreferences Leia { get; set; }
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

    // A profile may identify a display. Only a separate local approval may
    // authorize driver changes. Never infer consent from a game or an EDID.
    internal sealed class PackingPolicy {
        public string Edid { get; set; }
        public string[] PreviousIds { get; set; }
        public bool Restore1080p24 { get; set; }
        public bool Restore720p50 { get; set; }

        internal static bool ValidKey(string key) {
            return key!=null && key.Length==64 && key.All(c=>"0123456789ABCDEF".Contains(c));
        }
        internal static PackingPolicy Load(string path) {
            try {
                if(!File.Exists(path) || new FileInfo(path).Length>4096) return null;
                var p=new JavaScriptSerializer().Deserialize<PackingPolicy>(File.ReadAllText(path));
                if(p!=null && ValidKey(p.Edid)) return p;
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
              catch(ArgumentException) {} catch(InvalidOperationException) {}
            return null;
        }
        internal static Output Resolve(IEnumerable<Output> list,Preferences saved,PackingPolicy policy) {
            if(String.IsNullOrEmpty(saved.Target)) return list.FirstOrDefault();
            if(saved.Target=="window" || saved.Format=="leiasr")
                return list.FirstOrDefault(o=>o.Id==saved.Target);
            var key=saved.TargetEdid;
            if(String.IsNullOrEmpty(key) && policy!=null && policy.PreviousIds!=null &&
               policy.PreviousIds.Contains(saved.Target)) key=policy.Edid;
            if(String.IsNullOrEmpty(key)) return list.FirstOrDefault(o=>o.Id==saved.Target);
            // Do not fall back to a recycled interface number on a mismatch.
            var matches=list.Where(o=>o.Edid==key).Take(2).ToList();
            return matches.Count==1 ? matches[0] : null;
        }
        internal bool Verified(List<Output> inventory) {
            return inventory.Count(o=>o.Edid==Edid)==1 && Request(inventory)==null;
        }
        internal string Request(List<Output> inventory) {
            if(!ValidKey(Edid)) return null;
            var matches=inventory.Where(o=>o.Edid==Edid).ToList();
            if(matches.Count!=1) return null;
            var target=matches[0];
            bool need24=Restore1080p24 && !target.Formats.Contains("fp1080:24");
            bool need50=Restore720p50 && !target.Has50;
            if(!need24 && !need50) return null;
            return "--restore-packing "+(need24 && need50?"both":need24?"24":"50")+
                " --monitor "+target.Id+" --edid "+Edid;
        }
        internal static int Restore(string request) {
            // Never kill a timing trial. The native process owns the rollback.
            try {
                using(var p=Process.Start(AppFiles.Hidden(AppFiles.Engine,request))) {
                    p.WaitForExit();
                    return p.ExitCode;
                }
            } catch(System.ComponentModel.Win32Exception) { return -1; }
              catch(InvalidOperationException) { return -1; }
        }
    }

    internal class Output {
        public string Id, Caption, Edid;
        public bool Has50;
        public List<string> Formats = new List<string>();
        public override string ToString() { return Caption; }
        public static List<Output> Parse(string data,bool fr,PackingPolicy policy=null,bool includeEmpty=false) {
            var outputs = new List<Output>();
            var rows=data.Split('\n').Select(line=>line.Trim().Split(' ')).ToArray();
            foreach (var a in rows) {
                ulong id;
                if ((a.Length!=10 && a.Length!=11 && a.Length!=13 && a.Length!=14 && a.Length!=15) ||
                    (a.Length==15 && a[14]!="0" && a[14]!="1") ||
                    !UInt64.TryParse(a[1],out id) || id==0) continue;
                var o=new Output { Id=id.ToString(), Caption=(Locale.Text("Display ",fr))+a[0]+"   ·   "+a[3]+" × "+a[4]+"   ·   "+a[5]+" Hz" };
                if (a.Length>=11 && a[10]=="1" && (a[2]=="0" || a[2]=="1")) {
                    o.Caption="LeiaSR "+a[0]+"  ·  "+a[3]+" × "+a[4]+"  ·  "+a[5]+" Hz";
                    o.Formats.Add("leiasr");
                    outputs.Add(o);
                    continue; // never offer projector timings on an SR panel
                }
                if (a[2]!="0") continue;
                // Count even primary displays and rows without usable formats.
                if(a.Length>=14 && PackingPolicy.ValidKey(a[13]) &&
                   rows.Count(row=>row.Length>=14 && row[13]==a[13])==1 &&
                   rows.Count(row=>row.Length>=2 && row[1]==a[1])==1 &&
                   a.Skip(6).Take(7).All(v=>v=="0" || v=="1"))
                    o.Edid=a[13];
                o.Has50=a[7]=="1";
                if (a[6]=="1") o.Formats.Add("fp1080:24");
                // Keep 50 Hz available on a registered link even if 60 appears.
                // Never infer 720p frame packing from a 1080p desktop mode.
                bool fastPacking=a.Length>=13 && a[11]=="1";
                if (o.Has50 && (!fastPacking || (policy!=null && policy.Restore720p50 && policy.Edid==o.Edid)))
                    o.Formats.Add("fp720:50");
                if (fastPacking) o.Formats.Add("fp720:60");
                string fast=a.Length>=13 && a[12]=="1"?"60":a[9]=="1"?"50":null;
                foreach (string hz in new[]{a[8]=="1"?"24":null,fast}) {
                    if (hz==null) continue;
                    o.Formats.Add("sbs1080:"+hz);
                    o.Formats.Add("tab1080:"+hz);
                }
                if (a.Length==15 && a[14]=="1") o.Formats.Add("fsbs:60");
                if (o.Formats.Count>0 || (includeEmpty && o.Edid!=null)) outputs.Add(o);
            }
            outputs=outputs.Where(o=>outputs.Count(t=>t.Id==o.Id)==1).ToList();
            var preview=new Output{Id="window",Caption=Locale.Text("Desktop window",fr)};
            preview.Formats.Add("anaglyph");
            preview.Formats.Add("fsbs");
            preview.Formats.Add("fsbs:desktop");
            preview.Formats.Add("katanga");
            preview.Formats.Add("sequential");
            outputs.Add(preview);
            return outputs;
        }
        // A 60 Hz output always requires an explicit selection. Do not
        // silently upgrade a profile saved at 50 Hz on a wireless link.
        public int Selection(string previous) {
            return String.IsNullOrEmpty(previous) ?
                Formats.FindIndex(f=>!f.EndsWith(":60",StringComparison.Ordinal)) : Formats.IndexOf(previous);
        }
        public static List<Output> Read(bool fr,PackingPolicy policy=null,bool includeEmpty=false) {
            // A stalled or incompatible vendor service must not prevent
            // opening the launcher for a projector or anaglyph session.
            foreach (string args in new[]{"--outputs --edid","--outputs --edid --no-leiasr"}) {
                var info=AppFiles.Hidden(AppFiles.Engine,args);
                info.RedirectStandardOutput=true;
                using (var p=Process.Start(info)) {
                    var data=p.StandardOutput.ReadToEndAsync();
                    if (!p.WaitForExit(4000)) {
                        // Our own read-only inventory child has no display loan.
                        try { p.Kill(); } catch (InvalidOperationException) {}
                        continue;
                    }
                    if (p.ExitCode==0) return Parse(data.Result,fr,policy,includeEmpty);
                }
            }
            throw new InvalidOperationException();
        }
        public string Arguments(Preferences p,bool demo,int owner,bool retrain=false,ShutterOptions glasses=null,bool exactEyes=false) {
            if (p.Target!=Id || !Formats.Contains(p.Format) || p.Strength<1 || p.Strength>40)
                throw new InvalidOperationException();
            var parts=p.Format.Split(':');
            if(!demo && !Games.Candidate(p.Game)) throw new InvalidOperationException();
            string exe=demo?"sj3d_source.exe":Path.GetFileName(p.Game);
            if(exe.IndexOfAny(Path.GetInvalidFileNameChars())>=0) throw new InvalidOperationException();
            // The glasses show no interpolated picture: the choice waits for another screen.
            bool interpolated=!demo && p.FrameGeneration && p.Format!="sequential";
            // Experimental depth is opt-in for one exact executable name.
            bool regional=!demo && !interpolated &&
                string.Equals(exe,Environment.GetEnvironmentVariable("SYPLAY_REGIONAL_SESSION"),
                              StringComparison.OrdinalIgnoreCase);
            bool bubbles=!regional && !demo && !interpolated &&
                string.Equals(exe,Environment.GetEnvironmentVariable("SYPLAY_BUBBLE_SESSION"),
                              StringComparison.OrdinalIgnoreCase);
            if(exe.Contains(" ")) exe="\""+exe+"\"";
            return "--session "+exe+" --wait "+(demo?"20":"180")+
                " --owner "+owner+" --signal "+parts[0]+(p.Format=="fsbs:desktop"?" --fit-desktop":"")+
                (p.Format=="sequential" ? " --clock-leap"+(glasses??ShutterOptions.Load(AppFiles.Captures)).Arguments(true) : "")+
                (p.Format=="leiasr" && p.Leia!=null ? p.Leia.Arguments() : "")+
                (Id=="window"?"":" --monitor "+Id+
                (Edid==null?"":" --display-edid "+Edid)+
                (p.Format=="leiasr"?"":" --hz "+parts[1]))+
                " --relief "+(p.Strength/1000.0).ToString("0.000",CultureInfo.InvariantCulture)+
                (p.Markers?"":" --no-markers")+
                (demo?"":p.AutoCalibrate?" --autocalibrate":" --no-autocalibrate")+
                (!demo && p.AutoCalibrate && retrain && Games.Same(p.Game,p.RetrainExe)?" --retrain":"")+
                (interpolated?" --framegen":"")+
                (regional?" --regional-depth":bubbles?" --relief-bubbles":"")+
                (!demo && exactEyes?" --exact-eyes":"")+
                (p.Language=="fr"?" --fr":"")+" --stats";
        }
    }
}
