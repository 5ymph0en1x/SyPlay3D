using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Windows.Threading;

namespace SyPlay {
    // A preference is evidence of configuration only. Some games store
    // several vendor switches, even when only one can run on this adapter.
    internal static class GameFrameGen {
        static readonly Regex Shipping=new Regex(@"^([\p{L}\d_][\p{L}\d_ -]*)-Win64-Shipping\.exe$",
            RegexOptions.IgnoreCase|RegexOptions.CultureInvariant);
        static readonly Regex Flag=new Regex(
            @"^\s*b(DLSS|FSR|XeSS)FrameGeneration\s*=\s*(True|False|1|0)\s*(?:[;#].*)?$",
            RegexOptions.IgnoreCase|RegexOptions.CultureInvariant);
        internal static bool Configured(string exe,string local) {
            var match=Shipping.Match(Path.GetFileName(exe)??"");
            if(!match.Success || String.IsNullOrEmpty(local)) return false;
            foreach(var platform in new[]{"Windows","WindowsNoEditor"}) try {
                string dir=local;
                foreach(var part in new[]{match.Groups[1].Value,"Saved","Config",platform}) {
                    dir=Path.Combine(dir,part);
                    if(!Directory.Exists(dir)) break;
                    if((File.GetAttributes(dir)&FileAttributes.ReparsePoint)!=0) return false;
                }
                if(!Directory.Exists(dir)) continue;
                var file=new FileInfo(Path.Combine(dir,"GameUserSettings.ini"));
                if(!file.Exists) continue;
                if(file.Length>1024*1024 || (file.Attributes&FileAttributes.ReparsePoint)!=0) return false;
                var enabled=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                bool settings=false;
                foreach(string line in File.ReadLines(file.FullName)) {
                    string text=line.Trim();
                    if(text.StartsWith("[")) {
                        settings=text.EndsWith("UserSettings]",StringComparison.OrdinalIgnoreCase);
                        continue;
                    }
                    if(!settings) continue;
                    var m=Flag.Match(text);
                    if(!m.Success) continue;
                    string value=m.Groups[2].Value;
                    if(value=="1" || Games.Same(value,"True")) enabled.Add(m.Groups[1].Value);
                    else enabled.Remove(m.Groups[1].Value);
                }
                return enabled.Count!=0;
            } catch(IOException) {} catch(UnauthorizedAccessException) {} catch(System.Security.SecurityException) {}
            return false;
        }
        internal static string Phase(string message) {
            switch(message) {
                case "SYPLAY GAME_FG LIKELY": return "game-fg-likely";
                case "SYPLAY GAME_FG DEPTH_LOSS": return "game-fg-loss";
                case "SYPLAY GAME_FG CLEAR": return "game-fg-clear";
                default: return null;
            }
        }
    }

    // A normal process exit can follow a fatal dialog. Describe only what
    // the bridge observed, without treating a menu or a quick exit as a crash.
    internal sealed class StartupHistory {
        static readonly Regex Counts=new Regex(
            @"\| capture: sent (\d+), busy \d+, settling \d+, failed (\d+), flat (\d+),");
        public readonly Queue<string> Recent=new Queue<string>();
        public int Stops, SilentSeconds;
        public uint Sent;
        public bool Repeated { get { return Stops>=2; } }

