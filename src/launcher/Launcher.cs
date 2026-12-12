using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Markup;
using System.Windows.Media;
using Microsoft.Win32;

[assembly: AssemblyTitle("SyPlay 3D")]
[assembly: AssemblyProduct("SyPlay 3D")]
[assembly: AssemblyVersion("0.1.0.0")]

namespace SyPlay {
    internal sealed class Launcher {
        public readonly Window View;
        readonly Preferences prefs;
        readonly string steam;
        readonly bool preview;
        Check check;
        bool loading, closing, missing;
        bool direct;
        Session session;
        string lastIssue="";
        public static Window LoadView() {
            using (var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("Launcher.xaml"))
                return (Window)XamlReader.Load(stream);
        }
        T Find<T>(string name) where T:class { return (T)View.FindName(name); }
        Button B(string name) { return Find<Button>(name); }
        TextBlock Text(string name) { return Find<TextBlock>(name); }
        ComboBox Target { get { return Find<ComboBox>("Target"); } }
        ComboBox Mode { get { return Find<ComboBox>("Mode"); } }
        Output Screen { get { return Target.SelectedItem as Output; } }
        bool Fr { get { return prefs.Language=="fr"; } }
        string T(string text) { return Locale.Text(text,Fr); }
        static Visibility Show(bool yes) { return yes ? Visibility.Visible : Visibility.Collapsed; }
        bool Ready { get { return check==Check.Installed || check==Check.Legacy; } }
        bool Steam { get { return steam!=null && String.Equals(steam,prefs.Game,StringComparison.OrdinalIgnoreCase); } }

