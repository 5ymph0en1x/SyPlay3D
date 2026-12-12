using System;
using System.Diagnostics;
using System.IO;
using System.Windows.Threading;

namespace SyPlay {
    // All transitions run on the launcher's dispatcher. Only this process's
    // renderer receives a close request. Never kill Steam or the game.
    internal sealed class Session {
        readonly Dispatcher ui;
        readonly Action<string> update;
        readonly Action<int> finish;
        readonly Process engine = new Process();
        readonly DispatcherTimer watchdog;
        readonly Action startSource;
        bool started, stopping, ended;
        int failure;
        public Session(Dispatcher dispatcher, string arguments, Action launch,
                       Action<string> status, Action<int> done) {
            ui=dispatcher;
            update=status;
            finish=done;
            startSource=launch;
            engine.StartInfo=AppFiles.Hidden(AppFiles.Engine,arguments);
            engine.StartInfo.RedirectStandardOutput=true;
            engine.StartInfo.RedirectStandardError=true;
            engine.OutputDataReceived+=(s,e)=> {
                if (e.Data=="SYPLAY READY" || e.Data=="SYPLAY CONNECTED")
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
            } else if (line=="SYPLAY CONNECTED") update("connected");
        }
        public void Stop() {
            stopping=true;
            Poll();
        }
        void Poll() {
            if (ended) return;
            if (!engine.HasExited) {
                if (stopping) {
                    engine.Refresh();
                    try { engine.CloseMainWindow(); } catch (InvalidOperationException) {}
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

        public static void StartGame(string exe,bool steam,bool demo) {
            if (demo) {
                using (Process.Start(AppFiles.Hidden(AppFiles.Source,
                    "--size 1280x720 --fps 24 --seconds 10 --hud"))) {}
                return;
            }
            if (!Games.IsGame(exe)) throw new FileNotFoundException();
            var active=Process.GetProcessesByName("Cyberpunk2077");
            foreach (var p in active) p.Dispose();
            if (active.Length!=0) return;
            var info=new ProcessStartInfo(steam ? Games.SteamUri : exe) {
                UseShellExecute=steam, WorkingDirectory=Path.GetDirectoryName(exe)
            };
            using (Process.Start(info)) {}
        }
    }
}