        // `previous`: the half of the log before this one. Its end counts while this one is short.
        public static StartupHistory Read(string log,string previous,string exe,bool report=false) {
            if(String.IsNullOrEmpty(exe)) return new StartupHistory();
            int limit=report?4*1024*1024:256*1024;
            string now=End(log,limit), before=now.Length<limit ? End(previous,limit-now.Length) : "";
            return Parse(new StringReader(before+now),Path.GetFileName(exe));
        }
        static string End(string log,int limit) {
            try {
                // Delete: the engine may turn to its other half meanwhile.
                using(var fs=File.Open(log,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                using(var reader=new StreamReader(fs)) {
                    if(fs.Length>limit) { fs.Seek(-limit,SeekOrigin.End); reader.ReadLine(); }
                    return reader.ReadToEnd();
                }
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            return "";
        }
        internal static StartupHistory Parse(TextReader reader,string name) {
            var history=new StartupHistory();
            DateTime start=default(DateTime), last=start;
            bool selected=false, flatOnly=true;
            int prior=0, unchanged=0;
            string line;
            while((line=reader.ReadLine())!=null) {
                if(line.Length<22 || line.Length>2048) continue;
                string text=line.Substring(21);
                bool connected=text.Contains(" connected, signal ") || text.Contains(" connected with its profile, signal ");
                if(!connected && !selected) continue;
                DateTime stamp;
                if(!DateTime.TryParseExact(line.Substring(0,19),"yyyy-MM-dd HH:mm:ss",CultureInfo.InvariantCulture,
                                           DateTimeStyles.None,out stamp)) continue;
                if(connected) {
                    selected=text.StartsWith(name+" connected, signal ",StringComparison.OrdinalIgnoreCase) ||
                             text.StartsWith(name+" connected with its profile, signal ",StringComparison.OrdinalIgnoreCase);
                    if(!selected) continue;
                    prior=history.Stops;
                    history=new StartupHistory();
                    start=last=stamp;
                    unchanged=0;
                    flatOnly=true;
                    continue;
                }
                if(text=="the engine leaves") { selected=false; continue; }
                if(text=="the game has closed") {
                    selected=false;
                    double silence=(stamp-last).TotalSeconds;
                    if(flatOnly && history.Sent>0 && unchanged>=2 && (last-start).TotalSeconds<=10 &&
                       silence>=10 && silence<=180) {
                        history.Stops=prior+1;
                        history.SilentSeconds=(int)silence;
                    }
                    continue;
                }
                if(text.StartsWith("shown ",StringComparison.Ordinal)) {
                    var match=Counts.Match(text);
                    uint sent,flat;
                    if(!match.Success || !uint.TryParse(match.Groups[1].Value,out sent) ||
                       !uint.TryParse(match.Groups[3].Value,out flat) || sent!=flat ||
                       match.Groups[2].Value!="0" || sent<history.Sent || stamp<last) flatOnly=false;
                    else if(sent==history.Sent) ++unchanged;
                    else { history.Sent=sent; last=stamp; unchanged=0; }
                }
                if(!text.Contains(@"\") && !text.Contains("/") &&
                   (text.StartsWith("shown ",StringComparison.Ordinal) || text.Contains("screen at ") ||
                    text.Contains("DXGI:") || text.Contains("LeiaSR") || text.Contains("AutoCalibrate") ||
                    text.Contains("Game FG:") || text.Contains("FrameGen") || text.Contains("Embedded HUD") || text.Contains("Native HUD") ||
                    text.Contains("Layer analysis") || text.Contains("Stable 3D:") || text.Contains("depth survey:"))) {
                    history.Recent.Enqueue(line);
                    if(history.Recent.Count>12) history.Recent.Dequeue();
                }
            }
            return history;
        }
    }

    internal sealed class CalibrationUpdate {
        public const string Prefix="SYPLAY CALIBRATION ";
        public string Phase;
        public int Scenes, Hud, Pictures, Goal, Limit;
        public static CalibrationUpdate Parse(string line) {
            if(line==null || !line.StartsWith(Prefix,StringComparison.Ordinal)) return null;
            var parts=line.Substring(Prefix.Length).Split(' ');
            if(parts.Length!=6) return null;
            var p=new CalibrationUpdate{Phase=parts[0]};
            switch(p.Phase) {
                case "WAIT": case "SCENES": case "HUD": case "NO_DEPTH":
                case "SAVED": case "LOADED": case "INCONCLUSIVE": case "ERROR": break;
                default: return null;
            }
            if(!int.TryParse(parts[1],out p.Scenes) || !int.TryParse(parts[2],out p.Hud) ||
               !int.TryParse(parts[3],out p.Pictures) || !int.TryParse(parts[4],out p.Goal) ||
               !int.TryParse(parts[5],out p.Limit) || p.Goal<1 || p.Goal>p.Limit ||
               p.Hud<0 || p.Scenes<p.Hud || p.Pictures<p.Scenes || p.Pictures>p.Limit) return null;
            return p;
        }
    }

    // All transitions run on the launcher's dispatcher. Only this process's
    // renderer receives a close request. Never kill Steam or the game.
    internal sealed class Session {
        readonly Dispatcher ui;
        readonly Action<string> update;
        readonly Action<CalibrationUpdate> calibration;
        readonly Action<int> finish;
        readonly Process engine = new Process();
        readonly DispatcherTimer watchdog;
        readonly Action startSource;
        const string DepthPrefix="SYPLAY DEPTH STATUS ";
        const string StablePrefix="SYPLAY DEPTH STABLE ";
        const string KatangaPrefix="SYPLAY KATANGA ";
        const string LeapPrefix="SYPLAY LEAP ";
        const string CardPrefix="SYPLAY CARD ";
        const string ArgumentPrefix="SYPLAY VIEWS ARGUMENT ";
        const string SeenPrefix="SYPLAY VIEWS SEEN ";
        readonly Action<string> stable;
        bool started, connected, reported, stopping, ended;
        int failure;
        public Session(Dispatcher dispatcher, string arguments, Action launch,
                       Action<string> status, Action<int> done, Action<CalibrationUpdate> onCalibration=null,
                       Action<string> onStable=null, string program=null) {
            ui=dispatcher;
            update=status;
            calibration=onCalibration;
            stable=onStable;
            finish=done;
            startSource=launch;
            engine.StartInfo=AppFiles.Hidden(program??AppFiles.Engine,arguments);
            engine.StartInfo.RedirectStandardOutput=true;
            engine.StartInfo.RedirectStandardError=true;
            engine.OutputDataReceived+=(s,e)=> {
                if (e.Data=="SYPLAY READY" || e.Data=="SYPLAY CONNECTED" ||
                    e.Data=="SYPLAY LEIA PANEL" || e.Data=="SYPLAY LEIA IMAGE" ||
                    e.Data=="SYPLAY FRAMEGEN UNAVAILABLE" || GameFrameGen.Phase(e.Data)!=null ||
                    ViewsPhase(e.Data)!=null ||
                    (e.Data!=null && e.Data.StartsWith(DepthPrefix,StringComparison.Ordinal)) ||
                    (e.Data!=null && e.Data.StartsWith(StablePrefix,StringComparison.Ordinal)) ||
                    (e.Data!=null && e.Data.StartsWith(KatangaPrefix,StringComparison.Ordinal)) ||
                    (e.Data!=null && e.Data.StartsWith(LeapPrefix,StringComparison.Ordinal)) ||
                    (e.Data!=null && e.Data.StartsWith(CardPrefix,StringComparison.Ordinal)) ||
                    (e.Data!=null && e.Data.StartsWith(CalibrationUpdate.Prefix,StringComparison.Ordinal)))
                    ui.BeginInvoke(new Action(()=>Receive(e.Data)));
            };
            engine.ErrorDataReceived+=(s,e)=> {
                if (!String.IsNullOrEmpty(e.Data)) Error=e.Data;
            };
            watchdog=new DispatcherTimer { Interval=TimeSpan.FromMilliseconds(350) };
            watchdog.Tick+=(s,e)=>Poll();
        }
        // What the engine says of a game's own two views: whether the game was told to draw them, then what it sees
        // of them, a word at a time. Null for any other line, and for a word that is not known here.
        internal static string ViewsPhase(string line) {
            if(line==null) return null;
            if(line.StartsWith(ArgumentPrefix,StringComparison.Ordinal))
                switch(line.Substring(ArgumentPrefix.Length)) {
                    case "yes": return "views:yes";
                    case "no": return "views:no";
                }
            if(line.StartsWith(SeenPrefix,StringComparison.Ordinal))
                switch(line.Substring(SeenPrefix.Length)) {
                    case "two": return "views:two";
                    case "blind": return "views:blind";
                    case "single": return "views:single";
                    case "split": return "views:split";
                    case "apart": return "views:apart";
                }
            return null;
        }
        public string Error { get; private set; }
        public void Start() {
            engine.Start();
            engine.BeginOutputReadLine();
            engine.BeginErrorReadLine();
            watchdog.Start();
        }
        void Receive(string line) {
            if (ended || stopping || engine.HasExited) return;
            if (startSource==null) {
                if(line.StartsWith(CardPrefix,StringComparison.Ordinal)) update("card:"+line.Substring(CardPrefix.Length));
                if(line.StartsWith(LeapPrefix,StringComparison.Ordinal)) update("leap:"+line.Substring(LeapPrefix.Length));
                return;
            }
            // The live weaver reports its capabilities before READY and again on GPU changes.
            if (line=="SYPLAY LEIA PANEL" || line=="SYPLAY LEIA IMAGE") {
                update(line=="SYPLAY LEIA PANEL"?"leia:panel":"leia:image");
            } else if (line=="SYPLAY READY" && !started) {
                started=true;
                try {
                    startSource();
                    update("waiting");
                } catch (Exception ex) {
                    Error=ex.Message;
                    failure=7;
                    Stop();
                }
            } else if (line=="SYPLAY CONNECTED" && started) {
                connected=true;
                update("connected");
            }
            else if(connected && line.StartsWith(KatangaPrefix,StringComparison.Ordinal)) update("katanga");
            else if(started && line.StartsWith(LeapPrefix,StringComparison.Ordinal))
                update("leap:"+line.Substring(LeapPrefix.Length));
            else if(connected && line.StartsWith(DepthPrefix,StringComparison.Ordinal))
                update("depth:"+line.Substring(DepthPrefix.Length));
            else if(connected && line.StartsWith(StablePrefix,StringComparison.Ordinal)) {
                int pid;
                if(!reported && stable!=null && Int32.TryParse(line.Substring(StablePrefix.Length),
                        NumberStyles.None,CultureInfo.InvariantCulture,out pid) && pid>0) {
                    string path;
                    try {
                        using(var process=Process.GetProcessById(pid)) {
                            path=process.MainModule.FileName;
                            if(process.HasExited) return;
                        }
                    } catch(ArgumentException) { return; }
                      catch(InvalidOperationException) { return; }
                      catch(System.ComponentModel.Win32Exception) { return; }
                    reported=true;
                    stable(path);
                }
            }
            else if(started && ViewsPhase(line)!=null) update(ViewsPhase(line));
            else if(connected && GameFrameGen.Phase(line)!=null) update(GameFrameGen.Phase(line));
            else if (line=="SYPLAY FRAMEGEN UNAVAILABLE") update("framegen-unavailable");
            else if(started && calibration!=null) {
                var p=CalibrationUpdate.Parse(line);
                if(p!=null) calibration(p);
            }
        }
        public void Stop() {
            stopping=true;
            Poll();
        }
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]
        static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string type,string title);
        [DllImport("user32.dll")]
        static extern uint GetWindowThreadProcessId(IntPtr window,out uint process);
        [DllImport("user32.dll")]
        static extern bool PostMessage(IntPtr window,uint message,IntPtr w,IntPtr l);
        public bool AdjustCard(int key) {
            return startSource==null && !ended && !stopping && !engine.HasExited &&
                PostToEngine(0x0312,(IntPtr)key); // WM_HOTKEY
        }
        bool PostToEngine(uint message,IntPtr key) {
            // The LeiaSR overlay stays hidden until the game has a picture.
            // CloseMainWindow only knows about visible windows.
            IntPtr w=IntPtr.Zero;
            while ((w=FindWindowEx(IntPtr.Zero,w,"SyLCJeux3D",null))!=IntPtr.Zero) {
                uint pid;
                GetWindowThreadProcessId(w,out pid);
                if (pid==engine.Id) {
                    return PostMessage(w,message,key,IntPtr.Zero);
                }
            }
            return false;
        }
        void Poll() {
            if (ended) return;
            if (!engine.HasExited) {
                if (stopping) {
                    PostToEngine(0x0010,IntPtr.Zero); // WM_CLOSE
                }
                return;
            }
            ended=true;
            watchdog.Stop();
            engine.WaitForExit();
            int result=failure!=0 ? failure : engine.ExitCode;
            engine.Dispose();
            finish(result);
        }

        public const string OwnViewsArgument="-emulatestereo";
        // Fixed words and two numbers, never the player's text. Unreal's own arguments
        // for a window of a given size, larger than the screen allowed.
        public static string OwnViewsArguments(bool ownViews,int width=0,int height=0) {
            if(!ownViews) return "";
            if(width<640 || height<360 || width>16384 || height>16384) return OwnViewsArgument;
            return OwnViewsArgument+" -windowed -ResX="+width.ToString(CultureInfo.InvariantCulture)+
                " -ResY="+height.ToString(CultureInfo.InvariantCulture)+" -ForceRes";
        }
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]
        static extern bool EnumDisplaySettingsW(string device,int mode,IntPtr settings);
        // The main screen's size in real pixels. Unknown when Windows does not say, or says nonsense.
        public static Pixels MainScreen() {
            const int size=220; // DEVMODEW: its own size at 68, the picture's at 172 and 176
            IntPtr mode=Marshal.AllocHGlobal(size);
            try {
                for(int i=0;i<size;i++) Marshal.WriteByte(mode,i,0);
                Marshal.WriteInt16(mode,68,(short)size);
                if(!EnumDisplaySettingsW(null,-1,mode)) return default(Pixels);
                var screen=new Pixels(Marshal.ReadInt32(mode,172),Marshal.ReadInt32(mode,176));
                return screen.Width>=640 && screen.Height>=360 && screen.Width<=8192 && screen.Height<=8192 ? screen : default(Pixels);
            } finally { Marshal.FreeHGlobal(mode); }
        }
        // Processes of that name, but for the engine reading a game's program for this launcher: it shows nothing.
        internal static int Others(string name) {
            int count=0;
            foreach(var process in Process.GetProcessesByName(name))
                using(process) if(process.Id!=ViewsAnswer.Reading) ++count;
            return count;
        }
        internal static bool Running(string exe) {
            return !String.IsNullOrEmpty(exe) && Others(Path.GetFileNameWithoutExtension(exe))!=0;
        }
        // `steam`: Steam's program, looked for when null. Only it can pass a game its arguments; "" leaves Steam's
        // own address, and the launch options set in Steam.
        public static ProcessStartInfo GameStart(Game game,bool ownViews=false,int width=0,int height=0,string steam=null) {
            if(game==null || !game.Eligible || !Games.IsGame(game.Exe)) throw new FileNotFoundException();
            if(game.Standalone) {
                if(!Games.StillEligible(game)) throw new InvalidOperationException();
                // A fixed word, never the player's text: no command is built from input.
                return new ProcessStartInfo(game.Exe,OwnViewsArguments(ownViews,width,height)) {
                    UseShellExecute=false,WorkingDirectory=Path.GetDirectoryName(game.Exe)
                };
            }
            uint id;
            if(!UInt32.TryParse(game.SteamId,out id) || id==0) throw new InvalidOperationException();
            if(ownViews) steam=steam??Games.SteamProgram();
            if(ownViews && steam!="")
                return new ProcessStartInfo(steam,"-applaunch "+id.ToString(CultureInfo.InvariantCulture)+" "+
                    OwnViewsArguments(true,width,height)) {
                    UseShellExecute=false,WorkingDirectory=Path.GetDirectoryName(steam)
                };
            return new ProcessStartInfo("steam://rungameid/"+id) {
                UseShellExecute=true,WorkingDirectory=game.Root
            };
        }
        // True when a game was started: not the test, nor one that was open already.
        public static bool StartGame(Game game,bool demo,string format,bool ownViews=false,int width=0,int height=0) {
            if (demo) {
                string rate=format.EndsWith(":60") || format.StartsWith("fsbs") || format=="katanga" || format=="sequential"
                    ? "60" : format.EndsWith(":50")?"50":"24";
                using (Process.Start(AppFiles.Hidden(AppFiles.Source,
                    "--size 1280x720 --fps "+rate+" --seconds 10 --hud"))) {}
                return false;
            }
            var info=GameStart(game,ownViews,width,height);
            if (Running(game.Exe)) return false;
            using (Process.Start(info)) {}
            return true;
        }
    }
}