        public Launcher(Preferences initial,string steamPath,bool testing=false) {
            preview=testing;
            prefs=initial;
            steam=steamPath;
            View=LoadView();
            View.MaxHeight=SystemParameters.WorkArea.Height;
            var strength=Find<Slider>("Strength");
            strength.Value=prefs.Strength;
            strength.ValueChanged+=(s,e)=>{ prefs.Strength=(int)strength.Value; Amount(); };
            var markers=Find<CheckBox>("Markers");
            markers.IsChecked=prefs.Markers;
            markers.Click+=(s,e)=>prefs.Markers=markers.IsChecked==true;
            Target.SelectionChanged+=(s,e)=>{ if(!loading) Choose(""); };
            Mode.SelectionChanged+=(s,e)=>{ if(!loading) Chosen(); };
            On("Lang",()=>{ prefs.Language=Fr?"en":"fr"; Refresh(); });
            On("Refresh",Refresh);
            On("Browse",Browse);
            On("Fix",Fix);
            On("Shortcut",Shortcut);
            On("Report",Report);
            On("Remove",Remove);
            On("Demo",()=>Start(true));
            On("Play",()=>{ if (session==null) Start(false); else session.Stop(); });
            View.Closing+=(s,e)=>{
                if (session!=null) {
                    e.Cancel=true;
                    closing=true;
                    session.Stop();
                } else if (!preview) Run(()=>prefs.Save(AppFiles.Settings));
            };
            Refresh();
        }
        void On(string name,Action action) { B(name).Click+=(s,e)=>Run(action); }
        void Run(Action action) {
            try { action(); }
            catch(Exception ex) {
                lastIssue=ex.GetType().Name;
                Status(T("Action failed. ")+ex.Message,false);
            }
        }
        void Amount() {
            Text("Amount").Text=(prefs.Strength/10.0).ToString("0.0",
                CultureInfo.GetCultureInfo(Fr ? "fr-FR" : "en-US"))+" %";
        }
        void Status(string msg,bool ok) {
            Text("State").Text=msg;
            Find<System.Windows.Shapes.Ellipse>("Lamp").Fill=
                new SolidColorBrush(ok?Color.FromRgb(100,243,208):Color.FromRgb(255,188,112));
        }
        void Refresh() {
            B("Lang").Content=T("French");
            B("Browse").Content=Games.IsGame(prefs.Game)?T("Change folder"):T("Locate game");
            B("Browse").ToolTip=prefs.Game;
            Text("Store").Text=Steam?"STEAM   /   PC":Games.IsGame(prefs.Game)?"PC   /   LOCAL":T("PC   /   GAME NOT FOUND");
            Text("TargetLabel").Text=T("Output display");
            Text("ModeLabel").Text=T("3D format");
            Text("DepthLabel").Text=T("Stereo depth");
            Find<CheckBox>("Markers").Content=T("Objectives in the scene");
            B("Play").Content=T("Play in 3D");
            B("Demo").Content=T("Test 3D · 10 s");
            B("Refresh").Content=T("Refresh");
            B("Shortcut").Content=T("Create desktop shortcut");
            B("Report").Content=T("Export diagnostics");
            B("Remove").Content=T("Remove add-on");
            Amount();
            loading=true;
            try {
                var outputs=preview ? Output.Parse("2 123 0 1920 1080 24 1 1 1 1",Fr) : Output.Read(Fr);
                Target.ItemsSource=outputs;
                Target.SelectedItem=String.IsNullOrEmpty(prefs.Target)?outputs.First():
                    outputs.Find(o=>o.Id==prefs.Target);
            } finally { loading=false; }
            Choose(prefs.Format);
        }
        string Label(string code) {
            switch(code.Split(':')[0]) {
                case "fp1080":return "Frame packing   ·   1080p   ·   24 Hz";
                case "fp720":return "Frame packing   ·   720p   ·   50 Hz";
                case "anaglyph":return T("Red / cyan anaglyph");
                default:return (code.StartsWith("sbs")?T("Side by side"):T("Top and bottom"))+
                           "   ·   1080p   ·   "+code.Split(':')[1]+" Hz";
            }
        }
        void Choose(string previous) {
            loading=true;
            try {
                Mode.ItemsSource=Screen==null?null:Screen.Formats.Select(Label).ToList();
                Mode.SelectedIndex=Screen==null?-1:String.IsNullOrEmpty(previous)?0:Screen.Formats.IndexOf(previous);
            } finally { loading=false; }
            Chosen();
        }
        void Chosen() {
            missing=Screen==null || Mode.SelectedIndex<0;
            if (!missing) {
                prefs.Target=Screen.Id;
                prefs.Format=Screen.Formats[Mode.SelectedIndex];
            }
            Text("Hint").Text=missing?T("Choose an available display and format."):
                prefs.Format=="anaglyph"?T("Red and cyan glasses. Desktop mode stays unchanged."):
                prefs.Format.StartsWith("fp")?T("Automatic 3D on a compatible projector."):
                T("Select the matching 3D format on the TV or projector.");
            Inspect();
        }
        void Inspect() {
            bool complete=AppFiles.Complete();
            bool renderer=AppFiles.RendererReady();
            check=preview?Check.Legacy:!complete?Check.MissingGame:Addon.Inspect(prefs.Game,AppFiles.Plugin);
            B("Play").IsEnabled=B("Shortcut").IsEnabled=complete && !missing && Ready;
            B("Demo").IsEnabled=renderer && !missing;
            B("Remove").Visibility=Show(Games.IsGame(prefs.Game) && Addon.Owned(Path.GetDirectoryName(prefs.Game),AppFiles.Plugin));
            B("Fix").Visibility=Visibility.Collapsed;
            if(renderer && !complete) { Status(T("Add-on missing. You can still run Test 3D."),false); return; }
            if(!complete) { Status(T("Missing files. Extract the entire archive."),false); return; }
            string message;
            switch(check) {
                case Check.MissingGame:
                    message=T("Select Cyberpunk2077.exe in the bin\\x64 folder."); break;
                case Check.MissingReShade:
                    message=T("Install ReShade 6.8.0 with full add-on support, then refresh.");
                    B("Fix").Content=T("Official site");
                    B("Fix").Visibility=Visibility.Visible; break;
                case Check.CanInstall:
                    message=T("ReShade is ready. Add the SyPlay 3D capture plug-in.");
                    B("Fix").Content=T("Install"); B("Fix").Visibility=Visibility.Visible; break;
                case Check.Blocked:
                    message=T("Check disabled add-ons and the SJ3D channel in ReShade.ini."); break;
                case Check.Conflict:
                    message=T("Other add-on or incompatible version. No files replaced. See the guide."); break;
                default:
                    message=missing?T("Saved display or mode unavailable."):
                        T("Ready to play in 3D"); break;
            }
            Status(message,Ready && !missing);
        }
        void Browse() {
            var dialog=new OpenFileDialog{Filter="Cyberpunk 2077|Cyberpunk2077.exe",Title=T("Locate game")};
            if(dialog.ShowDialog(View)!=true) return;
            if(!Games.IsGame(dialog.FileName)) throw new InvalidDataException(@"bin\x64\Cyberpunk2077.exe");
            prefs.Game=dialog.FileName;
            Refresh();
        }
        bool Confirm(string msg) {
            return MessageBox.Show(View,msg,"SyPlay 3D",MessageBoxButton.YesNo,MessageBoxImage.Question,
                MessageBoxResult.No)==MessageBoxResult.Yes;
        }
        bool Closed() {
            var active=Process.GetProcessesByName("Cyberpunk2077");
            foreach(var p in active) p.Dispose();
            if (active.Length==0) return true;
            Status(T("Close Cyberpunk 2077 first."),false);
            return false;
        }
        void Fix() {
            if (check==Check.MissingReShade) {
                Process.Start(new ProcessStartInfo("https://reshade.me/"){UseShellExecute=true});
            } else if (check==Check.CanInstall && Closed() &&
                Confirm(T("Add SyPlay3D.addon64 and its receipt to this folder?")+
                        Environment.NewLine+Path.GetDirectoryName(prefs.Game))) {
                Addon.Install(prefs.Game,AppFiles.Plugin);
                Inspect();
            }
        }
        void Remove() {
            if (!Closed() || !Confirm(T("Remove only the SyPlay 3D add-on? ReShade will stay installed."))) return;
            Addon.Remove(Path.GetDirectoryName(prefs.Game),AppFiles.Plugin);
            Inspect();
        }
        void Shortcut() {
            string path=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
                                     "Cyberpunk 2077 - SyPlay 3D.lnk");
            if(File.Exists(path)) { Status(T("Existing shortcut left unchanged."),false); return; }
            prefs.Save(AppFiles.Settings);
            dynamic shell=Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
            dynamic shortcut=shell.CreateShortcut(path);
            shortcut.TargetPath=Assembly.GetExecutingAssembly().Location;
            shortcut.Arguments="--play";
            shortcut.WorkingDirectory=AppFiles.Home;
            shortcut.Description="Cyberpunk 2077 | SyPlay 3D";
            shortcut.Save();
            Status(T("Desktop shortcut created."),true);
        }
        void Report() {
            var dialog=new SaveFileDialog{FileName="SyPlay-3D.txt",Filter="Text|*.txt"};
            if (dialog.ShowDialog(View)!=true) return;
            var lines=new List<string>{"SyPlay 3D 0.1 beta", "OS "+Environment.OSVersion.Version,
                "Steam "+Steam,"Capture "+check,"Mode "+prefs.Format,"Depth "+prefs.Strength,
                "Markers "+prefs.Markers,"Last issue "+lastIssue};
            foreach(Output o in Target.Items) lines.Add(o.Caption+" "+String.Join(", ",o.Formats));
            if(File.Exists(AppFiles.Log)) {
                using(var fs=File.Open(AppFiles.Log,FileMode.Open,FileAccess.Read,FileShare.ReadWrite))
                using(var reader=new StreamReader(fs)) {
                    if(fs.Length>16384) fs.Seek(-16384,SeekOrigin.End);
                    var recent=new Queue<string>();
                    while(!reader.EndOfStream) {
                        var line=reader.ReadLine();
                        if(line!=null && (line.Contains("shown ") || line.Contains("screen at ") ||
                            line.Contains("DXGI ")) && !line.Contains(@"\") && !line.Contains("/")) recent.Enqueue(line);
                        if(recent.Count>12) recent.Dequeue();
                    }
                    lines.AddRange(recent);
                }
            }
            File.WriteAllLines(dialog.FileName,lines);
            Status(T("Diagnostics saved locally."),true);
        }

        void Busy(bool busy) {
            Find<StackPanel>("PreferencesPane").IsEnabled=!busy;
            foreach(string name in new[]{"Demo","Refresh","Lang","Browse","Shortcut","Remove","Fix"})
                B(name).IsEnabled=!busy;
            B("Play").IsEnabled=true;
            B("Play").Content=busy?T("Stop 3D"):T("Play in 3D");
        }
        public void Start(bool demo) {
            if(session!=null || preview) return;
            Inspect();
            if (missing || !(demo?B("Demo"):B("Play")).IsEnabled) return;
            if (new[]{"sj3d_engine","sj3d_source"}.Any(n=>Process.GetProcessesByName(n).Length>0)) {
                Status(T("A renderer or test is already running."),false);
                return;
            }
            prefs.Save(AppFiles.Settings);
            string arguments=Screen.Arguments(prefs,demo,Process.GetCurrentProcess().Id);
            var active=new Session(View.Dispatcher,arguments,()=>Session.StartGame(prefs.Game,Steam,demo),
                phase=>{
                    if (phase=="waiting") Status(demo?T("Preparing test…"):
                        T("Waiting for the game. If REDlauncher opens, click Play."),true);
                    else {
                        Status(demo?T("Test running · 10 seconds"):T("Game connected"),true);
                        if (!demo) View.WindowState=WindowState.Minimized;
                    }
                },Finish);
            active.Start();
            session=active;
            Busy(true);
            Status(T("Starting renderer…"),true);
        }
        void Finish(int code) {
            session=null;
            if ((closing && code!=9) || (direct && code==0)) { View.Close(); return; }
            closing=false;
            direct=false;
            Busy(false);
            View.WindowState=WindowState.Normal;
            Run(Refresh);
            lastIssue=code==0?"":"engine "+code;
            switch(code) {
                case 0: Status(T("Session ended."),true); return;
                case 3: Status(T("Display unavailable. Check your connection."),false);return;
                case 4: Status(T("Game connection timed out. Check ReShade."),false);return;
                case 5: Status(T("Incompatible add-on version."),false);return;
                case 6: Status(T("Another game is connected."),false);return;
                case 7: Status(T("Game could not start."),false);return;
                case 8: Status(T("Connected but no frames received. Check the add-on."),false);return;
                case 9: Status(T("Display mode not restored. Reconnect the same display and restart the renderer."),false);return;
                default: Status(T("Renderer failed. Check format and files."),false);return;
            }
        }
        [STAThread]
        public static int Main(string[] args) {
            try {
                bool acquired;
                using(var mutex=new Mutex(true,@"Local\SyPlay3D.Launcher",out acquired)) {
                    if(!acquired) {
                        MessageBox.Show("SyPlay 3D is already running.","SyPlay 3D");
                        return 0;
                    }
                    var app=new Application();
                    var prefs=Preferences.Load(AppFiles.Settings);
                    string steam=null;
                    try { steam=Games.Steam(); } catch(IOException) {} catch(UnauthorizedAccessException) {}
                    if(String.IsNullOrEmpty(prefs.Game)) {
                        try { prefs.Game=steam ?? Games.Other(); }
                        catch(IOException) {} catch(UnauthorizedAccessException) {}
                    }
                    var launcher=new Launcher(prefs,steam);
                    if (args.Length==1 && args[0]=="--play") {
                        EventHandler once=null;
                        once=(s,e)=>{
                            launcher.View.ContentRendered-=once;
                            launcher.Run(()=>launcher.Start(false));
                            launcher.direct=launcher.session!=null;
                        };
                        launcher.View.ContentRendered+=once;
                    }
                    return app.Run(launcher.View);
                }
            } catch(Exception ex) {
                MessageBox.Show(ex.GetBaseException().Message,"SyPlay 3D",MessageBoxButton.OK,MessageBoxImage.Error);
                return 1;
            }
        }
    }
}
