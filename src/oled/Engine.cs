using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

namespace SyPlay.Oled {
    // The keys the engine listens to with Ctrl+Alt: sent to its window, they do the same.
    internal static class Key {
        public const int Card='T', Swap='X', Earlier=0xBC, Later=0xBE;   // comma, period
    }

    internal static class Native {
        delegate bool EnumProc(IntPtr window,IntPtr l);
        [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc each,IntPtr l);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window,out uint process);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr window,StringBuilder text,int max);
        [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr window,uint message,IntPtr w,IntPtr l);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string device,int index,ref DevMode mode);

#pragma warning disable 0649, 0169
        [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]
        struct DevMode {
            [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string DeviceName;
            public short SpecVersion, DriverVersion, Size, DriverExtra;
            public int Fields, PositionX, PositionY, Orientation, FixedOutput;
            public short Color, Duplex, YResolution, TTOption, Collate;
            [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string FormName;
            public short LogPixels;
            public int BitsPerPel, Width, Height, Flags, Frequency, a, b, c, d, e, f, g, h;
        }
#pragma warning restore 0649, 0169

        const uint Hotkey=0x0312, Close=0x0010;

        // The engine's own window: the one its shortcuts go to.
        public static IntPtr EngineWindow(int process) {
            IntPtr found=IntPtr.Zero;
            var name=new StringBuilder(64);
            EnumWindows((window,l)=>{
                uint owner;
                GetWindowThreadProcessId(window,out owner);
                if(owner!=(uint)process) return true;
                name.Length=0;
                GetClassNameW(window,name,name.Capacity);
                if(name.ToString()!="SyLCJeux3D") return true;
                found=window;
                return false;
            },IntPtr.Zero);
            return found;
        }
        public static bool Press(IntPtr window,int key) {
            return window!=IntPtr.Zero && PostMessageW(window,Hotkey,(IntPtr)key,IntPtr.Zero);
        }
        public static bool AskToClose(IntPtr window) {
            return window!=IntPtr.Zero && PostMessageW(window,Close,IntPtr.Zero,IntPtr.Zero);
        }
        [DllImport("cfgmgr32.dll",CharSet=CharSet.Unicode)] static extern int CM_Get_Device_ID_List_SizeW(out uint size,string filter,uint flags);
        [DllImport("cfgmgr32.dll",CharSet=CharSet.Unicode)] static extern int CM_Get_Device_ID_ListW(string filter,[Out] char[] list,uint size,uint flags);
        // The USB devices present, as Windows names them; none when it does not answer.
        public static string[] UsbDevices() {
            const uint ofUsb=1, present=0x100;
            uint size;
            if(CM_Get_Device_ID_List_SizeW(out size,"USB",ofUsb|present)!=0 || size<2) return new string[0];
            var list=new char[size];
            if(CM_Get_Device_ID_ListW("USB",list,size,ofUsb|present)!=0) return new string[0];
            return new string(list).Split(new[]{'\0'},StringSplitOptions.RemoveEmptyEntries);
        }
        // Whether a screen offers a mode. Null: could not be asked (no name, or no answer).
        public static bool? HasMode(string device,int width,int height,int hz) {
            if(string.IsNullOrEmpty(device)) return null;
            var mode=new DevMode();
            mode.Size=(short)Marshal.SizeOf(typeof(DevMode));
            int seen=0;
            for(int i=0; EnumDisplaySettingsW(device,i,ref mode); ++i,++seen)
                if(mode.Width==width && mode.Height==height && mode.Frequency==hz) return true;
            return seen>0 ? (bool?)false : null;
        }
    }

    // The lines added to a journal since the last look. Once full the engine puts it aside
    // and begins another: what is left of the old one is read first.
    internal sealed class Tail {
        readonly string log, previous;
        readonly StringBuilder pending=new StringBuilder();
        long at;

        public Tail(string log,string previous) {
            this.log=log;
            this.previous=previous;
            at=File.Exists(log) ? new FileInfo(log).Length : 0;
        }

        public List<string> Read() {
            try {
                if(File.Exists(log))
                    using(var file=new FileStream(log,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)) {
                        if(file.Length<at) {
                            if(File.Exists(previous))
                                using(var old=new FileStream(previous,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                                    if(old.Length>=at) Take(old);
                            at=0;
                        }
                        Take(file);
                    }
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            var lines=new List<string>();
            string text=pending.ToString();
            int start=0,end;
            while((end=text.IndexOf('\n',start))>=0) {
                lines.Add(text.Substring(start,end-start).TrimEnd('\r'));
                start=end+1;
            }
            pending.Clear();
            pending.Append(text.Substring(start));
            return lines;
        }

        void Take(FileStream file) {
            file.Seek(at,SeekOrigin.Begin);
            var bytes=new byte[file.Length-at];
            int n=file.Read(bytes,0,bytes.Length);
            at+=n;
            pending.Append(Encoding.UTF8.GetString(bytes,0,n));
        }
    }

    // One engine, started and stopped by the module, and its journal followed while it runs.
    internal sealed class Engine {
        Process process;
        IntPtr window;
        public event Action<string> Journal;   // each new line of the journal; not on the window's thread
        public event Action<string> Said;      // what the engine wrote for the person who started it
        public event Action Exited;

        public bool Running { get { var p=process; return p!=null && !p.HasExited; } }
        public int ExitCode { get { var p=process; return p!=null && p.HasExited ? p.ExitCode : 0; } }
        // The engines asked for the screens: they leave at once, and are not another engine.
        static readonly HashSet<int> asked=new HashSet<int>();
        // Only one engine can be linked to a game.
        public bool OtherRunning() { return OtherRunning("sj3d_engine"); }
        internal bool OtherRunning(string name) {
            int own=Running ? process.Id : -1;
            // Held while they are listed: one that is being started is not seen before it is known.
            lock(asked)
                foreach(var p in Process.GetProcessesByName(name)) using(p) if(p.Id!=own && !asked.Contains(p.Id)) return true;
            return false;
        }
        // What the engine prints and leaves at once: the list of screens.
        public static string Ask(string arguments,int waitMs) { return Ask(Files.Engine,arguments,waitMs); }
        internal static string Ask(string program,string arguments,int waitMs) {
            var info=new ProcessStartInfo(program,arguments){UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=Files.Bin};
            Process p;
            lock(asked) asked.Add((p=Process.Start(info)).Id);
            using(p) try {
                p.ErrorDataReceived+=(s,e)=>{};
                p.BeginErrorReadLine();
                var read=p.StandardOutput.ReadToEndAsync();
                if(!read.Wait(waitMs)) return "";
                p.WaitForExit(waitMs);
                return read.Result;
            } finally { LetGo(p); }
        }
        // Unlike the engine at work it shows nothing and has no mode to give back: one that
        // does not answer is killed. Still there after that, it stays known.
        static void LetGo(Process p) {
            bool gone=false;
            try {
                if(!p.HasExited) p.Kill();
                gone=p.WaitForExit(2000);
            } catch(InvalidOperationException) { gone=true; } catch(System.ComponentModel.Win32Exception) {}
            if(gone) lock(asked) asked.Remove(p.Id);
        }

        // SyPlayLeap, which looks at the Leap and writes our program to it: its exit code and its last words.
        // Never cut short: nothing here stops it.
        public static KeyValuePair<int,string> AskLeap(string arguments) { return LeapTool.Run(arguments); }

        public void Start(string arguments) {
            if(Running) return;
            var read=new Tail(Files.Log,Files.PreviousLog);
            var info=new ProcessStartInfo(Files.Engine,arguments){UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=Files.Bin};
            var p=new Process{StartInfo=info};
            p.ErrorDataReceived+=(s,e)=>{
                var said=Said;
                if(said!=null && !string.IsNullOrWhiteSpace(e.Data)) said(e.Data.Trim());
            };
            p.OutputDataReceived+=(s,e)=>{};
            p.Start();
            p.BeginErrorReadLine();
            p.BeginOutputReadLine();
            window=IntPtr.Zero;
            process=p;
            new Thread(()=>Follow(p,read)){IsBackground=true,Name="journal"}.Start();
        }

        public bool Send(int key) {
            if(!Running) return false;
            if(window==IntPtr.Zero) window=Native.EngineWindow(process.Id);
            return Native.Press(window,key);
        }

        // Asks the engine to leave by its door, and waits. It is never killed: only by
        // leaving does it give the glasses' screen its mode back and keep the calibration.
        public bool Stop(int waitMs) {
            var p=process;
            if(p==null || p.HasExited) return true;
            var clock=Stopwatch.StartNew();
            bool asked=false;
            while(!p.HasExited && clock.ElapsedMilliseconds<waitMs) {
                if(!asked) {
                    if(window==IntPtr.Zero) window=Native.EngineWindow(p.Id);
                    asked=Native.AskToClose(window);
                }
                p.WaitForExit(200);
            }
            return p.HasExited;
        }

        void Follow(Process p,Tail read) {
            for(;;) {
                bool last=p.HasExited;
                var journal=Journal;
                foreach(string line in read.Read()) if(journal!=null) journal(line);
                if(last) break;
                Thread.Sleep(200);
            }
            p.WaitForExit();   // lets the last words written for the starter arrive
            var exited=Exited;
            if(exited!=null) exited();
        }
    }
}
