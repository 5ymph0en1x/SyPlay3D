using System;
using System.IO;
using System.Linq;
using System.Diagnostics;
using System.Windows.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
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
        static System.Collections.Generic.IEnumerable<CheckBox> CheckBoxes(DependencyObject node) {
            if(node is CheckBox) yield return (CheckBox)node;
            foreach(var child in LogicalTreeHelper.GetChildren(node).OfType<DependencyObject>())
                foreach(var box in CheckBoxes(child)) yield return box;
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
            Expect(RowButton((ComboBox)launcher.View.FindName("Games"))==null,"no hide button on the closed picker");
            bool card=((StackPanel)launcher.View.FindName("CardPane")).Visibility==Visibility.Visible;
            Expect(root.ActualHeight>=(card?160:350) && root.ActualHeight<(card?350:740),"launcher height");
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
        // Test the packaged engine and shaders from a hidden session. Read
        // the final stereo image, including the HUD from the synthetic source.
        static void TestStereoOutput(string scratch,string mode,int width,int height) {
            if(Process.GetProcessesByName("sj3d_engine").Length>0 ||
               Process.GetProcessesByName("sj3d_source").Length>0) throw new Exception("session busy");
            string path=Path.Combine(scratch,mode.Replace(':','-')+"-pair.png");
            var prefs=new Preferences{Target="window",Format=mode};
            string arguments=Output.Parse("",false).Single().Arguments(prefs,true,Process.GetCurrentProcess().Id)+
                " --warp --test-session --frames 3 --dump \""+path+"\"";
            var loop=new DispatcherFrame();
            var timeout=new DispatcherTimer{Interval=TimeSpan.FromSeconds(25)};
            timeout.Tick+=(s,e)=>loop.Continue=false;
            bool connected=false,katanga=false;
            int exit=-1;
            Process source=null;
            var session=new Session(Dispatcher.CurrentDispatcher,arguments,()=>{
                source=Process.Start(AppFiles.Hidden(AppFiles.Source,"--warp --size 480x270 --fps 15 --hud --seconds 5"));
            },phase=>{
                if(phase=="connected") connected=true;
                if(phase=="katanga") katanga=true;
            },code=>{exit=code;loop.Continue=false;});
            timeout.Start();
            session.Start();
            Dispatcher.PushFrame(loop);
            timeout.Stop();
            if(exit<0) session.Stop();
            using(source) {
                Expect(source!=null && source.WaitForExit(10000) && source.ExitCode==0,"source for "+mode);
            }
            Expect(connected && exit==0 && katanga==(mode=="katanga"),mode+" session "+exit+" "+session.Error);
            using(var file=File.OpenRead(path)) {
                var frame=BitmapFrame.Create(file,BitmapCreateOptions.None,BitmapCacheOption.OnLoad);
                Expect(width==0 ? frame.PixelWidth>0 && frame.PixelHeight>0 :
                    frame.PixelWidth==width && frame.PixelHeight==height,mode+" stereo image size");
                var bitmap=new FormatConvertedBitmap(frame,PixelFormats.Bgra32,null,0);
                int stride=4*bitmap.PixelWidth;
                byte[] row=new byte[stride];
                bitmap.CopyPixels(new Int32Rect(0,bitmap.PixelHeight/2,bitmap.PixelWidth,1),row,stride,0);
                int half=stride/2;
                Expect(row.Take(half).Where((b,i)=>i%4!=3).Any(b=>b!=0) &&
                       row.Skip(half).Where((b,i)=>i%4!=3).Any(b=>b!=0) &&
                       !row.Take(half).SequenceEqual(row.Skip(half)),mode+" two distinct eyes");
            }
        }

        // Render the actual drop-down template off screen, without activating
        // a native window, changing modes or starting a game.
        static FrameworkElement LayoutLibrary(ComboBox picker) {
            picker.ApplyTemplate();
            var popup=(System.Windows.Controls.Primitives.Popup)picker.Template.FindName("PART_Popup",picker);
            var body=(FrameworkElement)popup.Child;
            body.Measure(new Size(420,440));
            body.Arrange(new Rect(0,0,420,body.DesiredSize.Height));
            body.UpdateLayout();
            return body;
        }
        static Button RowButton(DependencyObject node) {
            var button=node as Button;
            if(button!=null && button.Name=="HideGame") return button;
            for(int i=0;i<VisualTreeHelper.GetChildrenCount(node);++i) {
                var child=RowButton(VisualTreeHelper.GetChild(node,i));
                if(child!=null) return child;
            }
            return null;
        }
        static Button HideButton(ComboBox picker,Game item) {
            LayoutLibrary(picker);
            var row=picker.ItemContainerGenerator.ContainerFromItem(item);
            var button=row==null?null:RowButton(row);
            Expect(button!=null && button.Visibility==Visibility.Visible && button.DataContext==item &&
                button.ActualWidth>=26 && button.ActualHeight>=26,"hide button on the row for "+item.Title);
            return button;
        }
        static void RenderLibrary(ComboBox picker,string path) {
            var body=LayoutLibrary(picker);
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
        static void GameFgChecks(string scratch) {
            var dir=Directory.CreateDirectory(Path.Combine(scratch,@"Sample\Saved\Config\Windows")).FullName;
            var file=Path.Combine(dir,"GameUserSettings.ini");
            const string name="Sample-Win64-Shipping.exe";
            const string start="[/Script/Project.InfernoUserSettings]\n";
            Expect(!GameFrameGen.Configured(name,scratch),"missing FG preferences");
            foreach(string vendor in new[]{"DLSS","FSR","XeSS"}) {
                var data=start+"b"+vendor+"FrameGeneration = True\n[Other]\nbDLSSFrameGeneration=False\n";
                File.WriteAllText(file,data);
                Expect(GameFrameGen.Configured(name,scratch) && File.ReadAllText(file)==data,
                    "detect configured "+vendor+" without writing");
            }
            Expect(!GameFrameGen.Configured("Sample.exe",scratch) &&
                   !GameFrameGen.Configured("Another-Win64-Shipping.exe",scratch),"scope preferences to the game");
            File.WriteAllText(file,start+"bDLSSFrameGeneration=True\nbDLSSFrameGeneration=False\n"+
                ";bFSRFrameGeneration=True\nbXeSSFrameGeneration=0\n[Other]\nbFSRFrameGeneration=True\n");
            Expect(!GameFrameGen.Configured(name,scratch),"disabled, overridden and commented settings ignored");
            Expect(GameFrameGen.Phase("SYPLAY GAME_FG LIKELY")=="game-fg-likely" &&
                   GameFrameGen.Phase("SYPLAY GAME_FG DEPTH_LOSS")=="game-fg-loss" &&
                   GameFrameGen.Phase("SYPLAY GAME_FG CLEAR")=="game-fg-clear" &&
                   GameFrameGen.Phase("SYPLAY FRAMEGEN UNAVAILABLE")==null &&
                   GameFrameGen.Phase("SYPLAY GAME_FG UNKNOWN")==null,"in-game and SyPlay interpolation stay separate");
        }

        static void FolderChecks(string scratch, bool preview) {
            var root=Path.Combine(scratch,"Mes jeux été");
            var first=Path.Combine(root,@"Alpha\bin\x64\Game.exe");
            var second=Path.Combine(root,@"Studio\Beta\Game.exe");
            var protectedExe=Path.Combine(root,@"Online\Runner.exe");
            var demo=Path.Combine(root,@"Demo\Runner\Binaries\Win64\Runner-Win64-Shipping.exe");
            Fake(first);
            Fake(second);
            Fake(protectedExe);
            Fake(Path.Combine(root,@"Online\EasyAntiCheat\Setup.exe"));
            Fake(Path.Combine(root,@"Tools\unins001.exe"));
            Fake(Path.Combine(root,@"Tools\GameLauncher.exe"));
            Fake(Path.Combine(root,@"Tools\CrashReport.exe"));
            Fake(Path.Combine(root,@"Tools\textures\Game.exe"));
            Fake(Path.Combine(root,@"Demo\BootstrapGame.exe"));
            Fake(Path.Combine(root,@"Demo\Demo.exe"));
            Fake(demo);
            var mixed=Path.Combine(scratch,"Mixed");
            Fake(Path.Combine(mixed,"Sample.exe"));
            Fake(Path.Combine(mixed,@"Separate\Other.exe"));
            var pair=new Games();
            pair.AddGames(mixed);
            Expect(pair.List().Count==2 && pair.List().All(g=>g.Choices.Count==1 && Games.StillEligible(g)),
                "loose EXE at the collection root does not swallow an installed game");
            var settings=Path.Combine(scratch,"folder.json");
            File.WriteAllText(settings,"{\"Language\":\"fr\",\"Folders\":[],\"Profiles\":{},\"Selected\":\"480490\"}");
            var lib=LibrarySettings.Load(settings,new Preferences());
            Expect(lib.Selected=="480490" && lib.GameFolders.Count==0,"old Steam-only settings preserved");
            Expect(lib.RememberFolder(root) && lib.RememberFolder(root.ToUpperInvariant()+"\\") &&
                   lib.GameFolders.Single()==root && lib.Folders.Count==0,"only remember a game folder once");
            Expect(!lib.RememberFolder(Path.GetPathRoot(root)) && !lib.RememberFolder(first) &&
                   !lib.RememberFolder(Path.Combine(root,"missing")),"skip drives, files and missing folders");
            Expect(lib.RememberFolder(scratch) && lib.Folders.Single()==scratch && lib.GameFolders.Count==1,
                "Steam registration stays separate");
            var catalog=new Games();
            catalog.AddGames(root);
            catalog.AddGames(Path.Combine(root,"Alpha"));
            catalog.AddGames(Path.GetDirectoryName(first));
            catalog.AddGames(scratch);
            var items=catalog.List();
            Expect(items.Count==4 && items.All(g=>g.Standalone && g.SteamId==null),"folder discovery and overlap");
            var alpha=items.Single(g=>g.Exe==first);
            var beta=items.Single(g=>g.Exe==second);
            Expect(alpha.Title=="Alpha" && beta.Title=="Beta" && items.Single(g=>g.Exe==demo).Choices.Count==2,
                "one renderer per install, including shipping EXE");
            Expect(alpha.Key!=beta.Key && alpha.ProfileName!=beta.ProfileName && alpha.ShortcutId==alpha.ProfileName &&
                alpha.Key==Games.LocalKey(alpha.Root.ToUpperInvariant()) && alpha.ProfileName.Length==38,
                "keys isolate two games called Game.exe");
            Refuses(()=>Session.GameStart(items.Single(g=>g.Exe==protectedExe)),"protected folder game");
            var info=Session.GameStart(alpha);
            Expect(info.FileName==first && !info.UseShellExecute && info.WorkingDirectory==Path.GetDirectoryName(first)
                && String.IsNullOrEmpty(info.Arguments),"direct launch with no shell or command");
            var prefs=lib.For(alpha,new Preferences());
            prefs.Strength=26;
            lib.For(beta,prefs).Strength=11;
            lib.Save(settings);
            lib=LibrarySettings.Load(settings,new Preferences());
            Expect(lib.Selected==beta.Key && lib.Profiles[alpha.Key].Strength==26 && lib.Profiles[beta.Key].Strength==11 &&
                lib.GameFolders.Single()==root,"independent folder settings survive a restart");
            var learned=Directory.CreateDirectory(Path.Combine(scratch,"Learned")).FullName;
            File.WriteAllText(Path.Combine(learned,alpha.ProfileName+".ini"),
                "# SyPlay AutoCalibrate v1\n# Frames 16, scenes 16\nconvergence = 0.1035839\nconvergence_follows = 1\n");
            var launcher=new Launcher(lib,items,true,learnedFolder:learned);
            Expect((Game)((ComboBox)launcher.View.FindName("Games")).SelectedItem==beta && alpha.Local && !beta.Local &&
                !alpha.Official && alpha.Origin.Contains("Hors Steam"),"correct selection, source and calibration");
            Expect(((Button)launcher.View.FindName("Browse")).Content.ToString().Contains("Ajouter un dossier"),
                "folder picker available in French");
            var picker=(ComboBox)launcher.View.FindName("Games");
            var menu=launcher.ManagementMenu();
            Expect(!menu.Items.OfType<MenuItem>().Any(m=>m.Header.ToString().Contains(root) ||
                   m.Header.ToString().Contains(scratch)),"no paths at the top of Manage");
            if(preview) {
                RenderLibrary(picker,Path.Combine(AppFiles.Bin,"launcher-library-fr.png"));
                Render(launcher,Path.Combine(AppFiles.Bin,"launcher-folders.png"));
            }
            var hide=HideButton(picker,alpha);
            Expect(hide.ToolTip.ToString().Contains("Masquer Alpha"),"localized row action");
            launcher.Busy(true);
            hide.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(lib.HiddenGames.Count==0,"cannot hide games during a session");
            launcher.Busy(false);
            hide.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(lib.HiddenGames.Single()==alpha.Key && picker.Items.Count==3 &&
                !picker.Items.Contains(alpha) && picker.SelectedItem==beta && lib.Selected==beta.Key &&
                lib.GameFolders.Single()==root && lib.Folders.Single()==scratch &&
                File.Exists(first) && File.Exists(second) && lib.Profiles[alpha.Key].Strength==26,
                "only hide one installation in a multi-game folder and keep the selected sibling");
            Expect(((TextBlock)launcher.View.FindName("Store")).Text.Contains("3 JEUX"),"visible game count");
            lib.Save(settings);
            lib=LibrarySettings.Load(settings,new Preferences());
            launcher=new Launcher(lib,catalog.List(),true,learnedFolder:learned);
            picker=(ComboBox)launcher.View.FindName("Games");
            Expect(picker.Items.Count==3 && !picker.Items.Contains(alpha) && picker.SelectedItem==beta,
                "hidden installation survives a new scan and restart");
            var hidden=launcher.ManagementMenu().Items.OfType<MenuItem>().Single(m=>m.Header.ToString()=="Jeux masqués (1)");
            var restore=hidden.Items.OfType<MenuItem>().Single();
            Expect(restore.Header.ToString()==alpha.Title,"restore by title");
            restore.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(picker.SelectedItem==alpha && picker.Items.Count==4 && lib.HiddenGames.Count==0 &&
                ((Slider)launcher.View.FindName("Strength")).Value==26 && alpha.Local,"restore game and settings");
            var filter=(TextBox)picker.Template.FindName("Filter",picker);
            filter.Text="Alpha";
            HideButton(picker,alpha).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(picker.Items.Count==0 && filter.Text=="Alpha" && lib.Selected==beta.Key &&
                ((TextBlock)picker.Template.FindName("NoMatch",picker)).Visibility==Visibility.Visible,
                "removing the selected search result keeps the filter and selects the next game");
            filter.Clear();
            Expect(picker.Items.Count==3 && !picker.Items.Contains(alpha),"clearing the search keeps the game hidden");
            var folders=launcher.ManagementMenu().Items.OfType<MenuItem>().Single(m=>m.Header.ToString()=="Retirer un dossier");
            var remove=folders.Items.OfType<MenuItem>().Single(m=>m.Header.ToString()==root.Replace("_","__"));
            remove.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(lib.GameFolders.Count==0 && lib.Folders.Single()==scratch && File.Exists(first) &&
                   File.Exists(second) && lib.Profiles.ContainsKey(alpha.Key),"stop scanning a folder without removing files");
            if(File.Exists(AppFiles.ReShade)) {
                Addon.Install(alpha,Check.MissingReShade);
                var dir=Path.GetDirectoryName(first);
                Expect(Addon.Inspect(first)==Check.Installed,"prepare a folder game");
                Addon.Remove(alpha,Addon.Owned(dir));
                Expect(Addon.Inspect(first)==Check.MissingReShade && File.Exists(first),"remove only owned files");
            }
            Fake(Path.Combine(root,@"Alpha\EasyAntiCheat\Setup.exe"));
            Refuses(()=>Session.GameStart(alpha),"new protection after scan");
            File.Delete(second);
            Refuses(()=>Session.GameStart(beta),"missing folder game");
            var cancelled=new Games(new System.Threading.CancellationToken(true));
            bool stopped=false;
            try { cancelled.AddGames(root); } catch(OperationCanceledException) { stopped=true; }
            Expect(stopped,"cancellable folder scan");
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
        static bool GlassesVisible(Launcher launcher) {
            return ((StackPanel)launcher.View.FindName("ShutterPane")).Visibility==Visibility.Visible;
        }
        static void SelectGlasses(Launcher launcher) {
            if(GlassesVisible(launcher)) return;
            var mode=(ComboBox)launcher.View.FindName("Mode");
            Expect(!mode.Items.Cast<string>().Any(s=>s.Contains("Leap Motion")),"ordinary format menu hides glasses");
            launcher.PrepareFormatMenu(ModifierKeys.Control);
            Expect(mode.Items[0].ToString().Contains("Leap Motion"),"Ctrl-click puts glasses first");
            mode.SelectedIndex=0;
            Expect(GlassesVisible(launcher) && !mode.Items.Cast<string>().Any(s=>s.Contains("Leap Motion")),
                "selecting glasses closes the temporary menu");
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

            foreach(string env in new[]{"SYPLAY_TEST_030","SYPLAY_TEST_LOCAL_SMALL","SYPLAY_TEST_LOCAL_DEPTH",
                                        "SYPLAY_TEST_PRE_REPORT","SYPLAY_TEST_PRE_CROSS",
                                        "SYPLAY_TEST_PRE_ALIAS","SYPLAY_TEST_PRE_STAMP","SYPLAY_TEST_PRE_STAR",
                                        "SYPLAY_TEST_PRE_INDIRECT","SYPLAY_TEST_PRE_RENAME","SYPLAY_TEST_020",
                                        "SYPLAY_TEST_PREVIEW2","SYPLAY_TEST_LOCAL_PREVIEW2",
                                        "SYPLAY_TEST_PREVIEW3","SYPLAY_TEST_LOCAL_PREVIEW3",
                                        "SYPLAY_TEST_PREVIEW4","SYPLAY_TEST_LOCAL_PREVIEW4",
                                        "SYPLAY_TEST_PREVIEW6","SYPLAY_TEST_LOCAL_PREVIEW6",
                                        "SYPLAY_TEST_PREVIEW7","SYPLAY_TEST_LOCAL_PREVIEW7",
                                        "SYPLAY_TEST_PREVIEW8","SYPLAY_TEST_LOCAL_PREVIEW8",
                                        "SYPLAY_TEST_PREVIEW9","SYPLAY_TEST_LOCAL_PREVIEW9",
                                        "SYPLAY_TEST_PREVIEW41","SYPLAY_TEST_PREVIEW40","SYPLAY_TEST_PREVIEW38","SYPLAY_TEST_PREVIEW37","SYPLAY_TEST_PREVIEW36","SYPLAY_TEST_PREVIEW35","SYPLAY_TEST_PREVIEW34","SYPLAY_TEST_PREVIEW33","SYPLAY_TEST_PREVIEW32","SYPLAY_TEST_PREVIEW31","SYPLAY_TEST_PREVIEW30","SYPLAY_TEST_PREVIEW29","SYPLAY_TEST_PREVIEW28","SYPLAY_TEST_PREVIEW26","SYPLAY_TEST_PREVIEW24","SYPLAY_TEST_PREVIEW23","SYPLAY_TEST_PREVIEW22","SYPLAY_TEST_PREVIEW21","SYPLAY_TEST_PREVIEW20","SYPLAY_TEST_PREVIEW19","SYPLAY_TEST_PREVIEW18","SYPLAY_TEST_PREVIEW17","SYPLAY_TEST_PREVIEW16","SYPLAY_TEST_PREVIEW15",
                                        "SYPLAY_TEST_PREVIEW14","SYPLAY_TEST_LOCAL_PREVIEW14",
                                        "SYPLAY_TEST_PREVIEW13","SYPLAY_TEST_LOCAL_PREVIEW13",
                                        "SYPLAY_TEST_PREVIEW12","SYPLAY_TEST_LOCAL_PREVIEW12",
                                        "SYPLAY_TEST_PREVIEW11","SYPLAY_TEST_LOCAL_PREVIEW11",
                                        "SYPLAY_TEST_PREVIEW10","SYPLAY_TEST_LOCAL_PREVIEW10"}) {
                string preReport=Environment.GetEnvironmentVariable(env);
                if(String.IsNullOrEmpty(preReport)) continue;
                bool compatible=env=="SYPLAY_TEST_030" || env=="SYPLAY_TEST_LOCAL_SMALL" || env=="SYPLAY_TEST_LOCAL_DEPTH";
                string expectedHash=env=="SYPLAY_TEST_030"?Addon.Release030:
                    env=="SYPLAY_TEST_LOCAL_DEPTH"?Addon.LocalDepth:
                    env=="SYPLAY_TEST_LOCAL_SMALL"?Addon.LocalSmallPass:
                    env=="SYPLAY_TEST_PRE_REPORT"?Addon.BeforeQueueReport:
                    env=="SYPLAY_TEST_PRE_CROSS"?Addon.BeforeCrossQueue:
                    env=="SYPLAY_TEST_PRE_ALIAS"?Addon.BeforeQueueAlias:
                    env=="SYPLAY_TEST_PRE_STAMP"?Addon.BeforeQueueStamp:
                    env=="SYPLAY_TEST_PRE_STAR"?Addon.BeforeContinuity:
                    env=="SYPLAY_TEST_PRE_INDIRECT"?Addon.BeforeIndirect:
                    env=="SYPLAY_TEST_PREVIEW41"?Addon.Preview41:
                    env=="SYPLAY_TEST_PREVIEW40"?Addon.Preview40:
                    env=="SYPLAY_TEST_PREVIEW38"?Addon.Preview38:
                    env=="SYPLAY_TEST_PREVIEW37"?Addon.Preview37:
                    env=="SYPLAY_TEST_PREVIEW36"?Addon.Preview36:
                    env=="SYPLAY_TEST_PREVIEW35"?Addon.Preview35:
                    env=="SYPLAY_TEST_PREVIEW34"?Addon.Preview34:
                    env=="SYPLAY_TEST_PREVIEW33"?Addon.Preview33:
                    env=="SYPLAY_TEST_PREVIEW32"?Addon.Preview32:
                    env=="SYPLAY_TEST_PREVIEW31"?Addon.Preview31:
                    env=="SYPLAY_TEST_PREVIEW30"?Addon.Preview30:
                    env=="SYPLAY_TEST_PREVIEW29"?Addon.Preview29:
                    env=="SYPLAY_TEST_PREVIEW28"?Addon.Preview28:
                    env=="SYPLAY_TEST_PREVIEW26"?Addon.Preview26:
                    env=="SYPLAY_TEST_PREVIEW24"?Addon.Preview24:
                    env=="SYPLAY_TEST_PREVIEW23"?Addon.Preview23:
                    env=="SYPLAY_TEST_PREVIEW22"?Addon.Preview22:
                    env=="SYPLAY_TEST_PREVIEW21"?Addon.Preview21:
                    env=="SYPLAY_TEST_PREVIEW20"?Addon.Preview20:
                    env=="SYPLAY_TEST_PREVIEW19"?Addon.Preview19:
                    env=="SYPLAY_TEST_PREVIEW18"?Addon.Preview18:
                    env=="SYPLAY_TEST_PREVIEW17"?Addon.Preview17:
                    env=="SYPLAY_TEST_PREVIEW16"?Addon.Preview16:
                    env=="SYPLAY_TEST_PREVIEW15"?Addon.Preview15:
                    env=="SYPLAY_TEST_PREVIEW14"?Addon.Preview14:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW14"?Addon.LocalPreview14:
                    env=="SYPLAY_TEST_PREVIEW13"?Addon.Preview13:
                    env=="SYPLAY_TEST_PREVIEW12"?Addon.Preview12:
                    env=="SYPLAY_TEST_PREVIEW11"?Addon.Preview11:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW13"?Addon.LocalPreview13:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW12"?Addon.LocalPreview12:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW11"?Addon.LocalPreview11:
                    env=="SYPLAY_TEST_PREVIEW10"?Addon.Preview10:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW10"?Addon.LocalPreview10:
                    env=="SYPLAY_TEST_PREVIEW9"?Addon.Preview9:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW9"?Addon.LocalPreview9:
                    env=="SYPLAY_TEST_PREVIEW8"?Addon.Preview8:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW8"?Addon.LocalPreview8:
                    env=="SYPLAY_TEST_PREVIEW7"?Addon.Preview7:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW7"?Addon.LocalPreview7:
                    env=="SYPLAY_TEST_PREVIEW6"?Addon.Preview6:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW6"?Addon.LocalPreview6:
                    env=="SYPLAY_TEST_PREVIEW4"?Addon.Preview4:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW4"?Addon.LocalPreview4:
                    env=="SYPLAY_TEST_PREVIEW3"?Addon.Preview3:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW3"?Addon.LocalPreview3:
                    env=="SYPLAY_TEST_PREVIEW2"?Addon.Preview2:
                    env=="SYPLAY_TEST_LOCAL_PREVIEW2"?Addon.LocalPreview2:
                    env=="SYPLAY_TEST_020"?Addon.Release020:Addon.BeforeRename;
                Expect(Addon.Hash(preReport)==expectedHash,"authenticated earlier modes fixture");
                foreach(CaptureMode mode in Enum.GetValues(typeof(CaptureMode))) {
                    Addon.Install(game,Check.MissingReShade,mode);
                    var expectedProof=File.ReadAllText(receipt);
                    var expectedRuntime=Addon.Hash(dxgi);
                    File.Copy(preReport,addon,true);
                    File.WriteAllText(receipt,expectedProof.Replace(Addon.Hash(AppFiles.Plugin),expectedHash));
                    var before=Addon.Owned(dir);
                    Expect(Addon.Inspect(game.Exe)==Check.Installed && before.CanPause &&
                        before.Mode==mode && before.DiagnosticUpdate!=compatible,"existing game can play, pause or update");
                    ((ComboBox)launcher.View.FindName("Games")).SelectedItem=unknown;
                    ((ComboBox)launcher.View.FindName("Games")).SelectedItem=game;
                    Func<MenuItem> optional=()=>launcher.ManagementMenu().Items.OfType<MenuItem>()
                        .SingleOrDefault(item=>item.Header.ToString()=="Mettre à jour le capteur");
                    if(compatible) {
                        SelectGlasses(launcher);
                        Expect(optional()==null && button("Play").IsEnabled && button("Play").Visibility==Visibility.Visible &&
                            library.Profiles[game.Key].Format=="sequential" && Addon.Hash(addon)==expectedHash,
                            "existing capture plays in shutter mode without reinstalling or downgrading");
                        click("Remove");
                        clean();
                        continue;
                    }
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
            launcher=open();
            Expect(planet.Detail=="Unverified" && entries.Last().Detail=="Unverified","ambiguous executable");
            picker=(ComboBox)launcher.View.FindName("Games");
            HideButton(picker,entries.Last()).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            launcher=open();
            Expect(planet.Detail=="Unverified" && lib.HiddenGames.Single()=="45",
                "a hidden installation still counts for ambiguous profile names");
        }
        static void LibraryRows(Games catalog,string scratch,bool preview) {
            var lib=new LibrarySettings{Language="en"};
            var games=catalog.List();
            var launcher=new Launcher(lib,games,true);
            var picker=(ComboBox)launcher.View.FindName("Games");
            if(preview) RenderLibrary(picker,Path.Combine(AppFiles.Bin,"launcher-library-en.png"));
            var first=games.First();
            var button=HideButton(picker,first);
            Expect(first.Official && button.ToolTip.ToString()=="Hide Cyberpunk 2077 from the library",
                "every Steam game has a localized hide action");
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(lib.HiddenGames.Single()==first.SteamId && picker.SelectedItem==games[1] &&
                lib.Selected==games[1].Key,"select neighbour when hiding the current game");
            var path=Path.Combine(scratch,"steam-rows.json");
            lib.Save(path);
            lib=LibrarySettings.Load(path,new Preferences());
            launcher=new Launcher(lib,catalog.List(),true);
            picker=(ComboBox)launcher.View.FindName("Games");
            Expect(!picker.Items.Contains(first) && picker.Items.Count==games.Count-1 &&
                picker.SelectedItem==games[1],"automatic Steam discovery respects the hidden list");
            foreach(var game in games.Skip(1))
                HideButton(picker,game).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(!picker.IsEnabled && picker.Items.Count==0 && lib.Selected==null &&
                !((Button)launcher.View.FindName("Play")).IsEnabled && ((Button)launcher.View.FindName("Manage")).IsEnabled &&
                ((TextBlock)launcher.View.FindName("State")).Text.Contains("Hidden games"),
                "recoverable empty library even without manually added folders");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-library-empty.png"));
            var hidden=launcher.ManagementMenu().Items.OfType<MenuItem>().Single();
            Expect(hidden.Header.ToString()=="Hidden games (5)" && hidden.Items.Count==5,
                "one recovery submenu for every hidden title");
            hidden.Items.OfType<MenuItem>().First().RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            Expect(picker.IsEnabled && picker.Items.Count==1 && picker.SelectedItem==first &&
                lib.Selected==first.Key && lib.HiddenGames.Count==4 && ((Button)launcher.View.FindName("Play")).IsEnabled,
                "restoring one Steam game enables its controls");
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
            if(list.SelectedItem!=null) {
                bool selected=GlassesVisible(launcher);
                bool enabled=play.IsEnabled;
                SelectGlasses(launcher);
                Console.WriteLine("Shutter enabled={0}, status {1}",play.IsEnabled,((TextBlock)launcher.View.FindName("State")).Text);
                Expect(!enabled || play.IsEnabled,"shutter selection keeps prepared games playable");
                if(!selected) ((Button)launcher.View.FindName("OtherOutputs")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            }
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
                return g.Eligible && !g.Official && (!lib.Profiles.TryGetValue(g.Key,out saved) ||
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
        static void PackingChecks(string scratch) {
            var key=new string('A',64);
            var file=Path.Combine(scratch,"FramePacking.json");
            var prefs=new Preferences{Target="12",Format="fp1080:24"};
            var policy=new PackingPolicy{Edid=key,PreviousIds=new[]{"12"},Restore1080p24=true,Restore720p50=true};
            Preferences.Write(file,policy);
            policy=PackingPolicy.Load(file);
            string flat="2 34 0 1920 1080 24 0 0 1 1 0 0 1 "+key;
            string full="2 34 0 1920 1080 24 1 1 1 1 0 0 1 "+key;
            var outputs=Output.Parse(flat,false,policy);
            Expect(PackingPolicy.Resolve(outputs,prefs,null)==null,"never infer alias from resolution");
            Expect(PackingPolicy.Resolve(outputs,prefs,policy).Id=="34","projector re-enumerated");
            Expect(outputs[0].Selection(prefs.Format)==-1 && prefs.Format=="fp1080:24","keep saved packing while unavailable");
            Expect(policy.Request(outputs)=="--restore-packing both --monitor 34 --edid "+key,"recover both on one approved output");
            Expect(policy.Request(Output.Parse(flat.Replace("24 0 0","24 1 0"),true)).Contains("packing 50 "),"only 50 missing");
            Expect(policy.Request(Output.Parse(flat.Replace("24 0 0","24 0 1"),true)).Contains("packing 24 "),"only 24 missing");
            Expect(policy.Request(Output.Parse(full,false))==null,"no driver work if present");
            Expect(policy.Request(Output.Parse("2 34 0 1920 1080 24 0 0 0 0 0 0 0 "+key,false,policy,true))!=null,
                   "recover even without selectable outputs");
            Expect(policy.Request(Output.Parse(flat.Replace("0 0 1 "+key,"1 0 1 "+key),false))==null,"skip Leia");
            Expect(policy.Request(Output.Parse(flat.Replace("34 0","34 1"),false))==null,"skip primary");
            Expect(policy.Request(Output.Parse(flat.Replace(key,"-"),false))==null,"skip unreadable EDID");
            Expect(policy.Request(Output.Parse(flat.Replace(key,new string('B',64)),false))==null,"skip unknown EDID");
            Expect(policy.Request(Output.Parse(flat.Replace(key,key+" --hz 60"),false))==null,"malformed inventory");
            var ambiguous=Output.Parse(flat+"\n1 67 1 1920 1080 24 0 0 0 0 0 0 0 "+key,false);
            Expect(policy.Request(ambiguous)==null && PackingPolicy.Resolve(ambiguous,prefs,policy)==null,"duplicate including primary");
            var fast=Output.Parse(full.Replace("0 0 1 "+key,"0 1 1 "+key),true,policy);
            Expect(fast[0].Formats.Contains("fp720:50") && policy.Request(fast)==null,"retain approved 50 if 60 exists");
            prefs.TargetEdid=key;
            prefs.Target="34";
            prefs.Format="sbs1080:24";
            prefs.Save(Path.Combine(scratch,"stored-output.json"));
            prefs=Preferences.Load(Path.Combine(scratch,"stored-output.json"));
            Expect(PackingPolicy.Resolve(Output.Parse(full.Replace("34 0","56 0"),true),prefs,null).Id=="56"
                   && prefs.Format=="sbs1080:24","EDID survives changes of port without changing format");
            Expect(PackingPolicy.Resolve(Output.Parse(full.Replace(key,new string('B',64)),true),prefs,policy)==null,
                   "old connector reused for another display");
            Expect(outputs[0].Arguments(prefs,true,100).Contains("--display-edid "+key),"recheck fingerprint on launch");
            Expect(policy.Verified(Output.Parse(full,false)) && !policy.Verified(outputs) &&
                   !policy.Verified(Output.Parse("",false)),"verify both modes on the same display after repair");
            policy.Restore1080p24=policy.Restore720p50=false;
            Expect(policy.Request(outputs)==null,"recognition alone does not grant driver access");
            File.WriteAllText(file,"{broken");
            Expect(PackingPolicy.Load(file)==null,"invalid approval");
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
                PackingChecks(scratch);
                var screens=Output.Parse("1 119 1 2560 1440 360 1 1 1 1\n2 123 0 1920 1080 24 1 1 1 1",true);
                Expect(screens.Count==2 && screens.First().Id=="123","primary excluded");
                Expect(screens[0].Formats.Count==6 && screens[1].Formats[0]=="anaglyph","formats");
                var xr=Output.Parse("2 123 0 1920 1080 60 0 0 0 0 0 0 0 "+new string('A',64)+" 1",true);
                Expect(xr[0].Formats.Single()=="fsbs:60" && xr[0].Selection("")==-1 &&
                    xr[0].Edid==new string('A',64),"XR requires an explicit 60 Hz selection");
                prefs.Target="123"; prefs.Format="fsbs:60";
                string full=xr[0].Arguments(prefs,true,42);
                Expect(full.Contains("--signal fsbs --monitor 123 --display-edid ") && full.Contains("--hz 60"),
                    "XR on a known secondary screen");
                Refuses(()=>screens[0].Arguments(prefs,true,42),"no XR without the timing");
                prefs.Target="window"; prefs.Format="fsbs";
                full=xr[1].Arguments(prefs,true,42);
                Expect(full.Contains("--signal fsbs ") && !full.Contains("--monitor") && !full.Contains("--hz"),
                    "borderless Full-SBS leaves the desktop mode alone");
                prefs.Format="fsbs:desktop";
                full=xr[1].Arguments(prefs,true,42);
                Expect(full.Contains("--signal fsbs --fit-desktop") && !full.Contains("--monitor") && !full.Contains("--hz"),
                    "fit both eyes into the desktop without a mode switch");
                prefs.Format="katanga";
                full=xr[1].Arguments(prefs,true,42);
                Expect(full.Contains("--signal katanga ") && !full.Contains("--monitor") && !full.Contains("--hz"),
                    "Katanga without a display loan");
                prefs.Save(path);
                Expect(Preferences.Load(path).Format=="katanga","Katanga preference persists");
                prefs.Format="sequential";
                string glasses=xr[1].Arguments(prefs,true,42);
                Expect(glasses.Contains("--signal sequential --clock-leap --seq-hz ") &&
                       !glasses.Contains("--monitor") && !glasses.Contains("--hz ") && !glasses.Contains("--framegen"),
                       "shutter glasses follow the unchanged desktop");
                var tuning=new ShutterOptions{At48=true,ShortLight=true,Boost=false};
                var cardArgs=tuning.CardArguments(42);
                var gameArgs=xr[1].Arguments(prefs,true,42,false,tuning);
                Expect(cardArgs=="--signal sequential --clock-leap --seq-card --owner 42 --seq-hz 48 --seq-lit 1.6 --no-seq-boost --stats --full-quality" &&
                    gameArgs.Contains("--signal sequential --clock-leap --seq-hz 48 --seq-lit 1.6 --no-seq-boost") &&
                    !gameArgs.Contains("--seq-card"),"test and calibration share settings without sharing the card");
                var newGame=new Game{SteamId="101",Exe="Sample.exe"};
                var fresh=new LibrarySettings().For(newGame,prefs);
                Expect(fresh.Format=="anaglyph" && fresh.Target=="window","glasses never inherited by a new game");
                prefs.Format="katanga";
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
                Expect(!demo.Contains("--leia-"),"existing preferences retain display calibration");
                prefs.Leia=new LeiaPreferences{Enabled=true,Mode=3,Strength=180,Lift=4};
                prefs.Save(path);
                var savedLeia=Preferences.Load(path);
                var adjusted=panels[0].Arguments(savedLeia,false,987);
                Expect(adjusted.Contains("--leia-mode dynamic --leia-strength 1.80 --leia-contrast 0.97 --leia-squeeze 0.95 --leia-lift 0.04"),
                    "LeiaSR per-game settings use decimal points in both languages");
                var badLeia=new LeiaPreferences{Enabled=true,Mode=4,Strength=500,Contrast=20,Squeeze=2,Lift=-4};
                Expect(badLeia.Arguments()==" --leia-mode panel --leia-strength 3.00 --leia-contrast 0.50 --leia-squeeze 0.70 --leia-lift 0.00",
                    "hand-edited Leia values stay in range");
                Refuses(()=>panels[1].Arguments(prefs,false,987),"no fallback from SR");
                prefs.Format="fp1080:24";
                Refuses(()=>panels[0].Arguments(prefs,false,987),"no projector mode for SR");
                prefs.Target="123"; prefs.Format="fp1080:24"; prefs.Markers=false;
                string cli=screens.First().Arguments(prefs,false,12345);
                Expect(!cli.Contains("--leia-"),"no display correction on a projector");
                prefs.Leia=null;
                Expect(!cli.Contains("--framegen"),"frame generation off by default");
                string savedRegional=Environment.GetEnvironmentVariable("SYPLAY_REGIONAL_SESSION");
                try {
                    Environment.SetEnvironmentVariable("SYPLAY_REGIONAL_SESSION",null);
                    Expect(!screens.First().Arguments(prefs,false,12345).Contains("--regional-depth"),"regional off by default");
                    Environment.SetEnvironmentVariable("SYPLAY_REGIONAL_SESSION",Path.GetFileName(prefs.Game)+".bak");
                    Expect(!screens.First().Arguments(prefs,false,12345).Contains("--regional-depth"),"exact executable only");
                    Environment.SetEnvironmentVariable("SYPLAY_REGIONAL_SESSION",Path.GetFileName(prefs.Game).ToUpperInvariant());
                    Expect(screens.First().Arguments(prefs,false,12345).Contains(" --regional-depth "),"regional enabled");
                    Expect(!screens.First().Arguments(prefs,true,12345).Contains("--regional-depth"),"demo unaffected");
                    prefs.FrameGeneration=true;
                    Expect(!screens.First().Arguments(prefs,false,12345).Contains("--regional-depth"),"originals only");
                } finally {
                    prefs.FrameGeneration=false;
                    Environment.SetEnvironmentVariable("SYPLAY_REGIONAL_SESSION",savedRegional);
                }
                string savedBubbles=Environment.GetEnvironmentVariable("SYPLAY_BUBBLE_SESSION");
                try {
                    Environment.SetEnvironmentVariable("SYPLAY_BUBBLE_SESSION",null);
                    Expect(!screens.First().Arguments(prefs,false,12345).Contains("--relief-bubbles"),"bubbles off by default");
                    Environment.SetEnvironmentVariable("SYPLAY_BUBBLE_SESSION","Cyberpunk2077.exe.bak");
                    Expect(!screens.First().Arguments(prefs,false,12345).Contains("--relief-bubbles"),"bubbles require exact name");
                    Environment.SetEnvironmentVariable("SYPLAY_BUBBLE_SESSION","CYBERPUNK2077.exe");
                    Expect(screens.First().Arguments(prefs,false,12345).Contains(" --relief-bubbles "),"bubbles for matching game");
                    prefs.FrameGeneration=true;
                    Expect(!screens.First().Arguments(prefs,false,12345).Contains("--relief-bubbles"),"no bubbles on generated frames");
                    prefs.FrameGeneration=false;
                    Environment.SetEnvironmentVariable("SYPLAY_BUBBLE_SESSION","sj3d_source.exe");
                    Expect(!screens.First().Arguments(prefs,true,12345).Contains("--relief-bubbles"),"demo unaffected");
                } finally {
                    prefs.FrameGeneration=false;
                    Environment.SetEnvironmentVariable("SYPLAY_BUBBLE_SESSION",savedBubbles);
                }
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

                GameFgChecks(scratch);
                FolderChecks(scratch,args.Contains("--preview"));
                LibraryRows(catalog,scratch,args.Contains("--preview"));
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
                    var shippingApp=System.Reflection.Assembly.ReflectionOnlyLoadFrom(Path.Combine(AppFiles.Home,"SyPlay3D.exe"));
                    var resources=shippingApp.GetManifestResourceNames();
                    Expect(resources.Contains("Launcher.xaml") && resources.Contains("Oled.xaml") &&
                           resources.Contains("fr.json"),"both interfaces embedded in the shipping executable");
                    Expect(!File.Exists(Path.Combine(AppFiles.Home,"SyPlayOLED.exe")) &&
                           !File.Exists(Path.Combine(AppFiles.Bin,"SyPlayOLED.exe")) &&
                           File.Exists(Path.Combine(AppFiles.Bin,"sj3d_decisions.exe")),"single launcher package");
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
                Expect(launcher.View.Title=="SyPlay3D" && Launcher.Version=="0.4.0" &&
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
                var windowMode=(ComboBox)launcher.View.FindName("Mode");
                windowMode.SelectedIndex=1;
                Expect(prefs.Format=="fsbs" && windowMode.Text.Contains("Full-SBS") &&
                    ((TextBlock)launcher.View.FindName("Hint")).Text.Contains("3840"),"Full-SBS window in launcher");
                windowMode.SelectedIndex=2;
                Expect(prefs.Format=="fsbs:desktop" && windowMode.Text.Contains("Fit desktop"),"desktop fit");
                windowMode.SelectedIndex=3;
                Expect(prefs.Format=="katanga" && ((TextBlock)launcher.View.FindName("Hint")).Text.Contains("VRScreenCap"),
                       "Katanga choice and setup");
                Render(launcher,Path.Combine(scratch,"katanga.png"));
                Func<string,RadioButton> radio=name=>(RadioButton)launcher.View.FindName(name);
                Func<string,Button> action=name=>(Button)launcher.View.FindName(name);
                Action<string> press=name=>action(name).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                launcher.PrepareFormatMenu(ModifierKeys.Shift);
                Expect(windowMode.Items.Count==4,"no glasses with Shift or ordinary clicks");
                launcher.PrepareFormatMenu(ModifierKeys.Control);
                Expect(windowMode.Items.Count==5 && prefs.Format=="katanga" && windowMode.Text.Contains("Katanga"),
                    "Ctrl alone never changes the active format");
                launcher.PrepareFormatMenu(ModifierKeys.None);
                Expect(windowMode.Items.Count==4 && windowMode.SelectedIndex==3 && prefs.Format=="katanga",
                    "dismissing the special menu restores the original list");
                SelectGlasses(launcher);
                Expect(prefs.Format=="sequential" &&
                       ((TextBlock)launcher.View.FindName("Hint")).Text.Contains("Ctrl+Alt+T") &&
                       GlassesVisible(launcher) &&
                       action("Play").IsEnabled && action("CalibrateGlasses").IsEnabled &&
                       radio("Beat60").IsChecked==true && radio("Light2").IsChecked==true,
                       "glasses with direct play and optional calibration");
                Render(launcher,Path.Combine(scratch,"shutter.png"));
                press("OtherOutputs");
                Expect(prefs.Format=="katanga","one click back to last display and format");
                var output=(ComboBox)launcher.View.FindName("Target");
                output.SelectedIndex=0;
                SelectGlasses(launcher);
                Expect(prefs.Format=="sequential" && prefs.Target=="window" && action("Play").IsEnabled,
                    "direct shutter selection from a projector");
                radio("Beat48").IsChecked=true;
                radio("Light16").IsChecked=true;
                press("Lang");
                Expect(radio("Beat48").IsChecked==true && radio("Light16").IsChecked==true &&
                    action("Play").IsEnabled && GlassesVisible(launcher),"switch language preserves choices");
                Render(launcher,Path.Combine(scratch,"shutter-fr.png"));
                bool visitedAdvanced=false;
                launcher.OpenGlasses(module=>{
                    visitedAdvanced=true;
                    Expect(module.GetType().Assembly==typeof(Launcher).Assembly && Oled.Texts.Language=="fr",
                        "advanced glasses in the same process, assembly and language");
                    var host=(ContentControl)module.View.FindName("Host");
                    var rate=CheckBoxes(host).Single(box=>Object.Equals(box.Content,Oled.Texts.At48));
                    Expect(rate.IsChecked==true,"advanced view inherits 48 Hz");
                    rate.IsChecked=false;
                    rate.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                    module.SwitchLanguage();
                    launcher.OpenGlasses(duplicate=>{throw new Exception("second advanced window");});
                    var back=(Button)module.View.FindName("ReturnButton");
                    Expect(back.Content.ToString().Contains("Back to SyPlay3D"),"advanced return follows language");
                    module.View.Opacity=0;
                    module.View.ShowActivated=false;
                    module.View.ContentRendered+=(s,e)=>back.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    module.View.ShowDialog();
                    Expect(!module.View.IsVisible,"return closes the advanced dialog");
                });
                Expect(visitedAdvanced && radio("Beat60").IsChecked==true && prefs.Language=="en" &&
                    action("Play").IsEnabled && GlassesVisible(launcher),"advanced changes reflected in the launcher");
                press("Lang");
                radio("Beat48").IsChecked=true;
                press("CalibrateGlasses");
                launcher.CardUpdate("card:invalid 0");
                Expect(!action("CardPlay").IsEnabled,"card not ready on invalid report");
                launcher.CardUpdate("card:-2.500 1");
                launcher.CardUpdate("leap:ready");
                Expect(action("CardPlay").IsEnabled && action("CardPlay").Visibility==Visibility.Visible &&
                    ((TextBlock)launcher.View.FindName("Offset")).Text=="-2,5 ms" &&
                    ((TextBlock)launcher.View.FindName("CardTitle")).Text.Contains("48"),"live calibration and direct play");
                Render(launcher,Path.Combine(scratch,"card-fr.png"));
                press("Done");
                Expect(action("Play").IsEnabled && prefs.Format=="sequential","card to game without changing output");
                press("CalibrateGlasses");
                launcher.CardUpdate("card:1.500 0");
                press("CardPlay");
                Expect(action("Play").IsEnabled && ((StackPanel)launcher.View.FindName("MainPane")).Visibility==Visibility.Visible &&
                    prefs.Format=="sequential","direct play closes the card and keeps the selected output");
                press("Lang");
                press("OtherOutputs");
                Expect(prefs.Target=="123" && prefs.Format=="fp1080:24","restore projector");
                output.SelectedIndex=1;
                SelectGlasses(launcher);
                picker.SelectedItem=extra;
                SelectGlasses(launcher);
                Expect(!action("Play").IsEnabled && action("Fix").Visibility==Visibility.Visible,
                    "glasses cannot skip compatibility review");
                press("CalibrateGlasses");
                launcher.CardUpdate("card:0.000 0");
                Expect(action("CardPlay").Visibility==Visibility.Collapsed,"no indirect play without review");
                press("Done");
                picker.SelectedItem=catalog.List().First();
                Expect(action("Play").IsEnabled && GlassesVisible(launcher),"per-game shutter recall");
                var target=(ComboBox)launcher.View.FindName("Target");
                target.ItemsSource=panels;
                target.SelectedIndex=0;
                Expect(prefs.Target=="119" && prefs.Format=="leiasr" &&
                       ((ComboBox)launcher.View.FindName("Mode")).Text.Contains("LeiaSR") &&
                       ((TextBlock)launcher.View.FindName("Hint")).Text.Contains("Ctrl+Alt+End"),"SR mode in launcher");
                Render(launcher,Path.Combine(scratch,"leiasr.png"));
                var enableLeia=(CheckBox)launcher.View.FindName("LeiaEnable");
                var panelControls=(StackPanel)launcher.View.FindName("LeiaPanelControls");
                Expect(enableLeia.IsChecked==false && prefs.Leia.Arguments()=="" &&
                    panelControls.Visibility==Visibility.Collapsed,"Leia control defaults preserve the original");
                enableLeia.IsChecked=true;
                enableLeia.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                press("LeiaAdjust");
                Expect(prefs.Leia.Arguments().Contains("--leia-strength 1.30") &&
                    ((TextBlock)launcher.View.FindName("Hint")).Text.Contains("Ctrl+Alt+G"),"one click preset with comparison");
                launcher.LeiaCapability(false);
                Expect(panelControls.Visibility==Visibility.Collapsed && action("Play").IsEnabled,
                    "missing panel interface keeps the image controls usable");
                Render(launcher,Path.Combine(scratch,"leia-image.png"));
                launcher.LeiaCapability(true);
                Expect(panelControls.Visibility==Visibility.Visible,"panel settings from live weaver");
                ((ComboBox)launcher.View.FindName("LeiaMode")).SelectedIndex=2;
                ((Slider)launcher.View.FindName("LeiaStrength")).Value=155;
                ((Slider)launcher.View.FindName("LeiaSqueeze")).Value=100;
                ((Slider)launcher.View.FindName("LeiaLift")).Value=0;
                Expect(prefs.Leia.Arguments().Contains("--leia-mode static --leia-strength 1.55 --leia-contrast 0.97 --leia-squeeze 1.00 --leia-lift 0.00"),
                    "native panel strength independent of shader compression");
                press("LeiaReset");
                Expect(prefs.Leia.Strength==130 && prefs.Leia.Lift==2 && prefs.Leia.Squeeze==95,
                    "restore suggested values");
                Render(launcher,Path.Combine(scratch,"leia-tuning.png"));
                Expect(CalibrationUpdate.Parse("SYPLAY CALIBRATION SCENES 11 8 9 16 60")==null &&
                    CalibrationUpdate.Parse("SYPLAY CALIBRATION X 0 0 0 16 60")==null,"reject inconsistent progress");
                ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                target.ItemsSource=panels;
                target.SelectedIndex=0;
                press("LeiaAdjust");
                Render(launcher,Path.Combine(scratch,"leia-fr.png"));
                enableLeia.IsChecked=false;
                enableLeia.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                Expect(prefs.Leia.Arguments()=="","one click restores the panel defaults");
                target.ItemsSource=Output.Parse("2 123 0 1920 1080 24 1 1 1 1 0 1 1",true);
                target.SelectedIndex=1;
                Expect(prefs.Target=="window" && prefs.Format=="anaglyph","progress preview window");
                Expect(((Border)launcher.View.FindName("LeiaPane")).Visibility==Visibility.Collapsed,
                    "Leia controls only appear on an SR display");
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
                Expect(state.Text.Contains("Sans profondeur") && bar.Value==3,"depth stalled");
                launcher.ShowDepth("MISALIGNED");
                launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION NO_DEPTH 3 0 4 16 60"));
                Expect(state.Text.Contains("Recherche de la profondeur") && bar.Value==3,"detail retains progress");
                launcher.ShowDepth("CHECKING");
                Expect(state.Text.Contains("Recherche de la profondeur"),"searching while candidates exist");
                launcher.ShowGameFrameGen("game-fg-loss");
                Expect(state.Text.Contains("génération d’images") && state.Text.Contains("Recherche de la profondeur") &&
                    bar.Value==3,"FG advice preserves depth and calibration progress");
                launcher.ShowGameFrameGen("game-fg-clear");
                Expect(!state.Text.Contains("génération d’images"),"FG advice clears");
                launcher.ShowDepth("INVALID");
                Expect(state.Text.Contains("Recherche de la profondeur"),"ignore unknown depth message");
                launcher.ShowDepth("INTERMITTENT");
                Expect(state.Text.Contains("Profil enregistré, relief intermittent"),"intermittent relief");
                launcher.ShowDepth("READY");
                Expect(!state.Text.Contains("intermittent"),"clear reason on recovery");
                launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SAVED 16 16 20 16 60"));
                Expect(state.Text.Contains("appliqué") && bar.Visibility==Visibility.Collapsed,"completion");
                launcher.Busy(false);
                if(args.Contains("--preview")) {
                    foreach (var lang in new[]{"fr","en","leiasr","leia-tuning","leia-image","leia-fr","katanga","shutter","shutter-fr","card-fr"})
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
                    var key=Games.LocalKey(Path.Combine(scratch,"Game.exe"));
                    foreach(var id in new[]{key,"local-1234","..\\game",key.Substring(0,37)+"!"}) {
                        var command="--signal leiasr --screens --session Game.exe --local-profile "+id;
                        using(var probe=Process.Start(AppFiles.Hidden(AppFiles.Engine,command)))
                            Expect(probe.WaitForExit(5000) && probe.ExitCode==(id==key?0:2),"local profile identifier "+id);
                    }
                    foreach (string flag in new[]{"--hz 50","--create-mode","--warp"}) {
                        using(var probe=Process.Start(AppFiles.Hidden(AppFiles.Engine,"--signal leiasr "+flag))) {
                            Expect(probe.WaitForExit(5000) && probe.ExitCode==2,"SR rejects "+flag);
                        }
                    }
                    foreach(string options in new[]{"leiasr --leia-mode dynamic --leia-strength 1.3 --leia-contrast 0.97 --leia-squeeze 0.95 --leia-lift 0.02",
                        "leiasr --leia-strength nan","leiasr --leia-lift 0.3","leiasr --leia-squeeze 0.3",
                        "leiasr --leia-contrast 2","leiasr --leia-mode custom","katanga --leia-lift 0.02","fsbs --leia-strength 1"}) {
                        using(var probe=Process.Start(AppFiles.Hidden(AppFiles.Engine,"--signal "+options+" --screens")))
                            Expect(probe.WaitForExit(5000) && probe.ExitCode==(options.StartsWith("leiasr --leia-mode dynamic")?0:2),
                                "LeiaSR option validation "+options);
                    }
                    foreach (string command in new[]{"fsbs --hz 60","fsbs --create-mode","fsbs --screen 2 --hz 120",
                                                     "anaglyph --fit-desktop","fsbs --fit-desktop --screen 1",
                                                     "katanga --hz 60","katanga --create-mode","katanga --monitor 1",
                                                     "katanga --fit-desktop","katanga --screen 2"}) {
                        using(var probe=Process.Start(AppFiles.Hidden(AppFiles.Engine,"--signal "+command+" --screens")))
                            Expect(probe.WaitForExit(5000) && probe.ExitCode==2,"invalid VR output "+command);
                    }
                    TestSession(false);
                    TestSession(false,true);
                    TestStereoOutput(scratch,"fsbs",3840,1080);
                    TestStereoOutput(scratch,"fsbs:desktop",0,0);
                    TestStereoOutput(scratch,"katanga",960,270);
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
