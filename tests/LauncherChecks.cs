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
        static void TestSession(bool withSource,bool cancel=false) {
            if(Process.GetProcessesByName("sj3d_engine").Length>0 ||
               Process.GetProcessesByName("sj3d_source").Length>0 ||
               Process.GetProcessesByName("Prey").Length>0 ||
               Process.GetProcessesByName("Cyberpunk2077").Length>0) throw new Exception("session busy");
            string cli=(withSource?"--autocalibrate --framegen ":"")+"--session sj3d_source.exe --signal anaglyph --warp --test-session --wait "+
                (withSource || cancel?"12":"1")+" --owner "+Process.GetCurrentProcess().Id;
            var loop=new DispatcherFrame();
            var timeout=new DispatcherTimer{Interval=TimeSpan.FromSeconds(28)};
            timeout.Tick+=(s,e)=>loop.Continue=false;
            int exit=-1;
            string stableExe=null;
            int signals=0;
            bool ready=false,connected=false,waiting=false,sampled=false,fallback=false;
            Session session=null;
            session=new Session(Dispatcher.CurrentDispatcher,cli,()=>{
                ready=true;
                if(cancel) session.Stop();
                // Allow WARP shader compilation before the 5 s / 60 originals
                // observation window. The producer must still be alive at verification.
                if(withSource) using(Process.Start(AppFiles.Hidden(AppFiles.Source,
                    "--warp --size 480x270 --fps 20 --hud --seconds 14"))) {}
            },phase=>{
                if(phase=="framegen-unavailable") fallback=true;
                if(phase=="connected") connected=true;
            },code=>{exit=code;loop.Continue=false;},p=>{
                if(p.Phase=="WAIT") waiting=connected && p.Pictures==0;
                if(p.Phase=="SCENES") sampled=waiting && p.Pictures>0 && p.Scenes>0;
            },exe=>{ ++signals; stableExe=exe; });
            timeout.Start();
            session.Start();
            Dispatcher.PushFrame(loop);
            timeout.Stop();
            Console.WriteLine("WARP session ready={0} connected={1} exit={2} stable={3} sourceMatch={4} {5}",
                ready,connected,exit,signals,Games.Same(stableExe,withSource?AppFiles.Source:null),session.Error);
            Expect(ready && connected==withSource && exit==(withSource || cancel?0:4),"session result");
            Expect(sampled==withSource && waiting==withSource,"live calibration events cross the engine pipe");
            Expect(fallback==withSource,"NVIDIA interpolation declines WARP without interrupting calibration");
            Expect(signals==(withSource?1:0) && Games.Same(stableExe,withSource?AppFiles.Source:null),
                   "stable depth identifies only the live source");
        }
        // Render the actual drop-down template off screen, without activating
        // a native window, changing modes or starting a game.
        static void RenderLibrary(ComboBox picker,string path) {
            picker.ApplyTemplate();
            var popup=(System.Windows.Controls.Primitives.Popup)picker.Template.FindName("PART_Popup",picker);
            var body=(FrameworkElement)popup.Child;
            body.Measure(new Size(420,440));
            body.Arrange(new Rect(0,0,420,body.DesiredSize.Height));
            body.UpdateLayout();
            Expect(body.DesiredSize.Height>80 && body.ActualHeight<=440,"visible library items");
            var bitmap=new RenderTargetBitmap(420,(int)Math.Ceiling(body.ActualHeight),96,96,PixelFormats.Pbgra32);
            bitmap.Render(body);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using(var file=File.Create(path)) encoder.Save(file);
        }
        static void Fake(string path) {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            using(var f=new BinaryWriter(File.Create(path))) {
                f.Write((ushort)0x5a4d);
                f.BaseStream.Position=60; f.Write(64);
                f.Write(0x4550); f.Write((ushort)0x8664);
            }
        }
        static void StartupChecks() {
            const string connected="2026-12-13 22:29:02  re9.exe connected, signal fp1080 on a screen of its own\n";
            const string sample=" | capture: sent 344, busy 0, settling 0, failed 0, flat 344, interface apart 0\n";
            const string stalled=connected+"2026-12-13 22:29:05  shown 30"+sample+
                "2026-12-13 22:29:07  shown 0"+sample+"2026-12-13 22:29:21  shown 0"+sample+
                "2026-12-13 22:29:23  the game has closed\n";
            Func<string,StartupHistory> read=text=>StartupHistory.Parse(new StringReader(text),"RE9.exe");
            Expect(!read(stalled).Repeated,"no warning after one short session");
            var repeated=read(stalled+stalled.Replace("re9.exe","xre9.exe")+stalled+
                stalled.Replace("re9.exe","other.exe").Replace("344","500"));
            Expect(repeated.Stops==2 && repeated.Repeated && repeated.Sent==344 && repeated.SilentSeconds==18 &&
                repeated.Recent.Count==3 && !repeated.Recent.Any(l=>l.Contains("500")),"stalled sessions per executable");
            Expect(read(stalled+stalled.Replace("flat 344","flat 300")).Stops==0,"a 3D scene clears the warning");
            Expect(!read(stalled+stalled+connected).Repeated,"new session clears the previous warning");
            Expect(read(stalled.Replace("22:29:05","22:29:00")).Stops==0,"clock went backwards");
            Expect(read(stalled.Replace("failed 0","failed 5")).Stops==0,"copy failure is a different issue");
            Expect(read(stalled.Replace("shown 0"+sample,"shown 1"+sample.Replace("344","355"))).Stops==0,
                   "menu that continues publishing");
            Expect(read(stalled.Replace("22:29:23","22:29:08")).Stops==0,"quick user exit");
            Expect(read(stalled.Replace("re9.exe connected","re9.exe connected with its profile")).Stops==1,
                   "recognise profiled connection");
            Expect(read(connected+"2026-12-13 22:29:05  AutoCalibrate C:\\private\\test.ini\n").Recent.Count==0,
                   "report keeps paths private");
        }
        static void Preparation(Game game,Game unknown,string scratch,bool preview) {
            var dir=Path.GetDirectoryName(game.Exe);
            string addon=Path.Combine(dir,Addon.Name), receipt=Path.Combine(dir,Addon.Receipt);
            string dxgi=Path.Combine(dir,"dxgi.dll"), ini=Path.Combine(dir,"ReShade.ini");
            var original=Directory.GetFiles(dir);
            Action clean=()=>Expect(Directory.GetFiles(dir).OrderBy(f=>f).SequenceEqual(original.OrderBy(f=>f)),"no residue");
            if(!File.Exists(AppFiles.ReShade)) {
                Expect(Addon.Inspect(game.Exe)==Check.BadSource,"no runtime available");
                return;
            }
            Expect(Addon.Hash(AppFiles.ReShade)==Addon.Full,"verified runtime");
            Expect(Addon.Inspect(game.Exe)==Check.MissingReShade,"ready to prepare");
            foreach(string name in new[]{"dxgi.dll","d3d11.dll","d3d12.dll","dxgi.ini",Addon.Name,Addon.Receipt,
                                        Addon.InactiveRuntime,Addon.InactiveCapture,
                                        "sylc_jeux3d.addon64","sylc_jeux3d_installed.json","other.addon64"}) {
                var file=Path.Combine(dir,name);
                File.WriteAllText(file,"foreign");
                Expect(Addon.Inspect(game.Exe)==Check.Conflict,"conflict with "+name);
                Refuses(()=>Addon.Install(game,Check.MissingReShade),"refuse conflict");
                Expect(File.ReadAllText(file)=="foreign","preserve "+name);
                File.Delete(file);
                clean();
            }
            Directory.CreateDirectory(dxgi);
            Expect(Addon.Inspect(game.Exe)==Check.Conflict,"folder collision");
            Directory.Delete(dxgi);
            string guard=Path.Combine(game.Root,"EasyAntiCheat");
            Directory.CreateDirectory(guard);
            Refuses(()=>Addon.Install(game,Check.MissingReShade),"protection appeared after detection");
            Directory.Delete(guard);
            clean();
            // A conflicting DLL appears after validation, just before the last rename.
            File.WriteAllText(dxgi,"concurrent install");
            Refuses(()=>Addon.CopyNew(game.Exe,true),"collision during deployment");
            Expect(File.ReadAllText(dxgi)=="concurrent install","do not overwrite concurrent install");
            File.Delete(dxgi);
            clean();

            // Exercise the same buttons as the user, with confirmations scoped to our synthetic library.
            string dialog="";
            bool accept=false;
            var library=LibrarySettings.Load(Path.Combine(scratch,"unused.json"),new Preferences{Language="fr"});
            var launcher=new Launcher(library,new System.Collections.Generic.List<Game>{game,unknown},false,
                msg=>{dialog=msg; return accept;});
            Func<string,Button> button=id=>(Button)launcher.View.FindName(id);
            Action<string> click=id=>button(id).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(button("Fix").Visibility==Visibility.Visible && button("Fix").Content.ToString()=="Préparer le jeu pour la 3D" &&
                   !button("Play").IsEnabled,"prepare action");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-prepare.png"));
            click("Fix");
            Expect(dialog.Contains("ReShade") && dialog.Contains(game.Exe),"informed consent");
            clean();
            accept=true;
            click("Fix");
            Expect(button("Play").IsEnabled && button("Remove").Visibility==Visibility.Visible,"UI ready after installation");
            Expect(Addon.Hash(dxgi)==Addon.Full && Addon.Hash(addon)==Addon.Hash(AppFiles.Plugin) &&
                   File.ReadAllText(ini).Contains("Bridge=main") && File.Exists(receipt),"complete setup");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-prepared.png"));
            string parkedRuntime=Path.Combine(dir,Addon.InactiveRuntime);
            string parkedCapture=Path.Combine(dir,Addon.InactiveCapture);
            string initialProof=Addon.Hash(receipt), initialIni=Addon.Hash(ini);
            Func<int,MenuItem> pause=index=>launcher.ManagementMenu().Items.OfType<MenuItem>()
                .Single(x=>x.Header.ToString()=="Diagnostic du démarrage").Items.OfType<MenuItem>().ElementAt(index);
            accept=false;
            pause(0).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(dialog.Contains("dxgi.dll") && Addon.Inspect(game.Exe)==Check.Installed,"pause declined");
            var beforePause=Addon.Owned(dir);
            using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                Refuses(()=>Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,beforePause),"busy pause");
            File.WriteAllText(parkedCapture,"foreign");
            Refuses(()=>Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,beforePause),"foreign parked name");
            Expect(Addon.Owned(dir)==null && File.ReadAllText(parkedCapture)=="foreign" && File.Exists(dxgi),
                   "collision prevents cleanup or pause");
            File.Delete(parkedCapture);
            accept=true;
            pause(0).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(Addon.Inspect(game.Exe)==Check.RuntimePaused && !File.Exists(dxgi) &&
                   Addon.Hash(parkedRuntime)==Addon.Full && File.Exists(addon),"pause only the runtime");
            Expect(!button("Play").IsEnabled && !button("Shortcut").IsEnabled &&
                   button("Fix").Content.ToString()=="Réactiver la 3D","no 3D start while paused");
            launcher=new Launcher(library,new System.Collections.Generic.List<Game>{game,unknown},false,
                msg=>{dialog=msg; return accept;});
            Expect(button("Fix").Visibility==Visibility.Visible && !button("Play").IsEnabled,"pause survives restart");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-runtime-paused.png"));
            var parked=Addon.Owned(dir);
            File.WriteAllText(dxgi,"replaced");
            Refuses(()=>Addon.ChangePause(game,Check.RuntimePaused,Check.Installed,parked),"no overwrite on resume");
            Expect(File.ReadAllText(dxgi)=="replaced" && Addon.Hash(parkedRuntime)==Addon.Full,"both copies kept");
            File.Delete(dxgi);
            click("Fix");
            Expect(Addon.Inspect(game.Exe)==Check.Installed && Addon.Hash(dxgi)==Addon.Full,"runtime restored");
            pause(1).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(Addon.Inspect(game.Exe)==Check.CapturePaused && Addon.Hash(dxgi)==Addon.Full &&
                   !File.Exists(addon) && Addon.Hash(parkedCapture)==Addon.Hash(AppFiles.Plugin),
                   "ReShade without capture");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-capture-paused.png"));
            accept=false;
            click("Fix");
            Expect(Addon.Inspect(game.Exe)==Check.CapturePaused,"resume declined");
            accept=true;
            click("Fix");
            Expect(Addon.Inspect(game.Exe)==Check.Installed && Addon.Hash(receipt)==initialProof &&
                   Addon.Hash(ini)==initialIni && !File.Exists(parkedCapture) && !File.Exists(parkedRuntime),
                   "both round trips preserve receipt and settings");
            Expect(Addon.Hash(AppFiles.ReShade69)==Addon.Full69,"verified ReShade 6.9.0");
            Func<CaptureMode,MenuItem> choice=mode=>launcher.ManagementMenu().Items.OfType<MenuItem>()
                .SelectMany(parent=>parent.Items.OfType<MenuItem>()).Single(item=>Object.Equals(item.Tag,mode));
            Action<CaptureMode> choose=mode=>choice(mode).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            string prior=Environment.GetEnvironmentVariable("SYPLAY_TEST_PRE_MODES");
            if(!String.IsNullOrEmpty(prior)) {
                Expect(Addon.Hash(prior)==Addon.BeforeModes,"verified pre-modes fixture");
                File.Copy(prior,addon,true);
                File.WriteAllText(receipt,File.ReadAllText(receipt).Replace(Addon.Hash(AppFiles.Plugin),Addon.BeforeModes));
                Expect(Addon.Inspect(game.Exe)==Check.Installed,"no upgrade required in Standard");
            }
            pause(0).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            var oldMode=Addon.Owned(dir);
            Expect(oldMode.Mode==CaptureMode.Standard && choice(CaptureMode.Standard).IsChecked,"paused Standard");
            accept=false;
            choose(CaptureMode.Compatibility);
            Expect(dialog.Contains("6.9.0") && dialog.Contains(game.Exe) && Addon.Hash(parkedRuntime)==Addon.Full,
                   "cancelled change leaves the paused runtime intact");
            using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                Refuses(()=>Addon.ChangeMode(game,Check.RuntimePaused,CaptureMode.Compatibility,oldMode),"busy switch");
            accept=true;
            choose(CaptureMode.Compatibility);
            var profile=library.Profiles[game.SteamId];
            Expect(Addon.Inspect(game.Exe)==Check.RuntimePaused && !File.Exists(dxgi) && Addon.Hash(parkedRuntime)==Addon.Full69 &&
                Addon.Hash(ini)==initialIni && Addon.Hash(addon)==Addon.Hash(AppFiles.Plugin) &&
                choice(CaptureMode.Compatibility).IsChecked && !profile.WorkingMode.HasValue,"switch while paused");
            Refuses(()=>Addon.ChangeMode(game,Check.RuntimePaused,CaptureMode.CaptureOnly,oldMode),"stale mode confirmation");
            Expect(!profile.RememberMode(game.Exe,CaptureMode.Compatibility),"no learning while paused");
            click("Fix");
            Expect(Addon.Hash(dxgi)==Addon.Full69 && Addon.Inspect(game.Exe)==Check.Installed,"explicit resume in 6.9.0");
            Expect(!profile.RememberMode(unknown.Exe,CaptureMode.Compatibility) &&
                   !profile.RememberMode(game.Exe,CaptureMode.Standard),"ignore other executables and stale sessions");
            choose(CaptureMode.CaptureOnly);
            Expect(Addon.Hash(dxgi)==Addon.Full69 && Addon.Hash(ini)==initialIni &&
                File.ReadAllText(receipt).StartsWith("SyPlay 3D v3 CaptureOnly\n",StringComparison.Ordinal) &&
                File.Exists(addon) && Addon.Owned(dir).Mode==CaptureMode.CaptureOnly,"effects off with sensor still active");
            Expect(profile.RememberMode(game.Exe,CaptureMode.CaptureOnly) &&
                   !profile.RememberMode(game.Exe,CaptureMode.CaptureOnly),"remember one matching success");
            var modesPath=Path.Combine(scratch,"modes.json");
            library.Save(modesPath);
            var restored=LibrarySettings.Load(modesPath,new Preferences());
            var verified=restored.Profiles[game.SteamId];
            Expect(verified.WorkingMode==CaptureMode.CaptureOnly && restored.For(unknown,verified).WorkingMode==null,
                   "last working mode survives restart and stays per Steam game");
            verified.Game=unknown.Exe;
            Expect(verified.WorkingMode==null,"alternate executable does not inherit proof");
            choose(CaptureMode.Standard);
            Expect(Addon.Hash(dxgi)==Addon.Full && Addon.Hash(receipt)==initialProof && Addon.Hash(ini)==initialIni &&
                choice(CaptureMode.CaptureOnly).Header.ToString().Contains("Mémorisé") && choice(CaptureMode.Standard).IsChecked,
                "return to Standard preserves last success until verified");
            click("Remove");
            clean();
            click("Fix");
            Expect(Addon.Owned(dir).Mode==CaptureMode.CaptureOnly && dialog.Contains("Capture seule"),
                   "reprepare defaults to the remembered mode");
            click("Remove");
            clean();
            choose(CaptureMode.Compatibility);
            Expect(Addon.Owned(dir).Mode==CaptureMode.Compatibility,"explicit choice on first install");
            choose(CaptureMode.Standard);
            foreach(var key in new[]{"SYPLAY_TEST_PREVIOUS","SYPLAY_TEST_PRE_NATIVE","SYPLAY_TEST_PRE_SURVEY",
                                     "SYPLAY_TEST_PRE_LATE","SYPLAY_TEST_PRE_ORDER"}) {
                string previous=Environment.GetEnvironmentVariable(key);
                if(String.IsNullOrEmpty(previous)) continue;
                string earlier=key=="SYPLAY_TEST_PREVIOUS"?Addon.BeforeMsaa:
                               key=="SYPLAY_TEST_PRE_NATIVE"?Addon.BeforeNativeHud:
                               key=="SYPLAY_TEST_PRE_SURVEY"?Addon.BeforeDepthSurvey:
                               key=="SYPLAY_TEST_PRE_LATE"?Addon.BeforeLatePass:Addon.BeforeDepthOrder;
                Expect(Addon.Hash(previous)==earlier,"authenticated earlier capture fixture");
                string newProof=File.ReadAllText(receipt), settings=Addon.Hash(ini);
                File.Copy(previous,addon,true);
                File.WriteAllText(receipt,newProof.Replace(Addon.Hash(AppFiles.Plugin),earlier));
                Expect(Addon.Inspect(game.Exe)==Check.Update,"recognized old capture");
                ((ComboBox)launcher.View.FindName("Games")).SelectedItem=unknown;
                ((ComboBox)launcher.View.FindName("Games")).SelectedItem=game;
                Expect(button("Fix").Content.ToString()=="Mettre à jour le capteur","upgrade action");
                if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-update.png"));
                accept=false;
                click("Fix");
                Expect(Addon.Hash(addon)==earlier && dialog.Contains("MSAA") && dialog.Contains("HUD"),"update declined");
                using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                    Refuses(()=>Addon.Install(game,Check.Update),"busy capture update");
                Expect(Addon.Inspect(game.Exe)==Check.Update,"old installation intact");
                accept=true;
                click("Fix");
                Expect(Addon.Inspect(game.Exe)==Check.Installed && File.ReadAllText(receipt)==newProof &&
                    Addon.Hash(ini)==settings && Addon.Hash(dxgi)==Addon.Full,"upgrade preserved runtime and settings");
            }
            Refuses(()=>Addon.Install(game,Check.MissingReShade),"second install");
            var ownership=Addon.Owned(dir);
            string proof=File.ReadAllText(receipt);
            File.WriteAllText(receipt,proof+"\n..\\other.txt");
            Expect(Addon.Owned(dir)==null && Addon.Inspect(game.Exe)==Check.Conflict,"reject malformed receipt");
            File.WriteAllText(receipt,proof);
            File.WriteAllText(addon,"changed");
            Refuses(()=>Addon.Remove(game,ownership),"modified add-on");
            Expect(File.Exists(dxgi) && File.Exists(ini) && File.ReadAllText(addon)=="changed","nothing removed on mismatch");
            File.Copy(AppFiles.Plugin,addon,true);
            File.WriteAllText(dxgi,"changed");
            Refuses(()=>Addon.Remove(game,ownership),"modified runtime");
            File.Copy(AppFiles.ReShade,dxgi,true);
            using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                Refuses(()=>Addon.Remove(game,ownership),"busy file");
            Expect(File.Exists(dxgi) && File.Exists(ini) && File.Exists(receipt),"busy removal preserves all files");
            accept=false;
            click("Remove");
            Expect(File.Exists(addon) && dialog.Contains("dxgi.dll"),"remove cancelled");
            accept=true;
            click("Remove");
            clean();
            Expect(!button("Play").IsEnabled && button("Fix").Visibility==Visibility.Visible,"UI reset after removal");

            foreach(string env in new[]{"SYPLAY_TEST_PRE_REPORT","SYPLAY_TEST_PRE_CROSS",
                                        "SYPLAY_TEST_PRE_ALIAS","SYPLAY_TEST_PRE_STAMP","SYPLAY_TEST_PRE_STAR",
                                        "SYPLAY_TEST_PRE_INDIRECT","SYPLAY_TEST_PRE_RENAME"}) {
                string preReport=Environment.GetEnvironmentVariable(env);
                if(String.IsNullOrEmpty(preReport)) continue;
                string expectedHash=env=="SYPLAY_TEST_PRE_REPORT"?Addon.BeforeQueueReport:
                    env=="SYPLAY_TEST_PRE_CROSS"?Addon.BeforeCrossQueue:
                    env=="SYPLAY_TEST_PRE_ALIAS"?Addon.BeforeQueueAlias:
                    env=="SYPLAY_TEST_PRE_STAMP"?Addon.BeforeQueueStamp:
                    env=="SYPLAY_TEST_PRE_STAR"?Addon.BeforeContinuity:
                    env=="SYPLAY_TEST_PRE_INDIRECT"?Addon.BeforeIndirect:Addon.BeforeRename;
                Expect(Addon.Hash(preReport)==expectedHash,"authenticated earlier modes fixture");
                foreach(CaptureMode mode in Enum.GetValues(typeof(CaptureMode))) {
                    Addon.Install(game,Check.MissingReShade,mode);
                    var expectedProof=File.ReadAllText(receipt);
                    var expectedRuntime=Addon.Hash(dxgi);
                    File.Copy(preReport,addon,true);
                    File.WriteAllText(receipt,expectedProof.Replace(Addon.Hash(AppFiles.Plugin),expectedHash));
                    var before=Addon.Owned(dir);
                    Expect(Addon.Inspect(game.Exe)==Check.Installed && before.CanPause &&
                        before.Mode==mode && before.DiagnosticUpdate,"existing game can play, pause or update");
                    ((ComboBox)launcher.View.FindName("Games")).SelectedItem=unknown;
                    ((ComboBox)launcher.View.FindName("Games")).SelectedItem=game;
                    Func<MenuItem> optional=()=>launcher.ManagementMenu().Items.OfType<MenuItem>()
                        .SingleOrDefault(item=>item.Header.ToString()=="Mettre à jour le capteur");
                    accept=false;
                    optional().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
                    Expect(dialog.Contains("DirectX 12") && Addon.Hash(addon)==expectedHash,
                        "declined diagnostic leaves sensor intact");
                    using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                        Refuses(()=>Addon.UpdateDiagnostics(game,before),"busy diagnostic update");
                    accept=true;
                    optional().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
                    Expect(optional()==null && Addon.Owned(dir).Mode==mode && Addon.Hash(dxgi)==expectedRuntime &&
                        Addon.Hash(ini)==initialIni && File.ReadAllText(receipt)==expectedProof &&
                        Addon.Hash(addon)==Addon.Hash(AppFiles.Plugin),"optional update preserves mode, runtime and ini");
                    Refuses(()=>Addon.UpdateDiagnostics(game,before),"stale diagnostic update");
                    click("Remove");
                    clean();
                }
            }
            Addon.Install(game,Check.MissingReShade);
            Addon.ChangePause(game,Check.Installed,Check.CapturePaused,Addon.Owned(dir));
            Addon.Remove(game,Addon.Owned(dir));
            clean();
            Addon.Install(game,Check.MissingReShade);
            Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,Addon.Owned(dir));
            File.WriteAllText(parkedRuntime,"changed");
            Expect(Addon.Inspect(game.Exe)==Check.Conflict && Addon.Owned(dir)==null,"reject modified paused runtime");
            File.Copy(AppFiles.ReShade,parkedRuntime,true);
            File.Delete(addon);
            Expect(Addon.Inspect(game.Exe)==Check.Conflict && Addon.Owned(dir)!=null,"recover interrupted removal");
            Refuses(()=>Addon.ChangePause(game,Check.RuntimePaused,Check.Installed,Addon.Owned(dir)),
                    "no resume after partial removal");
            Addon.Remove(game,Addon.Owned(dir));
            clean();
            Addon.Install(game,Check.MissingReShade);
            File.AppendAllText(ini,"\r\n[INPUT]\r\nKeyOverlay=36\r\n\r\n[STYLE]\r\nFontSize=14\r\n");
            string expanded=Addon.Hash(ini);
            var beforeRewrite=Addon.Owned(dir);
            Expect(beforeRewrite.Mode==CaptureMode.Standard && beforeRewrite.KeepConfig &&
                !beforeRewrite.Files.ContainsKey("ReShade.ini"),"auto-expanded ReShade settings are not owned");
            Addon.ChangeMode(game,Check.Installed,CaptureMode.CaptureOnly,beforeRewrite);
            Expect(Addon.Owned(dir).Mode==CaptureMode.CaptureOnly && Addon.Hash(ini)==expanded &&
                !profile.RememberMode(game.Exe,CaptureMode.CaptureOnly),"retain expanded settings and remembered mode");
            Addon.ChangePause(game,Check.Installed,Check.CapturePaused,Addon.Owned(dir));
            Addon.ChangeMode(game,Check.CapturePaused,CaptureMode.Compatibility,Addon.Owned(dir));
            Expect(Addon.Inspect(game.Exe)==Check.CapturePaused && !File.Exists(addon) && Addon.Hash(ini)==expanded,
                   "switch preserves suspended sensor and expanded ini");
            Addon.ChangePause(game,Check.CapturePaused,Check.Installed,Addon.Owned(dir));
            Expect(profile.RememberMode(game.Exe,CaptureMode.Compatibility),"working mode after ReShade expanded the ini");
            Addon.Remove(game,Addon.Owned(dir));
            Expect(Addon.Hash(ini)==expanded,"expanded settings retained after removal");
            Addon.Install(game,Check.MissingReShade,CaptureMode.CaptureOnly);
            Expect(Addon.Hash(ini)==expanded && Addon.Owned(dir).Mode==CaptureMode.CaptureOnly,
                   "reprepare with expanded ReShade settings");
            Addon.ChangeMode(game,Check.Installed,CaptureMode.Standard,Addon.Owned(dir));
            Addon.Remove(game,Addon.Owned(dir));
            Expect(Addon.Hash(ini)==expanded,"pre-existing expanded ini stays unowned");
            File.Delete(ini);
            clean();
            Addon.Install(game,Check.MissingReShade);
            File.AppendAllText(ini,"[User]\r\nKeep=1\r\n");
            Refuses(()=>Addon.ChangeMode(game,Check.Installed,CaptureMode.CaptureOnly,Addon.Owned(dir)),
                    "no change with customized config");
            Refuses(()=>Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,Addon.Owned(dir)),
                    "no pause with customized config");
            Addon.Remove(game,Addon.Owned(dir));
            Expect(!File.Exists(dxgi) && File.ReadAllText(ini).Contains("Keep=1"),"edited configuration retained");
            string originalIni=File.ReadAllText(ini);
            Refuses(()=>Addon.Install(game,Check.MissingReShade,CaptureMode.Compatibility),"preserve pre-existing ini");
            Addon.Install(game,Check.MissingReShade);
            Addon.Remove(game,Addon.Owned(dir));
            Expect(File.ReadAllText(ini)==originalIni,"preserve pre-existing configuration");
            File.Delete(ini);
            clean();

            Addon.Install(game,Check.MissingReShade);
            var otherMod=Path.Combine(dir,"AnotherMod.addon64");
            File.WriteAllText(otherMod,"mod");
            Refuses(()=>Addon.ChangeMode(game,Check.Installed,CaptureMode.Compatibility,Addon.Owned(dir)),
                    "no switch with shared runtime");
            Refuses(()=>Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,Addon.Owned(dir)),
                    "no pause with shared runtime");
            Addon.Remove(game,Addon.Owned(dir));
            Expect(File.Exists(dxgi) && File.Exists(ini) && !File.Exists(addon) && File.ReadAllText(otherMod)=="mod",
                   "keep runtime and configuration shared with later add-ons");
            File.Delete(otherMod);
            File.Delete(dxgi);
            File.Delete(ini);
            clean();

            File.Copy(AppFiles.ReShade,dxgi);
            string spare=Path.Combine(dir,"ReShade64.dll");
            File.WriteAllText(spare,"other version");
            Expect(Addon.Inspect(game.Exe)==Check.Conflict,"incompatible backup");
            File.Copy(AppFiles.ReShade,spare,true);
            Expect(Addon.Inspect(game.Exe)==Check.CanInstall,"matching local backup");
            File.Delete(spare);
            File.WriteAllText(ini,"[ADDON]\r\nDisabledAddons=SyPlay 3D\r\n");
            Expect(Addon.Inspect(game.Exe)==Check.Blocked,"disabled add-on");
            File.WriteAllText(ini,"[SJ3D]\r\nBridge=other\r\n");
            Expect(Addon.Inspect(game.Exe)==Check.Blocked,"other bridge");
            const string config="[ADDON]\r\nDisabledAddons=Generic Depth\r\n[SJ3D]\r\nBridge=main\r\n";
            File.WriteAllText(ini,config);
            Expect(Addon.Inspect(game.Exe)==Check.CanInstall,"existing ReShade");
            Refuses(()=>Addon.Install(game,Check.MissingReShade),"consent no longer applies");
            Addon.Install(game,Check.CanInstall);
            Expect(Addon.Inspect(game.Exe)==Check.Installed,"installed beside ReShade");
            Refuses(()=>Addon.ChangeMode(game,Check.Installed,CaptureMode.Compatibility,Addon.Owned(dir)),
                    "no switch of user runtime");
            Refuses(()=>Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,Addon.Owned(dir)),
                    "never park someone else's runtime");
            Addon.Remove(game,Addon.Owned(dir));
            Expect(File.ReadAllText(ini)==config && Addon.Hash(dxgi)==Addon.Full && !File.Exists(addon),"ReShade preserved");
            File.Copy(AppFiles.Plugin,addon);
            File.WriteAllText(receipt,"SyPlay 3D v1 "+Addon.Hash(addon));
            Addon.Remove(game,Addon.Owned(dir));
            Expect(File.Exists(dxgi) && File.Exists(ini) && !File.Exists(addon),"beta v1 ownership");
            var legacy=Path.Combine(dir,"sylc_jeux3d.addon64");
            var oldReceipt=Path.Combine(dir,"sylc_jeux3d_installed.json");
            File.Copy(AppFiles.Plugin,legacy);
            Expect(Addon.Inspect(game.Exe)==Check.Legacy && Addon.Owned(dir)==null,"no receipt, no removal");
            File.WriteAllText(oldReceipt,
                "{\"files\":[{\"name\":\"dxgi.dll\",\"hash\":\""+Addon.Full+"\"},"+
                "{\"name\":\"sylc_jeux3d.addon64\",\"hash\":\""+Addon.Hash(legacy)+"\"},"+
                "{\"name\":\"ReShade.ini\",\"hash\":\"\"}],\"before\":[]}");
            string oldRecord=File.ReadAllText(oldReceipt);
            Addon.Remove(game,Addon.Owned(dir));
            Expect(File.Exists(ini) && !File.Exists(dxgi) && !File.Exists(legacy),"old development receipt");
            File.Delete(ini);
            clean();
            Addon.Install(game,Check.MissingReShade);
            File.Move(addon,legacy);
            File.Delete(receipt);
            File.WriteAllText(oldReceipt,oldRecord);
            File.WriteAllText(ini,File.ReadAllText(ini).Replace("\r\n","\n").TrimEnd('\n')+"\r\n");
            var oldSettings=Addon.Hash(ini);
            var oldFiles=Addon.Owned(dir);
            Expect(Addon.Inspect(game.Exe)==Check.Legacy && oldFiles.Mode==CaptureMode.Standard,
                   "verified historical installation can keep Standard");
            Addon.ChangeMode(game,Check.Legacy,CaptureMode.Compatibility,oldFiles);
            Expect(!File.Exists(legacy) && !File.Exists(oldReceipt) && Addon.Hash(ini)==oldSettings &&
                Addon.Hash(dxgi)==Addon.Full69 && Addon.Owned(dir).Mode==CaptureMode.Compatibility,
                "migrate a verified historical installation on explicit switch only");
            Addon.Remove(game,Addon.Owned(dir));
            Expect(Addon.Hash(ini)==oldSettings,"keep historical configuration after migration");
            File.Delete(ini);
            clean();
            ((ComboBox)launcher.View.FindName("Games")).SelectedItem=unknown;
            click("Fix");
            Expect(dialog.Contains("anti-triche") && library.Profiles[unknown.SteamId].ReviewedExe==unknown.Exe &&
                Addon.Inspect(unknown.Exe)==Check.Installed,"one explicit confirmation for unverified games");
            click("Remove");
            Expect(Addon.Inspect(unknown.Exe)==Check.MissingReShade,"remove on second game");
        }
        static void Badges(string scratch,Game prey,Game cyberpunk) {
            string dir=Directory.CreateDirectory(Path.Combine(scratch,"AutoCalibrate")).FullName;
            string exe=Path.Combine(scratch,"Planet Crafter.exe");
            string ini=Path.Combine(dir,"Planet Crafter.ini");
            const string header="# SyPlay AutoCalibrate v1\n";
            const string learned=header+"# Frames 16, scenes 16\nconvergence = 0.1035839\nconvergence_follows = 1\n";
            var planet=new Game{Title="The Planet Crafter",SteamId="1284190",Root=scratch,Exe=exe,
                                Choices=new System.Collections.Generic.List<string>{exe}};
            var entries=new System.Collections.Generic.List<Game>{planet,prey,cyberpunk};
            var lib=new LibrarySettings{Language="fr"};
            Func<Launcher> open=()=>new Launcher(lib,entries,true,learnedFolder:dir);
            var launcher=open();
            var picker=(ComboBox)launcher.View.FindName("Games");
            Expect(planet.Detail=="À vérifier" && !planet.Official && !planet.Local,"no calibration yet");
            Expect(prey.Detail=="Officiel" && cyberpunk.Detail=="Officiel","approved Steam profiles");
            Expect(!ProfileCatalog.IsOfficial(planet.SteamId,prey.Exe,AppFiles.Profiles) &&
                   !ProfileCatalog.IsOfficial(prey.SteamId,cyberpunk.Exe,AppFiles.Profiles),"approval binds AppID and executable");
            string copy=Path.Combine(dir,"Prey.ini");
            File.Copy(Path.Combine(AppFiles.Profiles,"Prey.ini"),copy);
            Expect(ProfileCatalog.IsOfficial(prey.SteamId,prey.Exe,dir) && !ProfileCatalog.HasLocal(prey.Exe,dir),
                "supplied profile is not a calibration");
            File.AppendAllText(copy,"\n# changed");
            Expect(!ProfileCatalog.IsOfficial(prey.SteamId,prey.Exe,dir),"approval binds the reviewed bytes");
            foreach(var bad in new[]{"","sight_x=0.5\nsight_y=0.5",header,header+"sight_y=0.5",
                learned+"sight_x=NaN",learned+"unknown=1",learned+"sight_x=2",learned+"invalid",
                learned+"hud_linear=0.5",learned+"depth_flip_y=2"}) {
                File.WriteAllText(ini,bad);
                Expect(!ProfileCatalog.HasLocal(exe,dir),"reject invalid calibration");
            }
            File.Delete(ini);
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SCENES 15 15 15 16 60"));
            Expect(planet.Detail=="À vérifier","progress alone does not grant a profile");
            File.WriteAllText(ini,learned+"depth_flip_y=1\nhud_linear=0\n");
            Expect(ProfileCatalog.HasLocal(exe,dir),"learned layer decisions");
            File.WriteAllText(ini,learned);
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SAVED 16 16 16 16 60"));
            Expect(planet.Detail=="Local" && planet.Tint!=prey.Tint && planet.Tip.Contains("sur ce PC") &&
                planet.Tip==picker.ToolTip.ToString(),"badge immediately after save");
            var badge=(Button)launcher.View.FindName("LocalBadge");
            Func<MenuItem> action=()=>badge.ContextMenu.Items.OfType<MenuItem>().Single();
            Expect(badge.Visibility==Visibility.Visible && action().Header.ToString()=="Réentraîner","local action");
            var request=lib.Profiles[planet.SteamId];
            request.AutoCalibrate=false;
            launcher.Busy(true);
            action().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(!badge.IsEnabled && request.RetrainExe==null,"cannot retrain during play");
            launcher.Busy(false);
            action().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(request.RetrainExe==exe && request.AutoCalibrate && File.ReadAllText(ini)==learned &&
                ((CheckBox)launcher.View.FindName("AutoCalibrate")).IsChecked==true,"retrain scheduled without erasing");
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION INCONCLUSIVE 1 0 60 16 60"));
            Expect(request.RetrainExe==exe && File.ReadAllText(ini)==learned,"inconclusive retains previous profile");
            action().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(request.RetrainExe==null && planet.Local,"cancel retraining");
            action().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SAVED 16 16 16 16 60"));
            Expect(request.RetrainExe==null && planet.Local,"completed retraining clears request");
            File.WriteAllText(copy,header+"sight_x=0.5\nsight_y=0.575\n");
            launcher=open();
            picker=(ComboBox)launcher.View.FindName("Games");
            Expect(planet.Detail=="Local" && !((Button)launcher.View.FindName("Play")).IsEnabled,
                "local badge survives restart without bypassing compatibility review");
            Expect(prey.Detail=="Officiel" && prey.Local && prey.Tip.Contains("désactivés"),"official priority");
            lib.Profiles[planet.SteamId].ReviewedExe=exe;
            ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(prey.Detail=="Official" && planet.Detail=="Local" && planet.Tip.Contains("on this PC") &&
                   !planet.Official,"reviewed executable stays local in English");
            picker.SelectedItem=prey;
            Expect(((Button)launcher.View.FindName("LocalBadge")).Visibility==Visibility.Collapsed &&
                launcher.ManagementMenu().Items.OfType<MenuItem>().Any(item=>item.Header.ToString()=="Retrain"),
                "official badge retained with local action in manage");
            var auto=(CheckBox)launcher.View.FindName("AutoCalibrate");
            auto.IsChecked=true;
            auto.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
            Expect(prey.Detail=="Official" && prey.Tip.Contains("enabled") && picker.ToolTip.ToString()==prey.Tip,
                   "tooltip follows local override on an official game");
            picker.SelectedItem=planet;
            File.Delete(ini);
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION ERROR 0 0 0 16 60"));
            Expect(planet.Detail=="Unverified","missing file clears badge despite confirmation");
            File.WriteAllText(ini,learned);
            planet.Restricted=true;
            open();
            Expect(planet.Detail=="Listed only","restriction takes precedence");
            planet.Restricted=false;
            var collision=Path.Combine(scratch,"second","Planet Crafter.exe");
            entries.Add(new Game{Title="Second",SteamId="45",Root=scratch,Exe=collision,
                Choices=new System.Collections.Generic.List<string>{collision}});
            open();
            Expect(planet.Detail=="Unverified" && entries.Last().Detail=="Unverified","ambiguous executable");
        }
        static void Inventory(bool preview) {
            var clock=Stopwatch.StartNew();
            var legacy=Preferences.Load(AppFiles.Settings);
            var lib=LibrarySettings.Load(Environment.GetEnvironmentVariable("SYPLAY_TEST_LIBRARY")??AppFiles.Library,legacy);
            var launcher=new Launcher(lib);
            var list=(ComboBox)launcher.View.FindName("Games");
            var play=(Button)launcher.View.FindName("Play");
            var frame=new DispatcherFrame();
            var timer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(20)};
            timer.Tick+=(s,e)=>{ if(!launcher.Scanning || clock.Elapsed.TotalSeconds>60) frame.Continue=false; };
            launcher.View.Dispatcher.BeginInvoke(new Action(()=>{
                launcher.Scan(null);
                timer.Start();
            }));
            Dispatcher.PushFrame(frame);
            timer.Stop();
            Expect(!launcher.Scanning && ((ComboBox)launcher.View.FindName("Target")).Items.Count>0,"asynchronous inventory");
            var games=list.Items.Cast<Game>().ToList();
            Console.WriteLine("{0} installations in {1} ms",games.Count,clock.ElapsedMilliseconds);
            foreach(var game in games) Console.WriteLine("{0} | {1} | {2} | {3} | {4} | {5}",game.Title,
                game.SteamId,Path.GetFileName(game.Exe),game.Eligible?"x64":game.Restricted?"restricted":"other",
                game.Eligible?Addon.Inspect(game.Exe).ToString():"",game.Detail);
            Console.WriteLine("Selection {0}, play enabled={1}", list.SelectedItem,play.IsEnabled);
            Console.WriteLine("Action {0}, status {1}",play.Content,((TextBlock)launcher.View.FindName("State")).Text);
            if(preview && games.Count!=0) {
                RenderLibrary(list,Path.Combine(AppFiles.Bin,"launcher-steam.png"));
                var lang=(Button)launcher.View.FindName("Lang");
                lang.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                RenderLibrary(list,Path.Combine(AppFiles.Bin,"launcher-steam-"+lib.Language+".png"));
                lang.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            }
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-local.png"));
            foreach(var game in games.Where(g=>g.Eligible)) {
                list.SelectedItem=game;
                var state=Addon.Inspect(game.Exe);
                if(state!=Check.Installed && state!=Check.Update && state!=Check.Legacy && state!=Check.RuntimePaused) continue;
                var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                if(owned!=null && owned.DiagnosticUpdate) {
                    Expect(launcher.ManagementMenu().Items.OfType<MenuItem>().Any(item=>
                        item.Header.ToString()==(lib.Language=="fr"?"Mettre à jour le capteur":"Update capture add-on")),
                        "compatible capture can opt into diagnostics");
                    Console.WriteLine("{0} offers optional diagnostics",game.Title);
                }
                if(owned==null || !owned.Mode.HasValue) continue;
                var modes=launcher.ManagementMenu().Items.OfType<MenuItem>().SelectMany(m=>m.Items.OfType<MenuItem>())
                    .Where(m=>m.Tag is CaptureMode).ToList();
                Expect(modes.Count==3 && modes.Single(m=>m.IsChecked).Tag.Equals(owned.Mode.Value),
                       "real library selected mode and three menu choices");
                Console.WriteLine("{0} {1} with {2}, options {3}",game.Title,state,owned.Mode,modes.Count);
                if(state==Check.RuntimePaused) {
                    Expect(!play.IsEnabled,"no start while paused in the real library");
                    if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-paused-steam.png"));
                }
            }
            foreach(var game in games.Where(g=>g.Local && !g.Official)) {
                list.SelectedItem=game;
                Expect(game.Detail=="Local" && list.ToolTip.ToString()==game.Tip,"local Steam profile");
                if(preview && game.SteamId=="1284190") Render(launcher,Path.Combine(AppFiles.Bin,"launcher-planet.png"));
            }
            foreach(var game in games.Where(g=>g.Official)) {
                list.SelectedItem=game;
                Expect(((CheckBox)launcher.View.FindName("Markers")).Visibility==
                    (game.Cyberpunk?Visibility.Visible:Visibility.Collapsed),"selected game controls");
                Console.WriteLine("{0} ready={1}",game.Title,play.IsEnabled);
                if(preview && game.Title=="Prey") Render(launcher,Path.Combine(AppFiles.Bin,"launcher-prey.png"));
            }
            foreach(var game in games.Where(g=>g.Eligible && Addon.Inspect(g.Exe)==Check.Update)) {
                list.SelectedItem=game;
                Expect(!play.IsEnabled && ((Button)launcher.View.FindName("Fix")).Visibility==Visibility.Visible,
                       "existing Steam installation offers upgrade");
                if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-local-update.png"));
            }
            var unverified=games.Where(g=>{
                Preferences saved;
                return g.Eligible && !g.Official && (!lib.Profiles.TryGetValue(g.SteamId,out saved) ||
                    saved==null || !Games.Same(saved.ReviewedExe,g.Exe));
            });
            foreach(var game in unverified) {
                list.SelectedItem=game;
                var state=Addon.Inspect(game.Exe);
                bool blocked=state==Check.Conflict || state==Check.Blocked || state==Check.BadSource;
                Expect(!play.IsEnabled && ((Button)launcher.View.FindName("Fix")).Visibility==
                    (blocked?Visibility.Collapsed:Visibility.Visible),"review or conflict before playing");
                if(preview && state==Check.MissingReShade) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-review.png"));
            }
        }
        [STAThread]
        public static int Main(string[] args) {
            RenderOptions.ProcessRenderMode=System.Windows.Interop.RenderMode.SoftwareOnly;
            var app=new Application();
            string scratch=Path.Combine(AppFiles.Bin,"test-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(scratch);
            try {
                string path=Path.Combine(scratch,"settings.json");
                var prefs=new Preferences{Game=@"D:\jeux été\bin\x64\Cyberpunk2077.exe",Language="fr"};
                prefs.Save(path);
                prefs.Strength=18;
                prefs.AutoCalibrate=true;
                prefs.Save(path);
                var read=Preferences.Load(path);
                Expect(read.Strength==18 && read.Game==prefs.Game,"atomic JSON round trip");
                Expect(read.AutoCalibrate && !new Preferences().AutoCalibrate,"calibration opt-in saved");
                File.WriteAllText(path,"{bad");
                Expect(Preferences.Load(path).Strength==15,"corrupt file fallback");
                var screens=Output.Parse("1 119 1 2560 1440 360 1 1 1 1\n2 123 0 1920 1080 24 1 1 1 1",true);
                Expect(screens.Count==2 && screens.First().Id=="123","primary excluded");
                Expect(screens[0].Formats.Count==6 && screens[1].Formats.Single()=="anaglyph","formats");
                var fast=Output.Parse("2 123 0 1920 1080 24 1 1 1 1 0 1 1",true)[0];
                Expect(fast.Formats.SequenceEqual(new[]{"fp1080:24","fp720:60","sbs1080:24",
                    "tab1080:24","sbs1080:60","tab1080:60"}),"driver reports both fast timings");
                Expect(fast.Selection("")==0 && fast.Selection("fp720:50")==-1 &&
                       fast.Selection("fp720:60")==1,"60 Hz only by explicit selection");
                Expect(Output.Parse("2 123 0 1920 1080 24 0 0 0 0 0 1 1",true)[0].Selection("")==-1,
                       "no implicit 60 Hz even on 60-only display");
                var limited=Output.Parse("2 123 0 1920 1080 24 1 1 1 1 0 0 1",true)[0];
                Expect(limited.Formats.Contains("fp720:50") && !limited.Formats.Contains("fp720:60")
                       && limited.Formats.Contains("sbs1080:60"),"packed and desktop timings independent");
                Expect(Output.Parse("1 119 1 3840 2160 165 1 1 1 1 1 1 1",true)[0].Formats.Single()=="leiasr",
                       "new inventory keeps Leia timings");
                prefs.Target="123"; prefs.Format="fp720:60";
                Expect(fast.Arguments(prefs,true,987).Contains("--signal fp720 --monitor 123 --hz 60"),
                       "60 Hz sent to engine");
                Refuses(()=>limited.Arguments(prefs,true,987),"no automatic creation of a packed timing");
                Expect(Output.Parse("2 123 0 1 1 24 1 1 1 1\n3 123 0 1 1 24 1 1 1 1",true).Count==1,"ambiguous display");
                Expect(Output.Parse("",false).Single().Id=="window","no projector");
                var panels=Output.Parse("1 119 1 3840 2160 165 1 1 1 1 1\n2 123 0 1920 1080 24 1 1 1 1 0",true);
                Expect(panels.Count==3 && panels[0].Formats.Single()=="leiasr" &&
                       panels[1].Formats.Count==6,"only SR allowed on primary");
                Expect(Output.Parse("2 123 0 3840 2160 165 0 0 1 1 1",false).First().Formats.Single()=="leiasr",
                       "no timing change on secondary SR panel");
                Expect(Output.Parse("1 119 1 3840 2160 165 1 1 1 1 0",true).Single().Id=="window",
                       "primary without SR still excluded");
                prefs.Target="119"; prefs.Format="leiasr";
                string demo=panels[0].Arguments(prefs,true,987);
                Expect(demo.Contains("--session sj3d_source.exe") && demo.Contains("--signal leiasr --monitor 119")
                       && !demo.Contains("--hz") && !demo.Contains("create-mode"),"SR demo follows desktop");
                Refuses(()=>panels[1].Arguments(prefs,false,987),"no fallback from SR");
                prefs.Format="fp1080:24";
                Refuses(()=>panels[0].Arguments(prefs,false,987),"no projector mode for SR");
                prefs.Target="123"; prefs.Format="fp1080:24"; prefs.Markers=false;
                string cli=screens.First().Arguments(prefs,false,12345);
                Expect(!cli.Contains("--framegen"),"frame generation off by default");
                prefs.FrameGeneration=true;
                Expect(screens.First().Arguments(prefs,false,12345).Contains("--framegen") &&
                    !screens.First().Arguments(prefs,true,12345).Contains("--framegen"),"interpolate games only");
                prefs.FrameGeneration=false;
                Expect(cli.Contains("--autocalibrate") && cli.Contains("--fr") && !demo.Contains("--autocalibrate"),"calibration only in game");
                prefs.RetrainExe=prefs.Game;
                Expect(screens.First().Arguments(prefs,false,12345,true).Contains("--autocalibrate --retrain") &&
                    !screens.First().Arguments(prefs,true,12345,true).Contains("--retrain") &&
                    !screens.First().Arguments(prefs,false,12345,false).Contains("--retrain"),"retrain only eligible session");
                prefs.RetrainExe="Other.exe";
                Expect(!screens.First().Arguments(prefs,false,12345,true).Contains("--retrain"),"retraining follows the executable");
                prefs.RetrainExe=null;
                Expect(cli.Contains("--session Cyberpunk2077.exe") && cli.Contains("--monitor 123 --hz 24") &&
                       cli.Contains("--no-markers") && cli.Contains("--relief 0.018") && !cli.Contains("create-mode"),"session args");
                prefs.Format="fp1080:60";
                Refuses(()=>screens[0].Arguments(prefs,false,987),"refuse unsafe rate");
                prefs.Format="fp1080:24";
                Refuses(()=>screens[1].Arguments(prefs,false,987),"no fallback");
                var steam=Path.Combine(scratch,"steamapps");
                var dir=Path.Combine(steam,@"common\Cyberpunk 2077\bin\x64");
                Directory.CreateDirectory(dir);
                string exe=Path.Combine(dir,"Cyberpunk2077.exe");
                Fake(exe);
                File.WriteAllText(Path.Combine(steam,"appmanifest_1091500.acf"),"\"installdir\" \"Cyberpunk 2077\"");
                var other=Path.Combine(scratch,"other","steamapps");
                var prey=Path.Combine(other,@"common\Prey\Binaries\Danielle\x64\Release\Prey.exe");
                Fake(prey);
                Fake(Path.Combine(Path.GetDirectoryName(prey),"Restarter.exe"));
                File.WriteAllText(Path.Combine(other,"appmanifest_480490.acf"),"\"name\" \"Prey\"\n\"installdir\" \"Prey\"");
                File.WriteAllText(Path.Combine(steam,"libraryfolders.vdf"),"\"path\" \""+Path.GetDirectoryName(other).Replace("\\","\\\\")+"\"");
                var catalog=new Games();
                catalog.SteamIn(scratch);
                Expect(catalog.List().Count==2 && catalog.List().First().Exe==exe,"Steam and secondary library");
                var item=catalog.List().Last();
                Expect(item.Exe==prey && Session.GameStart(item).FileName=="steam://rungameid/480490","Prey Steam URI");
                var games=Path.Combine(scratch,"Jeux été");
                string apps=Path.Combine(games,"steamapps"),common=Path.Combine(apps,"common");
                string sub=Path.Combine(common,"New game");
                Fake(Path.Combine(sub,"Game.exe"));
                string main=Path.Combine(sub,@"Game\Binaries\Win64\New Game-Win64-Shipping.exe");
                Fake(main);
                Fake(Path.Combine(sub,@"Engine\CrashReportClient.exe"));
                Fake(Path.Combine(common,@"Test\Tools\unins001.exe"));
                Fake(Path.Combine(common,@"Test\bin\x64\Test.exe"));
                Fake(Path.Combine(common,@"Managed\Managed.exe"));
                Directory.CreateDirectory(Path.Combine(common,@"Managed\EasyAntiCheat"));
                Fake(Path.Combine(common,@"Ignored\Ignored.exe"));
                Fake(Path.Combine(games,@"Loose\Other.exe"));
                foreach(var pair in new[]{"11|New game","12|Test","13|Managed","228980|Ignored","14|..\\..\\Loose"}) {
                    var fields=pair.Split('|');
                    File.WriteAllText(Path.Combine(apps,"appmanifest_"+fields[0]+".acf"),
                        "\"StateFlags\" \"4\"\n\"installdir\" \""+fields[1]+"\"");
                }
                File.WriteAllText(Path.Combine(apps,"appmanifest_91.acf"),"unreadable");
                File.WriteAllText(Path.Combine(apps,"appmanifest_92.acf"),"\"StateFlags\" \"2\"\n\"installdir\" \"Ignored\"");
                File.WriteAllText(Path.Combine(apps,"appmanifest_93.acf"),"\"appid\" \"94\"\n\"installdir\" \"Ignored\"");
                catalog.AddFolder(games);
                catalog.AddFolder(apps);
                catalog.AddFolder(common);
                catalog.AddFolder(sub);
                catalog.AddFolder(Path.Combine(games,"Loose"));
                Expect(Games.LibraryAt(Path.GetDirectoryName(main))==games && Games.LibraryAt(Path.Combine(games,"Loose"))==null,"only Steam roots");
                Expect(catalog.List().Count==5 && catalog.List().Count(g=>g.Exe==main)==1,"manual library deduplication");
                var extra=catalog.List().Single(g=>g.SteamId=="11");
                Expect(extra.Exe==main && extra.Choices.Count==2 && Session.GameStart(extra).FileName=="steam://rungameid/11","Steam bootstrap and renderer");
                Refuses(()=>Session.GameStart(catalog.List().Single(g=>g.Title=="Managed")),"restricted entry cannot start");
                var gamePrefs=new Preferences{Game=main,Target="123",Format="fp1080:24"};
                Expect(screens[0].Arguments(gamePrefs,false,55).Contains("--session \"New Game-Win64-Shipping.exe\""),"quoted session");

                StartupChecks();
                Badges(scratch,item,catalog.List().First());
                Preparation(catalog.List().First(),extra,scratch,args.Contains("--preview"));
                Expect(AppFiles.Complete(),"resources");
                var local=Path.Combine(scratch,"LocalAppData");
                var canonical=Path.Combine(local,"SyPlay3D");
                var legacyData=Path.Combine(local,"SyPlay 3D");
                Expect(AppFiles.DataFolder(local)==canonical,"new data directory");
                Directory.CreateDirectory(legacyData);
                Expect(AppFiles.DataFolder(local)==legacyData,"preserve pre-0.2 settings");
                Directory.CreateDirectory(canonical);
                Expect(AppFiles.DataFolder(local)==canonical,"prefer current settings when both exist");
                Expect(File.Exists(Path.Combine(AppFiles.Root,"shaders","embedded_hud.hlsl")),
                       "embedded HUD detector shipped with renderer");
                if(AppFiles.Packaged) {
                    Expect(File.Exists(Path.Combine(AppFiles.Bin,"SyPlayLeiaSR.dll")),
                           "single package includes the LeiaSR adapter");
                    Expect(File.Exists(Path.Combine(AppFiles.Home,"LeiaSR-License.txt")),
                           "single package includes LeiaSR notices");
                }
                prefs.Markers=true;
                prefs.Game=exe;
                prefs.Strength=15;
                var lib=LibrarySettings.Load(Path.Combine(scratch,"library.json"),prefs);
                lib.Folders.Add(games);
                var launcher=new Launcher(lib,catalog.List(),true);
                Expect(launcher.View.Title=="SyPlay3D" && Launcher.Version=="0.2.0" &&
                       ((TextBlock)launcher.View.FindName("ReleaseVersion")).Text==Launcher.Version,"product and version");
                var picker=(ComboBox)launcher.View.FindName("Games");
                var filter=(TextBox)picker.Template.FindName("Filter",picker);
                Expect(picker.Items.Count==5 && ((Game)picker.SelectedItem).Cyberpunk,"game picker");
                filter.Text="pre";
                Expect(picker.Items.Count==1 && picker.Items[0]==item,"library search");
                picker.SelectedIndex=0;
                filter.Clear();
                Expect(lib.Selected==item.SteamId && ((CheckBox)launcher.View.FindName("Markers")).Visibility==Visibility.Collapsed,
                       "Prey controls");
                ((Slider)launcher.View.FindName("Strength")).Value=23;
                var interpolation=launcher.ManagementMenu().Items.OfType<MenuItem>().Single(m=>m.IsCheckable);
                Expect(!interpolation.IsChecked && interpolation.Header.ToString().Contains("Interpolation"),"optional interpolation");
                interpolation.IsChecked=true;
                interpolation.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
                picker.SelectedItem=extra;
                Expect(!((Button)launcher.View.FindName("Play")).IsEnabled && lib.Profiles[extra.SteamId].AutoCalibrate,"experimental review");
                picker.SelectedItem=catalog.List().First();
                Expect(prefs.Strength==15 && ((Slider)launcher.View.FindName("Strength")).Value==15,"separate game settings");
                lib.Save(path);
                var restored=LibrarySettings.Load(path,new Preferences());
                Expect(!restored.Profiles["1091500"].FrameGeneration && restored.Profiles[item.SteamId].FrameGeneration,
                    "interpolation opt-in persists separately per game");
                Expect(restored.Selected=="1091500" && restored.Profiles[item.SteamId].Strength==23 && restored.Folders.Single()==games,"library persistence");
                Expect(((Button)launcher.View.FindName("Play")).IsEnabled,"preview");
                Render(launcher,Path.Combine(scratch,"fr.png"));
                ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                Expect(prefs.Language=="en" && ((Button)launcher.View.FindName("Play")).Content.ToString()=="Play in 3D","language");
                filter=(TextBox)picker.Template.FindName("Filter",picker);
                filter.Text="480490";
                Expect(picker.Items.Count==1 && picker.Items[0]==item,"Steam AppID search after template reload");
                filter.Text="no such title";
                Expect(picker.Items.Count==0 && lib.Selected=="1091500","empty search preserves game");
                filter.Clear();
                picker.SelectedItem=catalog.List().First();
                Render(launcher,Path.Combine(scratch,"en.png"));
                ((ComboBox)launcher.View.FindName("Target")).SelectedIndex=1;
                Expect(prefs.Format=="anaglyph" && prefs.Target=="window","window choice");
                var target=(ComboBox)launcher.View.FindName("Target");
                target.ItemsSource=panels;
                target.SelectedIndex=0;
                Expect(prefs.Target=="119" && prefs.Format=="leiasr" &&
                       ((ComboBox)launcher.View.FindName("Mode")).Text.Contains("LeiaSR") &&
                       ((TextBlock)launcher.View.FindName("Hint")).Text.Contains("Ctrl+Alt+End"),"SR mode in launcher");
                Render(launcher,Path.Combine(scratch,"leiasr.png"));
                Expect(CalibrationUpdate.Parse("SYPLAY CALIBRATION SCENES 11 8 9 16 60")==null &&
                    CalibrationUpdate.Parse("SYPLAY CALIBRATION X 0 0 0 16 60")==null,"reject inconsistent progress");
                ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                target.SelectedIndex=1;
                Expect(prefs.Target=="window" && prefs.Format=="anaglyph","progress preview window");
                var bar=(ProgressBar)launcher.View.FindName("CalibrationBar");
                var state=(TextBlock)launcher.View.FindName("State");
                launcher.Busy(true);
                launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SCENES 9 7 12 16 60"));
                Expect(bar.Value==9 && bar.Maximum==16 && bar.Visibility==Visibility.Visible &&
                    state.Text.Contains("9/16") && state.Text.Contains("12/60"),"visible scene progress");
                if(args.Contains("--preview")) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-progress.png"));
                launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION HUD 18 11 24 16 60"));
                Expect(state.Text.Contains("HUD") && bar.Value==11,"HUD progress");
                launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION NO_DEPTH 3 0 4 16 60"));
                Expect(state.Text.Contains("Profondeur absente") && bar.Value==3,"depth stalled");
                launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SAVED 16 16 20 16 60"));
                Expect(state.Text.Contains("appliqué") && bar.Visibility==Visibility.Collapsed,"completion");
                launcher.Busy(false);
                if(args.Contains("--preview")) {
                    foreach (var lang in new[]{"fr","en","leiasr"})
                        File.Copy(Path.Combine(scratch,lang+".png"),Path.Combine(AppFiles.Bin,"launcher-"+lang+".png"),true);
                }
                if(args.Contains("--integration")) {
                    Expect(Output.Read(true).Last().Id=="window","display inventory");
                    // This path exits after listing screens, before any presentation or mode change.
                    foreach(string name in new[]{"Prey.exe","Planet Crafter.exe","other.EXE","..\\game.exe","bad.dll"}) {
                        var argsForCheck="--signal leiasr --screens --session \""+name+"\"";
                        using(var probe=Process.Start(AppFiles.Hidden(AppFiles.Engine,argsForCheck))) {
                            bool invalid=name.Contains("\\") || name.EndsWith(".dll");
                            Expect(probe.WaitForExit(5000) && probe.ExitCode==(invalid?2:0),"session name "+name);
                        }
                    }
                    foreach (string flag in new[]{"--hz 50","--create-mode","--warp"}) {
                        using(var probe=Process.Start(AppFiles.Hidden(AppFiles.Engine,"--signal leiasr "+flag))) {
                            Expect(probe.WaitForExit(5000) && probe.ExitCode==2,"SR rejects "+flag);
                        }
                    }
                    TestSession(false);
                    TestSession(false,true);
                    TestSession(true);
                }
                if(args.Contains("--inventory")) Inventory(args.Contains("--preview"));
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
