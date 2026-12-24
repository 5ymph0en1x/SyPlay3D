using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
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
        // The window's inside, at the size it opens with; the card's controls, at the size of a card.
        static void Host(Launcher launcher,Action<FrameworkElement,FrameworkElement> look,double width=1060,double height=761) {
            var root=(FrameworkElement)launcher.View.Content;
            bool card=Shown(launcher,"CardPane");
            if(card) width=692;
            var host=new Border{Background=launcher.View.Background,Width=width,Resources=launcher.View.Resources};
            System.Windows.Documents.TextElement.SetForeground(host, launcher.View.Foreground);
            System.Windows.Documents.TextElement.SetFontSize(host,launcher.View.FontSize);
            System.Windows.Documents.TextElement.SetFontFamily(host,launcher.View.FontFamily);
            launcher.View.Content=null;
            host.Child=root;
            try {
                // Twice: some parts follow the size once it is known.
                for(int i=0;i<2;++i) {
                    host.Measure(new Size(width,card?1000:height));
                    host.Arrange(new Rect(0,0,width,card?host.DesiredSize.Height:height));
                    host.UpdateLayout();
                }
                look(host,root);
            } finally {
                host.Child=null;
                launcher.View.Content=root;
            }
        }
        static IEnumerable<DependencyObject> Upward(DependencyObject node) {
            for(;node!=null;node=VisualTreeHelper.GetParent(node)) yield return node;
        }
        static Rect Place(FrameworkElement part,FrameworkElement root) {
            return new Rect(part.TranslatePoint(new Point(),root),new Size(part.ActualWidth,part.ActualHeight));
        }
        static void Render(Launcher launcher,string path,double width=1060,double height=761) {
            Host(launcher,(host,root)=>{
                string name=Path.GetFileName(path);
                if(Shown(launcher,"CardPane")) Expect(root.ActualHeight>=160 && root.ActualHeight<350,"card height "+root.ActualHeight+", "+name);
                else {
                    // Whatever is said above it, the large button stays where it is, and nothing is cut.
                    var hero=Place(Named<FrameworkElement>(launcher,"HeroPane"),root);
                    var button=Place(Named<FrameworkElement>(launcher,Shown(launcher,"Play")?"Play":"Fix"),root);
                    var state=Place(Named<FrameworkElement>(launcher,"StateLine"),root);
                    Expect(Said(Named<TextBlock>(launcher,"StateLine"))==Named<TextBlock>(launcher,"State").Text,"the state line, whole and as it is read aloud, "+name);
                    double bottom=Math.Max(300,Math.Min(440,Math.Min(width*.283,height*.42)))-14;
                    Expect(root.ActualWidth==width && root.ActualHeight==height,"the window keeps its size, "+name);
                    Expect(Math.Abs(hero.Height-bottom-14)<1 && Math.Abs(button.Bottom-bottom)<=1 && Math.Abs(button.Left-28)<=1,"the large button never moves: "+button+", "+name);
                    Expect(state.Top>=40 && state.Bottom<=button.Top,"the state line is whole: "+state+", "+name);
                    var daily=Place(Named<FrameworkElement>(launcher,"DailyPane"),root);
                    Expect(state.Right<=daily.Left && Math.Abs(daily.Bottom-bottom)<=1,"and beside the daily settings, "+name);
                }
                Readable(host,name);
                var bitmap=new RenderTargetBitmap((int)Math.Ceiling(host.ActualWidth),(int)Math.Ceiling(host.ActualHeight),96,96,PixelFormats.Pbgra32);
                bitmap.Render(host);
                var encoder=new PngBitmapEncoder();
                encoder.Frames.Add(BitmapFrame.Create(bitmap));
                using(var file=File.Create(path)) encoder.Save(file);
            },width,height);
        }
        // The words of a text in one piece or in several.
        static string Said(TextBlock text) {
            return text.Text!="" ? text.Text : String.Join("",text.Inlines.OfType<System.Windows.Documents.Run>().Select(r=>r.Text));
        }
        static readonly double[] Linear=Enumerable.Range(0,256).Select(i=>i/255.0).Select(c=>c<=.04045 ? c/12.92 : Math.Pow((c+.055)/1.055,2.4)).ToArray();
        static double Light(byte r,byte g,byte b) { return .2126*Linear[r]+.7152*Linear[g]+.0722*Linear[b]; }
        // Every word against the worst of what is really behind it: the page drawn without its words (WCAG 2, level AAA for
        // small text). What cannot be used at the moment is faint on purpose.
        static void Readable(FrameworkElement host,string name) {
            var all=new Rect(0,0,host.ActualWidth,host.ActualHeight);
            var seen=new List<KeyValuePair<TextBlock,Rect>>();
            foreach(var words in Inside<TextBlock>(host).Where(b=>Said(b).Trim()!="" && b.ActualWidth>0 && b.IsEnabled &&
                    Upward(b).OfType<UIElement>().All(u=>u.Visibility==Visibility.Visible && u.Opacity>.95))) {
                // The title of a drawn cover, under the picture that took its place.
                var cover=words.DataContext as Game;
                if(cover!=null && cover.Cover!=null && words.Text==cover.Title && Upward(words).OfType<ListBoxItem>().Any()) continue;
                var place=Place(words,host);
                place.Intersect(all);
                foreach(var view in Upward(words).OfType<ScrollContentPresenter>()) place.Intersect(Place(view,host));
                if(!place.IsEmpty && place.Width>=2 && place.Height>=2) seen.Add(new KeyValuePair<TextBlock,Rect>(words,place));
            }
            var hidden=seen.Select(s=>s.Key).ToDictionary(b=>b,b=>b.ReadLocalValue(UIElement.OpacityProperty));
            foreach(var words in hidden.Keys) words.Opacity=0;
            int wide=(int)Math.Ceiling(host.ActualWidth),high=(int)Math.Ceiling(host.ActualHeight);
            var bitmap=new RenderTargetBitmap(wide,high,96,96,PixelFormats.Pbgra32);
            host.UpdateLayout();
            bitmap.Render(host);
            foreach(var words in hidden) {
                if(words.Value==DependencyProperty.UnsetValue) words.Key.ClearValue(UIElement.OpacityProperty);
                else words.Key.SetValue(UIElement.OpacityProperty,words.Value);
            }
            var pixels=new byte[wide*high*4];
            bitmap.CopyPixels(pixels,wide*4,0);
            foreach(var words in seen) {
                var inks=words.Key.Inlines.Select(i=>i.Foreground).Concat(new[]{words.Key.Foreground}).OfType<SolidColorBrush>().Select(b=>b.Color).Distinct().ToList();
                if(inks.Count==0) continue;
                double lightest=0,darkest=1;
                for(int y=(int)words.Value.Top;y<Math.Min(high,(int)words.Value.Bottom);y+=2)
                    for(int x=(int)words.Value.Left;x<Math.Min(wide,(int)words.Value.Right);x+=2) {
                        int at=(y*wide+x)*4;
                        double paper=Light(pixels[at+2],pixels[at+1],pixels[at]);
                        lightest=Math.Max(lightest,paper);
                        darkest=Math.Min(darkest,paper);
                    }
                double worst=inks.Select(c=>Light(c.R,c.G,c.B)).Min(ink=>ink>=lightest ? (ink+.05)/(lightest+.05) : ink<=darkest ? (darkest+.05)/(ink+.05) : 1);
                string said=worst.ToString("00.0",System.Globalization.CultureInfo.InvariantCulture)+" "+inks[0]+" "+name+": "+Said(words.Key).Split('\n')[0];
                Expect(worst>=7,"seven to one at least between a word and what is behind it: "+said);
            }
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
                // The software card may take four seconds to join: another program at work must not end the test.
                source=Process.Start(AppFiles.Hidden(AppFiles.Source,"--warp --size 480x270 --fps 15 --hud --seconds 8"));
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

        static Button RowButton(DependencyObject node) {
            var button=node as Button;
            if(button!=null && button.Name=="HideGame") return button;
            for(int i=0;i<VisualTreeHelper.GetChildrenCount(node);++i) {
                var child=RowButton(VisualTreeHelper.GetChild(node,i));
                if(child!=null) return child;
            }
            return null;
        }
        // The cross of a cover, laid out as in the window.
        static Button HideButton(Launcher launcher,Game item) {
            Button button=null;
            Tab(launcher,"LibraryTab");
            Host(launcher,(host,root)=>{
                var cover=Named<ListBox>(launcher,"Games").ItemContainerGenerator.ContainerFromItem(item);
                button=cover==null?null:RowButton(cover);
                Expect(button!=null && button.DataContext==item && button.ActualWidth>=26 && button.ActualHeight>=26,"hide button on the cover of "+item.Title);
            });
            return button;
        }
        // The pages, as the player uses them: their choices ticked, their buttons pressed.
        static T Named<T>(Launcher launcher,string name) where T:class { return (T)launcher.View.FindName(name); }
        static void Press(Launcher launcher,string name) { Named<Button>(launcher,name).RaiseEvent(new RoutedEventArgs(Button.ClickEvent)); }
        static bool Shown(Launcher launcher,string name) { return Named<FrameworkElement>(launcher,name).Visibility==Visibility.Visible; }
        static TabControl Pages(Launcher launcher) { return Named<TabControl>(launcher,"Pages"); }
        static bool At(Launcher launcher,string name) { return Pages(launcher).SelectedItem==Named<TabItem>(launcher,name); }
        static TabItem Tab(Launcher launcher,string name) {
            var tab=Named<TabItem>(launcher,name);
            launcher.Go(name);
            return tab;
        }
        static RadioButton Choice(Launcher launcher,string name) { return Named<RadioButton>(launcher,name); }
        static RadioButton Way(Launcher launcher,string route) {
            return Choice(launcher,route=="auto"?"WayAuto":route=="game"?"WayGame":"WayDepth");
        }
        static RadioButton Sharp(Launcher launcher,string level) {
            return Choice(launcher,level=="light"?"SharpLight":level=="exact"?"SharpExact":"SharpMaximum");
        }
        static RadioButton Runtime(Launcher launcher,CaptureMode mode) { return Choice(launcher,"ReShade"+mode); }
        static void Tick(RadioButton choice) { choice.IsChecked=true; }
        static string Note(Launcher launcher,RadioButton card) { return Named<TextBlock>(launcher,card.Name+"Note").Text; }
        static string Tip(FrameworkElement control) { return control.ToolTip.ToString(); }
        static List<ManagedRow> Rows(Launcher launcher,string name) {
            return Named<ItemsControl>(launcher,name).Items.Cast<ManagedRow>().ToList();
        }
        static IEnumerable<T> Inside<T>(DependencyObject node) where T:DependencyObject {
            for(int i=0;i<VisualTreeHelper.GetChildrenCount(node);++i) {
                var child=VisualTreeHelper.GetChild(node,i);
                if(child is T) yield return (T)child;
                foreach(var deeper in Inside<T>(child)) yield return deeper;
            }
        }
        // The very button of a line, once the list is laid out.
        static void PressRow(Launcher launcher,string list,ManagedRow row) {
            var rows=Named<ItemsControl>(launcher,list);
            rows.Measure(new Size(638,2000));
            rows.Arrange(new Rect(0,0,638,rows.DesiredSize.Height));
            rows.UpdateLayout();
            var button=Inside<Button>(rows).Single(b=>b.DataContext==row);
            Expect(button.ActualHeight>=28 && button.Content.ToString()==row.Action &&
                System.Windows.Automation.AutomationProperties.GetName(button)==row.Label,"a button that says what it does: "+row.Label);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        static void RenderPage(Launcher launcher,string tab,string path) {
            Tab(launcher,tab);
            Render(launcher,Path.Combine(AppFiles.Bin,path));
        }
        static void Save(FrameworkElement body,string path) {
            var bitmap=new RenderTargetBitmap((int)Math.Ceiling(body.ActualWidth),(int)Math.Ceiling(body.ActualHeight),96,96,PixelFormats.Pbgra32);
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
            foreach(var each in new[]{
                new[]{@"C:\Games\Dying Light\ph_ft\work",@"C:\Games","Dying Light"},
                new[]{@"C:\Games\Alpha",@"C:\Games","Alpha"},
                new[]{@"C:\XboxGames\Sub 2\Content\Engine\Binaries\Win64",@"C:\XboxGames\Sub 2\Content\Engine\Binaries\Win64","Sub 2"},
                new[]{@"C:\game",@"C:\game","game"}})
                Expect(Games.Called(each[0],each[1])==each[2],"a folder that says nothing takes the game's own: "+each[0]);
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
            var twoViews=Session.GameStart(alpha,true);
            Expect(twoViews.FileName==first && !twoViews.UseShellExecute && twoViews.Arguments=="-emulatestereo"
                && twoViews.WorkingDirectory==info.WorkingDirectory,"a game told to draw its own two views");
            Expect(Session.GameStart(alpha,true,5120,2880).Arguments=="-emulatestereo -windowed -ResX=5120 -ResY=2880 -ForceRes"
                && Session.GameStart(alpha,false,5120,2880).Arguments=="" && Session.GameStart(alpha,true,5120,0).Arguments=="-emulatestereo"
                && Session.GameStart(alpha,true,99999,2880).Arguments=="-emulatestereo","a game told to draw them larger than the screen");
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
            Expect((Game)Named<ListBox>(launcher,"Games").SelectedItem==beta && alpha.Local && !beta.Local &&
                !alpha.Official && alpha.Source=="Hors Steam","correct selection, source and calibration");
            Expect(((Button)launcher.View.FindName("Browse")).Content.ToString().Contains("Ajouter un dossier"),
                "folder picker available in French");
            var picker=Named<ListBox>(launcher,"Games");
            Expect(Rows(launcher,"FolderRows").Select(r=>r.Title).SequenceEqual(new[]{scratch,root}) && Rows(launcher,"HiddenRows").Count==0 &&
                Shown(launcher,"HiddenText") && At(launcher,"LibraryTab") && Shown(launcher,"GridPane") && !Shown(launcher,"TidyPane"),
                "every folder with its own line, behind the covers");
            Press(launcher,"Tidy");
            Expect(Shown(launcher,"TidyPane") && !Shown(launcher,"GridPane") && Named<Button>(launcher,"Tidy").Content.ToString()=="Revenir aux jaquettes","and one click away");
            if(preview) {
                Render(launcher,Path.Combine(AppFiles.Bin,"launcher-folders.png"));
                RenderPage(launcher,"LibraryTab","launcher-library-fr.png");
            }
            var hide=HideButton(launcher,alpha);
            Expect(System.Windows.Automation.AutomationProperties.GetName(hide).Contains("Masquer Alpha"),"localized row action");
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
            Expect(((TextBlock)launcher.View.FindName("Store")).Text=="3 jeux","visible game count");
            lib.Save(settings);
            lib=LibrarySettings.Load(settings,new Preferences());
            launcher=new Launcher(lib,catalog.List(),true,learnedFolder:learned);
            picker=Named<ListBox>(launcher,"Games");
            Expect(picker.Items.Count==3 && !picker.Items.Contains(alpha) && picker.SelectedItem==beta,
                "hidden installation survives a new scan and restart");
            var restore=Rows(launcher,"HiddenRows").Single();
            Expect(restore.Title==alpha.Title && restore.Detail==alpha.Root && restore.Action=="Réafficher" &&
                restore.Label=="Réafficher Alpha dans la bibliothèque" && Named<TextBlock>(launcher,"HiddenLabel").Text=="Jeux masqués (1)","restore by title");
            if(preview) { Tab(launcher,"LibraryTab"); Press(launcher,"Tidy"); Render(launcher,Path.Combine(AppFiles.Bin,"launcher-tidy-fr.png")); }
            else { Tab(launcher,"LibraryTab"); Press(launcher,"Tidy"); }
            PressRow(launcher,"HiddenRows",restore);
            Expect(Rows(launcher,"HiddenRows").Count==0,"its line leaves");
            Expect(picker.SelectedItem==alpha && picker.Items.Count==4 && lib.HiddenGames.Count==0 &&
                ((Slider)launcher.View.FindName("Strength")).Value==26 && alpha.Local,"restore game and settings");
            var filter=Named<TextBox>(launcher,"Search");
            filter.Text="Alpha";
            HideButton(launcher,alpha).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(picker.Items.Count==0 && filter.Text=="Alpha" && lib.Selected==beta.Key &&
                Shown(launcher,"EmptyLibrary") && Named<TextBlock>(launcher,"EmptyLibrary").Text=="Aucun jeu ne porte ce nom.",
                "removing the selected search result keeps the filter and selects the next game");
            filter.Clear();
            Expect(picker.Items.Count==3 && !picker.Items.Contains(alpha),"clearing the search keeps the game hidden");
            launcher.Busy(true);
            Expect(!Pages(launcher).IsEnabled && !Named<Border>(launcher,"DailyPane").IsEnabled && !Named<StackPanel>(launcher,"LibraryTools").IsEnabled,"nothing is changed during a session");
            launcher.Busy(false);
            PressRow(launcher,"FolderRows",Rows(launcher,"FolderRows").Single(r=>r.Title==root));
            Expect(Rows(launcher,"FolderRows").Single().Title==scratch,"the other folder keeps its line");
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
            // The engine started another log between the two stops.
            string log=Path.Combine(Path.GetTempPath(),"syplay-"+Guid.NewGuid().ToString("N")+".log"), previous=log+".previous";
            try {
                Expect(StartupHistory.Read(log,previous,"re9.exe").Stops==0,"no log yet");
                File.WriteAllText(log,stalled);
                Expect(StartupHistory.Read(log,previous,"re9.exe").Stops==1,"one log only");
                File.WriteAllText(previous,String.Concat(Enumerable.Repeat("2026-12-13 22:00:00  Depth route: picture 1\n",20000))+stalled);
                Expect(StartupHistory.Read(log,previous,"re9.exe").Repeated,"what the last log ends with still counts");
                File.WriteAllText(log,String.Concat(Enumerable.Repeat("2026-12-13 23:00:00  Depth route: picture 1\n",20000))+stalled);
                Expect(StartupHistory.Read(log,previous,"re9.exe").Stops==1,"a long log is enough by itself");
            } finally { File.Delete(log); File.Delete(previous); }
        }
        static bool GlassesVisible(Launcher launcher) {
            return Shown(launcher,"ShutterPane");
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
        static IEnumerable<string> WordsOf(DependencyObject node) {
            var text=node as TextBlock;
            if(text!=null) yield return text.Text;
            var content=node as ContentControl;
            if(content!=null && content.Content is string) yield return (string)content.Content;
            foreach(var child in LogicalTreeHelper.GetChildren(node).OfType<DependencyObject>())
                foreach(var inside in WordsOf(child)) yield return inside;
        }
        static void RenderConsent(LeapConsent consent,string path) {
            var root=(FrameworkElement)consent.View.Content;
            var host=new Border{Background=consent.View.Background,Width=consent.View.Width,Resources=consent.View.Resources};
            System.Windows.Documents.TextElement.SetForeground(host,consent.View.Foreground);
            System.Windows.Documents.TextElement.SetFontSize(host,consent.View.FontSize);
            System.Windows.Documents.TextElement.SetFontFamily(host,consent.View.FontFamily);
            consent.View.Content=null;
            host.Child=root;
            host.Measure(new Size(consent.View.Width,2000));
            host.Arrange(new Rect(0,0,consent.View.Width,host.DesiredSize.Height));
            host.UpdateLayout();
            Expect(root.ActualHeight>=300 && root.ActualHeight<700,"the warning fits a screen: "+root.ActualHeight);
            var bitmap=new RenderTargetBitmap((int)consent.View.Width,(int)Math.Ceiling(host.ActualHeight),96,96,PixelFormats.Pbgra32);
            bitmap.Render(host);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using(var file=File.Create(path)) encoder.Save(file);
            host.Child=null;
            consent.View.Content=root;
        }
        // The Leap Motion's preparation. SyPlayLeap writes to a real device: here a list of answers stands in for
        // it, and nothing in these checks may start it (LeapTool.Real is off from the first line of Main).
        static void LeapChecks(Games catalog,string scratch,bool preview) {
            Expect(!LeapTool.Real,"the checks never start SyPlayLeap");
            Expect(AppFiles.LeapTool==Path.Combine(AppFiles.Bin,"SyPlayLeap.exe"),"the tool beside the engine");
            // What the launcher does by itself, from the tool's word and whether it already tried.
            Expect(LeapTool.Next("stock new",false)==LeapStep.Ask && LeapTool.Next("stock new",true)==LeapStep.Ask,
                   "a Leap never accepted is asked about");
            Expect(LeapTool.Next("stock failed",false)==LeapStep.Ask && LeapTool.Next("stock failed",true)==LeapStep.Ask,
                   "after a failure only the player asks again");
            Expect(LeapTool.Next("stock accepted",false)==LeapStep.Prepare,"an accepted Leap is prepared by itself");
            Expect(LeapTool.Next("stock accepted",true)==LeapStep.Nothing,"once only");
            Expect(LeapTool.Next("busy",false)==LeapStep.Wait && LeapTool.Next("busy",true)==LeapStep.Wait,"another copy at work is waited for");
            foreach(string other in new[]{"absent","ready","emitting","several","stock unsupported","stock blocked","","anything else"})
                Expect(LeapTool.Next(other,false)==LeapStep.Nothing && LeapTool.Next(other,true)==LeapStep.Nothing,"nothing to do: "+other);
            Expect(LeapTool.Words("stock unsupported")=="This Leap Motion model is not supported" &&
                   LeapTool.Words("stock blocked")=="Close the Leap Motion software, then try again" &&
                   LeapTool.Words("stock failed")=="Leap Motion preparation failed · Prepare it again when ready" &&
                   LeapTool.Words("several")=="Plug in a single Leap Motion" &&
                   LeapTool.Words("stock new")=="Leap Motion needs preparation · Flat view","the tool's words in the player's");
            foreach(string other in new[]{"absent","ready","emitting","stock accepted","busy",""})
                Expect(LeapTool.Words(other)==null,"the engine's line is kept: "+other);
            Expect(LeapTool.Offer("stock new") && LeapTool.Offer("stock failed") && LeapTool.Offer("stock accepted") &&
                   LeapTool.Offer("stock blocked") && !LeapTool.Offer("stock unsupported") && !LeapTool.Offer("several") &&
                   !LeapTool.Offer("ready") && !LeapTool.Offer("emitting") && !LeapTool.Offer("absent") && !LeapTool.Offer("busy"),
                   "the button is there for a Leap that can be prepared");
            var keys=new List<string>{"Prepare Leap Motion…","Writing to the Leap Motion · Do not unplug it","Leap Motion ready",
                "Leap Motion did not come back · Unplug it, plug it in again · See SHUTTER.md",
                "I have read this and I accept the risk","Prepare","Cancel"};
            foreach(string state in new[]{"stock new","stock failed","stock unsupported","stock blocked","several"}) keys.Add(LeapTool.Words(state));
            keys.AddRange(LeapTool.Warning);
            foreach(string key in keys)
                Expect(Locale.Text(key,true)!=key && Locale.Text(key,false)==key,"in French too: "+key);
            // The warning says what the design fixed.
            string warning=string.Join("\n",LeapTool.Warning);
            foreach(string must in new[]{"Prepare this Leap Motion for shutter glasses","(9 KB)","free firmware slot",
                    "not endorsed by the device's maker","one Leap Motion Controller (2013 model, firmware 1.7.0)","Yours may differ",
                    "erased for good","starts on its maker's firmware","in about ten seconds","Do not unplug it while it is being written",
                    "very first milliseconds","SPI clip","factory registers is kept on this PC first","You do this at your own risk"})
                Expect(warning.Contains(must),"the warning says: "+must);

            // The tool's last line and exit code, read from a program that pretends to be it.
            string self=System.Reflection.Assembly.GetExecutingAssembly().Location;
            int started=LeapTool.Started;
            var pretended=LeapTool.Run(self,"--pretend-leap 3");
            Expect(pretended.Key==3 && pretended.Value=="failed: pretended" && LeapTool.Started==started+1,
                   "exit code and last line: "+pretended.Key+" "+pretended.Value);
            var none=LeapTool.Run(Path.Combine(scratch,"no such tool.exe"),"state");
            Expect(none.Key==4 && none.Value=="absent" && LeapTool.Started==started+1,"a missing tool is as no Leap Motion");
            string named=Path.Combine(scratch,"named","SyPlayLeap.exe");
            Directory.CreateDirectory(Path.GetDirectoryName(named));
            File.Copy(self,named);
            var real=LeapTool.Run(named,"--pretend-leap 0");
            Expect(real.Key==4 && real.Value=="absent" && LeapTool.Started==started+1,"nothing of that name is started by the checks");
            var asked=LeapTool.Run("state");
            Expect(asked.Key==4 && asked.Value=="absent" && LeapTool.Started==started+1,"nor the one beside the engine");
            foreach(string words in new[]{"","prepare --checks-only","report","prepare --accept --checks-only","state x"}) {
                string unknown=words;
                Refuses(()=>LeapTool.Run(unknown),"only three commands are ever given: "+unknown);
            }
            Expect(LeapTool.Started==started+1,"refused before anything starts");

            // A launcher drawn for the checks, with a tool made of answers.
            var asks=new List<string>();
            var warnings=new List<string>();
            string leap="stock new", after="ready", last="ready", during=null, engineSays=null;
            int code=0;
            bool accept=false, pressable=true, holds=false, holdsTwice=true;
            var lib=LibrarySettings.Load(Path.Combine(scratch,"leap-library.json"),new Preferences{Language="en"});
            var launcher=new Launcher(lib,catalog.List(),true,msg=>{ warnings.Add(msg); return accept; });
            var button=(Button)launcher.View.FindName("PrepareLeap");
            var line=(TextBlock)launcher.View.FindName("State");
            Action press=()=>button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Func<string,int> count=what=>asks.Count(a=>a==what);
            Func<int> writes=()=>asks.Count(a=>a!="state");
            Expect(button.Visibility==Visibility.Collapsed,"no button before glasses are chosen");
            launcher.leapRun=arguments=>{
                asks.Add(arguments);
                if(arguments=="state") return new KeyValuePair<int,string>(0,leap);
                // While it writes: said, the button cannot be pressed again, and the engine's words do not hide it.
                pressable=button.IsEnabled;
                if(engineSays!=null) launcher.CardUpdate("leap:"+engineSays);
                during=line.Text;
                if(holds) holdsTwice=launcher.LeapKeepsOpen() && !launcher.LeapKeepsOpen();
                leap=after;
                return new KeyValuePair<int,string>(code,last);
            };
            ((ComboBox)launcher.View.FindName("Target")).SelectedIndex=1;
            SelectGlasses(launcher);
            Expect(count("state")>=1 && writes()==0,"choosing the glasses asks the tool what is plugged in");
            Expect(button.Visibility==Visibility.Visible && button.IsEnabled &&
                   button.Content.ToString()=="Prepare Leap Motion…","a Leap never accepted: the button");
            Render(launcher,Path.Combine(scratch,"leap-prepare.png"));
            if(preview) File.Copy(Path.Combine(scratch,"leap-prepare.png"),Path.Combine(AppFiles.Bin,"launcher-leap-prepare.png"),true);
            launcher.CardUpdate("leap:unprepared");
            Expect(writes()==0 && warnings.Count==0 && line.Text=="Leap Motion needs preparation · Flat view",
                   "the engine's word asks again, and nothing is written without the player");
            press();
            Expect(warnings.Count==1 && writes()==0 && button.Visibility==Visibility.Visible,"warning refused: nothing");
            Expect(warnings[0].Contains("SPI clip") && warnings[0].Contains("You do this at your own risk"),"the warning is what is shown");
            accept=true;
            engineSays="no Leap Motion is plugged in";
            press();
            Expect(warnings.Count==2 && count("prepare --accept")==1 && writes()==1,"warning accepted: prepared once, with the agreement");
            Expect(during=="Writing to the Leap Motion · Do not unplug it" && !pressable,"said while it writes");
            Expect(button.Visibility==Visibility.Collapsed && line.Text=="Leap Motion ready","and when it is ready");
            engineSays=null;
            launcher.CardUpdate("leap:ready");
            Expect(line.Text=="Leap Motion synchronized" && writes()==1,"the engine takes it from there");

            // Accepted before: prepared by itself, once for each time it is seen as its maker made it.
            asks.Clear();
            leap=after="stock accepted"; code=2; last="refused: the Leap Motion did not shake hands";
            launcher.CardUpdate("leap:unprepared");
            Expect(count("prepare")==1 && writes()==1 && warnings.Count==2,"an accepted Leap is prepared without a click or a warning");
            Expect(line.Text=="Leap Motion preparation failed · Prepare it again when ready" &&
                   button.Visibility==Visibility.Visible && button.IsEnabled,"refused: said, and left to the player");
            launcher.CardUpdate("leap:unprepared");
            launcher.CardUpdate("leap:being set");
            launcher.CardUpdate("leap:unprepared");
            Expect(writes()==1,"no second try by itself");
            press();
            Expect(count("prepare")==2 && writes()==2 && warnings.Count==2,"the player asks again: no warning twice for the same agreement");
            launcher.CardUpdate("leap:ready");
            launcher.CardUpdate("leap:unprepared");
            Expect(count("prepare")==3 && writes()==3,"unplugged and plugged in again: once more");
            launcher.CardUpdate("leap:no Leap Motion is plugged in");
            code=0; last="ready"; after="ready";
            launcher.CardUpdate("leap:unprepared");
            Expect(count("prepare")==4 && line.Text=="Leap Motion ready" && button.Visibility==Visibility.Collapsed,"and it goes well");

            // A failure is kept by the tool: nothing goes by itself after it.
            asks.Clear();
            leap="stock accepted"; after="stock failed"; code=1; last="failed: the Leap Motion is back on its maker's firmware";
            launcher.CardUpdate("leap:unprepared");
            Expect(writes()==1 && line.Text=="Leap Motion preparation failed · Prepare it again when ready" &&
                   button.Visibility==Visibility.Visible && button.IsEnabled,"a failure is said, with the button");
            launcher.CardUpdate("leap:no Leap Motion is plugged in");
            launcher.CardUpdate("leap:unprepared");
            Expect(writes()==1,"after a failure nothing is written by itself, plugged in again or not");
            accept=false;
            press();
            Expect(warnings.Count==3 && writes()==1,"the button opens the warning again");
            accept=true; code=5; last="unknown: the Leap Motion did not come back"; after="absent";
            press();
            Expect(count("prepare --accept")==1 && writes()==2 &&
                   line.Text=="Leap Motion did not come back · Unplug it, plug it in again · See SHUTTER.md","the grave case is told");

            // The other words of the tool.
            asks.Clear();
            foreach(string state in new[]{"stock unsupported","stock blocked","several"}) {
                leap=state;
                launcher.CardUpdate("leap:unprepared");
                Expect(line.Text==LeapTool.Words(state) && writes()==0 &&
                       (button.Visibility==Visibility.Visible)==(state=="stock blocked"),"said: "+state);
            }
            leap="busy";
            launcher.CardUpdate("leap:unprepared");
            Expect(line.Text=="Writing to the Leap Motion · Do not unplug it" && writes()==0,"another copy of the tool is at work");
            leap="absent";
            launcher.CardUpdate("leap:unprepared");
            Expect(line.Text=="Leap Motion needs preparation · Flat view" && writes()==0 && button.Visibility==Visibility.Collapsed,
                   "no tool, or no word from it: as before");
            ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            leap="stock new";
            launcher.CardUpdate("leap:unprepared");
            Expect(button.Content.ToString()=="Préparer le Leap Motion…" && line.Text=="Leap Motion à préparer · Image à plat","in French");
            ((Button)launcher.View.FindName("OtherOutputs")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(button.Visibility==Visibility.Collapsed,"no button on another output");

            // The warning itself: nothing goes on until its box is ticked.
            foreach(bool french in new[]{false,true}) {
                bool fr=french;
                var consent=new LeapConsent(launcher.View,key=>Locale.Text(key,fr));
                var words=WordsOf((DependencyObject)consent.View.Content).ToList();
                foreach(string key in LeapTool.Warning) Expect(words.Contains(Locale.Text(key,fr)),"the warning shows: "+key);
                Expect(!consent.Prepare.IsEnabled && consent.Read.IsChecked!=true && !consent.Accepted,"Prepare waits for the box");
                consent.Prepare.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                Expect(!consent.Accepted,"and does nothing before it");
                consent.Read.IsChecked=true;
                consent.Read.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                Expect(consent.Prepare.IsEnabled,"ticked: Prepare can be pressed");
                RenderConsent(consent,Path.Combine(scratch,"leap-warning"+(fr?"-fr":"")+".png"));
                if(preview) File.Copy(Path.Combine(scratch,"leap-warning"+(fr?"-fr":"")+".png"),
                                      Path.Combine(AppFiles.Bin,"launcher-leap-warning"+(fr?"-fr":"")+".png"),true);
                consent.Read.IsChecked=false;
                consent.Read.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                Expect(!consent.Prepare.IsEnabled,"unticked: it waits again");
                consent.Cancel.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                Expect(!consent.Accepted,"Cancel accepts nothing");
                consent=new LeapConsent(launcher.View,key=>Locale.Text(key,fr));
                consent.Read.IsChecked=true;
                consent.Read.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                consent.Prepare.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                Expect(consent.Accepted,"read, ticked, Prepare: accepted");
            }

            // A launcher drawn for the checks with no tool given: never a process, never a window to answer.
            started=LeapTool.Started;
            var bare=new Launcher(LibrarySettings.Load(Path.Combine(scratch,"leap-bare.json"),new Preferences{Language="en"}),catalog.List(),true);
            ((ComboBox)bare.View.FindName("Target")).SelectedIndex=1;
            SelectGlasses(bare);
            bare.CardUpdate("leap:unprepared");
            Expect(LeapTool.Started==started && ((Button)bare.View.FindName("PrepareLeap")).Visibility==Visibility.Collapsed &&
                   ((TextBlock)bare.View.FindName("State")).Text=="Leap Motion needs preparation · Flat view",
                   "a bare test launcher never starts the tool");
            Expect(!bare.LeapKeepsOpen(),"nothing being written: the window may close");

            // Closing while it writes: the tool is never stopped; the window waits for it, once.
            var closing=new Launcher(LibrarySettings.Load(Path.Combine(scratch,"leap-closing.json"),new Preferences{Language="en"}),
                                     catalog.List(),true,msg=>true);
            button=(Button)closing.View.FindName("PrepareLeap");
            line=(TextBlock)closing.View.FindName("State");
            asks.Clear();
            leap="stock accepted"; after="ready"; code=0; last="ready"; holds=true; holdsTwice=false;
            closing.leapRun=arguments=>{
                asks.Add(arguments);
                if(arguments=="state") return new KeyValuePair<int,string>(0,leap);
                holdsTwice=closing.LeapKeepsOpen() && !closing.LeapKeepsOpen();
                leap=after;
                return new KeyValuePair<int,string>(code,last);
            };
            ((ComboBox)closing.View.FindName("Target")).SelectedIndex=1;
            SelectGlasses(closing);
            Expect(writes()==1 && holdsTwice,"asked to close while writing: it waits; asked again, it lets the tool finish alone");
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
            Expect(button("Play").IsEnabled && Shown(launcher,"RemovePane"),"UI ready after installation");
            Expect(Addon.Hash(dxgi)==Addon.Full && Addon.Hash(addon)==Addon.Hash(AppFiles.Plugin) &&
                   File.ReadAllText(ini).Contains("Bridge=main") && File.Exists(receipt),"complete setup");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-prepared.png"));
            string parkedRuntime=Path.Combine(dir,Addon.InactiveRuntime);
            string parkedCapture=Path.Combine(dir,Addon.InactiveCapture);
            string initialProof=Addon.Hash(receipt), initialIni=Addon.Hash(ini);
            Action<int> pause=index=>{
                Expect(Shown(launcher,"StartupPane") && Named<TextBlock>(launcher,"StartupName").Text=="Diagnostic du démarrage","startup diagnostics offered");
                Press(launcher,index==0?"PauseAll":"PauseCapture");
            };
            if(preview) RenderPage(launcher,"SetupTab","launcher-setup-fr.png");
            accept=false;
            pause(0);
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
            pause(0);
            Expect(Addon.Inspect(game.Exe)==Check.RuntimePaused && !File.Exists(dxgi) &&
                   Addon.Hash(parkedRuntime)==Addon.Full && File.Exists(addon),"pause only the runtime");
            Expect(!Shown(launcher,"StartupPane"),"already paused: nothing more to pause on the page");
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
            pause(1);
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
            Expect(Addon.Hash(AppFiles.ReShade691)==Addon.Full691,"verified ReShade 6.9.1");
            Func<CaptureMode,RadioButton> choice=mode=>Runtime(launcher,mode);
            Action<CaptureMode> choose=mode=>Tick(choice(mode));
            string prior=Environment.GetEnvironmentVariable("SYPLAY_TEST_PRE_MODES");
            if(!String.IsNullOrEmpty(prior)) {
                Expect(Addon.Hash(prior)==Addon.BeforeModes,"verified pre-modes fixture");
                File.Copy(prior,addon,true);
                File.WriteAllText(receipt,File.ReadAllText(receipt).Replace(Addon.Hash(AppFiles.Plugin),Addon.BeforeModes));
                Expect(Addon.Inspect(game.Exe)==Check.Installed,"no upgrade required in Standard");
            }
            pause(0);
            var oldMode=Addon.Owned(dir);
            Expect(oldMode.Mode==CaptureMode.Standard && choice(CaptureMode.Standard).IsChecked==true,"paused Standard");
            accept=false;
            choose(CaptureMode.Compatibility);
            Expect(dialog.Contains("6.9.1") && dialog.Contains(game.Exe) && Addon.Hash(parkedRuntime)==Addon.Full,
                   "cancelled change leaves the paused runtime intact");
            Expect(choice(CaptureMode.Standard).IsChecked==true && choice(CaptureMode.Compatibility).IsChecked==false,
                   "and the page shows again what is really there");
            using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                Refuses(()=>Addon.ChangeMode(game,Check.RuntimePaused,CaptureMode.Compatibility,oldMode),"busy switch");
            accept=true;
            choose(CaptureMode.Compatibility);
            var profile=library.Profiles[game.SteamId];
            Expect(Addon.Inspect(game.Exe)==Check.RuntimePaused && !File.Exists(dxgi) && Addon.Hash(parkedRuntime)==Addon.Full691 &&
                Addon.Hash(ini)==initialIni && Addon.Hash(addon)==Addon.Hash(AppFiles.Plugin) &&
                choice(CaptureMode.Compatibility).IsChecked==true && !profile.WorkingMode.HasValue,"switch while paused");
            Refuses(()=>Addon.ChangeMode(game,Check.RuntimePaused,CaptureMode.CaptureOnly,oldMode),"stale mode confirmation");
            Expect(!profile.RememberMode(game.Exe,CaptureMode.Compatibility),"no learning while paused");
            click("Fix");
            Expect(Addon.Hash(dxgi)==Addon.Full691 && Addon.Inspect(game.Exe)==Check.Installed,"explicit resume in 6.9.1");
            Expect(!profile.RememberMode(unknown.Exe,CaptureMode.Compatibility) &&
                   !profile.RememberMode(game.Exe,CaptureMode.Standard),"ignore other executables and stale sessions");
            choose(CaptureMode.CaptureOnly);
            Expect(Addon.Hash(dxgi)==Addon.Full691 && Addon.Hash(ini)==initialIni &&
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
                Named<TextBlock>(launcher,"ReShadeText").Text.EndsWith("Dernier mode qui a marché : Capture seule.",StringComparison.Ordinal) && choice(CaptureMode.Standard).IsChecked==true,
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
                Named<ListBox>(launcher,"Games").SelectedItem=unknown;
                Named<ListBox>(launcher,"Games").SelectedItem=game;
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

            string current=Addon.Hash(AppFiles.Plugin);
            Expect(!Addon.Behind(current) && !Addon.Behind(null) && !Addon.Behind(new string('A',64)),"the capture shipped here is the current one");
            foreach(string hash in new[]{Addon.Release030,Addon.LocalSmallPass,Addon.LocalDepth,Addon.Release057,Addon.Release058,Addon.Release0516,
                    Addon.Release0517,Addon.Release0518,Addon.Release0519,Addon.Release0520,Addon.Release060,Addon.Release062,Addon.Release063,Addon.Release064,Addon.Release065,Addon.Release066,Addon.Release068,Addon.Release069,Addon.Release0610,Addon.Release0611,Addon.Release0612})
                Expect(Addon.Behind(hash)==(hash!=current),"behind once it is no longer the one shipped here: "+hash.Substring(0,8));
            Action<string> choosing=route=>{
                ReliefRoute.Choose(library.Profiles[game.Key],route);
                Named<ListBox>(launcher,"Games").SelectedItem=unknown;
                Named<ListBox>(launcher,"Games").SelectedItem=game;
            };
            Func<string> state=()=>((TextBlock)launcher.View.FindName("State")).Text;
            foreach(string env in new[]{"SYPLAY_TEST_0612","SYPLAY_TEST_0611","SYPLAY_TEST_0610","SYPLAY_TEST_069","SYPLAY_TEST_068","SYPLAY_TEST_066","SYPLAY_TEST_065","SYPLAY_TEST_064","SYPLAY_TEST_063","SYPLAY_TEST_062","SYPLAY_TEST_060","SYPLAY_TEST_0520","SYPLAY_TEST_0519","SYPLAY_TEST_0518","SYPLAY_TEST_0517","SYPLAY_TEST_0516","SYPLAY_TEST_058","SYPLAY_TEST_057","SYPLAY_TEST_056","SYPLAY_TEST_054","SYPLAY_TEST_052","SYPLAY_TEST_051","SYPLAY_TEST_050","SYPLAY_TEST_040","SYPLAY_TEST_030","SYPLAY_TEST_LOCAL_SMALL","SYPLAY_TEST_LOCAL_DEPTH",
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
                string expectedHash=env=="SYPLAY_TEST_057"?Addon.Release057:
                    env=="SYPLAY_TEST_0612"?Addon.Release0612:
                    env=="SYPLAY_TEST_0611"?Addon.Release0611:
                    env=="SYPLAY_TEST_0610"?Addon.Release0610:
                    env=="SYPLAY_TEST_069"?Addon.Release069:
                    env=="SYPLAY_TEST_068"?Addon.Release068:
                    env=="SYPLAY_TEST_066"?Addon.Release066:
                    env=="SYPLAY_TEST_065"?Addon.Release065:
                    env=="SYPLAY_TEST_064"?Addon.Release064:
                    env=="SYPLAY_TEST_063"?Addon.Release063:
                    env=="SYPLAY_TEST_062"?Addon.Release062:
                    env=="SYPLAY_TEST_060"?Addon.Release060:
                    env=="SYPLAY_TEST_0520"?Addon.Release0520:
                    env=="SYPLAY_TEST_0519"?Addon.Release0519:
                    env=="SYPLAY_TEST_0518"?Addon.Release0518:
                    env=="SYPLAY_TEST_0517"?Addon.Release0517:
                    env=="SYPLAY_TEST_0516"?Addon.Release0516:
                    env=="SYPLAY_TEST_058"?Addon.Release058:
                    env=="SYPLAY_TEST_056"?Addon.Release055:
                    env=="SYPLAY_TEST_054"?Addon.Release054:
                    env=="SYPLAY_TEST_052"?Addon.Release052:
                    env=="SYPLAY_TEST_051"?Addon.Release051:
                    env=="SYPLAY_TEST_050"?Addon.Release050:
                    env=="SYPLAY_TEST_040"?Addon.Release040:
                    env=="SYPLAY_TEST_030"?Addon.Release030:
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
                    if(expectedHash==current) {
                        Expect(!before.Outdated && !before.DiagnosticUpdate,"the current capture has nothing to update");
                        click("Remove");
                        clean();
                        continue;
                    }
                    Expect(Addon.Inspect(game.Exe)==Check.Installed && before.CanPause && before.Outdated &&
                        before.Mode==mode && before.DiagnosticUpdate!=compatible,"existing game can play, pause or update");
                    // In two eyes the current capture is needed: the game's button becomes the update, with the same confirmation.
                    choosing(ReliefRoute.Game);
                    Expect(button("Play").Visibility==Visibility.Collapsed && button("Fix").Visibility==Visibility.Visible &&
                        button("Fix").Content.ToString()=="Mettre à jour le capteur" && !button("Shortcut").IsEnabled &&
                        state()=="Les deux yeux du jeu demandent le capteur actuel.","two eyes wait for the current capture: "+state());
                    accept=false;
                    click("Fix");
                    Expect(dialog.Contains("DirectX 12") && Addon.Hash(addon)==expectedHash,"declined in two eyes: the capture stays");
                    choosing(ReliefRoute.Depth);
                    Expect(button("Play").Visibility==Visibility.Visible && button("Play").IsEnabled && button("Fix").Visibility==Visibility.Collapsed &&
                        state().EndsWith("Une mise à jour du capteur t’attend dans Installation.",StringComparison.Ordinal)!=compatible,"in depth the game plays as before: "+state());
                    if(compatible) {
                        choosing(ReliefRoute.Game);
                        accept=true;
                        click("Fix");
                        Expect(Addon.Hash(addon)==current && Addon.Hash(dxgi)==expectedRuntime && File.ReadAllText(receipt)==expectedProof &&
                            button("Play").IsEnabled && button("Fix").Visibility==Visibility.Collapsed,"an exempted capture is updated for the two eyes");
                        // Back to the earlier one for what follows.
                        File.Copy(preReport,addon,true);
                        File.WriteAllText(receipt,expectedProof.Replace(current,expectedHash));
                        choosing(ReliefRoute.Depth);
                    }
                    Named<ListBox>(launcher,"Games").SelectedItem=unknown;
                    Named<ListBox>(launcher,"Games").SelectedItem=game;
                    Func<Button> optional=()=>{
                        bool offered=Shown(launcher,"UpdatePane");
                        Expect(offered==Object.Equals(Named<TabItem>(launcher,"SetupTab").Tag,"waiting"),"the Setup page is marked when something waits there");
                        return offered ? Named<Button>(launcher,"UpdateCapture") : null;
                    };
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
                    Expect(optional()!=null,"the update waits on the page");
                    if(preview) RenderPage(launcher,"SetupTab","launcher-manage-update-fr.png");
                    optional().RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    Expect(dialog.Contains("DirectX 12") && Addon.Hash(addon)==expectedHash,
                        "declined diagnostic leaves sensor intact");
                    using(File.Open(addon,FileMode.Open,FileAccess.Read,FileShare.Read))
                        Refuses(()=>Addon.UpdateDiagnostics(game,before),"busy diagnostic update");
                    accept=true;
                    optional().RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    Expect(optional()==null && Addon.Owned(dir).Mode==mode && Addon.Hash(dxgi)==expectedRuntime &&
                        Addon.Hash(ini)==initialIni && File.ReadAllText(receipt)==expectedProof &&
                        Addon.Hash(addon)==Addon.Hash(AppFiles.Plugin),"optional update preserves mode, runtime and ini");
                    Refuses(()=>Addon.UpdateDiagnostics(game,before),"stale diagnostic update");
                    click("Remove");
                    clean();
                }
            }
            // A game prepared by 0.5.21 or earlier keeps ReShade 6.9.0 until its player says so.
            string earlierRuntime=Environment.GetEnvironmentVariable("SYPLAY_TEST_RESHADE690")??"";
            if(earlierRuntime=="" && !AppFiles.Packaged)
                earlierRuntime=Path.Combine(Path.GetDirectoryName(AppFiles.ReShade691),"ReShade64-6.9.0.dll");
            if(!File.Exists(earlierRuntime)) Console.WriteLine("    NOT DONE: the update from ReShade 6.9.0, whose file is not there");
            else {
                Expect(Addon.Hash(earlierRuntime)==Addon.Full69,"authenticated ReShade 6.9.0");
                string oldCapture=Environment.GetEnvironmentVariable("SYPLAY_TEST_0520");
                choosing(ReliefRoute.Depth);
                foreach(CaptureMode mode in new[]{CaptureMode.Compatibility,CaptureMode.CaptureOnly})
                foreach(bool expandedIni in new[]{false,true})
                foreach(bool bothOld in new[]{false,true}) {
                    if(bothOld && String.IsNullOrEmpty(oldCapture)) continue;
                    Addon.Install(game,Check.MissingReShade,mode);
                    string freshProof=File.ReadAllText(receipt);
                    if(expandedIni) File.AppendAllText(ini,"\r\n[INPUT]\r\nKeyOverlay=36\r\n\r\n[STYLE]\r\nFontSize=14\r\n");
                    string settings=Addon.Hash(ini);
                    Action age=()=>{
                        File.Copy(earlierRuntime,dxgi,true);
                        string aged=freshProof.Replace(Addon.Full691,Addon.Full69);
                        if(bothOld) { File.Copy(oldCapture,addon,true); aged=aged.Replace(current,Addon.Hash(oldCapture)); }
                        File.WriteAllText(receipt,aged);
                    };
                    age();
                    string agedProof=File.ReadAllText(receipt), agedCapture=Addon.Hash(addon);
                    var held=Addon.Owned(dir);
                    Expect(Addon.Inspect(game.Exe)==Check.Installed && held!=null && held.Mode==mode && held.CanPause && held.RuntimeOutdated &&
                        held.Outdated==bothOld,"a game on 6.9.0 is recognised as it is");
                    choosing(ReliefRoute.Depth);
                    Expect(button("Play").IsEnabled && button("Play").Visibility==Visibility.Visible && button("Fix").Visibility==Visibility.Collapsed &&
                        state().EndsWith(bothOld?"\nUne mise à jour du capteur t’attend dans Installation.":"\nUne mise à jour de ReShade t’attend dans Installation.",StringComparison.Ordinal),
                        "it plays, and says what waits: "+state());
                    Reopen(launcher);
                    Expect(Shown(launcher,"UpdatePane") && "waiting".Equals(Named<TabItem>(launcher,"SetupTab").Tag) &&
                        Named<TextBlock>(launcher,"UpdateText").Text=="ReShade 6.9.0 devient 6.9.1. Tes réglages seront conservés." &&
                        Named<Button>(launcher,"UpdateCapture").Content.ToString()==(bothOld?"Mettre à jour le capteur":"Mettre à jour ReShade") &&
                        Named<TextBlock>(launcher,"ReShadeText").Text.StartsWith("ReShade 6.9.0.",StringComparison.Ordinal),"the page offers the update");
                    if(preview && !bothOld && !expandedIni && mode==CaptureMode.Compatibility)
                        RenderPage(launcher,"SetupTab","launcher-manage-reshade-fr.png");
                    accept=false;
                    Press(launcher,"UpdateCapture");
                    Expect(dialog.Contains("6.9.1") && dialog.Contains(game.Exe) && Addon.Hash(dxgi)==Addon.Full69 && File.ReadAllText(receipt)==agedProof,
                        "declined: 6.9.0 stays");
                    foreach(string busy in new[]{addon,dxgi})
                        using(File.Open(busy,FileMode.Open,FileAccess.Read,FileShare.Read))
                            Refuses(()=>Addon.UpdateDiagnostics(game,held),"busy update of ReShade");
                    Expect(Addon.Hash(dxgi)==Addon.Full69 && Addon.Hash(addon)==agedCapture && File.ReadAllText(receipt)==agedProof &&
                        Addon.Hash(ini)==settings && Directory.GetFiles(dir,"*.bak").Length==0,"a refused update leaves everything as it was");
                    // Paused with it, and changed of mode while paused: it goes on, then leaves with the mode.
                    Addon.ChangePause(game,Check.Installed,Check.RuntimePaused,held);
                    var resting=Addon.Owned(dir);
                    Expect(Addon.Inspect(game.Exe)==Check.RuntimePaused && resting.Mode==mode && !resting.RuntimeOutdated &&
                        Addon.Hash(parkedRuntime)==Addon.Full69,"6.9.0 can be paused, and nothing is offered meanwhile");
                    Addon.ChangePause(game,Check.RuntimePaused,Check.Installed,resting);
                    Expect(Addon.Hash(dxgi)==Addon.Full69 && Addon.Owned(dir).RuntimeOutdated,"and resumed as it was");
                    accept=true;
                    Reopen(launcher);
                    Press(launcher,"UpdateCapture");
                    var renewed=Addon.Owned(dir);
                    // Settings ReShade has since written in are the player's from then on, as with a change of mode.
                    string renewedProof=expandedIni ? freshProof.Substring(0,freshProof.LastIndexOf('\n')+1)+"-" : freshProof;
                    Expect(Addon.Hash(dxgi)==Addon.Full691 && Addon.Hash(addon)==current && File.ReadAllText(receipt)==renewedProof &&
                        Addon.Hash(ini)==settings && renewed.Mode==mode && !renewed.RuntimeOutdated && !renewed.Outdated &&
                        Directory.GetFiles(dir,"*.bak").Length==0,"one update brings ReShade 6.9.1, the capture and the receipt, and keeps the settings");
                    Expect(!Shown(launcher,"UpdatePane") && Named<TextBlock>(launcher,"ReShadeText").Text.StartsWith("ReShade 6.9.1.",StringComparison.Ordinal) &&
                        !state().Contains("disponible"),"and nothing waits any more: "+state());
                    Refuses(()=>Addon.UpdateDiagnostics(game,held),"stale update of ReShade");
                    Refuses(()=>Addon.UpdateDiagnostics(game,renewed),"nothing to update");
                    // Its other ways out: another mode, or the removal.
                    age();
                    Addon.ChangeMode(game,Check.Installed,CaptureMode.Standard,Addon.Owned(dir));
                    Expect(Addon.Hash(dxgi)==Addon.Full && !Addon.Owned(dir).RuntimeOutdated && Addon.Hash(ini)==settings,"6.9.0 leaves for Standard");
                    Addon.ChangeMode(game,Check.Installed,mode,Addon.Owned(dir));
                    age();
                    Addon.Remove(game,Addon.Owned(dir));
                    Expect(!File.Exists(dxgi) && !File.Exists(addon) && File.Exists(ini)==expandedIni,"6.9.0 is removed as SyPlay3D's own");
                    if(expandedIni) File.Delete(ini);
                    clean();
                }
                // Someone else's 6.9.0, or one shared since with another add-on, is theirs to update.
                File.Copy(earlierRuntime,dxgi);
                Expect(Addon.Inspect(game.Exe)==Check.CanInstall,"a player's own 6.9.0 is still accepted");
                File.WriteAllText(ini,"[SJ3D]\r\nBridge=main\r\n");
                Addon.Install(game,Check.CanInstall);
                Expect(!Addon.Owned(dir).RuntimeOutdated && Addon.Hash(dxgi)==Addon.Full69,"and never offered for replacement");
                Addon.Remove(game,Addon.Owned(dir));
                Expect(Addon.Hash(dxgi)==Addon.Full69 && File.Exists(ini),"nor removed");
                File.Delete(ini);
                File.Delete(dxgi);
                clean();
                Addon.Install(game,Check.MissingReShade,CaptureMode.Compatibility);
                File.Copy(earlierRuntime,dxgi,true);
                File.WriteAllText(receipt,File.ReadAllText(receipt).Replace(Addon.Full691,Addon.Full69));
                string beside=Path.Combine(dir,"AnotherMod.addon64");
                File.WriteAllText(beside,"mod");
                Expect(!Addon.Owned(dir).RuntimeOutdated,"a 6.9.0 shared with another add-on is left alone");
                File.Delete(beside);
                Addon.Remove(game,Addon.Owned(dir));
                clean();
                // A receipt that names one version for another's file proves nothing.
                Addon.Install(game,Check.MissingReShade,CaptureMode.Compatibility);
                File.Copy(earlierRuntime,dxgi,true);
                Expect(Addon.Owned(dir)==null,"a receipt for 6.9.1 beside 6.9.0 is not ours");
                File.Copy(AppFiles.ReShade691,dxgi,true);
                Addon.Remove(game,Addon.Owned(dir));
                clean();
                choosing(ReliefRoute.Depth);
            }
            TestReShadeNews(launcher);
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
                Addon.Hash(dxgi)==Addon.Full691 && Addon.Owned(dir).Mode==CaptureMode.Compatibility,
                "migrate a verified historical installation on explicit switch only");
            Addon.Remove(game,Addon.Owned(dir));
            Expect(Addon.Hash(ini)==oldSettings,"keep historical configuration after migration");
            File.Delete(ini);
            clean();
            Named<ListBox>(launcher,"Games").SelectedItem=unknown;
            click("Fix");
            Expect(dialog.Contains("anti-triche") && library.Profiles[unknown.SteamId].ReviewedExe==unknown.Exe &&
                Addon.Inspect(unknown.Exe)==Check.Installed,"one explicit confirmation for unverified games");
            string own=GameIni.Window.Locate(unknown.Exe), engine=GameIni.Blur.Locate(unknown.Exe);
            var views=library.Profiles[unknown.SteamId].Views;
            Action written=()=>{
                Directory.CreateDirectory(Path.GetDirectoryName(own));
                File.WriteAllText(own,"[Player]\r\nKeep=1\r\n");
                GameIni.Window.Write(views.Window,own,()=>{});
            };
            written();
            GameIni.Together(GameIni.Blur,GameIni.Reflections,GameIni.Refractions).Write(views.Blur,engine,()=>{});
            views.Reflections=views.Refractions="yes";
            accept=false;
            click("Remove");
            Expect(dialog.Contains("Game.ini") && dialog.Contains("Engine.ini") && GameIni.Window.State(own)==IniState.Conforming &&
                GameIni.Blur.State(engine)==IniState.Conforming,"removal cancelled: Game.ini and Engine.ini stay too");
            accept=true;
            click("Remove");
            Expect(Addon.Inspect(unknown.Exe)==Check.MissingReShade,"remove on second game");
            Expect(File.ReadAllText(own)=="[Player]\r\nKeep=1\r\n" && (File.GetAttributes(own)&FileAttributes.ReadOnly)==0 &&
                views.IniWritten==null && state().StartsWith("3D retirée",StringComparison.Ordinal),"its own Game.ini given back with the 3D");
            Expect(!File.Exists(engine) && views.Blur.Written==null && views.Blur.Word==null && !views.Wrote && views.Reflections==null && views.Refractions==null,"and no Engine.ini where there was none");
            Expect(File.Exists(Launcher.LibraryFile),"and the library says so");
            // Changed since: left as it is, and said. Nothing else of SyPlay3D is needed for it to be given back.
            written();
            File.SetAttributes(own,FileAttributes.Normal);
            File.AppendAllText(own,"Mine=1\r\n");
            string mine=File.ReadAllText(own);
            Named<ListBox>(launcher,"Games").SelectedItem=game;
            Named<ListBox>(launcher,"Games").SelectedItem=unknown;
            Expect(button("Remove").Visibility==Visibility.Visible,"Game.ini alone can still be given back");
            click("Remove");
            Expect(File.ReadAllText(own)==mine && state().Contains("Game.ini a changé depuis"),"a Game.ini changed since is left, and it is said: "+state());
            // Engine.ini alone.
            GameIni.Blur.Write(views.Blur,engine,()=>{});
            Named<ListBox>(launcher,"Games").SelectedItem=game;
            Named<ListBox>(launcher,"Games").SelectedItem=unknown;
            Expect(button("Remove").Visibility==Visibility.Visible,"Engine.ini alone can still be given back");
            click("Remove");
            Expect(!dialog.Contains("Game.ini") && dialog.Contains("Engine.ini") && !File.Exists(engine) && state()=="Le jeu a retrouvé ses propres réglages.",
                "and the game has its own settings again: "+state());
        }
        static void Badges(string scratch,Game prey,Game cyberpunk,bool preview,bool menus) {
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
            var picker=Named<ListBox>(launcher,"Games");
            Expect(planet.Detail=="Pas encore testé" && !planet.Official && !planet.Local,"no calibration yet");
            Expect(prey.Detail=="Profil vérifié" && cyberpunk.Detail=="Profil vérifié","approved Steam profiles");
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
            Expect(planet.Detail=="Pas encore testé","progress alone does not grant a profile");
            File.WriteAllText(ini,learned+"depth_flip_y=1\nhud_linear=0\n");
            Expect(ProfileCatalog.HasLocal(exe,dir),"learned layer decisions");
            File.WriteAllText(ini,learned);
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SAVED 16 16 16 16 60"));
            Expect(planet.Detail=="Appris sur ce PC" && planet.Tip.Contains("sur ce PC") &&
                Object.Equals(Named<StackPanel>(launcher,"GameLine").ToolTip,planet.Tip) && Named<TextBlock>(launcher,"GameDetail").Text==planet.Detail,"said beside its title immediately after save");
            Expect(Shown(launcher,"LearnedPane") && Named<Button>(launcher,"Retrain").Content.ToString()=="Réentraîner","local action");
            MenuChecks(launcher,preview);
            QuestionChecks(launcher,preview);
            if(menus) {
                OpenMenus(launcher);
                launcher=open();
                picker=Named<ListBox>(launcher,"Games");
            }
            var request=lib.Profiles[planet.SteamId];
            request.AutoCalibrate=false;
            launcher.Busy(true);
            Press(launcher,"Retrain");
            Expect(!Pages(launcher).IsEnabled && request.RetrainExe==null,"cannot retrain during play");
            launcher.Busy(false);
            Press(launcher,"Retrain");
            Expect(request.RetrainExe==exe && request.AutoCalibrate && File.ReadAllText(ini)==learned &&
                ((CheckBox)launcher.View.FindName("AutoCalibrate")).IsChecked==true,"retrain scheduled without erasing");
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION INCONCLUSIVE 1 0 60 16 60"));
            Expect(request.RetrainExe==exe && File.ReadAllText(ini)==learned,"inconclusive retains previous profile");
            Press(launcher,"Retrain");
            Expect(request.RetrainExe==null && planet.Local,"cancel retraining");
            Press(launcher,"Retrain");
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION SAVED 16 16 16 16 60"));
            Expect(request.RetrainExe==null && planet.Local,"completed retraining clears request");
            File.WriteAllText(copy,header+"sight_x=0.5\nsight_y=0.575\n");
            launcher=open();
            picker=Named<ListBox>(launcher,"Games");
            Expect(planet.Detail=="Appris sur ce PC" && !((Button)launcher.View.FindName("Play")).IsEnabled,
                "local badge survives restart without bypassing compatibility review");
            Expect(prey.Detail=="Profil vérifié" && prey.Local && prey.Tip.Contains("désactivés"),"official priority");
            lib.Profiles[planet.SteamId].ReviewedExe=exe;
            ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(prey.Detail=="Verified profile" && planet.Detail=="Learned on this PC" && planet.Tip.Contains("on this PC") &&
                   !planet.Official,"reviewed executable stays local in English");
            picker.SelectedItem=prey;
            Expect(Shown(launcher,"LearnedPane") && Named<Button>(launcher,"Retrain").Content.ToString()=="Retrain",
                "a verified game keeps its word, and its local action");
            Press(launcher,"Retrain");
            Expect(lib.Profiles[prey.SteamId].RetrainExe==prey.Exe && Named<Button>(launcher,"Retrain").Content.ToString()=="Cancel retraining","scheduled from the page");
            Press(launcher,"Retrain");
            Expect(lib.Profiles[prey.SteamId].RetrainExe==null && Named<Button>(launcher,"Retrain").Content.ToString()=="Retrain","and taken back");
            var auto=(CheckBox)launcher.View.FindName("AutoCalibrate");
            auto.IsChecked=true;
            auto.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
            Expect(prey.Detail=="Verified profile" && prey.Tip.Contains("enabled") && Object.Equals(Named<StackPanel>(launcher,"GameLine").ToolTip,prey.Tip),
                   "tooltip follows local override on an official game");
            picker.SelectedItem=planet;
            File.Delete(ini);
            launcher.ShowCalibration(CalibrationUpdate.Parse("SYPLAY CALIBRATION ERROR 0 0 0 16 60"));
            Expect(planet.Detail=="Not tested yet","missing file clears badge despite confirmation");
            File.WriteAllText(ini,learned);
            planet.Restricted=true;
            open();
            Expect(planet.Detail=="Protected, no 3D","restriction takes precedence");
            planet.Restricted=false;
            var collision=Path.Combine(scratch,"second","Planet Crafter.exe");
            entries.Add(new Game{Title="Second",SteamId="45",Root=scratch,Exe=collision,
                Choices=new System.Collections.Generic.List<string>{collision}});
            launcher=open();
            Expect(planet.Detail=="Not tested yet" && entries.Last().Detail=="Not tested yet","ambiguous executable");
            picker=Named<ListBox>(launcher,"Games");
            HideButton(launcher,entries.Last()).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            launcher=open();
            Expect(planet.Detail=="Not tested yet" && lib.HiddenGames.Single()=="45",
                "a hidden installation still counts for ambiguous profile names");
        }
        // ---------------------------------------------------------------- the covers

        static byte[] Picture(int width,int height,Color colour,Color? second=null) {
            var pixels=new byte[width*height*4];
            for(int i=0;i<width*height;++i) {
                var c=second.HasValue && i%2==1 ? second.Value : colour;
                pixels[4*i]=c.B; pixels[4*i+1]=c.G; pixels[4*i+2]=c.R; pixels[4*i+3]=c.A;
            }
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(BitmapSource.Create(width,height,96,96,PixelFormats.Bgra32,null,pixels,width*4)));
            using(var stream=new MemoryStream()) { encoder.Save(stream); return stream.ToArray(); }
        }
        static void Put(string path,byte[] bytes) {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            File.WriteAllBytes(path,bytes);
        }
        static Color Middle(BitmapSource picture) {
            var one=new byte[4];
            new FormatConvertedBitmap(picture,PixelFormats.Bgra32,null,0).CopyPixels(new Int32Rect(picture.PixelWidth/2,picture.PixelHeight/2,1,1),one,4,0);
            return Color.FromArgb(one[3],one[2],one[1],one[0]);
        }
        static bool Near(Color a,Color b) { return Math.Abs(a.R-b.R)+Math.Abs(a.G-b.G)+Math.Abs(a.B-b.B)<24; }

        static void CoverChecks(string scratch,bool preview) {
            var caches=Artwork.Caches; var web=Artwork.Web; var own=Artwork.Own;
            string cache=Directory.CreateDirectory(Path.Combine(scratch,"librarycache")).FullName;
            Artwork.Caches=()=>new[]{Path.Combine(scratch,"no such cache"),cache};
            Artwork.Own=Path.Combine(scratch,"Covers été");
            var asked=new List<string>();
            Artwork.Web=address=>{ asked.Add(address); throw new System.Net.WebException("offline"); };
            try {
                Func<string,string,Game> make=(name,steam)=>{
                    string file=Path.Combine(scratch,"Art",name.Replace(":",""),"Game.exe");
                    Fake(file);
                    return new Game{Title=name,SteamId=steam,FolderId=steam==null?Games.LocalKey(Path.GetDirectoryName(file)):null,Root=Path.GetDirectoryName(file),
                        Exe=file,Choices=new List<string>{file}};
                };
                var red=Colors.Red; var blue=Colors.Blue; var lime=Colors.Lime;
                var plain=make("Plain","101"); var hashed=make("Hashed","102"); var older=make("Older","103");
                var folder=make("Portal 2",null); var bare=make("Marks & Co: Été™",null);
                // Steam's three ways of filing them.
                Put(Path.Combine(cache,@"101\library_600x900.jpg"),Picture(60,90,red));
                Put(Path.Combine(cache,@"101\library_hero.jpg"),Picture(192,62,red));
                Put(Path.Combine(cache,@"101\logo.png"),Picture(64,36,Colors.White));
                Put(Path.Combine(cache,@"102\0123abcd\library_capsule.jpg"),Picture(60,90,blue));
                Put(Path.Combine(cache,"103_library_600x900.jpg"),Picture(60,90,lime));
                foreach(var pair in new[]{Tuple.Create(plain,red),Tuple.Create(hashed,blue),Tuple.Create(older,lime)})
                    Expect(Near(Middle(Artwork.Load(pair.Item1,SyPlay.Picture.Cover,0)),pair.Item2),"Steam's cover: "+pair.Item1.Title);
                Expect(Artwork.Load(plain,SyPlay.Picture.Cover,30).PixelWidth==30 && Artwork.Load(plain,SyPlay.Picture.Cover,400).PixelWidth==60,"read no larger than the screen needs, never stretched");
                Expect(Artwork.Find(plain,SyPlay.Picture.Hero)!=null && Artwork.Find(hashed,SyPlay.Picture.Hero)==null && Artwork.Load(hashed,SyPlay.Picture.Hero,0)==null,"no picture, no invention");
                // A game outside Steam: its folder may say its number.
                Expect(Artwork.Number(folder)==null && Artwork.Find(folder,SyPlay.Picture.Cover)==null,"nothing known of a folder");
                foreach(string wrong in new[]{"480","","0","12a","..\\101","1\n2","99999999999"}) {
                    File.WriteAllText(Path.Combine(folder.Root,"steam_appid.txt"),wrong);
                    Expect(Artwork.Number(folder)==null,"not a number to trust: "+wrong);
                }
                File.WriteAllText(Path.Combine(folder.Root,"steam_appid.txt"),"101\r\n");
                Expect(Artwork.Number(folder)=="101" && Near(Middle(Artwork.Load(folder,SyPlay.Picture.Cover,0)),red),"the folder's own number finds Steam's cover");
                File.Delete(Path.Combine(folder.Root,"steam_appid.txt"));
                // The player's own picture goes first, is copied, and can be taken back.
                string chosen=Path.Combine(scratch,"chosen.png");
                Put(chosen,Picture(1200,1800,lime));
                Expect(Artwork.Choose(plain,chosen) && Artwork.HasOwn(plain),"a picture of the player's");
                File.Delete(chosen);
                var mine=Artwork.Load(plain,SyPlay.Picture.Cover,0);
                Expect(Near(Middle(mine),lime) && mine.PixelHeight==900 && mine.PixelWidth==600,"kept at a cover's size, wherever the original goes");
                foreach(var file in Directory.GetFiles(Artwork.Own)) Expect(Path.GetFileName(file)=="101.cover.jpg","one file, named after the game: "+file);
                Expect(Artwork.Forget(plain) && !Artwork.HasOwn(plain) && Near(Middle(Artwork.Load(plain,SyPlay.Picture.Cover,0)),red),"and Steam's comes back");
                File.WriteAllText(chosen,"not a picture");
                Expect(!Artwork.Choose(plain,chosen) && !Artwork.Choose(plain,Path.Combine(scratch,"none.png")) && !Artwork.HasOwn(plain),"not a picture: nothing changes");
                Put(Path.Combine(cache,@"104\library_600x900.jpg"),new byte[]{0xFF,0xD8,0xFF,1,2,3});
                var broken=make("Broken","104");
                Expect(Artwork.Load(broken,SyPlay.Picture.Cover,0)==null && Launcher.Paint(broken).Cover==null,"a damaged file is no cover");
                Expect(!Artwork.Choose(new Game{SteamId="..\\x",Exe=plain.Exe},chosen) && Artwork.Load(new Game{SteamId="..\\101",Exe=plain.Exe},SyPlay.Picture.Cover,0)==null,"no path in a name");
                // The drawn cover.
                Func<byte[],Color> shade=bytes=>Artwork.Shade(Artwork.Read(bytes,0));
                var night=Artwork.Shade(null);
                var warm=shade(Picture(32,32,red,Colors.Black)); var cold=shade(Picture(32,32,blue,Colors.White));
                Expect(shade(Picture(32,32,Colors.Gray,Colors.White))==night && warm.R>2*warm.B && cold.B>2*cold.R && warm.R<110 && cold.B<110,"the colour of an icon, dark enough for its title");
                Expect(Artwork.Bright(Artwork.Read(Picture(32,32,Colors.White,Colors.Transparent),0)) && !Artwork.Bright(Artwork.Read(Picture(32,32,Color.FromRgb(120,0,0),Colors.Transparent),0)) &&
                    !Artwork.Bright(Artwork.Read(Picture(32,32,Colors.Transparent),0)) && !Artwork.Bright(null),"a logo too dark for the window gives way to the title");
                Expect(Artwork.Icon(Path.Combine(Environment.SystemDirectory,"notepad.exe"))!=null && Artwork.Icon(plain.Exe)==null && Artwork.Icon(null)==null && Artwork.Icon("nowhere.exe")==null,"a program's icon, or none");
                Expect(asked.Count==0,"nothing of all this asks anyone");

                // Steam's answers: the same title or nothing.
                Func<string,byte[]> say=text=>System.Text.Encoding.UTF8.GetBytes(text);
                const string search="{\"total\":3,\"items\":[{\"type\":\"app\",\"name\":\"Portal 2 Soundtrack\",\"id\":7},{\"type\":\"app\",\"name\":\"PORTAL\u2122 2\",\"id\":620},{\"type\":\"sub\",\"name\":\"Portal 2\",\"id\":8}]}";
                Expect(Artwork.Match(say(search),"Portal 2")=="620","the very title, whatever its marks and capitals");
                Expect(Artwork.Match(say(search),"Portal")==null && Artwork.Match(say(search),"")==null && Artwork.Match(say(search),"Portal 2 Soundtrack")=="7","a title that only begins alike is another game");
                Expect(Artwork.Match(say("{\"items\":[{\"type\":\"app\",\"name\":\"Twin\",\"id\":1},{\"type\":\"app\",\"name\":\"TWIN\",\"id\":2}]}"),"Twin")==null,"two games of the same title: neither");
                foreach(string other in new[]{"","<html>","[]","null","{}","{\"items\":5}","{\"items\":[1,null,\"x\"]}","{\"items\":[{\"type\":\"app\",\"name\":\"Portal 2\",\"id\":\"../620\"}]}"})
                    Expect(Artwork.Match(say(other),"Portal 2")==null,"not an answer: "+other);
                Expect(Artwork.Plain("Clive Barker's Hellraiser: Revival")==Artwork.Plain("Clive Barkers Hellraiser Revival") && Artwork.Plain("Ratchet & Clank")==Artwork.Plain("Ratchet and Clank") &&
                    Artwork.Plain("Été")==Artwork.Plain("ETE") && Artwork.Plain("Portal")!=Artwork.Plain("Portal 2"),"titles compared by their letters and digits");
                Func<string,string,string,byte[]> item=(id,format,cover)=>say("{\"response\":{\"store_items\":[{\"appid\":"+id+",\"assets\":{\"asset_url_format\":\""+format+"\",\"library_capsule\":\""+cover+"\",\"library_hero\":\"library_hero.jpg\"}}]}}");
                const string format620="steam/apps/620/${FILENAME}?t=1745363004";
                var found=Artwork.Addresses(item("620",format620,"library_600x900.jpg"),"620");
                Expect(found[SyPlay.Picture.Cover]=="https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/620/library_600x900.jpg?t=1745363004" && found.Count==2,"where its pictures are");
                Expect(Artwork.Addresses(item("621",format620,"library_600x900.jpg"),"620").Count==0,"an answer about another game");
                foreach(string wrong in new[]{"https://elsewhere.example/${FILENAME}","steam/apps/621/${FILENAME}","steam/apps/620/../${FILENAME}","//elsewhere.example/steam/apps/620/${FILENAME}",""})
                    Expect(Artwork.Addresses(item("620",wrong,"library_600x900.jpg"),"620").Count==0,"an address that is not that of the game: "+wrong);
                foreach(string wrong in new[]{"../../x.jpg","x.exe","http://elsewhere.example/x.jpg","x.jpg?y"})
                    Expect(!Artwork.Addresses(item("620",format620,wrong),"620").ContainsKey(SyPlay.Picture.Cover),"a file that is not a picture of it: "+wrong);

                // From the library: nothing leaves before the click, and then the titles alone.
                var lib=new LibrarySettings{Language="fr"};
                var launcher=new Launcher(lib,new List<Game>{plain,folder,bare},true);
                Func<string> strip=()=>Named<TextBlock>(launcher,"CoversText").Text;
                Expect(Shown(launcher,"CoversStrip") && strip()=="2 jeux n’ont pas de jaquette sur ce PC. Seuls leurs titres sont envoyés à Steam." && asked.Count==0,"said, and nothing asked: "+strip());
                Expect(plain.Cover!=null && plain.Icon==null && folder.Cover==null && Named<Image>(launcher,"HeroLogo").Source!=null && !Shown(launcher,"HeroTitle"),"Steam's pictures at once");
                if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-covers-ask.png"));
                Press(launcher,"CoversNow");
                Expect(asked.Count==2 && asked.All(a=>a.StartsWith("https://store.steampowered.com/api/storesearch/?",StringComparison.Ordinal)) && asked[0].EndsWith("&term=Portal%202",StringComparison.Ordinal),"one question a game, with its title: "+asked[0]);
                Expect(strip()=="Pas de réponse de Steam. Réessaie plus tard." && !lib.CoversAsked,"no network: said, and it can be asked again");
                Press(launcher,"CoversNot");
                Expect(!Shown(launcher,"CoversStrip"),"closed");
                asked.Clear();
                Artwork.Web=address=>{
                    asked.Add(address);
                    if(address.Contains("storesearch")) return say(search);
                    if(address.Contains("GetItems")) return item("620",format620,"library_600x900.jpg");
                    return Picture(60,90,blue);
                };
                launcher.FindCovers();
                Expect(asked.Count==5 && asked.Count(a=>a.StartsWith("https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/620/",StringComparison.Ordinal))==2,"a search each, then the one game's pictures");
                Expect(folder.Cover!=null && Near(Middle((BitmapSource)folder.Cover),blue) && bare.Cover==null && lib.CoversAsked,"found for the very title only");
                Expect(strip()=="Trouvées : 1 sur 2. Pour les autres, un clic droit sur la jaquette permet de choisir une image.","the outcome: "+strip());
                Expect(Artwork.Find(folder,SyPlay.Picture.Hero)!=null,"with the wide picture");
                Press(launcher,"CoversNot");
                string path=Path.Combine(scratch,"covers.json");
                lib.Width=1300; lib.Height=900; lib.Maximized=true;
                lib.Save(path);
                lib=LibrarySettings.Load(path,new Preferences());
                Expect(lib.CoversAsked && lib.Width==1300 && lib.Height==900 && lib.Maximized,"remembered, as the window's size");
                asked.Clear();
                launcher=new Launcher(lib,new List<Game>{plain,folder,bare},true);
                Expect(!Shown(launcher,"CoversStrip") && Shown(launcher,"CoversFind") && asked.Count==0,"offered once, then only behind the covers");
                launcher.Frame();
                Expect(launcher.View.Width<=SystemParameters.WorkArea.Width && launcher.View.Height<=SystemParameters.WorkArea.Height && launcher.View.WindowState==WindowState.Maximized,"the window as it was left");
                launcher=new Launcher(new LibrarySettings{Width=20,Height=99999},new List<Game>{plain,folder,bare},true);
                launcher.Frame();
                Expect(launcher.View.Width>=940 && launcher.View.Height<=SystemParameters.WorkArea.Height,"a size that cannot be is left aside");
                // The player's choice from the window, and its menu.
                Named<ListBox>(launcher,"Games").SelectedItem=bare;
                Put(chosen,Picture(300,450,red));
                launcher.SetCover(bare,chosen);
                Expect(Near(Middle((BitmapSource)bare.Cover),red) && Named<ListBox>(launcher,"Games").ContextMenu.Items.OfType<MenuItem>().Any(m=>m.Header.ToString()=="Remove this cover"),"a cover of one's own can be removed");
                Named<ListBox>(launcher,"Games").ContextMenu.Items.OfType<MenuItem>().Single(m=>m.Header.ToString()=="Remove this cover").RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
                Expect(bare.Cover==null && bare.Shade!=null,"then it is drawn again");
                GridChecks(launcher,plain,bare);
                Signs(scratch,preview,make);
            } finally { Artwork.Caches=caches; Artwork.Web=web; Artwork.Own=own; }
        }
        // What the covers say of the 3D in each game, one of every kind, over pictures of every shape.
        static void Signs(string scratch,bool preview,Func<string,string,Game> make) {
            string learned=Directory.CreateDirectory(Path.Combine(scratch,"Learned signs")).FullName;
            var names=new[]{"Bare","Prepared","Learnt","Native","Late native","Late depth","Paused","Older kept"};
            var games=names.Select(n=>make(n,(700+Array.IndexOf(names,n)).ToString())).ToList();
            foreach(var g in games) {
                string own=Path.Combine(g.Root,g.Title+".exe");
                File.Copy(g.Exe,own,true);
                g.Exe=own; g.Choices=new List<string>{own};
            }
            string now=Addon.Hash(AppFiles.Plugin);
            Action<int,string> equip=(i,hash)=>{
                File.WriteAllText(Path.Combine(games[i].Root,Addon.Name),"");
                File.WriteAllText(Path.Combine(games[i].Root,Addon.Receipt),"SyPlay 3D v2\n"+hash+"\n-\n-");
            };
            for(int i=1;i<7;++i) equip(i,i==4 || i==5 ? Addon.Release065 : now);
            equip(7,Addon.Release030);
            File.WriteAllText(Path.Combine(games[6].Root,Addon.InactiveRuntime),"");
            foreach(int i in new[]{2,5,6,7})
                File.WriteAllText(Path.Combine(learned,games[i].Title+".ini"),"# SyPlay AutoCalibrate v1\n# Frames 16, scenes 16\nconvergence = 0.1035839\nconvergence_follows = 1\n");
            // The worst large picture there is for the words over it.
            Put(Path.Combine(scratch,@"librarycache\703\library_hero.jpg"),Picture(1920,620,Colors.White));
            var lib=new LibrarySettings{Language="fr",Selected=games[3].Key};
            foreach(int i in new[]{3,4}) {
                var p=lib.Profiles[games[i].Key]=new Preferences{Game=games[i].Exe,ReviewedExe=games[i].Exe,Language="fr"};
                ReliefRoute.Choose(p,i==3 ? ReliefRoute.Auto : ReliefRoute.Game);
                p.Views.Program=ViewsAnswer.Stamp(games[i].Exe);
                p.Views.Two=true;
                // Read by an earlier SyPlay3D: what was seen since still holds.
                p.Views.Answer=new ViewsAnswer{Exe=games[i].Exe,Line="argument=yes rectangle=yes framing=short spacing=yes",By="0.6.0"};
            }
            // A square, a wide one, a small one: the player's own pictures come as they are.
            var shapes=new[]{new Size(600,900),new Size(460,215),new Size(400,400),new Size(60,90)};
            for(int i=0;i<games.Count;++i) {
                string file=Path.Combine(scratch,"shape.png");
                Put(file,Picture((int)shapes[i%4].Width,(int)shapes[i%4].Height,i%2==0 ? Colors.White : Color.FromRgb(120,60,40)));
                Expect(Artwork.Choose(games[i],file),"a cover of any shape");
            }
            Func<Launcher> open=()=>new Launcher(lib,games,true,learnedFolder:learned);
            var launcher=open();
            Func<string> all=()=>String.Join("|",games.Select(g=>g.SignText+(g.Waiting ? "*" : "")));
            Expect(all()=="|3D à essayer|3D|3D native|Mise à jour|3D*||3D","each cover says its own: "+all());
            Expect(games[3].Detail=="Testé sur ce PC" && games[1].Detail=="Pas encore testé" && games[2].Detail=="Appris sur ce PC","two eyes seen here are a test too");
            Expect(games[3].Spoken=="Native, Testé sur ce PC, 3D native" && games[5].Spoken=="Late depth, Appris sur ce PC, 3D, Mise à jour du capteur disponible" && games[0].Spoken=="Bare, Pas encore testé","and aloud: "+games[5].Spoken);
            var picker=Named<ListBox>(launcher,"Games");
            Host(launcher,(host,root)=>{
                var faces=Inside<Grid>(picker).Where(f=>f.Name=="Face").Select(f=>Place(f,root)).ToList();
                Expect(faces.Count==games.Count && faces.All(f=>f.Width==123 && f.Height==185),"whatever its picture's shape, a cover is 123 by 185");
                foreach(var row in faces.GroupBy(f=>f.Top)) Expect(row.Select(f=>f.Bottom).Distinct().Count()==1,"and the rows are straight");
                Expect(Inside<ListBoxItem>(picker).All(c=>c.ToolTip==null),"no tip over a cover: the player's wish");
            });
            if(preview) RenderPage(launcher,"LibraryTab","launcher-signs-fr.png");
            Press(launcher,"Lang");
            Expect(all()=="|3D to try|3D|Native 3D|Update|3D*||3D","in English too: "+all());
            if(preview) {
                RenderPage(launcher,"LibraryTab","launcher-signs-en.png");
                Render(launcher,Path.Combine(AppFiles.Bin,"launcher-signs-small.png"),944,640);
                Render(launcher,Path.Combine(AppFiles.Bin,"launcher-signs-large.png"),1900,1040);
            }
            // The sign follows what is chosen for the game, and the program it was seen in.
            var kept=lib.Profiles[games[3].Key];
            ReliefRoute.Choose(kept,ReliefRoute.Depth);
            open();
            Expect(games[3].SignText=="3D to try" && games[3].Detail=="Not tested yet","depth chosen instead, and never learned");
            ReliefRoute.Choose(kept,ReliefRoute.Auto);
            kept.Views.Program="another";
            open();
            Expect(games[3].SignText=="3D to try","the game was updated: to be seen again");
            kept.Views.Program=ViewsAnswer.Stamp(games[3].Exe);
            kept.Views.Alone=true;
            open();
            Expect(games[3].SignText=="3D to try","held against it: depth");
            // The first sentence of the state line carries, the rest explains; nothing of it is lost.
            foreach(var said in new[]{Tuple.Create("Ready to play in 3D",19),Tuple.Create("Ready\nAn update waits. Later.",5),Tuple.Create("Version 6.9.1 is there. Try it.",23),Tuple.Create("",0),Tuple.Create("Wait… then play",5)})
                Expect(Launcher.FirstSentence(said.Item1)==said.Item2,"first sentence of: "+said.Item1);
        }
        // The covers under the arrows, and what follows the window's size.
        static void GridChecks(Launcher launcher,Game first,Game last) {
            foreach(double width in new[]{944.0,1060,1300,1900,2544}) {
                double pitch=Launcher.Pitch(width);
                int across=(int)Math.Round((width-56-123)/pitch)+1;
                Expect(pitch>=141 && pitch<172 && Math.Abs(28+(across-1)*pitch+123-(width-28))<.01,"a row fills the width: "+width);
            }
            var games=Named<ListBox>(launcher,"Games");
            Tab(launcher,"LibraryTab");
            Host(launcher,(host,root)=>{
                games.SelectedItem=first;
                Expect(launcher.GridKey(Key.Right) && games.SelectedIndex==1 && launcher.GridKey(Key.End) && games.SelectedItem==last && launcher.GridKey(Key.Right) && games.SelectedItem==last &&
                    launcher.GridKey(Key.Home) && games.SelectedItem==first && launcher.GridKey(Key.Left) && games.SelectedItem==first && !launcher.GridKey(Key.A),"arrows, Home and End");
                Expect(launcher.GridKey(Key.Up) && games.SelectedItem==first && launcher.GridKey(Key.Enter),"up to the large button, Enter for it");
                var covers=Enumerable.Range(0,games.Items.Count).Select(i=>Place((FrameworkElement)games.ItemContainerGenerator.ContainerFromIndex(i),root)).ToList();
                Expect(covers.All(c=>c.Top==covers[0].Top && c.Width>=141) && covers[1].Left-covers[0].Left>=141,"side by side");
                foreach(var part in Inside<FrameworkElement>(games)) Expect(part.ToolTip==null,"no tip over the covers");
            });
            Host(launcher,(host,root)=>{
                Expect(!Shown(launcher,"Store") && Place(Named<StackPanel>(launcher,"LibraryTools"),root).Left>=Place(Named<TabItem>(launcher,"SetupTab"),root).Right,"a narrow window keeps its tools beside the tabs");
            },944,581);
            Expect(launcher.WindowKey(Key.F,ModifierKeys.Control) && !launcher.WindowKey(Key.F,ModifierKeys.None) && !launcher.WindowKey(Key.Escape,ModifierKeys.None),"keys of the window");
            // How strong, in words, and in the planes behind the cover chosen.
            var words=new[]{1,10,11,20,21,30,31,40}.Select(Launcher.ReliefWord);
            Expect(words.SequenceEqual(new[]{"Gentle","Gentle","Natural","Natural","Strong","Strong","Very strong","Very strong"}),"the relief in words");
            Named<Slider>(launcher,"Strength").Value=5;
            var weak=(Thickness)launcher.View.Resources["PlaneFar"];
            Named<Slider>(launcher,"Strength").Value=40;
            var strong=(Thickness)launcher.View.Resources["PlaneFar"];
            Expect(Named<TextBlock>(launcher,"DepthWord").Text=="Very strong" && Named<TextBlock>(launcher,"Amount").Text=="4.0 %" && strong.Left<weak.Left && strong.Left>=0 && strong.Top>weak.Top,"a stronger relief spreads the planes");
            Expect(Chrome.Reference(Color.FromRgb(0x0C,0x12,0x1E))==0x1E120C,"the title bar's colour, as Windows wants it");
        }
        static void PadChecks() {
            Expect(Gamepad.FromXbox(0,0,0)==Pad.None && Gamepad.FromXbox(0x1000,0,0)==Pad.Choose && Gamepad.FromXbox(0x2000,0,0)==Pad.Back && Gamepad.FromXbox(0x100,0,0)==Pad.Previous &&
                Gamepad.FromXbox(0x200,0,0)==Pad.Next && Gamepad.FromXbox(0x10,0,0)==Pad.Play && Gamepad.FromXbox(0xC0E0,0,0)==Pad.None,"an Xbox controller's buttons, and only the useful ones");
            Expect(Gamepad.FromXbox(1,0,0)==Pad.Up && Gamepad.FromXbox(2,0,0)==Pad.Down && Gamepad.FromXbox(4,0,0)==Pad.Left && Gamepad.FromXbox(8,0,0)==Pad.Right,"its cross");
            Expect(Gamepad.FromXbox(0,9000,-9000)==Pad.None && Gamepad.FromXbox(0,32767,12000)==Pad.Right && Gamepad.FromXbox(0,-32768,0)==Pad.Left && Gamepad.FromXbox(0,0,32767)==Pad.Up &&
                Gamepad.FromXbox(0,5000,-32768)==Pad.Down,"its stick, on one axis at a time");
            Expect(Gamepad.FromPlayStation(0,65535,32767,32767)==Pad.None && Gamepad.FromPlayStation(2,65535,32767,32767)==Pad.Choose && Gamepad.FromPlayStation(4,65535,32767,32767)==Pad.Back &&
                Gamepad.FromPlayStation(0x10,65535,32767,32767)==Pad.Previous && Gamepad.FromPlayStation(0x20,65535,32767,32767)==Pad.Next && Gamepad.FromPlayStation(0x200,65535,32767,32767)==Pad.Play,"a PlayStation controller's");
            Expect(new uint[]{0,9000,18000,27000}.Select(hat=>Gamepad.FromPlayStation(0,hat,32767,32767)).SequenceEqual(new[]{Pad.Up,Pad.Right,Pad.Down,Pad.Left}) &&
                Gamepad.FromPlayStation(0,65535,65535,32767)==Pad.Right && Gamepad.FromPlayStation(0,65535,32767,0)==Pad.Up,"its cross and its stick");
            var edges=new Gamepad.Edges();
            Expect(edges.Look(Pad.Choose,0)==Pad.None && edges.Look(Pad.Choose,20)==Pad.None && edges.Look(Pad.None,40)==Pad.None,"a button still held from the game is not a press");
            Expect(edges.Look(Pad.Choose,60)==Pad.Choose && edges.Look(Pad.Choose,80)==Pad.None && edges.Look(Pad.Choose,5000)==Pad.None,"once, however long it is held");
            edges.Look(Pad.None,5020);
            Expect(edges.Look(Pad.Down,5040)==Pad.Down && edges.Look(Pad.Down,5400)==Pad.None && edges.Look(Pad.Down,5470)==Pad.Down && edges.Look(Pad.Down,5500)==Pad.None && edges.Look(Pad.Down,5590)==Pad.Down,"a direction held repeats");
            edges.Forget();
            Expect(edges.Look(Pad.Down,5600)==Pad.None,"forgotten when the window loses the controller");
        }
        static void LibraryRows(Games catalog,string scratch,bool preview) {
            var lib=new LibrarySettings{Language="en"};
            var games=catalog.List();
            var launcher=new Launcher(lib,games,true);
            var picker=Named<ListBox>(launcher,"Games");
            if(preview) RenderPage(launcher,"LibraryTab","launcher-library-en.png");
            var first=games.First();
            var button=HideButton(launcher,first);
            Expect(first.Official && System.Windows.Automation.AutomationProperties.GetName(button)=="Hide Cyberpunk 2077 from the library",
                "every Steam game has a localized hide action");
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(lib.HiddenGames.Single()==first.SteamId && picker.SelectedItem==games[1] &&
                lib.Selected==games[1].Key,"select neighbour when hiding the current game");
            var path=Path.Combine(scratch,"steam-rows.json");
            lib.Save(path);
            lib=LibrarySettings.Load(path,new Preferences());
            launcher=new Launcher(lib,catalog.List(),true);
            picker=Named<ListBox>(launcher,"Games");
            Expect(!picker.Items.Contains(first) && picker.Items.Count==games.Count-1 &&
                picker.SelectedItem==games[1],"automatic Steam discovery respects the hidden list");
            foreach(var game in games.Skip(1))
                HideButton(launcher,game).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(!picker.IsEnabled && picker.Items.Count==0 && lib.Selected==null &&
                !((Button)launcher.View.FindName("Play")).IsEnabled && Named<Button>(launcher,"Tidy").IsEnabled &&
                ((TextBlock)launcher.View.FindName("State")).Text=="Every game is hidden. The library brings them back." && Shown(launcher,"EmptyLibrary") &&
                Shown(launcher,"HeroEmpty") && !Shown(launcher,"GameLine"),
                "recoverable empty library even without manually added folders");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-library-empty.png"));
            var hidden=Rows(launcher,"HiddenRows");
            Expect(Named<TextBlock>(launcher,"HiddenLabel").Text=="Hidden games (5)" && hidden.Count==5 &&
                At(launcher,"LibraryTab") &&
                !Named<TabItem>(launcher,"ReliefTab").IsEnabled && !Named<TabItem>(launcher,"SetupTab").IsEnabled,
                "without a game, only the library and the screen, with a line for every hidden title");
            Press(launcher,"Tidy");
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-tidy-en.png"));
            PressRow(launcher,"HiddenRows",hidden[0]);
            Expect(Named<TabItem>(launcher,"ReliefTab").IsEnabled,"a game is there again, with its pages");
            Expect(picker.IsEnabled && picker.Items.Count==1 && picker.SelectedItem==first &&
                lib.Selected==first.Key && lib.HiddenGames.Count==4 && ((Button)launcher.View.FindName("Play")).IsEnabled,
                "restoring one Steam game enables its controls");
        }
        static void Inventory(bool preview) {
            var clock=Stopwatch.StartNew();
            var legacy=Preferences.Load(AppFiles.Settings);
            var lib=LibrarySettings.Load(Environment.GetEnvironmentVariable("SYPLAY_TEST_LIBRARY")??AppFiles.Library,legacy);
            var launcher=new Launcher(lib);
            var list=Named<ListBox>(launcher,"Games");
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
                RenderPage(launcher,"LibraryTab","launcher-steam.png");
                var lang=(Button)launcher.View.FindName("Lang");
                lang.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                RenderPage(launcher,"LibraryTab","launcher-steam-"+lib.Language+".png");
                lang.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            }
            if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-local.png"));
            foreach(var game in games.Where(g=>g.Eligible)) {
                list.SelectedItem=game;
                var state=Addon.Inspect(game.Exe);
                if(state!=Check.Installed && state!=Check.Update && state!=Check.Legacy && state!=Check.RuntimePaused) continue;
                var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                if(owned!=null && owned.DiagnosticUpdate) {
                    Expect(Shown(launcher,"UpdatePane"),"compatible capture can opt into diagnostics");
                    Console.WriteLine("{0} offers optional diagnostics",game.Title);
                }
                if(owned==null || !owned.Mode.HasValue) continue;
                Expect(Runtime(launcher,owned.Mode.Value).IsChecked==true && Shown(launcher,"ReShadePane"),"real library selected mode");
                Console.WriteLine("{0} {1} with {2}",game.Title,state,owned.Mode);
                if(state==Check.RuntimePaused) {
                    Expect(!play.IsEnabled,"no start while paused in the real library");
                    if(preview) Render(launcher,Path.Combine(AppFiles.Bin,"launcher-paused-steam.png"));
                }
            }
            foreach(var game in games.Where(g=>g.Local && !g.Official)) {
                list.SelectedItem=game;
                Expect(game.Detail==Locale.Text("Learned on this PC",lib.Language=="fr") && Object.Equals(Named<StackPanel>(launcher,"GameLine").ToolTip,game.Tip),"local Steam profile");
                if(preview && game.SteamId=="1284190") Render(launcher,Path.Combine(AppFiles.Bin,"launcher-planet.png"));
            }
            foreach(var game in games.Where(g=>g.Official)) {
                list.SelectedItem=game;
                Expect(Named<Border>(launcher,"MarkersPane").Visibility==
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
        // The game's own two views: what its program says, the way chosen, the sizes, the start, what is remembered.
        // No check runs the real engine on a program, and none may reach a real Game.ini: both are replaced in Main.
        static void ViewsChecks(Game steamGame,string scratch) {
            Fake(Path.Combine(scratch,@"Vues dossier\Solo\Binaries\Win64\Solo-Win64-Shipping.exe"));
            var folders=new Games();
            folders.AddGames(Path.Combine(scratch,"Vues dossier"));
            var folderGame=folders.List().Single();
            const string possible="argument=yes rectangle=yes framing=short spacing=no";
            const string attempt="argument=yes rectangle=no framing=no spacing=no";
            const string never="argument=no rectangle=no framing=no spacing=no";
            string exe=Path.Combine(scratch,@"Vues été\Program.exe");
            Fake(exe);
            Func<string,ViewsAnswer> say=line=>ViewsAnswer.Read(exe,line);
            Expect(say(possible).Case==ViewsCase.Possible && say(attempt).Case==ViewsCase.Try &&
                   say(never).Case==ViewsCase.Impossible && say("unreadable").Case==ViewsCase.Impossible,"three cases from one line");
            Expect(say("argument=yes rectangle=yes framing=long spacing=yes").Case==ViewsCase.Possible &&
                   say("argument=yes rectangle=several framing=long spacing=yes").Case==ViewsCase.Try &&
                   say("argument=yes rectangle=yes framing=no spacing=yes").Case==ViewsCase.Try &&
                   say(ViewsAnswer.Prefix+possible).Case==ViewsCase.Possible,"both framings, and nothing by halves");
            foreach(string bad in new[]{null,"","yes","argument=maybe rectangle=yes framing=long spacing=yes",
                    "argument=yes","argument=yes rectangle=yes framing=long spacing=yes more"})
                Expect(say(bad)==null,"no answer in: "+bad);
            Expect(ViewsAnswer.Read(Path.Combine(scratch,"nowhere.exe"),possible)==null,"no answer about a missing program");

            // The command is replaced here; the real engine only has to print the line.
            var asked=new List<string>();
            var engine=ViewsAnswer.Engine;
            try {
                ViewsAnswer.Engine=program=>{ asked.Add(program); return "something else\r\n"+ViewsAnswer.Prefix+possible+"\r\n"; };
                var told=ViewsAnswer.Ask(exe);
                Expect(told!=null && told.Case==ViewsCase.Possible && told.Line==possible && told.For(exe) && asked.Single()==exe,
                       "the engine's line, found among its words");
                ViewsAnswer.Engine=program=>null;
                Expect(ViewsAnswer.Ask(exe)==null,"a silent engine gives no answer");
                ViewsAnswer.Engine=program=>"SYPLAY VIEWS OF\n";
                Expect(ViewsAnswer.Ask(exe)==null,"nor does one that says something else");
                ViewsAnswer.Engine=program=>{ File.AppendAllText(exe,"x"); return ViewsAnswer.Prefix+possible; };
                Expect(ViewsAnswer.Ask(exe)==null,"nor one read while the game was being updated");
            } finally { ViewsAnswer.Engine=engine; }
            string self=System.Reflection.Assembly.GetExecutingAssembly().Location;
            Expect(ViewsAnswer.Listen(self,"--pretend-views \"\"",20000).Trim()==ViewsAnswer.Prefix+possible,"read from a real process");
            try {
                ViewsAnswer.Engine=program=>ViewsAnswer.Listen(self,"--pretend-views unreadable",20000);
                Expect(ViewsAnswer.Ask(exe).Case==ViewsCase.Impossible,"an unreadable program is an answer, though the engine ends with 1");
            } finally { ViewsAnswer.Engine=engine; }
            string mark=Path.Combine(scratch,"pretend.pid");
            var clock=Stopwatch.StartNew();
            Expect(ViewsAnswer.Listen(self,"--pretend-views \""+mark+"\"",3000)==null && clock.Elapsed.TotalSeconds<15,
                   "an engine that does not answer in time is not waited for");
            bool gone=false;
            try { using(var child=Process.GetProcessById(int.Parse(File.ReadAllText(mark)))) gone=child.WaitForExit(3000); }
            catch(ArgumentException) { gone=true; }
            Expect(gone,"and that one, ours, is stopped");
            // It bears the engine's name, and must not pass for a 3D session: Play would be refused while a game is read.
            // Under a name of its own here, for other checks may be running on this PC.
            string reader=Path.Combine(scratch,"Reads-"+Guid.NewGuid().ToString("N")+".exe"), named=Path.GetFileNameWithoutExtension(reader);
            File.Copy(self,reader);
            File.Delete(mark);
            var reading=System.Threading.Tasks.Task.Run(()=>ViewsAnswer.Listen(reader,"--pretend-views \""+mark+"\"",4000));
            for(int i=0;i<140 && !File.Exists(mark);++i) System.Threading.Thread.Sleep(25);
            int alive=0;
            foreach(var one in Process.GetProcessesByName(named)) using(one) ++alive;
            Expect(alive==1 && Session.Others(named)==0,"a program being read is no 3D session");
            reading.Wait();
            File.Delete(mark);
            using(var other=Process.Start(new ProcessStartInfo(reader,"--pretend-views \""+mark+"\""){UseShellExecute=false,CreateNoWindow=true})) {
                Expect(ViewsAnswer.Reading==0 && Session.Others(named)==1,"any other process of that name is one");
                other.Kill();
                other.WaitForExit();
            }
            Expect(ViewsAnswer.Listen(Path.Combine(scratch,"no engine.exe"),"",1000)==null,"no engine, no answer");

            // An answer holds for one state of one program, read by this SyPlay3D.
            Func<Preferences> about=()=>{
                var p=new Preferences{Game=exe};
                p.Views.Learn(say(possible));
                return p;
            };
            var prefs=about();
            Expect(prefs.Views.Answer.For(exe) && ReliefRoute.Case(prefs)==ViewsCase.Possible,"an answer holds for its program");
            prefs.Views.Answer.By="0.5.18";
            Expect(!prefs.Views.Answer.For(exe) && ReliefRoute.Case(prefs)==ViewsCase.Unknown,"another SyPlay3D asks again");
            prefs=about();
            File.SetLastWriteTimeUtc(exe,File.GetLastWriteTimeUtc(exe).AddMinutes(-5));
            Expect(!prefs.Views.Answer.For(exe) && ReliefRoute.Case(prefs)==ViewsCase.Unknown,"another date: asked again");
            prefs=about();
            File.AppendAllText(exe,"y");
            Expect(!prefs.Views.Answer.For(exe) && ReliefRoute.Case(prefs)==ViewsCase.Unknown,"a changed game is asked again");
            Expect(!prefs.Views.Answer.For(self) && ReliefRoute.Case(new Preferences())==ViewsCase.Unknown,"and one program's answer is not another's");

            // The way chosen.
            var old=new Preferences{Game=exe,OwnViews=true};
            old.Views.Learn(say(never));
            Expect(ReliefRoute.Of(old)==ReliefRoute.Game && ReliefRoute.TwoEyes(old),"the player's own choice stands");
            var fresh=new Preferences{Game=exe};
            Expect(ReliefRoute.Of(fresh)==ReliefRoute.Depth && !ReliefRoute.TwoEyes(fresh),"a new game starts in depth");
            ReliefRoute.Choose(fresh,ReliefRoute.Auto);
            Expect(ReliefRoute.Of(fresh)==ReliefRoute.Auto && !fresh.OwnViews && !ReliefRoute.TwoEyes(fresh),"automatic waits for an answer");
            foreach(string line in new[]{attempt,never,"unreadable"}) {
                fresh.Views.Learn(say(line));
                Expect(!ReliefRoute.TwoEyes(fresh),"automatic stays in depth: "+line);
            }
            fresh.Views.Learn(say(possible));
            Expect(ReliefRoute.TwoEyes(fresh),"automatic takes the two eyes once possible");
            ReliefRoute.Choose(fresh,ReliefRoute.Game);
            Expect(fresh.OwnViews && fresh.Views.Route=="game","0.5.19 would read the same choice");
            ReliefRoute.Choose(fresh,ReliefRoute.Depth);
            Expect(!fresh.OwnViews && !ReliefRoute.TwoEyes(fresh),"depth is depth");
            fresh.Views.Route="nonsense";
            fresh.OwnViews=true;
            Expect(ReliefRoute.Of(fresh)==ReliefRoute.Game,"an unknown word is no choice");

            // Sizes, from the design's table, on a 2560 x 1440 main screen.
            var screen=new Pixels(2560,1440);
            Func<Pixels,string> text=size=>size.Width+"x"+size.Height;
            Expect(text(EyeSharpness.PerEye(EyeSharpness.Light,"sequential",screen))=="1280x1440" &&
                   !EyeSharpness.Window(EyeSharpness.Light,"sequential",screen).Known,"Light: the game's own window");
            foreach(string output in new[]{"sequential","katanga","leiasr"})
                Expect(text(EyeSharpness.Window(EyeSharpness.Exact,output,screen))=="5120x2880" &&
                       text(EyeSharpness.PerEye(EyeSharpness.Exact,output,screen))=="2560x1440","Exact on the main screen: "+output);
            foreach(string output in new[]{"fp1080:24","sbs1080:60","tab1080:24","fsbs","fsbs:60","anaglyph"})
                Expect(text(EyeSharpness.Window(EyeSharpness.Exact,output,screen))=="3840x2160" &&
                       text(EyeSharpness.PerEye(EyeSharpness.Exact,output,screen))=="1920x1080","Exact on a 1080p output: "+output);
            foreach(string output in new[]{"fp720:50","fp720:60","fsbs:desktop"})
                Expect(text(EyeSharpness.Eye(output,screen))=="1280x720" && !EyeSharpness.Window(EyeSharpness.Exact,output,screen).Known,
                       "Exact would give no more than Light: "+output);
            Expect(!EyeSharpness.Window(EyeSharpness.Exact,"fp1080:24",new Pixels(3840,2160)).Known &&
                   !EyeSharpness.Window(EyeSharpness.Exact,"fp1080:24",new Pixels(5120,1440)).Known,
                   "nor in a window smaller than the screen, even one way");
            Expect(text(EyeSharpness.Window(EyeSharpness.Maximum,"fp720:50",screen))=="5120x2880" &&
                   text(EyeSharpness.PerEye(EyeSharpness.Maximum,"fp720:50",screen))=="2560x2880","Maximum: twice the screen, whatever the output");
            Expect(!EyeSharpness.Window(EyeSharpness.Maximum,"sequential",default(Pixels)).Known,"no size without a screen");
            var twice=new Preferences{OwnViews=true,OwnViewsDouble=true,Format="sequential"};
            Expect(EyeSharpness.Of(twice)==EyeSharpness.Maximum && EyeSharpness.Of(new Preferences())==EyeSharpness.Light,
                   "twice the screen's size became Maximum");
            EyeSharpness.Choose(twice,EyeSharpness.Exact);
            Expect(EyeSharpness.Of(twice)==EyeSharpness.Exact && !twice.OwnViewsDouble,"the new choice replaces it");
            Expect(EyeSharpness.InForce(twice,screen)==EyeSharpness.Exact && EyeSharpness.InForce(twice,new Pixels(0,0))==EyeSharpness.Light,
                   "in force only with a size");
            twice.Format="fp720:50";
            Expect(EyeSharpness.InForce(twice,screen)==EyeSharpness.Light,"in force only where it gives more than Light");
            twice.Format="sequential";
            Expect(!EyeSharpness.Offered(twice,screen),"Exact is not offered before the interface was seen apart");
            twice.Views.Apart=true;
            Expect(EyeSharpness.Offered(twice,screen),"then it is");
            twice.Views.Apart=false;
            string known=Path.Combine(scratch,"Known-Win64-Shipping.exe");
            Fake(known);
            twice.Game=known;
            twice.Views.Learn(ViewsAnswer.Read(known,"argument=yes rectangle=no framing=no spacing=no"));
            Expect(!EyeSharpness.Offered(twice,screen),"nor for a program that has the option and is not recognised");
            twice.Views.Learn(ViewsAnswer.Read(known,"argument=yes rectangle=yes framing=short spacing=yes"));
            Expect(EyeSharpness.Offered(twice,screen) && !twice.Views.Apart,"a program that is recognised needs no first session");
            twice.Format="fp720:50";
            Expect(!EyeSharpness.Offered(twice,screen),"unless it gives no more than Light");
            var real=Session.MainScreen();
            Expect(!real.Known || (real.Width>=640 && real.Height>=360),"the main screen has a size");

            // The start.
            const string client=@"C:\Steam\steam.exe";
            var steam=Session.GameStart(steamGame,true,0,0,client);
            Expect(steam.FileName==client && steam.Arguments=="-applaunch "+steamGame.SteamId+" -emulatestereo" && !steam.UseShellExecute,
                   "Steam is told the fixed words");
            Expect(Session.GameStart(steamGame,true,5120,2880,client).Arguments==
                   "-applaunch "+steamGame.SteamId+" -emulatestereo -windowed -ResX=5120 -ResY=2880 -ForceRes","and the window's size");
            Expect(Session.GameStart(steamGame,false,5120,2880,client).FileName=="steam://rungameid/"+steamGame.SteamId &&
                   Session.GameStart(steamGame,true,0,0,"").FileName=="steam://rungameid/"+steamGame.SteamId,"Steam's own address otherwise");
            Expect(Session.GameStart(folderGame,true,0,0,client).FileName==folderGame.Exe,"a folder game never goes through Steam");
            string found=Games.SteamProgram();
            Expect(found=="" || (File.Exists(found) && Path.GetFileName(found).ToLowerInvariant()=="steam.exe"),"Steam's program, or none");
            var output1080=Output.Parse("2 123 0 1920 1080 24 1 1 1 1",false).First();
            var line1080=new Preferences{Game=exe,Target="123",Format="fp1080:24"};
            Expect(output1080.Arguments(line1080,false,42,exactEyes:true).Contains(" --exact-eyes") &&
                   !output1080.Arguments(line1080,true,42,exactEyes:true).Contains("--exact-eyes") &&
                   !output1080.Arguments(line1080,false,42).Contains("--exact-eyes"),"the engine is told Exact, never for the test");

            // What the engine says while the game runs.
            Expect(Session.ViewsPhase("SYPLAY VIEWS ARGUMENT yes")=="views:yes" && Session.ViewsPhase("SYPLAY VIEWS ARGUMENT no")=="views:no",
                   "the argument reached the game, or not");
            foreach(string word in new[]{"two","blind","single","split","apart"})
                Expect(Session.ViewsPhase("SYPLAY VIEWS SEEN "+word)=="views:"+word,"seen: "+word);
            foreach(string line in new[]{null,"SYPLAY VIEWS ARGUMENT maybe","SYPLAY VIEWS ARGUMENT","SYPLAY VIEWS SEEN yes","SYPLAY VIEWS SEEN both",
                    "SYPLAY VIEWS SEEN two ","SYPLAY VIEWS OF unreadable","SYPLAY VIEWS ARGUMENT two"})
                Expect(Session.ViewsPhase(line)==null,"ignored: "+line);

            // A start that fails: the game is gone within 90 seconds of its appearing.
            var t=new DateTime(2026,12,22,10,0,0,DateTimeKind.Utc);
            Func<bool,int[],int[],StartWatch> run=(direct,there,absent)=>{
                var watch=new StartWatch(direct,t);
                foreach(int s in there.Concat(absent).OrderBy(x=>x)) watch.Look(there.Contains(s),t.AddSeconds(s));
                return watch;
            };
            Expect(run(false,new[]{30,31,60},new[]{61}).Failed,"closed 30 seconds after it appeared");
            Expect(run(false,new[]{30,100,120},new[]{121}).Failed && !run(false,new[]{30,100,121},new[]{122}).Failed,"90 seconds, counted from its appearing");
            Expect(run(false,new[]{30,31,121},new[]{122}).Lasted && !run(false,new[]{30,31},new[]{32}).Lasted,"it lasted");
            Expect(!run(false,new[]{5,6},new int[0]).Failed && !run(false,new[]{5,6},new int[0]).Lasted,"still open: not known");
            Expect(run(false,new[]{5,9},new[]{7}).Failed==false,"closed and back again, as Steam does: still open");
            Expect(!run(false,new int[0],new[]{5,180}).Failed,"Steam never started it");
            Expect(run(true,new int[0],new[]{1,180}).Failed,"started from here and gone at once");

            // What is held against a game, and what clears it.
            Func<ViewsRecord> met=()=>{ var r=new ViewsRecord(); r.Learn(say(possible)); return r; };
            Func<ViewsRecord,Preferences> auto=r=>new Preferences{Game=exe,Views=r};
            var record=met();
            record.Route=ReliefRoute.Auto;
            record.Started=true;
            Expect(record.End(true,false) && record.Failed==1 && !record.Started && record.Held && !ReliefRoute.TwoEyes(auto(record)),
                   "a game never seen in two views: one failure is enough");
            Expect(!record.End(true,false) && record.Failed==1,"counted once");
            record.Forgive();
            Expect(!record.Held && ReliefRoute.TwoEyes(auto(record)),"trying again clears it");
            record.Started=true;
            Expect(record.SeenTwo() && record.Two && !record.Started && !record.SeenTwo(),"two views seen: the note is cleared");
            Expect(!record.End(true,false) && record.Failed==0,"and closing the game afterwards is no failure");
            record.Started=true; record.End(true,false);
            Expect(record.Failed==1 && !record.Held && ReliefRoute.TwoEyes(auto(record)),"a game already seen: once is let go");
            record.Started=true; record.End(true,false);
            Expect(record.Failed==2 && record.Held && !ReliefRoute.TwoEyes(auto(record)),"twice in a row is not");
            record.Route=ReliefRoute.Game;
            Expect(ReliefRoute.TwoEyes(auto(record)),"the player's own choice is never overruled");
            record.Route=ReliefRoute.Auto;
            record.Started=true; record.End(false,true);
            Expect(record.Failed==0 && !record.Held,"a start that lasted breaks the row");
            record.Failed=1; record.Started=true; record.End(false,false);
            Expect(record.Failed==1 && !record.Started,"a start of unknown end changes nothing");
            record.Alone=true;
            Expect(record.Held && !ReliefRoute.TwoEyes(auto(record)),"a game that draws one view goes back to depth");
            record.SeenTwo();
            Expect(!record.Alone && !record.Held,"until it draws two");
            record.Failed=2; record.Apart=record.Started=true;
            Expect(!record.Meet(exe) && record.Failed==2 && record.Two && record.Apart,"the same program: all is kept");
            File.AppendAllText(exe,"z");
            Expect(record.Meet(exe) && record.Failed==0 && !record.Two && !record.Apart && !record.Alone && !record.Started &&
                   record.Route==ReliefRoute.Auto,"an update of the game clears what was seen, not what was chosen");

            // Everything survives the file, and an older file has nothing of it.
            record.Learn(say(possible));
            record.Sharpness=EyeSharpness.Exact; record.Two=record.Apart=true; record.Failed=1; record.GameIni="yes"; record.IniProject="Sample";
            record.Blur.Word="yes"; record.Blur.Project="Sample"; record.Blur.Written="AB"; record.Blur.Kept="Engine.ini.before-SyPlay3D";
            record.Blur.Lines="r.DepthOfFieldQuality r.Lumen.Reflections.Allow"; record.Reflections=record.Refractions="yes";
            string file=Path.Combine(scratch,"views.json");
            auto(record).Save(file);
            var back=Preferences.Load(file);
            Expect(back.Views.Route==ReliefRoute.Auto && back.Views.Sharpness==EyeSharpness.Exact && back.Views.Two && back.Views.Apart &&
                   back.Views.Failed==1 && back.Views.GameIni=="yes" && back.Views.IniProject=="Sample" && back.Views.Answer.For(exe) &&
                   back.Views.Answer.Line==possible && !back.Views.Meet(exe),"settings survive the file");
            Expect(back.Views.Window.Word=="yes" && back.Views.Window.Project=="Sample" && back.Views.Blur.Word=="yes" && back.Views.Blur.Project=="Sample" &&
                   back.Views.Blur.Written=="AB" && back.Views.Blur.Kept=="Engine.ini.before-SyPlay3D" && back.Views.Blur.Original==null &&
                   back.Views.Reflections=="yes" && back.Views.Refractions=="yes" && back.Views.Blur.Lines==record.Blur.Lines,"and what was written in both files");
            File.WriteAllText(file,"{\"Views\":{\"GameIni\":\"yes\",\"IniWritten\":\"CD\",\"Blur\":null}}");
            back=Preferences.Load(file);
            Expect(back.Views.Window.Word=="yes" && back.Views.Window.Written=="CD" && back.Views.Blur!=null && back.Views.Blur.Word==null && back.Views.Wrote && back.Views.Reflections==null && back.Views.Refractions==null,
                   "a file of 0.5.22 is read as it was");
            File.WriteAllText(file,"{\"Language\":\"fr\",\"Strength\":15,\"OwnViews\":true,\"OwnViewsDouble\":true,\"Views\":null}");
            back=Preferences.Load(file);
            Expect(ReliefRoute.Of(back)==ReliefRoute.Game && EyeSharpness.Of(back)==EyeSharpness.Maximum && back.Views.Failed==0,
                   "the two beta boxes are read as they were set");
        }
        // One line added to a file of the game's settings, and given back. Every file here is in the scratch folder.
        static void GameIniChecks(string scratch) {
            IniChecks(scratch,GameIni.Window,"Game.ini","[/Script/EngineSettings.GeneralProjectSettings]","bUseBorderlessWindow","True","1","False");
            IniChecks(scratch,GameIni.Blur,"Engine.ini","[SystemSettings]","r.DepthOfFieldQuality","0","-1","2");
            IniChecks(scratch,GameIni.Reflections,"Engine.ini","[SystemSettings]","r.Lumen.Reflections.Allow","0","00","1");
            IniChecks(scratch,GameIni.Refractions,"Engine.ini","[SystemSettings]","r.Refraction.Blur.TemporalAA","0","-1","1");
            // Two lines, as one: only what is not there is added.
            var both=GameIni.Together(GameIni.Blur,GameIni.Reflections);
            var latin=System.Text.Encoding.GetEncoding(28591);
            Func<string,string> with=text=>latin.GetString(both.With(latin.GetBytes(text)));
            const string blur="r.DepthOfFieldQuality=0\r\n", mirrors="r.Lumen.Reflections.Allow=0\r\n", section="[SystemSettings]\r\n";
            Expect(with("")==section+blur+mirrors && both.File=="Engine.ini" && both.Name=="r.DepthOfFieldQuality r.Lumen.Reflections.Allow","two lines, one section");
            Expect(with(section+blur)==section+blur+mirrors && with(section+mirrors+"\r\n[B]\r\n")==section+mirrors+blur+"\r\n[B]\r\n","the one that is missing");
            Expect(with(section+mirrors+blur)==section+mirrors+blur && both.Conforms(latin.GetBytes(section+mirrors+blur)) &&
                   !both.Conforms(latin.GetBytes(section+blur)) && !both.Conforms(latin.GetBytes(section+blur+mirrors+"r.DepthOfFieldQuality=2")),"as needed with both only");
            Expect(GameIni.Together(GameIni.Blur)==GameIni.Blur,"one line is itself");
            Refuses(()=>GameIni.Together(GameIni.Window,GameIni.Blur),"never of two files");
            Expect(GameIni.Sparkles(@"C:\Games\S.T.A.L.K.E.R. 2\Stalker2\Binaries\Win64\Stalker2-Win64-Shipping.exe") &&
                   !GameIni.Sparkles(@"C:\Games\Stalker2\Other\Binaries\Win64\Stalker2.exe") && !GameIni.Sparkles(@"C:\Stalker2.exe") && !GameIni.Sparkles(null),
                   "the project says which game it is");
            Expect(GameIni.Smears(@"C:\Games\S.T.A.L.K.E.R. 2\Stalker2\Binaries\Win64\Stalker2-Win64-Shipping.exe") && !GameIni.Smears(@"C:\Stalker2.exe") && !GameIni.Smears(null),"and for the water");
        }
        // `also`: another value that does as well. `against`: one that does not.
        static void IniChecks(string scratch,GameIni ini,string file,string section,string name,string value,string also,string against) {
            Expect(GameIni.Local.StartsWith(scratch,StringComparison.OrdinalIgnoreCase),"the checks have a local folder of their own");
            string line=name+"="+value;
            Expect(ini.File==file && ini.Section==section && ini.Line==line,"the file and the line that are shown");
            string exe=Path.Combine(scratch,@"Ini\Sample\Binaries\Win64\Sample-Win64-Shipping.exe");
            string path=ini.Locate(exe);
            Expect(path==Path.Combine(GameIni.Local,@"Sample\Saved\Config\Windows\"+file),"as the engine reads it");
            Expect(ini.Locate(Path.Combine(scratch,@"Ini\Sample\Sample.exe"))==null && ini.Locate(@"C:\Binaries\Win64\x.exe")==null &&
                   ini.Locate(null)==null,"no such file for a program laid out otherwise");
            string dir=Path.GetDirectoryName(path);
            Func<string[]> beside=()=>Directory.GetFiles(dir).Select(Path.GetFileName).OrderBy(f=>f).ToArray();
            Action sweep=()=>{
                if(!Directory.Exists(dir)) return;
                foreach(var f in Directory.GetFiles(dir)) { File.SetAttributes(f,FileAttributes.Normal); File.Delete(f); }
            };
            var latin=System.Text.Encoding.GetEncoding(28591);
            Func<string,string> with=text=>latin.GetString(ini.With(latin.GetBytes(text)));

            // The one line, wherever it belongs; every other byte stays.
            Expect(with("")==section+"\r\n"+line+"\r\n","a file of its own");
            Expect(with("[A]\r\nx=1\r\n")=="[A]\r\nx=1\r\n\r\n"+section+"\r\n"+line+"\r\n","a section added at the end");
            Expect(with("[A]\nx=1")=="[A]\nx=1\n\n"+section+"\n"+line+"\n","with the file's own line ends");
            Expect(with(section+"\nProjectID=7\n\n[B]\ny=2\n")==section+"\nProjectID=7\n"+line+"\n\n[B]\ny=2\n","in the section already there");
            Expect(with("[B]\r\ny=2\r\n"+section.ToUpperInvariant())=="[B]\r\ny=2\r\n"+section.ToUpperInvariant()+"\r\n"+line,"even when it ends the file");
            Expect(with(section+"\r\n"+name+"="+against+"\r\n")==section+"\r\n"+name+"="+against+"\r\n"+line+"\r\n",
                   "after the game's own value: the last one is kept by Unreal");
            foreach(string conforming in new[]{section+"\n"+line+"\n",section+"\r\n "+name.ToUpperInvariant()+" = "+value.ToLowerInvariant()+" \r\n",section+"\n"+name+"="+also,
                    section+"\n"+name+"="+against+"\n[B]\n"+section+"\n"+line})
                Expect(ini.Conforms(latin.GetBytes(conforming)),"already as needed: "+conforming);
            foreach(string other in new[]{"",line,"[B]\n"+line,section+"\n;"+line,section+"\n"+line+"\n"+name+"="+against,section+"\n"+name+"="})
                Expect(!ini.Conforms(latin.GetBytes(other)),"not as needed: "+other);
            foreach(var encoding in new System.Text.Encoding[]{new System.Text.UnicodeEncoding(false,true),new System.Text.UnicodeEncoding(true,true),
                    new System.Text.UTF8Encoding(true)}) {
                string text="[Été]\r\nNom=Œuvre ツ\r\n";
                var was=encoding.GetPreamble().Concat(encoding.GetBytes(text)).ToArray();
                var now=ini.With(was);
                Expect(now.SequenceEqual(was.Concat(encoding.GetBytes("\r\n"+section+"\r\n"+line+"\r\n"))) && ini.Conforms(now) &&
                       !ini.Conforms(was),"in the file's own encoding: "+encoding.WebName);
            }
            Expect(ini.With(new byte[]{0x41,0,0x42,0})==null && ini.With(new byte[]{0xFF,0xFE,0x41})==null,"not a text: nothing is added");

            // No file at first: ours is removed.
            var record=new IniRecord();
            int saved=0;
            Expect(ini.State(path)==IniState.Missing,"no file yet");
            ini.Write(record,path,()=>{ ++saved; Expect(!File.Exists(path) && record.Written!=null,"noted before it is written"); });
            Expect(saved==1 && ini.State(path)==IniState.Conforming && beside().SequenceEqual(new[]{file}) &&
                   (File.GetAttributes(path)&FileAttributes.ReadOnly)!=0 && record.Kept==null,"written, read-only, with a note that there was none");
            Expect(ini.GiveBack(record)==IniReturn.Returned && beside().Length==0 && record.Written==null && record.Word==null &&
                   ini.GiveBack(record)==IniReturn.Nothing,"nothing is left of it");

            // The player's own file, read-only or not, comes back as it was.
            foreach(bool locked in new[]{false,true}) {
                string own="[Player]\nKeep=1\n";
                File.WriteAllText(path,own);
                var date=new DateTime(2026,3,4,5,6,8,DateTimeKind.Utc);
                File.SetLastWriteTimeUtc(path,date);
                if(locked) File.SetAttributes(path,FileAttributes.ReadOnly);
                ini.Write(record,path,()=>{});
                Expect(File.ReadAllText(path)==own+"\n"+section+"\n"+line+"\n" && beside().Length==2 && record.Kept!=null &&
                       File.ReadAllText(Path.Combine(dir,record.Kept))==own && (File.GetAttributes(path)&FileAttributes.ReadOnly)!=0,
                       "one section and one line more, the original beside it");
                Expect(ini.GiveBack(record)==IniReturn.Returned && File.ReadAllText(path)==own && beside().Length==1 &&
                       ((File.GetAttributes(path)&FileAttributes.ReadOnly)!=0)==locked && File.GetLastWriteTimeUtc(path)==date,
                       "given back: content, date and read-only state, locked "+locked);
                sweep();
            }
            // Changed since by someone else: left alone, the original too.
            File.WriteAllText(path,"[Player]\r\n");
            ini.Write(record,path,()=>{});
            string kept=Path.Combine(dir,record.Kept);
            File.SetAttributes(path,FileAttributes.Normal);
            File.AppendAllText(path,"Mine=1\r\n");
            string changed=File.ReadAllText(path);
            Expect(ini.GiveBack(record)==IniReturn.Changed && File.ReadAllText(path)==changed && File.ReadAllText(kept)=="[Player]\r\n" &&
                   record.Written==null,"a file changed since stays as it is");
            // A second time, the first original is not written over.
            File.WriteAllText(path,"[Second]\r\n");
            ini.Write(record,path,()=>{});
            Expect(record.Kept!=Path.GetFileName(kept) && File.ReadAllText(kept)=="[Player]\r\n","no original is ever replaced");
            // The original gone, or changed: ours stays, for want of anything to give back.
            string second=Path.Combine(dir,record.Kept);
            File.WriteAllText(second,"other");
            Expect(ini.GiveBack(record)==IniReturn.Changed && File.Exists(path) && File.ReadAllText(second)=="other","only the very original is given back");
            sweep();
            // Busy, or failing halfway: as before.
            File.WriteAllText(path,"[Player]\r\n");
            using(File.Open(path,FileMode.Open,FileAccess.Read,FileShare.Read))
                Refuses(()=>ini.Write(record,path,()=>{}),"a file in use");
            Expect(File.ReadAllText(path)=="[Player]\r\n" && beside().Length==1 && record.Written==null,"left as it was, and no note stands");
            // A record is no list of paths.
            ini.Write(record,path,()=>{});
            string project=record.Project, keptName=record.Kept, written=record.Written, original=record.Original;
            Func<string,string,IniRecord> claim=(p,n)=>new IniRecord{Word="yes",Project=p,Kept=n,Written=written,Original=original};
            foreach(string bad in new[]{@"..\Sample","","..",@"C:\Windows"})
                Expect(ini.GiveBack(claim(bad,keptName))==IniReturn.Changed && File.Exists(path) && File.Exists(Path.Combine(dir,keptName)),"refused project: "+bad);
            foreach(string bad in new[]{@"..\"+file+".before-SyPlay3D","Other.ini",file})
                Expect(ini.GiveBack(claim(project,bad))==IniReturn.Changed && File.Exists(path) && File.Exists(Path.Combine(dir,keptName)),"refused name: "+bad);
            Expect(ini.GiveBack(claim(project,keptName))==IniReturn.Returned && File.ReadAllText(path)=="[Player]\r\n","and the true one is accepted");
            record=new IniRecord();
            sweep();
            // Never through a link, nor over a folder, nor into something too large to be one.
            Directory.CreateDirectory(path);
            Expect(ini.State(path)==IniState.Unsafe,"a folder of that name");
            Directory.Delete(path);
            File.WriteAllBytes(path,new byte[1024*1024+1]);
            Expect(ini.State(path)==IniState.Unsafe,"far too large");
            sweep();
            string elsewhere=Path.Combine(scratch,"Elsewhere "+file);
            string target=Directory.CreateDirectory(Path.Combine(elsewhere,@"Saved\Config\Windows")).FullName;
            File.WriteAllText(Path.Combine(target,file),"[Player]\r\n");
            string link=Path.Combine(GameIni.Local,"Linked");
            using(var make=Process.Start(new ProcessStartInfo("cmd.exe","/c mklink /J \""+link+"\" \""+elsewhere+"\"") {
                    UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true})) make.WaitForExit();
            try {
                Expect(Directory.Exists(link),"a junction to try");
                string through=ini.Locate(Path.Combine(scratch,@"Ini\Linked\Binaries\Win64\Linked.exe"));
                Expect(File.Exists(through) && ini.State(through)==IniState.Unsafe,"never through a link");
                Refuses(()=>ini.Write(new IniRecord(),through,()=>{}),"not even when asked to");
                Expect(File.ReadAllText(Path.Combine(target,file))=="[Player]\r\n" && Directory.GetFiles(target).Length==1,"nothing was written there");
            } finally { if(Directory.Exists(link)) Directory.Delete(link); }
        }
        // The versions of ReShade, as GitHub lists them; asked only by a click, answered here by the check itself.
        static void TestReShadeNews(Launcher launcher) {
            const string list="[{\"name\":\"v6.9.1\",\"commit\":{\"sha\":\"a\"}},{\"name\":\"v6.10.0\"},{\"name\":\"v6.9.0\"}]";
            Expect(ReShadeNews.Latest(list)==new Version(6,10,0),"the highest version, by number and not by letter");
            foreach(string other in new[]{null,"","<html>","{}","{\"message\":\"API rate limit exceeded\"}","[]","[1,null,\"v7.0.0\"]","[{\"name\":5}]",
                    "[{\"name\":\"v7.0.0-beta\"},{\"name\":\"x7.0.0\"},{\"name\":\"v7.0\"},{\"name\":\"v99999.0.0\"},{\"name\":\"v7.0.0\\n\"}]"})
                Expect(ReShadeNews.Latest(other)==null,"not a list of versions: "+other);
            var answer=ReShadeNews.Answer;
            int asked=0;
            string given=list;
            bool fails=false;
            ReShadeNews.Answer=()=>{
                Interlocked.Increment(ref asked);
                if(fails) throw new System.Net.WebException("no network");
                return given;
            };
            try {
                Func<string> words=()=>Named<TextBlock>(launcher,"ReShadeNews").Text;
                Func<string> ask=()=>{
                    Press(launcher,"ReShadeCheck");
                    Expect(!Named<Button>(launcher,"ReShadeCheck").IsEnabled,"one question at a time");
                    Expect(Until(()=>Named<Button>(launcher,"ReShadeCheck").IsEnabled),"GitHub's answer is shown");
                    return words();
                };
                Tab(launcher,"SetupTab");
                Reopen(launcher);
                Expect(asked==0 && words().Contains("GitHub"),"nothing is asked before the click");
                Expect(ask()=="ReShade 6.10.0 est sorti. SyPlay3D fournit la 6.9.1, testée avec son capteur. Un prochain SyPlay3D apportera la nouvelle.","a newer one: "+words());
                given="[{\"name\":\"v6.9.1\"}]";
                Expect(ask()=="ReShade 6.9.1 est la version la plus récente.","none newer: "+words());
                given="<html>";
                Expect(ask()=="Pas de réponse de GitHub. Réessaie plus tard.","a page that is not the list: "+words());
                fails=true;
                Expect(ask()=="Pas de réponse de GitHub. Réessaie plus tard." && asked==4,"no network: "+words());
            } finally { ReShadeNews.Answer=answer; }
        }
        // The window goes on meanwhile.
        static bool Until(Func<bool> done) {
            var loop=new DispatcherFrame();
            var limit=System.Diagnostics.Stopwatch.StartNew();
            var look=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(15)};
            look.Tick+=(s,e)=>{ if(done() || limit.Elapsed.TotalSeconds>10) loop.Continue=false; };
            look.Start();
            Dispatcher.PushFrame(loop);
            look.Stop();
            return done();
        }
        static void Reopen(Launcher launcher) { Tab(launcher,"ScreenTab"); Tab(launcher,"ReliefTab"); }

        // Every menu wears the launcher's colours and round corners: none is left to Windows, which draws them white.
        static bool Dark(Brush brush,double limit) {
            var solid=brush as SolidColorBrush;
            return solid!=null && solid.Color.A==255 && 0.2126*solid.Color.R+0.7152*solid.Color.G+0.0722*solid.Color.B<limit;
        }
        static void Lay(FrameworkElement body) {
            body.Measure(new Size(900,900));
            body.Arrange(new Rect(body.DesiredSize));
            body.UpdateLayout();
        }
        static Border Frame(FrameworkElement body,string name) {
            Lay(body);
            var frame=body as Border ?? Inside<Border>(body).First();
            Expect(Dark(frame.Background,60) && Dark(frame.BorderBrush,110) && frame.CornerRadius.TopLeft>=5 && frame.CornerRadius.TopLeft<=8,name+" is dark, with slightly round corners");
            return frame;
        }
        static void MenuChecks(Launcher launcher,bool preview) {
            foreach(string name in new[]{"Target","Mode","Program","LeiaMode"}) {
                var list=Named<ComboBox>(launcher,name);
                list.ApplyTemplate();
                Frame((FrameworkElement)((System.Windows.Controls.Primitives.Popup)list.Template.FindName("PART_Popup",list)).Child,"list "+name);
            }
            var filter=Named<TextBox>(launcher,"Search");
            var cover=Named<ListBox>(launcher,"Games").ContextMenu;
            Expect(cover.Items.OfType<MenuItem>().Select(m=>m.Header.ToString()).SequenceEqual(new[]{"Choisir une jaquette…","Masquer de la bibliothèque"}),"what can be done with a cover");
            foreach(var menu in new[]{cover,filter.ContextMenu}) {
                Frame(menu,"menu");
                foreach(var item in menu.Items.OfType<MenuItem>()) Expect(Inside<Border>(item).First().CornerRadius.TopLeft==4 && item.ActualHeight>=28,"entry "+item.Header);
            }
            Expect(filter.ContextMenu.Items.OfType<MenuItem>().Select(m=>m.InputGestureText).All(keys=>keys!=""),"cut, copy and paste say their keys");
            if(preview) Save(cover,Path.Combine(AppFiles.Bin,"launcher-menu-cover.png"));
            if(preview) Save(filter.ContextMenu,Path.Combine(AppFiles.Bin,"launcher-menu-edit.png"));
            var tip=new ToolTip{Content="A tip long enough to need a second line, for it is wider than the room it is given on the screen.",Resources=launcher.View.Resources};
            Frame(tip,"tip");
            Expect(tip.ActualWidth<=380 && tip.ActualHeight>40,"a long tip is cut into lines");
            // A menu with everything a menu can hold.
            var full=new ContextMenu{Resources=launcher.View.Resources};
            var parent=new MenuItem{Header="Parent"};
            parent.Items.Add(new MenuItem{Header="Child"});
            foreach(var item in new Control[]{new MenuItem{Header="Checked",IsChecked=true},parent,new Separator(),new MenuItem{Header="Off",IsEnabled=false}}) full.Items.Add(item);
            Frame(full,"full menu");
            Expect(full.Items.OfType<Separator>().Single().ActualHeight==9 && parent.Template.FindName("PART_Popup",parent) is System.Windows.Controls.Primitives.Popup,"separator and submenu");
            Frame((FrameworkElement)((System.Windows.Controls.Primitives.Popup)parent.Template.FindName("PART_Popup",parent)).Child,"submenu");
            if(preview) Save(full,Path.Combine(AppFiles.Bin,"launcher-menu-full.png"));
        }
        // The confirmation asked before a game's files change.
        static void QuestionChecks(Launcher launcher,bool preview) {
            const string words="Hellraiser\nI:\\Games\\Hellraiser.exe\n\nInstall ReShade?\nNothing is overwritten.\n\nThe pause stays.";
            Func<Question> ask=()=>new Question(launcher.View,words,text=>text=="Yes"?"Oui":text=="No"?"Non":text);
            var question=ask();
            Expect(question.No.IsDefault && question.No.IsCancel && !question.Yes.IsDefault && !question.Accepted &&
                question.Yes.Content.ToString()=="Oui" && question.No.Content.ToString()=="Non","No is the answer until Yes is pressed");
            var page=(FrameworkElement)question.View.Content;
            var texts=new List<string>();
            Action<DependencyObject> read=null;
            read=node=>{ if(node is TextBlock) texts.Add(((TextBlock)node).Text); foreach(var child in LogicalTreeHelper.GetChildren(node).OfType<DependencyObject>()) read(child); };
            read(page);
            Expect(texts.SequenceEqual(new[]{"Hellraiser","I:\\Games\\Hellraiser.exe","Install ReShade?\nNothing is overwritten.","The pause stays."}),"every word of the question is there");
            question.No.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(!question.Accepted,"No");
            question=ask();
            question.Yes.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(question.Accepted,"Yes");
            if(!preview) return;
            question=ask();
            page=(FrameworkElement)question.View.Content;
            question.View.Content=null;
            var host=new Border{Background=launcher.View.Background,Width=600,Child=page,Resources=launcher.View.Resources};
            System.Windows.Documents.TextElement.SetForeground(host,launcher.View.Foreground);
            System.Windows.Documents.TextElement.SetFontSize(host,launcher.View.FontSize);
            System.Windows.Documents.TextElement.SetFontFamily(host,launcher.View.FontFamily);
            Lay(host);
            Save(host,Path.Combine(AppFiles.Bin,"launcher-question.png"));
        }
        // By hand only (--menus): the real window, its real menus opened on the screen one after the other, each kept as a picture.
        static void OpenMenus(Launcher launcher) {
            Action<int> wait=ms=>{
                var frame=new DispatcherFrame();
                var timer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(ms)};
                timer.Tick+=(s,e)=>{ timer.Stop(); frame.Continue=false; };
                timer.Start();
                Dispatcher.PushFrame(frame);
            };
            Action<Visual,string> keep=(inside,name)=>{
                var root=(FrameworkElement)((System.Windows.Interop.HwndSource)PresentationSource.FromVisual(inside)).RootVisual;
                Save(root,Path.Combine(AppFiles.Bin,"menu-"+name+".png"));
                Console.WriteLine("{0}: {1}x{2}",name,root.ActualWidth,root.ActualHeight);
            };
            launcher.View.Show();
            launcher.View.Activate();
            wait(400);
            double wide=launcher.View.ActualWidth,high=launcher.View.ActualHeight;
            var games=Named<ListBox>(launcher,"Games");
            Func<FrameworkElement> focus=()=>(FrameworkElement)Keyboard.FocusedElement;
            // The covers, with the arrows.
            launcher.FocusPage();
            wait(100);
            Expect(focus() is ListBoxItem && focus().DataContext==games.SelectedItem,"the keyboard is on the cover chosen");
            Action<Key> key=k=>{
                InputManager.Current.ProcessInput(new KeyEventArgs(Keyboard.PrimaryDevice,PresentationSource.FromVisual(launcher.View),0,k){RoutedEvent=Keyboard.PreviewKeyDownEvent});
                wait(60);
            };
            int at=games.SelectedIndex;
            object chosen=games.SelectedItem;
            key(at==0?Key.Right:Key.Left);
            Expect(games.SelectedIndex==(at==0?1:at-1) && focus().DataContext==games.SelectedItem,"an arrow chooses the next game");
            key(at==0?Key.Left:Key.Right);
            key(Key.Up);
            Expect(focus()==Named<Button>(launcher,Shown(launcher,"Play")?"Play":"Fix") || !focus().IsEnabled,"above the covers, the large button");
            // The controller speaks the same language.
            launcher.OnPad(Pad.Down);
            wait(60);
            Expect(focus() is ListBoxItem,"down again to the covers");
            launcher.OnPad(Pad.Next);
            wait(100);
            Expect(At(launcher,"ReliefTab") && focus() is RadioButton,"the next page, on its first choice: "+focus().Name);
            Tick(Way(launcher,"depth"));
            Named<RadioButton>(launcher,"WayDepth").Focus();
            launcher.OnPad(Pad.Left);
            wait(60);
            Expect(focus().Name=="WayGame" && Way(launcher,"depth").IsChecked==true,"a direction goes over a choice, without making it: "+focus().Name);
            launcher.OnPad(Pad.Choose);
            wait(60);
            Expect(Way(launcher,"game").IsChecked==true,"A makes it");
            keep(launcher.View,"focus");
            Named<CheckBox>(launcher,"AutoCalibrate").Focus();
            bool learned=Named<CheckBox>(launcher,"AutoCalibrate").IsChecked==true;
            launcher.OnPad(Pad.Choose);
            wait(60);
            Expect((Named<CheckBox>(launcher,"AutoCalibrate").IsChecked==true)!=learned,"and turns a switch");
            launcher.OnPad(Pad.Choose);
            wait(60);
            launcher.OnPad(Pad.Next);
            wait(100);
            Expect(At(launcher,"ScreenTab") && focus()==Named<ComboBox>(launcher,"Target"),"the screen, on its list: "+focus().Name);
            var target=Named<ComboBox>(launcher,"Target");
            object before=target.SelectedItem;
            launcher.OnPad(Pad.Down);
            wait(60);
            Expect(target.SelectedItem==before && focus()!=target,"past a closed list, which keeps its choice: "+focus().Name);
            target.Focus();
            launcher.OnPad(Pad.Choose);
            wait(250);
            Expect(target.IsDropDownOpen,"A opens it");
            launcher.OnPad(Pad.Back);
            wait(100);
            Expect(!target.IsDropDownOpen && At(launcher,"ScreenTab"),"B closes it, and nothing else");
            var strength=Named<Slider>(launcher,"Strength");
            strength.Focus();
            double value=strength.Value;
            launcher.OnPad(Pad.Right);
            wait(60);
            Expect(strength.Value==value+1,"the relief, one step at a time");
            launcher.OnPad(Pad.Down);
            wait(60);
            Expect(strength.Value==value+1 && focus()!=strength,"up and down go past it");
            strength.Value=value;
            launcher.OnPad(Pad.Back);
            wait(100);
            Expect(At(launcher,"LibraryTab") && focus() is ListBoxItem,"B comes back to the covers");
            launcher.OnPad(Pad.Previous);
            wait(100);
            Expect(At(launcher,"SetupTab"),"round and round");
            key(Key.Escape);
            Expect(At(launcher,"LibraryTab"),"Escape, as B");
            foreach(string name in new[]{"Target","Mode"}) {
                Tab(launcher,"ScreenTab");
                wait(100);
                var list=Named<ComboBox>(launcher,name);
                list.IsDropDownOpen=true;
                wait(350);
                keep((Visual)((System.Windows.Controls.Primitives.Popup)list.Template.FindName("PART_Popup",list)).Child,name);
                list.IsDropDownOpen=false;
                wait(100);
            }
            // The search, from anywhere.
            Expect(launcher.WindowKey(Key.F,ModifierKeys.Control),"Ctrl+F");
            wait(100);
            var filter=Named<TextBox>(launcher,"Search");
            Expect(filter.IsKeyboardFocused && At(launcher,"LibraryTab"),"the search box has the keyboard");
            filter.Text="pre";
            filter.SelectAll();
            // The Menu key, as pressed: opened by hand, the box would not know the menu is its own.
            InputManager.Current.ProcessInput(new KeyEventArgs(Keyboard.PrimaryDevice,PresentationSource.FromVisual(filter),0,Key.Apps){RoutedEvent=Keyboard.KeyUpEvent});
            wait(350);
            keep(filter.ContextMenu,"edit");
            Expect(filter.ContextMenu.IsOpen && ((MenuItem)filter.ContextMenu.Items[1]).IsEnabled,"its own menu opens, and Copy works");
            filter.ContextMenu.IsOpen=false;
            wait(150);
            key(Key.Enter);
            Expect(focus() is ListBoxItem && games.SelectedItem==games.Items[0],"Enter chooses the first answer");
            key(Key.Escape);
            Expect(filter.Text=="" && games.Items.Count>1,"Escape clears the search");
            games.SelectedItem=chosen;
            // The Tab key, through a whole page.
            Tab(launcher,"ReliefTab");
            Tick(Way(launcher,"game"));
            wait(100);
            Named<TabItem>(launcher,"ReliefTab").Focus();
            var walk=new List<string>();
            for(int i=0;i<14 && !walk.Contains("Play") && !walk.Contains("Fix");++i) {
                ((UIElement)Keyboard.FocusedElement).MoveFocus(new TraversalRequest(FocusNavigationDirection.Next));
                walk.Add(focus().Name);
            }
            Console.WriteLine("Tab: "+String.Join(" > ",walk));
            Expect(new[]{"WayAuto","WayGame","WayDepth","SharpLight","SharpMaximum","AutoCalibrate"}.All(walk.Contains),"every choice within reach of the Tab key");
            Tick(Way(launcher,"depth"));
            foreach(string tab in new[]{"ReliefTab","ScreenTab","SetupTab","LibraryTab"}) {
                Tab(launcher,tab);
                wait(200);
                keep(launcher.View,tab);
                Expect(launcher.View.ActualWidth==wide && launcher.View.ActualHeight==high,"the window never changes its size by itself");
            }
            // A question, answered from the sofa: the first press says no, unless the other answer is gone to.
            foreach(bool yes in new[]{false,true}) {
                var question=new Question(launcher.View,"A game\nC:\\Game.exe\n\nInstall?",text=>text);
                bool answer=yes;
                question.View.ContentRendered+=(s,e)=>{
                    question.View.Activate();
                    wait(150);
                    if(!(focus() is Button)) { launcher.OnPad(Pad.Right); wait(60); }
                    for(int i=0;i<3 && focus()!=(answer?question.Yes:question.No);++i) { launcher.OnPad(i==0?Pad.Left:Pad.Right); wait(60); }
                    Expect(focus()==(answer?question.Yes:question.No),"both answers within reach of the controller");
                    launcher.OnPad(Pad.Choose);
                };
                question.View.ShowDialog();
                Expect(question.Accepted==yes,"answered with the controller");
            }
            var left=new Question(launcher.View,"A game\nC:\\Game.exe\n\nInstall?",text=>text);
            left.View.ContentRendered+=(s,e)=>{ left.View.Activate(); wait(150); launcher.OnPad(Pad.Back); };
            left.View.ShowDialog();
            Expect(!left.Accepted,"B is no");
            games.ContextMenu.PlacementTarget=games;
            games.ContextMenu.IsOpen=true;
            wait(300);
            keep(games.ContextMenu,"cover");
            games.ContextMenu.IsOpen=false;
            var tip=new ToolTip{Content="Garde ce jeu dans la bibliothèque, avec ses fichiers et ses réglages.",PlacementTarget=Named<Button>(launcher,"Tidy")};
            Named<Button>(launcher,"Tidy").ToolTip=tip;
            tip.IsOpen=true;
            wait(250);
            keep(tip,"tip");
            tip.IsOpen=false;
            launcher.View.Close();
        }
        // A key press needs a window it comes from: none is shown for the checks.
        sealed class FakeSource : PresentationSource {
            public override Visual RootVisual { get; set; }
            public override bool IsDisposed { get { return false; } }
            protected override CompositionTarget GetCompositionTargetCore() { return null; }
        }
        // The launcher around the two eyes. Drawn for the checks: nothing is started, no engine, no game.
        static void EyesChecks(string scratch,bool preview) {
            const string possible="argument=yes rectangle=yes framing=long spacing=yes";
            const string never="argument=no rectangle=no framing=no spacing=no";
            const string attempt="argument=yes rectangle=no framing=no spacing=no";
            Func<string,Game> make=name=>{
                string file=Path.Combine(scratch,"Eyes",name,name,@"Binaries\Win64",name+"-Win64-Shipping.exe");
                Fake(file);
                return new Game{Title=name,FolderId=Games.LocalKey(Path.Combine(scratch,"Eyes",name)),Root=Path.Combine(scratch,"Eyes",name),
                    Exe=file,Choices=new List<string>{file}};
            };
            var a=make("EyesAlpha"); var b=make("EyesBeta");
            var lib=new LibrarySettings{Language="en"};
            foreach(var g in new[]{a,b}) lib.Profiles[g.Key]=new Preferences{Game=g.Exe,ReviewedExe=g.Exe,Target="window",Format="sequential",Language="en"};
            lib.Selected=a.Key;
            var pa=lib.Profiles[a.Key]; var pb=lib.Profiles[b.Key];
            string question=null; bool accept=false; int questions=0;
            var launcher=new Launcher(lib,new List<Game>{a,b},true,msg=>{ question=msg; ++questions; return accept; });
            var picker=Named<ListBox>(launcher,"Games");
            var line=(TextBlock)launcher.View.FindName("State");
            var play=(Button)launcher.View.FindName("Play");
            var retry=(Button)launcher.View.FindName("RetryEyes");
            Action language=()=>((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));

            // The page.
            Expect(At(launcher,"LibraryTab"),"the covers at first");
            Tab(launcher,"ReliefTab");
            Expect(At(launcher,"ReliefTab") && Shown(launcher,"HeroPane") && Shown(launcher,"LaunchActions") && !Shown(launcher,"LibraryTools"),"the game and its large button stay in sight");
            Expect(new[]{"WayAutoName","WayGameName","WayDepthName"}.Select(n=>Named<TextBlock>(launcher,n).Text)
                       .SequenceEqual(new[]{"Automatic","The game's two eyes","Depth"}) &&
                   new[]{"SharpLightName","SharpExactName","SharpMaximumName"}.Select(n=>Named<TextBlock>(launcher,n).Text)
                       .SequenceEqual(new[]{"Light","Exact","Maximum · heavy"}),"three ways, three levels");
            Expect(!Shown(launcher,"SharpPane"),"the sharpness, for two eyes only");
            Expect(Way(launcher,"depth").IsChecked==true && Way(launcher,"auto").IsChecked==false && Way(launcher,"game").IsChecked==false && line.Text=="Ready to play in 3D" &&
                   Named<TextBlock>(launcher,"WayText").Text==Tip(Way(launcher,"depth")),"a new game: Depth, explained, and nothing changes");
            Tick(Way(launcher,"game"));
            Expect(ReliefRoute.Of(pa)=="game" && ReliefRoute.Of(pb)=="depth" && Way(launcher,"game").IsChecked==true && Way(launcher,"depth").IsChecked==false &&
                   Shown(launcher,"SharpPane"),"chosen for this game only");
            Expect(line.Text=="Ready to play in 3D, with the game's own two eyes" && play.IsEnabled,"said on the state line: "+line.Text);
            Expect(Sharp(launcher,"light").IsChecked==true && Note(launcher,Sharp(launcher,"light"))=="about 1280 × 1440" &&
                   Note(launcher,Sharp(launcher,"exact"))=="2560 × 1440" && Note(launcher,Sharp(launcher,"maximum"))=="2560 × 2880","the size of an eye in each level");
            var eyes=new[]{"SharpLightShape","SharpExactShape","SharpMaximumShape"}.Select(n=>Named<System.Windows.Shapes.Rectangle>(launcher,n)).ToArray();
            Expect(Math.Abs(eyes[0].Width*2-eyes[1].Width)<=1 && eyes[0].Height==eyes[1].Height && eyes[1].Width==eyes[2].Width &&
                   Math.Abs(eyes[1].Height*2-eyes[2].Height)<=1,"each eye drawn to the same scale");
            Expect(!Sharp(launcher,"exact").IsEnabled && Tip(Sharp(launcher,"exact")).StartsWith("For Exact, play once in Light",StringComparison.Ordinal) &&
                   Shown(launcher,"SharpWhy") && Named<TextBlock>(launcher,"SharpWhy").Text==Tip(Sharp(launcher,"exact")) &&
                   ToolTipService.GetShowOnDisabled(Sharp(launcher,"exact")),"Exact waits for an interface seen apart, and says so in plain sight");
            pa.Views.Apart=true;
            pa.Format="fp720:50";
            Reopen(launcher);
            Expect(!Sharp(launcher,"exact").IsEnabled && Named<TextBlock>(launcher,"SharpWhy").Text=="On this output, Exact would give no more than Light.",
                   "nor is it offered where it gives nothing");
            pa.Format="sequential";
            Reopen(launcher);
            Expect(Sharp(launcher,"exact").IsEnabled && !Shown(launcher,"SharpWhy"),"then it is offered");
            Tick(Sharp(launcher,"exact"));
            Expect(EyeSharpness.Of(pa)=="exact" && Sharp(launcher,"exact").IsChecked==true && !line.Text.Contains("1440"),"Exact chosen: its size is written on its card alone");
            Expect(!Tip(Sharp(launcher,"exact")).Contains("as much as Maximum"),"seen apart: it costs what it shows");
            pa.Views.Apart=false;
            Reopen(launcher);
            Expect(Sharp(launcher,"exact").IsEnabled && Sharp(launcher,"exact").IsChecked==true,"a level already chosen is never taken away");
            // S.T.A.L.K.E.R. 2: played in its two eyes, recognised, and Exact stayed locked.
            Tick(Sharp(launcher,"light"));
            Expect(!Sharp(launcher,"exact").IsEnabled,"locked again");
            pa.Views.Learn(ViewsAnswer.Read(a.Exe,possible));
            Reopen(launcher);
            Expect(Sharp(launcher,"exact").IsEnabled && !Shown(launcher,"SharpWhy") && Tip(Sharp(launcher,"exact")).Contains("as much as Maximum"),
                   "a program that is recognised has Exact at once, with what it costs at first");
            pa.Views.Answer=null; pa.Views.Meet(a.Exe);
            Reopen(launcher);
            Tick(Sharp(launcher,"maximum"));
            Expect(EyeSharpness.Of(pa)=="maximum" && pa.OwnViewsDouble && Sharp(launcher,"maximum").IsChecked==true,"Maximum chosen");
            Tick(Sharp(launcher,"light"));
            Expect(!Named<CheckBox>(launcher,"Interpolation").IsEnabled && Named<TextBlock>(launcher,"InterpolationText").Text=="Not with shutter glasses.","off, with the reason written");
            pa.FrameGeneration=true;
            Reopen(launcher);
            Expect(Named<CheckBox>(launcher,"Interpolation").IsChecked==false && !Named<CheckBox>(launcher,"Interpolation").IsEnabled &&
                   Named<TextBlock>(launcher,"InterpolationText").Text=="Not with shutter glasses. It comes back on another screen." && pa.FrameGeneration,"never lit while nothing is interpolated; the choice is kept, and said");
            var desk=Output.Parse("",false).Single();
            Environment.SetEnvironmentVariable("SYPLAY_REGIONAL_SESSION",Path.GetFileName(a.Exe));
            try {
                Expect(desk.Arguments(pa,false,1).Contains("--regional-depth") && !desk.Arguments(pa,false,1).Contains("--framegen"),"nor does it hold back anything else");
                pa.Format="anaglyph";
                Expect(!desk.Arguments(pa,false,1).Contains("--regional-depth") && desk.Arguments(pa,false,1).Contains("--framegen"),"back on another screen");
            } finally { Environment.SetEnvironmentVariable("SYPLAY_REGIONAL_SESSION",null); }
            pa.Format="sequential";
            pa.FrameGeneration=false;
            // Another game chosen above the page: the page follows.
            picker.SelectedItem=b;
            Expect(At(launcher,"ReliefTab") && Way(launcher,"depth").IsChecked==true && !Shown(launcher,"SharpPane"),"the page follows the game");
            picker.SelectedItem=a;
            Expect(Way(launcher,"game").IsChecked==true && ReliefRoute.Of(pb)=="depth","and comes back, with nothing written in the other");
            // Escape goes back to the covers, and does nothing more there.
            var escape=new KeyEventArgs(Keyboard.PrimaryDevice,new FakeSource(),0,Key.Escape){RoutedEvent=UIElement.KeyDownEvent};
            launcher.View.RaiseEvent(escape);
            Expect(escape.Handled && At(launcher,"LibraryTab"),"Escape comes back to the covers");
            escape=new KeyEventArgs(Keyboard.PrimaryDevice,new FakeSource(),0,Key.Escape){RoutedEvent=UIElement.KeyDownEvent};
            launcher.View.RaiseEvent(escape);
            Expect(!escape.Handled && At(launcher,"LibraryTab"),"and stays there");
            Tab(launcher,"ReliefTab");

            // What the program says, on the entry.
            launcher.ViewsRead(pa,a.Exe,ViewsAnswer.Read(a.Exe,never));
            Expect(Way(launcher,"game").IsEnabled && Tip(Way(launcher,"game")).StartsWith("This game cannot draw both eyes",StringComparison.Ordinal),
                   "impossible, but already chosen: not taken away");
            Tick(Way(launcher,"depth"));
            Expect(!Way(launcher,"game").IsEnabled && ToolTipService.GetShowOnDisabled(Way(launcher,"game")) && line.Text=="Ready to play in 3D" &&
                   Note(launcher,Way(launcher,"game"))=="Not with this game",
                   "impossible: greyed, said on its card, with the reason in its tip");
            Tick(Way(launcher,"auto"));
            Expect(!Shown(launcher,"SharpPane") && Named<TextBlock>(launcher,"WayText").Text=="This game will use depth: it cannot draw both eyes itself." &&
                   line.Text=="Ready to play in 3D","automatic, and impossible: one sentence, and no sharpness to choose");
            launcher.ViewsRead(pa,a.Exe,ViewsAnswer.Read(a.Exe,possible));
            Expect(Shown(launcher,"SharpPane") && Named<TextBlock>(launcher,"WayText").Text==Tip(Way(launcher,"auto")),"automatic, and possible: the sharpness is there");
            Tick(Way(launcher,"depth"));
            launcher.ViewsRead(pa,a.Exe,ViewsAnswer.Read(a.Exe,attempt));
            Expect(Way(launcher,"game").IsEnabled && Tip(Way(launcher,"game")).Contains("It may still work"),"to be tried");
            language();
            Expect(new[]{"WayAutoName","WayGameName","WayDepthName"}.Select(n=>Named<TextBlock>(launcher,n).Text)
                       .SequenceEqual(new[]{"Automatique","Les deux yeux du jeu","Profondeur"}) &&
                   Named<TextBlock>(launcher,"SharpLabel").Text=="Netteté des deux yeux" && Tip(Way(launcher,"game")).Contains("peut marcher quand même") &&
                   Note(launcher,Way(launcher,"game"))=="Unreal · à essayer" && Named<TextBlock>(launcher,"SharpMaximumName").Text=="Maximale · lourd" &&
                   Note(launcher,Sharp(launcher,"light"))=="environ 1280 × 1440" && Named<TabItem>(launcher,"SetupTab").Header.ToString()=="Installation","the same in French");
            if(preview) RenderPage(launcher,"ReliefTab","launcher-manage-depth-fr.png");
            Tick(Way(launcher,"game"));
            Expect(line.Text=="Prêt à jouer en 3D, avec les deux yeux du jeu","and on the state line: "+line.Text);
            if(preview) {
                RenderPage(launcher,"ReliefTab","launcher-manage-relief-fr.png");
                RenderPage(launcher,"LibraryTab","launcher-eyes-fr.png");
            }
            language();
            if(preview) RenderPage(launcher,"ReliefTab","launcher-manage-relief-en.png");
            Tick(Way(launcher,"depth"));

            // The program is read apart from the window, one at a time, and a late answer goes to its own game.
            pa.Views=new ViewsRecord(); pb.Views=new ViewsRecord();
            var reads=new List<KeyValuePair<string,Action<ViewsAnswer>>>();
            launcher.viewsAsk=(file,then)=>reads.Add(new KeyValuePair<string,Action<ViewsAnswer>>(file,then));
            Tick(Way(launcher,"auto"));
            Expect(reads.Count==1 && reads[0].Key==a.Exe && !play.IsEnabled && line.Text=="Reading the game's program…","automatic waits for the answer, and says so");
            Expect(Tip(Way(launcher,"game"))=="Reading the game's program…" && Note(launcher,Way(launcher,"game"))=="Reading the game…","on the page too");
            Tick(Way(launcher,"depth"));
            Expect(play.IsEnabled && line.Text=="Ready to play in 3D" && reads.Count==1,"depth does not wait, nor asks twice");
            Tick(Way(launcher,"auto"));
            picker.SelectedItem=b;
            string before=line.Text;
            Expect(reads.Count==1 && before=="Ready to play in 3D" && play.IsEnabled,"another game chosen meanwhile: its turn comes later");
            launcher.ViewsRead(pa,a.Exe,ViewsAnswer.Read(a.Exe,possible));
            Expect(pa.Views.Answer!=null && pa.Views.Answer.Case==ViewsCase.Possible && pb.Views.Answer==null && line.Text==before && play.IsEnabled,
                   "a late answer goes to its own game");
            Expect(reads.Count==2 && reads[1].Key==b.Exe,"then the game on screen is read");
            Tick(Way(launcher,"auto"));
            Expect(!play.IsEnabled,"and waited for");
            reads[1].Value(null);
            Expect(play.IsEnabled && !ReliefRoute.TwoEyes(pb) && line.Text=="Ready to play in 3D" && reads.Count==2,
                   "a silent engine does not hold the game, and is not asked again at once");
            Expect(Way(launcher,"game").IsEnabled && Tip(Way(launcher,"game"))=="The game's program could not be read this time.","nor does it forbid anything");
            picker.SelectedItem=a;
            Expect(reads.Count==2 && ReliefRoute.TwoEyes(pa) && play.IsEnabled &&
                   line.Text=="Ready to play in 3D, with the game's own two eyes","an answer that holds is not asked again");
            File.AppendAllText(a.Exe,"update");
            picker.SelectedItem=b; picker.SelectedItem=a;
            Expect(reads.Count==3 && !play.IsEnabled,"an updated game is read again");
            launcher.ViewsRead(pa,Path.Combine(scratch,"another.exe"),ViewsAnswer.Read(b.Exe,possible));
            Expect(ReliefRoute.Case(pa)==ViewsCase.Unknown,"an answer about another program is not kept");
            launcher.ViewsRead(pa,a.Exe,ViewsAnswer.Read(a.Exe,possible));
            Expect(ReliefRoute.TwoEyes(pa) && play.IsEnabled,"and the new answer serves");

            // What the engine sees while the game runs. Only a start that asked for two eyes is told about it.
            Action connected=()=>launcher.ShowDepth("READY");
            Action<bool> begin=two=>{ launcher.Busy(true); launcher.BeginEyes(new EyesStart{TwoEyes=two},false); };
            var told=new[]{
                new[]{"no","The game is running without its two eyes. Close it, then play again from here.","Le jeu tourne sans ses deux yeux. Ferme-le, puis relance-le d’ici."},
                new[]{"blind","One eye loses its scenery: turn off DLSS, FSR or XeSS in the game.","Un œil perd son décor : coupe DLSS, FSR ou XeSS dans le jeu."},
                new[]{"single","This game does not draw both eyes. Start it again: SyPlay3D will use depth.","Ce jeu ne dessine pas les deux yeux. Relance-le : SyPlay3D prendra la profondeur."},
                new[]{"split","The game's interface stays cut in two: try HDR.","L’interface du jeu reste coupée : essaie le HDR."}};
            foreach(var row in told) {
                begin(true);
                connected();
                launcher.ShowViews("views:yes");
                Expect(!line.Text.Contains("\n"),"nothing to say yet");
                launcher.ShowViews("views:"+row[0]);
                Expect(line.Text.EndsWith("\n"+row[1],StringComparison.Ordinal),"told: "+row[0]);
                connected();
                launcher.ShowDepth("NO_SCENE");
                Expect(line.Text=="No usable scene depth\n"+row[1],"kept over what comes next: "+row[0]);
                launcher.ShowDepth("READY");
                Expect(Locale.Text(row[1],true)==row[2],"in French: "+row[0]);
                launcher.Finish(0);
                Expect(line.Text=="Session ended.\n"+row[1] && play.Content.ToString()=="Play in 3D","told again when the session ends: "+line.Text);
                pa.Views.Forgive();
                begin(false);
                connected();
                launcher.ShowViews("views:"+row[0]);
                connected();
                Expect(line.Text=="Game connected","a start in depth is told nothing: "+row[0]);
                launcher.Finish(0);
                Expect(line.Text=="Session ended." && !pa.Views.Alone,"nor at the end: "+row[0]);
            }
            begin(true);
            launcher.ShowViews("views:blind");
            launcher.ShowViews("views:split");
            Expect(line.Text.EndsWith("in the game.",StringComparison.Ordinal),"the lost eye comes first");
            launcher.ShowViews("views:two");
            Expect(line.Text.EndsWith("try HDR.",StringComparison.Ordinal) && pa.Views.Two,"its scenery back: the interface is left");
            launcher.ShowViews("views:apart");
            Expect(!line.Text.Contains("\n") && pa.Views.Apart,"apart: nothing more to say, and it is remembered");
            launcher.Finish(0);
            Expect(line.Text.Contains("choose Exact in Relief.") && pa.Views.Proposed,"after a good start in Light, Exact is proposed: "+line.Text);
            begin(true); launcher.ShowViews("views:two"); launcher.Finish(0);
            Expect(line.Text=="Session ended.","once");
            begin(true);
            ReliefRoute.Choose(pa,ReliefRoute.Game);
            launcher.ShowViews("views:single");
            Expect(line.Text.EndsWith("Choose Depth in Relief, then start it again.",StringComparison.Ordinal),"depth would not come by itself: said otherwise");
            launcher.Finish(0);
            ReliefRoute.Choose(pa,ReliefRoute.Auto);
            launcher.Busy(true);
            launcher.BeginEyes(new EyesStart{TwoEyes=true},true);
            launcher.ShowViews("views:no");
            Expect(line.Text.Contains("add -emulatestereo to its launch options"),"a Steam game that could not be told: how to tell it");
            launcher.Finish(0);

            // Automatic goes back to depth, says why, and can be told to try again.
            pa.Views.Forgive();
            begin(true);
            launcher.ShowViews("views:single");
            launcher.Finish(0);
            picker.SelectedItem=b; picker.SelectedItem=a;
            Expect(!ReliefRoute.TwoEyes(pa) && play.IsEnabled && line.Text=="Ready to play in 3D\nThis game does not draw both eyes: it starts in depth." &&
                   retry.Visibility==Visibility.Visible && retry.Content.ToString()=="Try the two eyes again","a single view: depth, said, with a way back: "+line.Text);
            retry.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(ReliefRoute.TwoEyes(pa) && retry.Visibility==Visibility.Collapsed && line.Text.Contains("the game's own two eyes") && !line.Text.Contains("\n"),"tried again");
            // A failed start, first in a game never seen in two views, then in one already seen.
            Action<bool> crash=seen=>{
                launcher.Busy(true);
                launcher.BeginEyes(new EyesStart{TwoEyes=true},false);
                launcher.NoteEyes(true);
                Expect(pa.Views.Started,"the start is noted");
                if(seen) { launcher.ShowViews("views:two"); Expect(!pa.Views.Started,"and the note cleared by two views"); }
                launcher.Finish(0);
            };
            pa.Views.Two=false;
            crash(false);
            Expect(pa.Views.Failed==1 && !ReliefRoute.TwoEyes(pa) && line.Text=="Session ended.\nThe game closed while starting with its two eyes. Next time, SyPlay3D will use depth." &&
                   retry.Visibility==Visibility.Visible,"closed at the start: depth next time, and it is said: "+line.Text);
            if(preview) { language(); Render(launcher,Path.Combine(AppFiles.Bin,"launcher-eyes-retry-fr.png")); language(); }
            picker.SelectedItem=b; picker.SelectedItem=a;
            Expect(line.Text=="Ready to play in 3D\nThe game closed while starting with its two eyes: it starts in depth." && play.IsEnabled,"and still, later: "+line.Text);
            retry.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Expect(pa.Views.Failed==0 && ReliefRoute.TwoEyes(pa),"until the player tries again");
            crash(true);
            Expect(pa.Views.Failed==0 && pa.Views.Two,"two views seen: closing is only closing");
            crash(false);
            Expect(pa.Views.Failed==1 && ReliefRoute.TwoEyes(pa) && line.Text.EndsWith("\nThe game closed while starting with its two eyes.",StringComparison.Ordinal),
                   "a game already seen: told, and tried again by itself: "+line.Text);
            crash(false);
            Expect(pa.Views.Failed==2 && !ReliefRoute.TwoEyes(pa),"twice in a row: depth");
            pa.Views.Forgive();
            // The launcher or the PC went down with the game: the note is still there the next time.
            pa.Views.Two=false; pa.Views.Started=true;
            picker.SelectedItem=b; picker.SelectedItem=a;
            Expect(pa.Views.Failed==1 && !pa.Views.Started && !ReliefRoute.TwoEyes(pa),"a note that still stands is a failed start");
            pa.Views.Forgive();
            begin(true); launcher.NoteEyes(true); launcher.ShowViews("views:no"); launcher.Finish(0);
            Expect(pa.Views.Failed==0 && !pa.Views.Started,"a game that was not told did not fail in two eyes");

            // Game.ini: one question a game, only for a window larger than the screen.
            string ini=GameIni.Window.Locate(a.Exe), engine=GameIni.Blur.Locate(a.Exe);
            pa.Views.Blur.Word="no";
            ReliefRoute.Choose(pa,ReliefRoute.Game);
            EyeSharpness.Choose(pa,EyeSharpness.Light);
            var start=launcher.PrepareEyes();
            Expect(start.TwoEyes && !start.Window.Known && !start.Exact && questions==0 && !File.Exists(ini),"Light asks nothing and writes nothing");
            EyeSharpness.Choose(pa,EyeSharpness.Exact);
            start=launcher.PrepareEyes();
            Expect(questions==1 && question.Contains(ini) && question.Contains("bUseBorderlessWindow=True") && question.Contains(a.Title),"the exact file and the one line are shown");
            Expect(start.TwoEyes && !start.Window.Known && !start.Exact && !File.Exists(ini) && pa.Views.GameIni=="no" && EyeSharpness.Of(pa)=="light",
                   "no: Light for this game, and no file");
            launcher.PrepareEyes();
            Expect(questions==1,"asked once");
            EyeSharpness.Choose(pa,EyeSharpness.Exact);
            accept=true;
            start=launcher.PrepareEyes();
            Expect(questions==2 && start.Window.Width==5120 && start.Window.Height==2880 && start.Exact && GameIni.Window.State(ini)==IniState.Conforming &&
                   pa.Views.GameIni=="yes","another level chosen, and yes this time");
            string wrote=File.ReadAllText(ini);
            var stamp=File.GetLastWriteTimeUtc(ini);
            EyeSharpness.Choose(pa,EyeSharpness.Maximum);
            start=launcher.PrepareEyes();
            Expect(questions==2 && start.Window.Width==5120 && !start.Exact && File.GetLastWriteTimeUtc(ini)==stamp,"yes holds for the game, whatever the level");
            File.SetAttributes(ini,FileAttributes.Normal);
            File.WriteAllText(ini,"[Mine]\r\n");
            accept=false;
            start=launcher.PrepareEyes();
            Expect(questions==3 && File.ReadAllText(ini)=="[Mine]\r\n" && !start.Window.Known,"a file changed since is not changed again without a word");
            File.Delete(ini);
            Directory.CreateDirectory(ini);
            pa.Views.GameIni=null; pa.Views.IniWritten=null;
            EyeSharpness.Choose(pa,EyeSharpness.Exact);
            start=launcher.PrepareEyes();
            Expect(questions==3 && !start.Window.Known && start.Notice!=null && EyeSharpness.Of(pa)=="exact","a file that cannot be prepared: Light this time, and it is said");
            launcher.Busy(true); launcher.BeginEyes(start,false);
            Expect(line.Text.EndsWith(start.Notice,StringComparison.Ordinal) && Locale.Text(start.Notice,true)!=start.Notice,"on the state line");
            launcher.Finish(0);
            Directory.Delete(ini);
            ReliefRoute.Choose(pa,ReliefRoute.Depth);
            Expect(!launcher.PrepareEyes().TwoEyes && questions==3 && !File.Exists(engine),"depth asks nothing");

            // Engine.ini: the game's depth blur, which goes wrong in the second view of some games. One question a game too.
            Action bothEyes=()=>ReliefRoute.Choose(pa,ReliefRoute.Game), depth=()=>ReliefRoute.Choose(pa,ReliefRoute.Depth);
            pa.Views.Blur.Word=null;
            questions=0; accept=false;
            depth(); launcher.PrepareEyes();
            Expect(questions==0,"nothing in depth: the blur is right there");
            bothEyes(); EyeSharpness.Choose(pa,EyeSharpness.Light);
            start=launcher.PrepareEyes();
            Expect(questions==1 && question.Contains(engine) && question.Contains("[SystemSettings]\nr.DepthOfFieldQuality=0") && question.Contains(a.Title),
                   "the exact file and the one line are shown, in Light too: "+question);
            Expect(start.TwoEyes && start.Notice==null && !File.Exists(engine) && pa.Views.Blur.Word=="no","no: the game starts all the same, with its blur");
            launcher.PrepareEyes();
            Expect(questions==1,"asked once");
            pa.Views.Blur.Word=null; accept=true;
            launcher.PrepareEyes();
            Expect(questions==2 && GameIni.Blur.State(engine)==IniState.Conforming && pa.Views.Blur.Word=="yes" && pa.Views.Blur.Written!=null,"yes: written");
            stamp=File.GetLastWriteTimeUtc(engine);
            launcher.PrepareEyes();
            Expect(questions==2 && File.GetLastWriteTimeUtc(engine)==stamp,"once for all");
            depth(); launcher.PrepareEyes();
            Expect(questions==2 && !File.Exists(engine) && pa.Views.Blur.Word=="yes" && pa.Views.Blur.Written==null,"in depth the game has its blur back");
            bothEyes(); launcher.PrepareEyes();
            Expect(questions==2 && GameIni.Blur.State(engine)==IniState.Conforming,"and loses it again in two eyes, without a word");
            pa.Views.Blur.Word="no"; launcher.PrepareEyes();
            Expect(questions==2 && !File.Exists(engine) && pa.Views.Blur.Word=="no","the player changed their mind: given back");
            // One question a start: the window's goes first.
            pa.Views.Blur.Word=null; pa.Views.GameIni=null; EyeSharpness.Choose(pa,EyeSharpness.Maximum);
            launcher.PrepareEyes();
            Expect(questions==3 && question.Contains("bUseBorderlessWindow") && !File.Exists(engine),"the window first");
            launcher.PrepareEyes();
            Expect(questions==4 && question.Contains("r.DepthOfFieldQuality") && File.Exists(engine),"the blur at the next start");
            // Written by someone else, or changed since.
            File.SetAttributes(engine,FileAttributes.Normal);
            File.WriteAllText(engine,"[Mine]\r\n");
            accept=false; launcher.PrepareEyes();
            Expect(questions==5 && File.ReadAllText(engine)=="[Mine]\r\n" && pa.Views.Blur.Word=="no","a file changed since is not changed again without a word");
            depth(); launcher.PrepareEyes(); bothEyes();
            Expect(File.ReadAllText(engine)=="[Mine]\r\n" && pa.Views.Blur.Written==null,"nor given back over what the player wrote");
            File.WriteAllText(engine,"[SystemSettings]\r\nr.DepthOfFieldQuality=0\r\n");
            pa.Views.Blur.Word=null; launcher.PrepareEyes(); depth(); launcher.PrepareEyes(); bothEyes();
            Expect(questions==5 && File.ReadAllText(engine).EndsWith("Quality=0\r\n",StringComparison.Ordinal) && pa.Views.Blur.Written==null,
                   "already off by the player's own hand: nothing to ask, nothing to take back");
            File.Delete(engine);
            Directory.CreateDirectory(engine);
            pa.Views.Blur.Word="yes";
            start=launcher.PrepareEyes();
            Expect(questions==5 && start.TwoEyes && start.Window.Known && start.Notice!=null,"a file that cannot be prepared: it is said, and the start is as asked");
            launcher.Busy(true); launcher.BeginEyes(start,false);
            launcher.ShowViews("views:two");
            Expect(line.Text.EndsWith(start.Notice,StringComparison.Ordinal) && Locale.Text(start.Notice,true)!=start.Notice,"and stays said while the two eyes are there: "+line.Text);
            launcher.Finish(0);
            Directory.Delete(engine);

            // The same choice on the Relief page.
            pa.Views.Blur.Word=null; accept=false;
            Reopen(launcher);
            var blur=Named<CheckBox>(launcher,"BlurOff");
            Expect(Shown(launcher,"BlurPane") && blur.IsEnabled && blur.IsChecked==false,"a choice of the two eyes, not made yet");
            questions=0; blur.IsChecked=true;
            Expect(questions==1 && question.Contains(engine) && blur.IsChecked==false && pa.Views.Blur.Word=="no" && !File.Exists(engine),"it asks, and a no is a no");
            accept=true; blur.IsChecked=true;
            Expect(questions==2 && blur.IsChecked==true && pa.Views.Blur.Word=="yes" && !File.Exists(engine),"a yes, for the next start");
            launcher.PrepareEyes();
            Expect(questions==2 && File.Exists(engine),"which asks nothing more");
            blur.IsChecked=false;
            Expect(questions==2 && pa.Views.Blur.Word=="no" && File.Exists(engine),"back to the game's own blur, at the next start");
            launcher.PrepareEyes();
            Expect(!File.Exists(engine),"given back then");
            Way(launcher,"depth").IsChecked=true;
            Expect(!Shown(launcher,"BlurPane"),"nothing to choose in depth");
            Way(launcher,"game").IsChecked=true;
            File.WriteAllText(engine,"[SystemSettings]\r\nr.DepthOfFieldQuality=0\r\n");
            Reopen(launcher);
            Expect(Shown(launcher,"BlurPane") && blur.IsChecked==true && !blur.IsEnabled,"off by the player's own hand: shown, and left to them");
            File.Delete(engine);
            File.SetAttributes(ini,FileAttributes.Normal);
            Mirrors(scratch);
            // Laid out otherwise: started as in 0.5.19, with no file to prepare.
            var c=new Game{Title="Bare",FolderId="local-bare",Root=scratch,Exe=Path.Combine(scratch,"Bare.exe"),Choices=new List<string>{Path.Combine(scratch,"Bare.exe")}};
            Fake(c.Exe);
            lib=new LibrarySettings{Language="en"};
            lib.Profiles[c.Key]=new Preferences{Game=c.Exe,ReviewedExe=c.Exe,Target="window",Format="sequential",OwnViews=true,OwnViewsDouble=true};
            launcher=new Launcher(lib,new List<Game>{c},true,msg=>{ throw new Exception("no question here"); });
            start=launcher.PrepareEyes();
            Expect(start.TwoEyes && start.Window.Width==5120 && start.Window.Height==2880 && !start.Exact,"the two beta boxes start a game as they did");
        }
        // Lumen's reflections, wrong in the right eye of S.T.A.L.K.E.R. 2 (23 December 2026): the same file as the blur.
        static void Mirrors(string scratch) {
            Func<string,Launcher> open=null;
            string question=null; bool accept=true; int questions=0;
            Preferences p=null; string engine=null;
            open=name=>{
                string file=Path.Combine(scratch,"Mirrors",name,name,@"Binaries\Win64",name+"-Win64-Shipping.exe");
                Fake(file);
                var game=new Game{Title=name,FolderId=Games.LocalKey(Path.Combine(scratch,"Mirrors",name)),Root=Path.Combine(scratch,"Mirrors",name),
                    Exe=file,Choices=new List<string>{file}};
                var lib=new LibrarySettings{Language="en"};
                p=lib.Profiles[game.Key]=new Preferences{Game=file,ReviewedExe=file,Target="window",Format="sequential",Language="en"};
                ReliefRoute.Choose(p,ReliefRoute.Game);
                engine=GameIni.Blur.Locate(file);
                return new Launcher(lib,new List<Game>{game},true,msg=>{ question=msg; ++questions; return accept; });
            };
            const string blur="r.DepthOfFieldQuality=0", mirrors="r.Lumen.Reflections.Allow=0", water="r.Refraction.Blur.TemporalAA=0";
            Func<string> text=()=>File.Exists(engine) ? File.ReadAllText(engine) : null;
            Func<int> beside=()=>Directory.GetFiles(Path.GetDirectoryName(engine)).Length;

            var launcher=open("Stalker2");
            Directory.CreateDirectory(Path.GetDirectoryName(engine));
            const string own="[Core.System]\r\nPaths=x\r\n";
            File.WriteAllText(engine,own);
            launcher.PrepareEyes();
            Expect(questions==1 && question.Contains(engine) && question.Contains(blur) && question.Contains(mirrors) && question.Contains(water),"three lines, one question: "+question);
            Expect(text()==own+"\r\n[SystemSettings]\r\n"+blur+"\r\n"+mirrors+"\r\n"+water+"\r\n" && p.Views.Blur.Word=="yes" && p.Views.Reflections=="yes" && p.Views.Refractions=="yes" && beside()==2,"written once: "+text());
            launcher.PrepareEyes();
            ReliefRoute.Choose(p,ReliefRoute.Depth); launcher.PrepareEyes();
            Expect(questions==1 && text()==own && p.Views.Reflections=="yes" && p.Views.Refractions=="yes" && p.Views.Blur.Word=="yes" && beside()==1,"given back in depth, and the word stays");
            ReliefRoute.Choose(p,ReliefRoute.Game); launcher.PrepareEyes();
            Expect(questions==1 && text().Contains(mirrors) && text().Contains(blur) && text().Contains(water),"there again in two eyes");
            // One of them is changed: from the original again, never one file over the other.
            p.Views.Blur.Word="no"; launcher.PrepareEyes();
            Expect(questions==1 && text()==own+"\r\n[SystemSettings]\r\n"+mirrors+"\r\n"+water+"\r\n" && p.Views.Blur.Word=="no" && beside()==2,"the blur is back, the others stay off: "+text());
            launcher.PrepareEyes();
            Expect(p.Views.Blur.Word=="no" && questions==1,"and a no is never a yes");
            p.Views.Reflections="no"; launcher.PrepareEyes();
            Expect(text()==own+"\r\n[SystemSettings]\r\n"+water+"\r\n" && questions==1,"the water alone: "+text());
            p.Views.Refractions="no"; launcher.PrepareEyes();
            Expect(text()==own && beside()==1 && p.Views.Blur.Written==null,"none: the game's own file");

            // As 0.6.5 left it: the blur's line written, nothing said of the reflections.
            p.Views.Blur.Word="yes"; p.Views.Reflections="no"; launcher.PrepareEyes();
            p.Views.Blur.Lines=null; p.Views.Reflections=null;
            Expect(questions==1 && text().Contains(blur) && !text().Contains(mirrors),"the file of 0.6.5");
            accept=false; launcher.PrepareEyes();
            Expect(questions==2 && question.Contains(mirrors) && !question.Contains(blur) && text().Contains(blur) && !text().Contains(mirrors) &&
                   p.Views.Reflections=="no" && p.Views.Blur.Word=="yes","asked about the new line only; no, and the other one stays");
            launcher.PrepareEyes();
            Expect(questions==2,"asked once");
            p.Views.Reflections=null; accept=true; launcher.PrepareEyes();
            Expect(questions==3 && text()==own+"\r\n[SystemSettings]\r\n"+blur+"\r\n"+mirrors+"\r\n" && beside()==2,"yes: one file, from the original");
            // As 0.6.9 left it: both of these written, nothing said of the water.
            p.Views.Refractions=null; launcher.PrepareEyes();
            Expect(questions==4 && question.Contains(water) && !question.Contains(blur) && !question.Contains(mirrors) && p.Views.Refractions=="yes" &&
                   text()==own+"\r\n[SystemSettings]\r\n"+blur+"\r\n"+mirrors+"\r\n"+water+"\r\n" && beside()==2,"asked about the water only: "+text());
            // Changed since by the player: asked again, and never taken back.
            File.SetAttributes(engine,FileAttributes.Normal);
            File.WriteAllText(engine,"[Mine]\r\n");
            ReliefRoute.Choose(p,ReliefRoute.Depth); launcher.PrepareEyes();
            Expect(text()=="[Mine]\r\n" && p.Views.Reflections==null && p.Views.Refractions==null && p.Views.Blur.Word==null && p.Views.Blur.Written==null,"theirs");
            ReliefRoute.Choose(p,ReliefRoute.Game); accept=false; launcher.PrepareEyes();
            Expect(questions==5 && text()=="[Mine]\r\n","and asked before it is touched");
            foreach(var f in Directory.GetFiles(Path.GetDirectoryName(engine))) { File.SetAttributes(f,FileAttributes.Normal); File.Delete(f); }

            // Its own "Async compute": read, said on the page and at a start, never written; gone once it is off.
            string applied=Path.Combine(GameIni.Local,"Stalker2",@"Saved\GameSettings\AppliedSettingsWin64.cfg");
            Directory.CreateDirectory(Path.GetDirectoryName(applied));
            p.Views.Blur.Word=p.Views.Reflections=p.Views.Refractions="no"; questions=0;
            foreach(string said in new[]{"AsyncCompute = true\r\n","ShowHUD = true\r\nasynccompute=True","AsyncCompute = false\r\n","AsyncCompute = true\r\nAsyncCompute = false\r\n","Other = true\r\n",""}) {
                bool on=!said.Contains("false") && said.IndexOf("async",StringComparison.OrdinalIgnoreCase)>=0;
                File.WriteAllText(applied,said,new System.Text.UTF8Encoding(true));
                ReliefRoute.Choose(p,ReliefRoute.Game);
                Reopen(launcher);
                var begun=launcher.PrepareEyes();
                Expect(Shown(launcher,"AsyncPane")==on && (begun.Notice!=null)==on && File.ReadAllText(applied)==said,"\""+said+"\": "+begun.Notice);
                launcher.BeginEyes(begun,false);
                launcher.ShowViews("views:two");
                Expect(Named<TextBlock>(launcher,"State").Text.Contains("Async compute")==on,"said over the game: "+Named<TextBlock>(launcher,"State").Text);
                if(on) {
                    File.WriteAllText(applied,"AsyncCompute = false\r\n");
                    launcher.ShowViews("views:two");
                    Expect(!Named<TextBlock>(launcher,"State").Text.Contains("Async compute"),"and no longer, once off");
                    File.WriteAllText(applied,said,new System.Text.UTF8Encoding(true));
                    ReliefRoute.Choose(p,ReliefRoute.Depth);
                    Reopen(launcher);
                    Expect(!Shown(launcher,"AsyncPane") && launcher.PrepareEyes().Notice==null,"not in depth");
                }
            }
            File.Delete(applied);
            Expect(questions==0 && !GameIni.AsyncCompute(p.Game) && !GameIni.AsyncCompute(null) && !GameIni.AsyncCompute(@"C:\Else\Else.exe"),"nothing asked, nothing without the file");

            // Another game: its reflections are its own, until the player says otherwise on the page.
            launcher=open("MirrorsOther");
            questions=0; accept=true;
            launcher.PrepareEyes();
            Expect(questions==1 && !question.Contains("Lumen") && !text().Contains("Lumen") && !question.Contains("Refraction") && !text().Contains("Refraction"),"not asked where it is not known to be needed");
            Reopen(launcher);
            var off=Named<CheckBox>(launcher,"ReflectionsOff");
            Expect(Shown(launcher,"ReflectionsPane") && off.IsEnabled && off.IsChecked==false && Named<CheckBox>(launcher,"BlurOff").IsChecked==true,"a switch for it");
            accept=false; off.IsChecked=true;
            Expect(questions==2 && question.Contains(mirrors) && !question.Contains(blur) && off.IsChecked==false && p.Views.Reflections=="no","it asks, and a no is a no");
            accept=true; off.IsChecked=true;
            Expect(questions==3 && off.IsChecked==true && p.Views.Reflections=="yes" && !text().Contains("Lumen"),"a yes, for the next start");
            launcher.PrepareEyes();
            Expect(questions==3 && text()=="[SystemSettings]\r\n"+blur+"\r\n"+mirrors+"\r\n","which asks nothing more");
            Reopen(launcher);
            Expect(off.IsEnabled && off.IsChecked==true && Named<CheckBox>(launcher,"BlurOff").IsEnabled,"written here: still a choice");
            off.IsChecked=false; launcher.PrepareEyes();
            Expect(questions==3 && text()=="[SystemSettings]\r\n"+blur+"\r\n","and back");
            Reopen(launcher);
            var behind=Named<CheckBox>(launcher,"RefractionsOff");
            Expect(Shown(launcher,"RefractionsPane") && behind.IsEnabled && behind.IsChecked==false && off.IsChecked==false,"a switch for the water");
            behind.IsChecked=true; launcher.PrepareEyes();
            Expect(questions==4 && question.Contains(water) && !question.Contains(mirrors) && text()=="[SystemSettings]\r\n"+blur+"\r\n"+water+"\r\n" && p.Views.Reflections=="no","its own line: "+text());
            behind.IsChecked=false; launcher.PrepareEyes();
            Expect(questions==4 && text()=="[SystemSettings]\r\n"+blur+"\r\n","and back too");
            ReliefRoute.Choose(p,ReliefRoute.Depth); launcher.PrepareEyes();
            Expect(!File.Exists(engine),"no file where there was none");
            File.WriteAllText(engine,"[SystemSettings]\r\n"+mirrors+"\r\n");
            ReliefRoute.Choose(p,ReliefRoute.Game);
            Reopen(launcher);
            Expect(off.IsChecked==true && !off.IsEnabled && Named<CheckBox>(launcher,"BlurOff").IsEnabled,"off by the player's own hand: shown, and left to them");
            File.Delete(engine);
        }
        // The engine's pipe, with a program that speaks as it does: nothing of the bridge is used.
        static void EyesSession() {
            var loop=new DispatcherFrame();
            var timeout=new DispatcherTimer{Interval=TimeSpan.FromSeconds(20)};
            timeout.Tick+=(s,e)=>loop.Continue=false;
            var phases=new List<string>();
            int exit=-1, starts=0;
            var session=new Session(Dispatcher.CurrentDispatcher,"--pretend-engine now",()=>++starts,phases.Add,
                code=>{ exit=code; loop.Continue=false; },program:System.Reflection.Assembly.GetExecutingAssembly().Location);
            timeout.Start();
            session.Start();
            Dispatcher.PushFrame(loop);
            timeout.Stop();
            Expect(exit==0 && starts==1 && phases.SequenceEqual(new[]{"waiting","views:no","connected","views:two","views:apart","depth:READY"}),
                   "the engine's words, in order: "+exit+" "+String.Join(" ",phases));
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
            // SyPlayLeap writes to a real device: no check starts it, whatever the code under test does.
            LeapTool.Real=false;
            // Started by LeapChecks: a program that speaks and leaves as the tool does.
            if(args.Length==2 && args[0]=="--pretend-leap") {
                Console.WriteLine("reading the registers");
                Console.WriteLine("failed: pretended");
                Console.WriteLine();
                return int.Parse(args[1]);
            }
            // Started by ViewsChecks: the engine's answer about a program, or none for a long minute.
            if(args.Length==2 && args[0]=="--pretend-views") {
                if(args[1]=="unreadable") {
                    Console.WriteLine(ViewsAnswer.Prefix+"unreadable");
                    return 1;
                }
                if(args[1]!="") {
                    File.WriteAllText(args[1],Process.GetCurrentProcess().Id.ToString());
                    System.Threading.Thread.Sleep(60000);
                }
                Console.WriteLine(ViewsAnswer.Prefix+"argument=yes rectangle=yes framing=short spacing=no");
                return 0;
            }
            // Started by EyesSession: the engine's lines of a session, two of them unknown.
            if(args.Length==2 && args[0]=="--pretend-engine") {
                foreach(string said in new[]{"READY","VIEWS ARGUMENT no","CONNECTED","VIEWS ARGUMENT maybe","VIEWS SEEN two","VIEWS SEEN triple",
                        "VIEWS SEEN apart","DEPTH STATUS READY"}) Console.WriteLine("SYPLAY "+said);
                System.Threading.Thread.Sleep(2500);
                return 0;
            }
            RenderOptions.ProcessRenderMode=System.Windows.Interop.RenderMode.SoftwareOnly;
            var app=new Application();
            string scratch=Path.Combine(AppFiles.Bin,"test-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(scratch);
            // No check reads a program with the real engine, writes the player's library or reaches a real Game.ini.
            // The main screen is the one of the design's table.
            ViewsAnswer.Engine=program=>null;
            Launcher.LibraryFile=Path.Combine(scratch,"never-the-real-library.json");
            // Nor asks Steam for a cover, or keeps one beside the player's.
            Artwork.Web=address=>{ throw new Exception("the checks never go online"); };
            Artwork.Own=Path.Combine(scratch,"never-the-real-covers");
            GameIni.Local=Directory.CreateDirectory(Path.Combine(scratch,"Local été")).FullName;
            EyeSharpness.Screen=()=>new Pixels(2560,1440);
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
                CoverChecks(scratch,args.Contains("--preview"));
                PadChecks();
                StartupChecks();
                ViewsChecks(item,scratch);
                GameIniChecks(scratch);
                EyesChecks(scratch,args.Contains("--preview"));
                EyesSession();
                Badges(scratch,item,catalog.List().First(),args.Contains("--preview"),args.Contains("--menus"));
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
                    Expect(File.Exists(AppFiles.LeapTool) && File.Exists(Path.Combine(AppFiles.Bin,"leap","emitter.img")),
                           "single package includes the Leap Motion tool and the emitter");
                }
                prefs.Markers=true;
                prefs.Game=exe;
                prefs.Strength=15;
                var lib=LibrarySettings.Load(Path.Combine(scratch,"library.json"),prefs);
                lib.Folders.Add(games);
                var launcher=new Launcher(lib,catalog.List(),true);
                Expect(launcher.View.Title=="SyPlay3D" && Launcher.Version=="0.7.0" &&
                       ((TextBlock)launcher.View.FindName("ReleaseVersion")).Text==Launcher.Version,"product and version");
                var picker=Named<ListBox>(launcher,"Games");
                var filter=Named<TextBox>(launcher,"Search");
                Expect(picker.Items.Count==5 && ((Game)picker.SelectedItem).Cyberpunk,"game picker");
                filter.Text="pre";
                Expect(picker.Items.Count==1 && picker.Items[0]==item,"library search");
                picker.SelectedIndex=0;
                filter.Clear();
                Expect(lib.Selected==item.SteamId && !Shown(launcher,"MarkersPane"),
                       "Prey controls");
                ((Slider)launcher.View.FindName("Strength")).Value=23;
                var interpolation=(CheckBox)launcher.View.FindName("Interpolation");
                Expect(interpolation.IsChecked==false,"optional interpolation");
                Expect(Way(launcher,"depth").IsChecked==true && Way(launcher,"game").IsEnabled,
                       "a Steam game can be told to draw its own two views from here");
                lib.Profiles[item.SteamId].OwnViews=true;
                lib.Profiles[item.SteamId].OwnViewsDouble=true;
                interpolation.IsChecked=true;
                picker.SelectedItem=extra;
                Expect(!((Button)launcher.View.FindName("Play")).IsEnabled && lib.Profiles[extra.SteamId].AutoCalibrate,"experimental review");
                picker.SelectedItem=catalog.List().First();
                Expect(prefs.Strength==15 && ((Slider)launcher.View.FindName("Strength")).Value==15,"separate game settings");
                lib.Save(path);
                var restored=LibrarySettings.Load(path,new Preferences());
                Expect(!restored.Profiles["1091500"].FrameGeneration && restored.Profiles[item.SteamId].FrameGeneration,
                    "interpolation opt-in persists separately per game");
                Expect(!restored.Profiles["1091500"].OwnViews && restored.Profiles[item.SteamId].OwnViews
                    && !restored.Profiles["1091500"].OwnViewsDouble && restored.Profiles[item.SteamId].OwnViewsDouble,
                    "own views opt-in persists separately per game");
                Expect(restored.Selected=="1091500" && restored.Profiles[item.SteamId].Strength==23 && restored.Folders.Single()==games,"library persistence");
                Expect(((Button)launcher.View.FindName("Play")).IsEnabled,"preview");
                Render(launcher,Path.Combine(scratch,"fr.png"));
                ((Button)launcher.View.FindName("Lang")).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                Expect(prefs.Language=="en" && ((Button)launcher.View.FindName("Play")).Content.ToString()=="Play in 3D","language");
                filter.Text="480490";
                Expect(picker.Items.Count==1 && picker.Items[0]==item,"Steam AppID search");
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
                Tab(launcher,"ScreenTab");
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
                Expect(action("Play").IsEnabled && Shown(launcher,"HeroPane") && Shown(launcher,"Pages") &&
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
                Expect(!launcher.WindowKey(Key.Escape,ModifierKeys.None) && At(launcher,"ScreenTab"),"the page stays where it is during a session");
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
                LeapChecks(catalog,scratch,args.Contains("--preview"));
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
