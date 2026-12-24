using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;

namespace SyPlay {
    // One line of the Library page: a folder or a hidden game, and what its button does to it.
    internal sealed class ManagedRow {
        public string Title { get; set; }
        public string Detail { get; set; }
        public string Where { get; set; }       // in full, for a line cut short
        public string Action { get; set; }
        public string Label { get; set; }       // the button's name read aloud: it says which line it is about
        public Visibility DetailShown { get { return String.IsNullOrEmpty(Detail) ? Visibility.Collapsed : Visibility.Visible; } }
        internal object Target;
        internal bool Same(ManagedRow other) { return Title==other.Title && Label==other.Label && Equals(Target,other.Target); }
    }

    // A yes or no in the launcher's own colours. No is what Escape, Enter and closing the window answer.
    internal sealed class Question {
        public readonly Window View;
        public readonly Button Yes, No;
        public bool Accepted;

        static Brush Paint(byte r,byte g,byte b) { return new SolidColorBrush(Color.FromRgb(r,g,b)); }

        // `message`: the game, then its file, on two lines; what is asked follows, a blank line between paragraphs.
        public Question(Window owner,string message,Func<string,string> T) {
            View=new Window{Title="SyPlay3D",Width=600,SizeToContent=SizeToContent.Height,ResizeMode=ResizeMode.NoResize,
                MaxHeight=SystemParameters.WorkArea.Height,Background=owner.Background,Foreground=owner.Foreground,
                FontFamily=owner.FontFamily,FontSize=owner.FontSize,Resources=owner.Resources,ShowInTaskbar=false,UseLayoutRounding=true,
                WindowStartupLocation=owner.IsLoaded ? WindowStartupLocation.CenterOwner : WindowStartupLocation.CenterScreen};
            if(owner.IsLoaded) View.Owner=owner;
            Chrome.Dress(View);
            var page=new DockPanel{Margin=new Thickness(26,20,26,20)};
            Yes=new Button{Content=T("Yes"),MinWidth=120,Margin=new Thickness(10,0,0,0),Background=Paint(0x65,0xEE,0xD1),Foreground=Paint(0x0B,0x20,0x31)};
            No=new Button{Content=T("No"),IsCancel=true,IsDefault=true,MinWidth=120};
            var actions=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Right,Margin=new Thickness(0,20,0,0)};
            actions.Children.Add(No);
            actions.Children.Add(Yes);
            DockPanel.SetDock(actions,Dock.Bottom);
            page.Children.Add(actions);
            var words=new StackPanel();
            string[] parts=message.Split(new[]{"\n\n"},StringSplitOptions.None);
            string[] about=parts[0].Split(new[]{'\n'},2);
            words.Children.Add(new TextBlock{Text=about[0],FontSize=19,FontWeight=FontWeights.SemiBold,Foreground=Paint(0x80,0xF3,0xD8),TextWrapping=TextWrapping.Wrap});
            if(about.Length>1) words.Children.Add(new TextBlock{Text=about[1],FontSize=12,Foreground=Paint(0xA5,0xBD,0xD8),TextWrapping=TextWrapping.Wrap,Margin=new Thickness(0,3,0,0)});
            foreach(string part in parts.Skip(1).Where(p=>p.Trim().Length>0))
                words.Children.Add(new TextBlock{Text=part.Trim('\n'),TextWrapping=TextWrapping.Wrap,Margin=new Thickness(0,14,0,0)});
            page.Children.Add(new ScrollViewer{Content=words,Focusable=false,VerticalScrollBarVisibility=ScrollBarVisibility.Auto});
            View.Content=page;
            AutomationProperties.SetHelpText(View,message);
            Yes.Click+=(s,e)=>{ Accepted=true; View.Close(); };
            No.Click+=(s,e)=>View.Close();
            FocusManager.SetFocusedElement(View,No);
        }
        public static bool Ask(Window owner,string message,Func<string,string> T) {
            var question=new Question(owner,message,T);
            question.View.ShowDialog();
            return question.Accepted;
        }
    }

    // The pages about the game chosen: its relief, its setup, and the library's folders. What they show is read again
    // after every change.
    internal sealed partial class Launcher {
        static readonly KeyValuePair<string,string>[] Ways={
            new KeyValuePair<string,string>(ReliefRoute.Auto,"WayAuto"),new KeyValuePair<string,string>(ReliefRoute.Game,"WayGame"),
            new KeyValuePair<string,string>(ReliefRoute.Depth,"WayDepth")};
        static readonly KeyValuePair<string,string>[] Levels={
            new KeyValuePair<string,string>(EyeSharpness.Light,"SharpLight"),new KeyValuePair<string,string>(EyeSharpness.Exact,"SharpExact"),
            new KeyValuePair<string,string>(EyeSharpness.Maximum,"SharpMaximum")};
        static readonly KeyValuePair<CaptureMode,string>[] Modes={
            new KeyValuePair<CaptureMode,string>(CaptureMode.Standard,"ReShadeStandard"),
            new KeyValuePair<CaptureMode,string>(CaptureMode.Compatibility,"ReShadeCompatibility"),
            new KeyValuePair<CaptureMode,string>(CaptureMode.CaptureOnly,"ReShadeCaptureOnly")};
        static readonly bool OpticalFlow=File.Exists(System.IO.Path.Combine(Environment.SystemDirectory,"nvofapi64.dll"));

        bool showing;       // the pages are being filled: what their controls say then is not the player's word
        bool Manageable { get { return game!=null && game.Eligible; } }

        void BindManage() {
            foreach(var way in Ways) {
                string route=way.Key;
                Radio(way.Value).Checked+=(s,e)=>Managed(()=>{ ReliefRoute.Choose(prefs,route); EyesChanged(); });
            }
            foreach(var entry in Levels) {
                string level=entry.Key;
                Radio(entry.Value).Checked+=(s,e)=>Managed(()=>{ EyeSharpness.Choose(prefs,level); EyesChanged(); });
            }
            foreach(var entry in Modes) {
                var mode=entry.Key;
                // Both ask first. Declined, the page shows again what is really there.
                Radio(entry.Value).Checked+=(s,e)=>Managed(()=>{
                    if(installedMode.HasValue) ChangeMode(installedMode.Value,mode);
                    else Prepare(mode);
                });
            }
            foreach(var entry in new Dictionary<string,GameIni>{{"BlurOff",GameIni.Blur},{"ReflectionsOff",GameIni.Reflections},{"RefractionsOff",GameIni.Refractions}}) {
                var off=Find<CheckBox>(entry.Key);
                var line=entry.Value;
                // Its file is shown, and the line, before the yes; written at the next start in two eyes.
                RoutedEventHandler turn=(s,e)=>Managed(()=>{
                    if(off.IsChecked==true) AskEngine(line.Locate(game.Exe),line);
                    else prefs.Views.Say(line,"no");
                });
                off.Checked+=turn;
                off.Unchecked+=turn;
            }
            var interpolation=Find<CheckBox>("Interpolation");
            RoutedEventHandler change=(s,e)=>Managed(()=>prefs.FrameGeneration=interpolation.IsChecked==true);
            interpolation.Checked+=change;
            interpolation.Unchecked+=change;
            var program=Find<ComboBox>("Program");
            program.SelectionChanged+=(s,e)=>{
                int index=program.SelectedIndex;
                Managed(()=>{
                    if(index<0 || index>=game.Choices.Count || Games.Same(game.Exe,game.Choices[index])) return;
                    game.Exe=game.Choices[index];
                    ReadProfiles();
                    SelectGame(game);
                });
            };
            On("UpdateCapture",UpdateDiagnostics);
            On("ReShadeCheck",AskReShade);
            On("PauseAll",()=>ChangePause(Check.RuntimePaused));
            On("PauseCapture",()=>ChangePause(Check.CapturePaused));
            On("Retrain",()=>Retrain(game,Retraining));
            foreach(string rows in new[]{"FolderRows","HiddenRows"})
                Find<ItemsControl>(rows).AddHandler(Button.ClickEvent,new RoutedEventHandler((s,e)=>{
                    var button=e.OriginalSource as Button;
                    var row=button==null ? null : button.DataContext as ManagedRow;
                    if(row==null) return;
                    e.Handled=true;
                    Run(()=>{
                        if(row.Target is Game) SetHidden((Game)row.Target,false);
                        else RemoveFolder((string)row.Target);
                    });
                    ShowManage();
                    // The line and its button are gone: the keyboard stays on the page.
                    if(View.IsActive) B("Tidy").Focus();
                }));
        }
        // A choice made on the page, about the game on screen.
        void Managed(Action change) {
            if(showing) return;
            if(Manageable && session==null && !Scanning) Run(change);
            ShowManage();
        }

        void ShowManage() {
            if(showing) return;
            showing=true;
            try {
                Page("LibraryTab").Header=T("Library");
                Page("ReliefTab").Header=T("Relief");
                Page("ScreenTab").Header=T("Screen");
                Page("SetupTab").Header=T("Setup");
                Page("ReliefTab").IsEnabled=Page("SetupTab").IsEnabled=Manageable && !Scanning;
                if(!Manageable && (At("ReliefTab") || At("SetupTab"))) {
                    Pages.SelectedItem=Page("LibraryTab");
                    ShowTools();
                }
                bool waiting=Manageable && (diagnosticUpdate || eyesOutdated || runtimeUpdate);
                Page("SetupTab").Tag=waiting ? "waiting" : null;
                AutomationProperties.SetHelpText(Page("SetupTab"),!waiting ? "" : T(diagnosticUpdate || eyesOutdated ? "Capture add-on update available" : "ReShade update available"));
                if(Manageable) {
                    ShowRelief();
                    ShowSetup();
                }
                ShowFolders();
            } finally { showing=false; }
        }

        // One of the choices laid side by side.
        void ShowCard(string name,string title,string note,string tip,bool chosen,bool enabled) {
            var card=Radio(name);
            Text(name+"Name").Text=title;
            Text(name+"Note").Text=note;
            card.IsEnabled=enabled;
            card.IsChecked=chosen;
            card.ToolTip=tip;
            AutomationProperties.SetName(card,title+", "+note);
            AutomationProperties.SetHelpText(card,tip);
        }
        void Say(string name,string words) {
            Text(name).Text=words;
            Text(name).Visibility=Show(words!="");
        }

        // One line of the game's Engine.ini, for its two eyes.
        void ShowEngine(string pane,GameIni line,bool eyes,string name,string help) {
            string engine=line.Locate(game.Exe);
            Find<Border>(pane+"Pane").Visibility=Show(eyes && engine!=null);
            if(engine==null) return;
            var record=prefs.Views.Blur;
            bool written=record.Written!=null && (record.Lines??GameIni.Blur.Name).Split(' ').Contains(line.Name);
            // Off by someone else's hand: theirs to turn on again.
            bool theirs=!written && line.State(engine)==IniState.Conforming;
            var off=Find<CheckBox>(pane+"Off");
            if(theirs) help=T("Already off: the line is in the game's Engine.ini.");
            Text(pane+"Name").Text=name;
            Text(pane+"Text").Text=help;
            off.IsChecked=theirs || prefs.Views.Word(line)=="yes";
            off.IsEnabled=!theirs;
            AutomationProperties.SetName(off,name);
            AutomationProperties.SetHelpText(off,help);
        }
        void ShowRelief() {
            string route=ReliefRoute.Of(prefs);
            var can=ReliefRoute.Case(prefs);
            // Off only when it cannot work, and never taken away from whoever chose it.
            bool game=route==ReliefRoute.Game || can!=ViewsCase.Impossible;
            Text("WayLabel").Text=T("How the relief is made");
            ShowCard("WayAuto",T("Automatic"),T("Chooses for you"),WayTip(ReliefRoute.Auto),route==ReliefRoute.Auto,true);
            ShowCard("WayGame",T("The game's two eyes"),T(can==ViewsCase.Possible ? "Unreal · this game can" : can==ViewsCase.Try ? "Unreal · worth a try" :
                can==ViewsCase.Impossible ? "Not with this game" : AnswerExpected ? "Reading the game…" : "Unreal games only"),
                WayTip(ReliefRoute.Game),route==ReliefRoute.Game,game);
            ShowCard("WayDepth",T("Depth"),T("Works with every game"),WayTip(ReliefRoute.Depth),route==ReliefRoute.Depth,true);
            // One sentence: what the choice does, or where it leads with this game.
            bool eyes=route==ReliefRoute.Game || (route==ReliefRoute.Auto && can!=ViewsCase.Impossible);
            Say("WayText",route==ReliefRoute.Auto && !eyes ? T("This game will use depth: it cannot draw both eyes itself.") : WayTip(route));

            // Sharpness is about the game's two eyes: without them there is nothing to choose.
            Find<StackPanel>("SharpPane").Visibility=Show(eyes);
            var screen=EyeSharpness.Screen();
            string level=EyeSharpness.Of(prefs);
            bool exact=level==EyeSharpness.Exact || EyeSharpness.Offered(prefs,screen);
            Text("SharpLabel").Text=T("Sharpness of the two eyes");
            Text("SharpUnit").Text=T("pixels per eye");
            ShowLevel(EyeSharpness.Light,"SharpLight",T("Light"),level,true,screen);
            ShowLevel(EyeSharpness.Exact,"SharpExact",T("Exact"),level,exact,screen);
            ShowLevel(EyeSharpness.Maximum,"SharpMaximum",T("Maximum")+T(" · heavy"),level,true,screen);
            Say("SharpText",LevelTip(level,screen));
            Say("SharpWhy",exact ? "" : LevelTip(EyeSharpness.Exact,screen));

            ShowEngine("Blur",GameIni.Blur,eyes,T("Turn off the game's depth blur"),
                T("Unreal can get it wrong in the right eye: neon colours. A line in Engine.ini."));
            ShowEngine("Reflections",GameIni.Reflections,eyes,T("Turn off the game's Lumen reflections"),
                T("Unreal can get them wrong in the right eye: sparks of colour. A line in Engine.ini."));
            ShowEngine("Refractions",GameIni.Refractions,eyes,T("Turn off the game's smoothing behind water"),
                T("Unreal can get it wrong in the right eye: old pictures pile up. A line in Engine.ini."));
            Find<Border>("AsyncPane").Visibility=Show(eyes && AsyncOn);
            Text("AsyncName").Text=T("The game's Async compute is on");
            Text("AsyncText").Text=T("With it, the right eye loses the sunlight and the weapon stays double. Turn it off in the game's graphics options.");

            bool glasses=prefs.Format=="sequential";
            var box=Find<CheckBox>("Interpolation");
            Text("InterpolationName").Text=T("NVIDIA 3D interpolation · beta");
            // Off with the glasses, since nothing is interpolated there. The choice is kept for the other screens, and said.
            Text("InterpolationText").Text=T(glasses ? (prefs.FrameGeneration ? "Not with shutter glasses. It comes back on another screen." : "Not with shutter glasses.") : !OpticalFlow ? "NVIDIA Optical Flow driver not found." :
                "Uses NVIDIA Optical Flow when timing allows. May add latency and artifacts. Turn off in-game frame generation.");
            box.IsChecked=prefs.FrameGeneration && !glasses;
            box.IsEnabled=!glasses && (OpticalFlow || prefs.FrameGeneration);
            AutomationProperties.SetName(box,Text("InterpolationName").Text);
            AutomationProperties.SetHelpText(box,Text("InterpolationText").Text);

            Text("GameOnly").Text=T("For this game only");
            Row("AutoCalibrate","AutoCalibrate","Learns the best relief of the game while you play. Off: the supplied profile.");
            Row("Markers","Objectives in the scene","The game's markers float where they point.");
        }
        // A switch, its name and what it does. The name is read aloud with it.
        void Row(string name,string title,string help) {
            Text(name+"Name").Text=T(title);
            Text(name+"Text").Text=T(help);
            var box=Find<CheckBox>(name);
            AutomationProperties.SetName(box,T(title));
            AutomationProperties.SetHelpText(box,T(help));
        }
        // A button at the end of its line.
        void Deed(string button,string line,string title,string help,string action) {
            Text(line+"Name").Text=T(title);
            Text(line+"Text").Text=T(help);
            B(button).Content=T(action);
            AutomationProperties.SetHelpText(B(button),T(title)+". "+T(help));
        }
        void ShowLevel(string level,string name,string title,string current,bool enabled,Pixels screen) {
            var eye=EyeSharpness.PerEye(level,prefs.Format,screen);
            ShowCard(name,title,eye.Known ? String.Format(T(level==EyeSharpness.Light ? "about {0} × {1}" : "{0} × {1}"),eye.Width,eye.Height) : "",
                LevelTip(level,screen),level==current,enabled);
            // The three to one scale: the largest fills the room there is.
            var largest=EyeSharpness.PerEye(EyeSharpness.Maximum,prefs.Format,screen);
            var shape=Find<Rectangle>(name+"Shape");
            Find<Grid>(name+"Eye").Visibility=Show(eye.Known);
            if(!eye.Known) return;
            double scale=Math.Min(36.0/Math.Max(largest.Width,eye.Width),38.0/Math.Max(largest.Height,eye.Height));
            shape.Width=Math.Max(4,Math.Round(scale*eye.Width));
            shape.Height=Math.Max(4,Math.Round(scale*eye.Height));
        }

        void ShowSetup() {
            bool sensor=diagnosticUpdate || eyesOutdated;
            Find<Border>("UpdatePane").Visibility=Show(sensor || runtimeUpdate);
            Text("UpdateName").Text=T(sensor ? "Capture add-on update available" : "ReShade update available");
            Text("UpdateText").Text=(eyesOutdated ? T("The game's two eyes need the current capture add-on.")+(runtimeUpdate?" ":"") : "")+
                (runtimeUpdate ? String.Format(T("ReShade 6.9.0 becomes {0}. Your settings will be kept."),ReShadeNews.Shipped) :
                eyesOutdated ? "" : T("ReShade and your settings will be kept."));
            B("UpdateCapture").Content=T(sensor ? "Update capture add-on" : "Update ReShade");

            Text("ProgramName").Text=T("Game executable");
            Text("ProgramText").Text=T("Started and followed by SyPlay3D.");
            var names=game.Choices.Select(path=>path.Substring(game.Root.Length+1)).ToList();
            int index=game.Choices.FindIndex(path=>Games.Same(game.Exe,path));
            var program=Find<ComboBox>("Program");
            var shown=program.ItemsSource as List<string>;
            if(shown==null || !shown.SequenceEqual(names)) program.ItemsSource=names;
            program.SelectedIndex=index;
            program.Visibility=Show(names.Count>1);
            AutomationProperties.SetName(program,Text("ProgramName").Text);
            Text("OnlyProgram").Text=index<0 ? "" : names[index];
            Text("OnlyProgram").Visibility=Show(names.Count<=1);

            Find<Border>("ReShadePane").Visibility=Show(installedMode.HasValue || freshModes);
            var mode=installedMode??DefaultMode;
            Text("ReShadeName").Text=T("ReShade mode");
            foreach(var entry in Modes) {
                var choice=Radio(entry.Value);
                choice.Content=ModeName(entry.Key);
                choice.IsChecked=entry.Key==mode;
                choice.ToolTip=ModeDescription(entry.Key);
                AutomationProperties.SetHelpText(choice,ModeDescription(entry.Key));
            }
            Text("ReShadeText").Text="ReShade "+(runtimeUpdate && mode==installedMode ? "6.9.0" : ModeVersion(mode))+". "+ModeEffect(mode)+
                (prefs.WorkingMode.HasValue ? " "+String.Format(T("Last mode that worked: {0}."),ModeName(prefs.WorkingMode.Value)) : "");

            Text("ReShadeNews").Text=ReShadeWords();
            B("ReShadeCheck").Content=T("Check");
            B("ReShadeCheck").IsEnabled=!asking;
            AutomationProperties.SetName(B("ReShadeCheck"),T("Check for a new ReShade version"));

            Find<Border>("StartupPane").Visibility=Show(canPause);
            Text("StartupName").Text=T("Startup diagnostics");
            Text("StartupText").Text=T("If the game closes at startup, pause one part, then start it as usual. Resume 3D puts it back.");
            B("PauseAll").Content=T("Pause ReShade and SyPlay3D");
            B("PauseCapture").Content=T("Pause capture only");

            Find<Border>("LearnedPane").Visibility=Show(game.Local);
            Text("LearnedName").Text=T("Learned profile");
            Text("LearnedText").Text=T(Retraining ? "Retraining scheduled for the next game session." :
                "The current profile is kept until the new analysis succeeds.");
            B("Retrain").Content=T(Retraining ? "Cancel retraining" : "Retrain");

            Deed("Shortcut","Shortcut","Desktop shortcut","Starts this game in 3D with one click.","Create");
            Deed("CoverChoose","Cover","Cover","A picture of yours for this game. Portrait suits it best.","Choose…");
            Deed("Report","Report","Diagnostics","A text file about this game, kept on this PC.","Export");
            Deed("Remove","Remove","Remove 3D from this game","Takes back what SyPlay3D added. The game stays as it was.","Remove 3D");
        }

        // What GitHub answered, once asked. The launcher never goes online by itself: only this button does.
        bool asking,asked;
        Version latest;
        string ReShadeWords() {
            if(asking) return T("Asking GitHub…");
            if(!asked) return T("Is there a newer ReShade? SyPlay3D asks GitHub only when you click.");
            if(latest==null) return T("No answer from GitHub. Try again later.");
            return latest>new Version(ReShadeNews.Shipped) ?
                String.Format(T("ReShade {0} is out. SyPlay3D ships {1}, tested with its capture add-on. A later SyPlay3D will bring the new one."),latest,ReShadeNews.Shipped) :
                String.Format(T("ReShade {0} is the latest version."),ReShadeNews.Shipped);
        }
        void AskReShade() {
            if(asking) return;
            asking=true;
            ShowManage();
            Task.Run(()=>ReShadeNews.Ask()).ContinueWith(done=>View.Dispatcher.BeginInvoke(new Action(()=>{
                // No network, a proxy, a page that is not the list: no answer.
                latest=done.Exception==null ? done.Result : null;
                asking=false;
                asked=true;
                ShowManage();
            })));
        }

        void ShowFolders() {
            var folders=lib.Folders.Concat(lib.GameFolders).Select(path=>new ManagedRow{Title=path,Where=path,Target=path,
                Action=T("Remove"),Label=String.Format(T("Stop scanning {0}"),path)}).ToList();
            var hidden=catalog.Except(visibleGames).Select(entry=>new ManagedRow{Title=entry.Title,Detail=entry.Root,Where=entry.Root,Target=entry,
                Action=T("Show again"),Label=String.Format(T("Show {0} in the library again"),entry.Title)}).ToList();
            Text("FoldersLabel").Text=T("Folders you added");
            Text("FoldersText").Text=T(folders.Count==0 ? "None. Steam libraries are found by themselves." :
                "Removing a folder only stops the search there. Files and settings are kept, and Steam may still find its games.");
            Text("HiddenLabel").Text=hidden.Count==0 ? T("Hidden games") : String.Format(T("Hidden games ({0})"),hidden.Count);
            Text("HiddenText").Text=T("None. The cross on a cover hides the game, with its files and settings kept.");
            Text("HiddenText").Visibility=Show(hidden.Count==0);
            Fill("FolderRows",folders);
            Fill("HiddenRows",hidden);
        }
        // Lines that have not changed are left alone, with the keyboard and the scrolling where they are.
        void Fill(string name,List<ManagedRow> rows) {
            var list=Find<ItemsControl>(name);
            var shown=list.ItemsSource as List<ManagedRow>;
            if(shown!=null && shown.Count==rows.Count && shown.Zip(rows,(a,b)=>a.Same(b)).All(same=>same)) return;
            list.ItemsSource=rows;
        }
        void RemoveFolder(string path) {
            if(Scanning || session!=null) return;
            lib.Folders.Remove(path);
            lib.GameFolders.Remove(path);
            if(!preview) Save();
            Scan(null);
        }

        // The menu of the search box, in the launcher's colours and language: Windows' own is white.
        ContextMenu EditMenu(TextBox box) {
            var menu=new ContextMenu{Tag=Fr};
            foreach(var entry in new[]{new KeyValuePair<string,RoutedUICommand>("Cut",ApplicationCommands.Cut),
                new KeyValuePair<string,RoutedUICommand>("Copy",ApplicationCommands.Copy),
                new KeyValuePair<string,RoutedUICommand>("Paste",ApplicationCommands.Paste)})
                menu.Items.Add(new MenuItem{Header=T(entry.Key),Command=entry.Value,CommandTarget=box});
            return Dressed(menu);
        }
        // A menu made here is no part of the window until it opens: it is given the window's styles.
        ContextMenu Dressed(ContextMenu menu) {
            menu.Resources=View.Resources;
            return menu;
        }
    }
}
