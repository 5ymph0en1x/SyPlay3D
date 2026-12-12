using System;
using System.IO;
using System.Linq;
using System.Diagnostics;
using System.Windows.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SyPlay {
    static class LauncherChecks {
        static int count;
        static void Expect(bool ok,string name) {
            if (!ok) throw new Exception(name);
            ++count;
        }
        static void Refuses(Action action,string name) {
            try { action(); } catch(IOException) { ++count; return; }
            catch (InvalidOperationException) { ++count; return; }
            throw new Exception(name);
        }
        static void Render(Launcher launcher,string path) {
            var root=(FrameworkElement)launcher.View.Content;
            var host=new Border{Background=launcher.View.Background,Width=690,Resources=launcher.View.Resources};
            System.Windows.Documents.TextElement.SetForeground(host, launcher.View.Foreground);
            System.Windows.Documents.TextElement.SetFontSize(host,launcher.View.FontSize);
            System.Windows.Documents.TextElement.SetFontFamily(host,launcher.View.FontFamily);
            launcher.View.Content=null;
            host.Child=root;
            host.Measure(new Size(690,1000));
            host.Arrange(new Rect(0,0,690,host.DesiredSize.Height));
            host.UpdateLayout();
            Expect(root.ActualHeight>=350 && root.ActualHeight<740,"launcher height");
            var bitmap=new RenderTargetBitmap(690,(int)Math.Ceiling(host.ActualHeight),96,96,PixelFormats.Pbgra32);
            bitmap.Render(host);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using(var file=File.Create(path)) encoder.Save(file);
            host.Child=null;
            launcher.View.Content=root;
        }
        static void TestSession(bool withSource) {
            if(Process.GetProcessesByName("sj3d_engine").Length>0 ||
               Process.GetProcessesByName("sj3d_source").Length>0 ||
               Process.GetProcessesByName("Cyberpunk2077").Length>0) throw new Exception("session busy");
            string cli="--session sj3d_source.exe --signal anaglyph --warp --test-session --wait "+
                (withSource?"12":"1")+" --owner "+Process.GetCurrentProcess().Id;
            var loop=new DispatcherFrame();
            var timeout=new DispatcherTimer{Interval=TimeSpan.FromSeconds(28)};
            timeout.Tick+=(s,e)=>loop.Continue=false;
            int exit=-1;
            bool ready=false,connected=false;
            var session=new Session(Dispatcher.CurrentDispatcher,cli,()=>{
                ready=true;
                if(withSource) using(Process.Start(AppFiles.Hidden(AppFiles.Source,
                    "--warp --size 480x270 --fps 8 --hud --seconds 3"))) {}
            },phase=>connected=phase=="connected",code=>{exit=code;loop.Continue=false;});
            timeout.Start();
            session.Start();
            Dispatcher.PushFrame(loop);
            timeout.Stop();
            Console.WriteLine("WARP session ready={0} connected={1} exit={2} {3}", ready,connected,exit,session.Error);
            Expect(ready && connected==withSource && exit==(withSource?0:4),"session result");
        }
        [STAThread]
        public static int Main(string[] args) {
            RenderOptions.ProcessRenderMode=System.Windows.Interop.RenderMode.SoftwareOnly;
            var app=new Application();
            string scratch=Path.Combine(AppFiles.Bin,"test-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(scratch);
            try {
                string path=Path.Combine(scratch,"settings.json");
                var prefs=new Preferences{Game=@"D:\Games Café\bin\x64\Cyberpunk2077.exe"};
                Expect(prefs.Language=="en","English default");
                prefs.Save(path);
                prefs.Strength=18;
                prefs.Save(path);
                var read=Preferences.Load(path);
                Expect(read.Strength==18 && read.Game==prefs.Game,"atomic JSON round trip");
                File.WriteAllText(path,"{bad");
                Expect(Preferences.Load(path).Strength==15,"corrupt file fallback");
                var screens=Output.Parse("1 119 1 2560 1440 360 1 1 1 1\n2 123 0 1920 1080 24 1 1 1 1",true);
                Expect(screens.Count==2 && screens.First().Id=="123","primary excluded");
                Expect(screens[0].Formats.Count==6 && screens[1].Formats.Single()=="anaglyph","formats");
                Expect(Output.Parse("2 123 0 1 1 24 1 1 1 1\n3 123 0 1 1 24 1 1 1 1",true).Count==1,"ambiguous display");
                Expect(Output.Parse("",false).Single().Id=="window","no projector");
                prefs.Target="123"; prefs.Format="fp1080:24"; prefs.Markers=false;
                string cli=screens.First().Arguments(prefs,false,12345);
                Expect(cli.Contains("--session Cyberpunk2077.exe") && cli.Contains("--monitor 123 --hz 24") &&
                       cli.Contains("--no-markers") && cli.Contains("--relief 0.018") && !cli.Contains("create-mode"),"session args");
                prefs.Format="fp1080:60";
                Refuses(()=>screens[0].Arguments(prefs,false,987),"refuse unsafe rate");
                prefs.Format="fp1080:24";
                Refuses(()=>screens[1].Arguments(prefs,false,987),"no fallback");
                var steam=Path.Combine(scratch,"steamapps");
                var dir=Path.Combine(steam,@"common\Cyberpunk 2077\bin\x64");
                Directory.CreateDirectory(dir);
                string exe=Path.Combine(dir,Games.Exe);
                File.WriteAllText(exe,"fixture");
                File.WriteAllText(Path.Combine(steam,"appmanifest_1091500.acf"),"\"installdir\" \"Cyberpunk 2077\"");
                Expect(Games.SteamIn(scratch)==exe,"Steam manifest");
                string addon=Path.Combine(dir,Addon.Name), plugin=Path.Combine(scratch,"addon"), dxgi=Path.Combine(dir,"dxgi.dll");
                File.WriteAllText(plugin,"test");
                Expect(Addon.Inspect(exe,plugin)==Check.MissingReShade,"ReShade absent");
                File.WriteAllText(dxgi,"foreign");
                Expect(Addon.Inspect(exe,plugin)==Check.Conflict,"foreign DLL");
                Refuses(()=>Addon.Install(exe,plugin),"reject incompatible DLL");
                File.WriteAllText(addon,"other");
                Refuses(()=>Addon.CopyNew(dir,plugin),"no overwrite");
                Expect(File.ReadAllText(addon)=="other" && File.ReadAllText(dxgi)=="foreign","preserve existing mods");
                File.Delete(addon);
                Addon.CopyNew(dir,plugin);
                Expect(Addon.Owned(dir,plugin),"receipt");
                File.WriteAllText(addon,"changed");
                Refuses(()=>Addon.Remove(dir,plugin),"preserve changed file");
                File.WriteAllText(addon,"test");
                Addon.Remove(dir,plugin);
                Expect(!File.Exists(addon) && File.Exists(dxgi),"selective removal");
                string runtime=Path.Combine(AppFiles.Root,@"third_party\reshade\ReShade64.dll");
                if (!AppFiles.Packaged && File.Exists(runtime)) {
                    // This is a throwaway game folder. The DLL is only hashed, never loaded.
                    File.Copy(runtime,dxgi,true);
                    string ini=Path.Combine(dir,"ReShade.ini");
                    File.WriteAllText(ini,"[ADDON]\r\nDisabledAddons=SyPlay 3D\r\n");
                    Expect(Addon.Inspect(exe,plugin)==Check.Blocked,"disabled add-on");
                    const string config="[ADDON]\r\nDisabledAddons=Generic Depth\r\n[SJ3D]\r\nBridge=main\r\n";
                    File.WriteAllText(ini,config);
                    Expect(Addon.Inspect(exe,AppFiles.Plugin)==Check.CanInstall,"full support detected");
                    Addon.Install(exe,AppFiles.Plugin);
                    Expect(Addon.Inspect(exe,AppFiles.Plugin)==Check.Installed,"installed");
                    Refuses(()=>Addon.Install(exe,AppFiles.Plugin),"second install");
                    Addon.Remove(dir,AppFiles.Plugin);
                    Expect(File.ReadAllText(ini)==config && Addon.Hash(dxgi)==Addon.Full &&
                           !File.Exists(addon),"ReShade preserved");
                }
                Expect(AppFiles.RendererReady(),"renderer resources");
                prefs.Markers=true;
                prefs.Game=exe;
                prefs.Strength=15;
                var launcher=new Launcher(prefs,prefs.Game,true);
                Expect(((Button)launcher.View.FindName("Play")).IsEnabled==AppFiles.Complete(),"play requires the add-on");
                Expect(((Button)launcher.View.FindName("Demo")).IsEnabled,"preview without ReShade");
                Expect((string)((Button)launcher.View.FindName("Play")).Content=="Play in 3D","English play action");
                Render(launcher,Path.Combine(scratch,"en.png"));
                ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                Expect(prefs.Language=="fr" && (string)((Button)launcher.View.FindName("Play")).Content!="Play in 3D","language switch");
                Render(launcher,Path.Combine(scratch,"fr.png"));
                ((ComboBox)launcher.View.FindName("Target")).SelectedIndex=1;
                Expect(prefs.Format=="anaglyph" && prefs.Target=="window","window choice");
                if(args.Contains("--preview")) {
                    foreach (var lang in new[]{"fr","en"})
                        File.Copy(Path.Combine(scratch,lang+".png"),Path.Combine(AppFiles.Bin,"launcher-"+lang+".png"),true);
                }
                if(args.Contains("--integration")) {
                    TestSession(false);
                    TestSession(true);
                }
                if (args.Contains("--inventory")) {
                    string game=Games.Steam();
                    Console.WriteLine("Steam detected: {0}, capture: {1}", game!=null, Addon.Inspect(game,AppFiles.Plugin));
                    foreach(var o in Output.Read(false)) Console.WriteLine("{0}  {1}",o,String.Join(" ",o.Formats));
                    if(File.Exists(AppFiles.Settings)) {
                        var profile=Preferences.Load(AppFiles.Settings);
                        var actual=new Launcher(profile,game);
                        var output=(Output)((ComboBox)actual.View.FindName("Target")).SelectedItem;
                        var play=(Button)actual.View.FindName("Play");
                        Console.WriteLine("Saved profile {0}, {1}, launch ready={2}",profile.Language,profile.Format,play.IsEnabled);
                        if(output!=null && play.IsEnabled)
                            Console.WriteLine(output.Arguments(profile,false,Process.GetCurrentProcess().Id));
                        if(args.Contains("--preview")) Render(actual,Path.Combine(AppFiles.Bin,"launcher-local.png"));
                    }
                }
                Console.WriteLine("{0} launcher checks passed", count);
                return 0;
            } catch(Exception ex) {
                Console.Error.WriteLine(ex);
                return 1;
            } finally {
                app.Shutdown();
                Directory.Delete(scratch,true);
            }
        }
    }
}
