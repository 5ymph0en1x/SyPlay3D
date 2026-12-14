using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Windows.Threading;

namespace SyPlay {
    // A normal process exit can follow a fatal dialog. Describe only what
    // the bridge observed, without treating a menu or a quick exit as a crash.
    internal sealed class StartupHistory {
        static readonly Regex Counts=new Regex(
            @"\| capture: sent (\d+), busy \d+, settling \d+, failed (\d+), flat (\d+),");
        public readonly Queue<string> Recent=new Queue<string>();
        public int Stops, SilentSeconds;
        public uint Sent;
        public bool Repeated { get { return Stops>=2; } }

        public static StartupHistory Read(string log,string exe,bool report=false) {
            if(String.IsNullOrEmpty(exe)) return new StartupHistory();
            try {
                using(var fs=File.Open(log,FileMode.Open,FileAccess.Read,FileShare.ReadWrite))
                using(var reader=new StreamReader(fs)) {
                    int limit=report?4*1024*1024:256*1024;
                    if(fs.Length>limit) { fs.Seek(-limit,SeekOrigin.End); reader.ReadLine(); }
                    return Parse(reader,Path.GetFileName(exe));
                }
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            return new StartupHistory();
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
                    text.Contains("FrameGen") || text.Contains("Embedded HUD") || text.Contains("Native HUD") ||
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
        const string StablePrefix="SYPLAY DEPTH STABLE ";
        readonly Action<string> stable;
        bool started, connected, reported, stopping, ended;
        int failure;
        public Session(Dispatcher dispatcher, string arguments, Action launch,
                       Action<string> status, Action<int> done, Action<CalibrationUpdate> onCalibration=null,
                       Action<string> onStable=null) {
            ui=dispatcher;
            update=status;
            calibration=onCalibration;
            stable=onStable;
            finish=done;
            startSource=launch;
            engine.StartInfo=AppFiles.Hidden(AppFiles.Engine,arguments);
            engine.StartInfo.RedirectStandardOutput=true;
            engine.StartInfo.RedirectStandardError=true;
            engine.OutputDataReceived+=(s,e)=> {
                if (e.Data=="SYPLAY READY" || e.Data=="SYPLAY CONNECTED" ||
                    e.Data=="SYPLAY FRAMEGEN UNAVAILABLE" ||
                    (e.Data!=null && e.Data.StartsWith(StablePrefix,StringComparison.Ordinal)) ||
                    (e.Data!=null && e.Data.StartsWith(CalibrationUpdate.Prefix,StringComparison.Ordinal)))
                    ui.BeginInvoke(new Action(()=>Receive(e.Data)));
            };
            engine.ErrorDataReceived+=(s,e)=> {
                if (!String.IsNullOrEmpty(e.Data)) Error=e.Data;
            };
            watchdog=new DispatcherTimer { Interval=TimeSpan.FromMilliseconds(350) };
            watchdog.Tick+=(s,e)=>Poll();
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
            if (line=="SYPLAY READY" && !started) {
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
        void RequestClose() {
            // The LeiaSR overlay stays hidden until the game has a picture.
            // CloseMainWindow only knows about visible windows.
            IntPtr w=IntPtr.Zero;
            while ((w=FindWindowEx(IntPtr.Zero,w,"SyLCJeux3D",null))!=IntPtr.Zero) {
                uint pid;
                GetWindowThreadProcessId(w,out pid);
                if (pid==engine.Id) {
                    PostMessage(w,0x0010,IntPtr.Zero,IntPtr.Zero);
                    return;
                }
            }
        }
        void Poll() {
            if (ended) return;
            if (!engine.HasExited) {
                if (stopping) {
                    RequestClose();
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

        public static ProcessStartInfo GameStart(Game game) {
            if(game==null || !game.Eligible || !Games.IsGame(game.Exe)) throw new FileNotFoundException();
            uint id;
            if(!UInt32.TryParse(game.SteamId,out id) || id==0) throw new InvalidOperationException();
            return new ProcessStartInfo("steam://rungameid/"+id) {
                UseShellExecute=true,WorkingDirectory=game.Root
            };
        }
        public static void StartGame(Game game,bool demo,string format) {
            if (demo) {
                string rate=format.EndsWith(":60")?"60":format.EndsWith(":50")?"50":"24";
                using (Process.Start(AppFiles.Hidden(AppFiles.Source,
                    "--size 1280x720 --fps "+rate+" --seconds 10 --hud"))) {}
                return;
            }
            var info=GameStart(game);
            var active=Process.GetProcessesByName(Path.GetFileNameWithoutExtension(game.Exe));
            foreach (var p in active) p.Dispose();
            if (active.Length!=0) return;
            using (Process.Start(info)) {}
        }
    }
}
