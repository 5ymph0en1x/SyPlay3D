using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Shell;
using Microsoft.Win32;

[assembly: AssemblyTitle("SyPlay3D")]
[assembly: AssemblyProduct("SyPlay3D")]
[assembly: AssemblyVersion("0.4.0.0")]
[assembly: AssemblyInformationalVersion("0.4.0")]

namespace SyPlay {
    internal sealed partial class Launcher {
        internal static readonly string Version = Assembly.GetExecutingAssembly().GetCustomAttribute<AssemblyInformationalVersionAttribute>().InformationalVersion;
        public readonly Window View;
        Preferences prefs;
        readonly LibrarySettings lib;
        readonly string learnedFolder;
        // Keep every installation for profile and EXE collision checks, even when hidden.
        List<Game> catalog=new List<Game>();
        ObservableCollection<Game> visibleGames=new ObservableCollection<Game>();
        Game game;
        TextBox activeSearch;
        CancellationTokenSource scan;
        readonly bool preview;
        readonly Func<string,bool> confirm;
        Check check;
        bool canPause,diagnosticUpdate;
        CaptureMode? installedMode;
        bool freshModes;
        StartupHistory startup=new StartupHistory();
        bool Paused { get { return check==Check.RuntimePaused || check==Check.CapturePaused; } }
        bool loading, closing, missing;
        bool direct;
        Session session;
        readonly PackingPolicy packing;
        bool restoring, attempted;
        int displayEvent;
        string calibrationSummary;
        bool calibrationSuccess;
        bool interpolationUnavailable;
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
        internal bool Scanning { get { return scan!=null; } }
        ComboBox Picker { get { return Find<ComboBox>("Games"); } }
        bool Blocked { get { return game!=null && !game.Eligible; } }
        bool Review { get { return game!=null && game.Eligible && !game.Official && !Games.Same(prefs.ReviewedExe,game.Exe); } }
        bool Retraining { get { return game!=null && game.Local && game.Eligible && prefs.AutoCalibrate &&
            Games.Same(prefs.RetrainExe,game.Exe); } }

        public Launcher(LibrarySettings library,List<Game> initial=null,bool testing=false,Func<string,bool> confirmation=null,
                        string learnedFolder=null,PackingPolicy packing=null) {
            this.packing=testing ? null : packing;
            this.learnedFolder=learnedFolder??AppFiles.Learned;
            preview=testing;
            confirm=confirmation;
            lib=library;
            prefs=new Preferences{Language=lib.Language};
            View=LoadView();
            Text("ReleaseVersion").Text=Version;
            View.MaxHeight=SystemParameters.WorkArea.Height;
            Find<Slider>("Strength").ValueChanged+=(s,e)=>{
                if(!loading) { prefs.Strength=(int)Find<Slider>("Strength").Value; Amount(); }
            };
            var markers=Find<CheckBox>("Markers");
            markers.Click+=(s,e)=>prefs.Markers=markers.IsChecked==true;
            var autoCalibrate=Find<CheckBox>("AutoCalibrate");
            autoCalibrate.Click+=(s,e)=>{
                prefs.AutoCalibrate=autoCalibrate.IsChecked==true;
                if(!prefs.AutoCalibrate) prefs.RetrainExe=null;
                if(game!=null) Describe(game);
            };
            On("LocalBadge",()=>{
                var button=B("LocalBadge");
                if(button.ContextMenu==null || !button.IsEnabled) return;
                button.ContextMenu.PlacementTarget=button;
                button.ContextMenu.Placement=System.Windows.Controls.Primitives.PlacementMode.Bottom;
                button.ContextMenu.IsOpen=true;
            });
            Target.SelectionChanged+=(s,e)=>{ if(!loading) Choose(""); };
            Mode.SelectionChanged+=(s,e)=>{
                if(loading) return;
                string code=Mode.SelectedIndex<0?null:modeCodes[Mode.SelectedIndex];
                if(code=="sequential") SwitchOutput(true);
                else Chosen(code);
            };
            Mode.PreviewMouseLeftButtonDown+=(s,e)=>{
                if(!Mode.IsDropDownOpen) PrepareFormatMenu(Keyboard.Modifiers);
            };
            Mode.DropDownClosed+=(s,e)=>PrepareFormatMenu(ModifierKeys.None);
            Picker.SelectionChanged+=(s,e)=>{
                var selected=Picker.SelectedItem as Game;
                if(!loading && selected!=null && selected!=game) Run(()=>SelectGame(selected));
            };
            Picker.AddHandler(Button.ClickEvent,new RoutedEventHandler((s,e)=>{
                var button=e.OriginalSource as Button;
                if(button==null || button.Name!="HideGame") return;
                e.Handled=true;
                var row=button.DataContext as Game;
                Run(()=>SetHidden(row,true));
            }));
            Picker.DropDownOpened+=(s,e)=>{
                SetupSearch();
                View.Dispatcher.BeginInvoke(new Action(()=>{if(Picker.IsDropDownOpen) activeSearch.Focus();}));
            };
            Picker.DropDownClosed+=(s,e)=>{
                if(activeSearch!=null) activeSearch.Clear();
                Picker.SelectedItem=game;
            };
            On("Lang",()=>{ lib.Language=prefs.Language=Fr?"en":"fr"; Refresh(); });
            On("Refresh",()=>Scan(null));
            On("Browse",()=>Browse());
            On("Manage",Manage);
            On("Fix",Fix);
            On("Shortcut",Shortcut);
            On("Report",Report);
            On("Remove",Remove);
            BindGlasses();
            BindLeia();
            On("Demo",()=>Start(true));
            On("Play",()=>{ if (session==null) Start(false); else session.Stop(); });
            View.Closing+=(s,e)=>{
                if (session!=null) {
                    e.Cancel=true;
                    closing=true;
                    session.Stop();
                } else {
                    if(scan!=null) scan.Cancel();
                    if(!preview && View.IsLoaded) Run(Save);
                }
            };
            if(initial!=null) Populate(initial,null,null);
            else Refresh(false);
        }
        void Save() { lib.Save(AppFiles.Library); }

        void SetupSearch() {
            Picker.ApplyTemplate();
            var filter=(TextBox)Picker.Template.FindName("Filter",Picker);
            var hint=(TextBlock)Picker.Template.FindName("SearchHint",Picker);
            var empty=(TextBlock)Picker.Template.FindName("NoMatch",Picker);
            empty.Text=T("No matching games");
            hint.Text=T("Search games or AppIDs…");
            if(filter==activeSearch) return;
            activeSearch=filter;
            filter.TextChanged+=(s,e)=>{
                string query=filter.Text.Trim();
                loading=true;
                try {
                    Picker.Items.Filter=query.Length==0?null:new Predicate<object>(item=>{
                        var g=(Game)item;
                        return (g.Title+" "+g.SteamId+" "+Path.GetFileName(g.Exe)).IndexOf(query,
                            StringComparison.CurrentCultureIgnoreCase)>=0;
                    });
                    hint.Visibility=Show(filter.Text.Length==0);
                    UpdateSearchResult();
                } finally { loading=false; }
            };
            filter.PreviewKeyDown+=(s,e)=>{
                if(e.Key==Key.Escape) { Picker.IsDropDownOpen=false; e.Handled=true; }
                if(e.Key==Key.Enter && Picker.Items.Count>0) {
                    Picker.SelectedIndex=0;
                    Picker.IsDropDownOpen=false;
                    e.Handled=true;
                }
            };
        }
        void UpdateSearchResult() {
            var empty=(TextBlock)Picker.Template.FindName("NoMatch",Picker);
            empty.Visibility=Show(Picker.Items.Count==0);
        }
        void Describe(Game item) {
            Preferences saved;
            bool enabled=lib.Profiles.TryGetValue(item.Key,out saved) && saved!=null ?
                saved.AutoCalibrate : !item.Official;
            item.Describe(Fr,enabled);
            if(item==game) {
                Picker.ToolTip=item.Tip;
                var badge=B("LocalBadge");
                badge.Visibility=Show(item.Local && !item.Official);
                badge.Content=Retraining?"Local  ↻":"Local  ▾";
                badge.ToolTip=item.Tip+"\n"+(Retraining ?
                    T("Retraining scheduled for the next game session.") :
                    T("Click to retrain."));
                badge.IsEnabled=!Scanning;
                badge.ContextMenu=null;
                if(item.Local && !item.Official) {
                    var menu=new ContextMenu();
                    menu.Items.Add(RetrainItem());
                    badge.ContextMenu=menu;
                }
            }
        }
        void ReadProfiles() {
            // v1 profiles are named after the executable. Do not assign a generic
            // Game.ini to multiple Steam games sharing the same executable name.
            foreach(var group in catalog.GroupBy(g=>g.ProfileName,StringComparer.OrdinalIgnoreCase)) {
                bool unique=group.Count(g=>g.Eligible)==1;
                foreach(var item in group) item.ReadProfiles(learnedFolder,unique);
            }
        }
        void ShowLibrary() {
            SetupSearch();
            Picker.ToolTip=null;
            B("LocalBadge").Visibility=Visibility.Collapsed;
            foreach(var item in catalog) Describe(item);
            Text("Store").Text=Scanning?T("SCANNING LIBRARIES…"):
                String.Format(T("GAME LIBRARY   /   {0} GAME{1}"),visibleGames.Count,visibleGames.Count==1?"":T("S"));
            Text("EmptyLibrary").Text=Scanning?T("Finding games…"):
                catalog.Count>0?T("All games are hidden"):T("Add a game folder");
            Text("EmptyLibrary").Visibility=Show(game==null);
            Picker.IsEnabled=!Scanning && visibleGames.Count>0;
            B("Browse").Content=T("+  Add folder");
            B("Manage").IsEnabled=!Scanning && (lib.Folders.Count>0 || lib.GameFolders.Count>0 ||
                catalog.Count>visibleGames.Count || game!=null && game.Eligible);
            B("Manage").Content=T("Manage  ▾");
            Find<CheckBox>("Markers").Visibility=Show(game!=null && game.Cyberpunk);
            Find<CheckBox>("AutoCalibrate").IsEnabled=game!=null && game.Eligible;
            loading=true;
            try {
                Picker.ItemsSource=visibleGames;
                Picker.SelectedItem=game;
                Find<Slider>("Strength").Value=prefs.Strength;
                Find<CheckBox>("Markers").IsChecked=prefs.Markers;
                Find<CheckBox>("AutoCalibrate").IsChecked=prefs.AutoCalibrate;
            } finally { loading=false; }
            Amount();
        }
        void SelectGame(Game selected) {
            game=selected;
            prefs=game==null?new Preferences{Language=lib.Language}:lib.For(game,prefs);
            ShowLibrary();
            loading=true;
            try {
                Target.SelectedItem=PackingPolicy.Resolve(Target.Items.Cast<Output>(),prefs,packing);
            } finally { loading=false; }
            Choose(prefs.Format);
        }
        ObservableCollection<Game> VisibleGames() {
            var hidden=new HashSet<string>(lib.HiddenGames);
            return new ObservableCollection<Game>(catalog.Where(g=>!hidden.Contains(g.Key)));
        }
        void SetHidden(Game row,bool hide) {
            if(Scanning || session!=null || !Find<Border>("LibraryPane").IsEnabled ||
               row==null || !catalog.Contains(row) || visibleGames.Contains(row)!=hide) return;
            var next=hide?game:row;
            if(hide && row==game) {
                // Prefer a neighbour in the search results, then in the full list.
                var rows=Picker.Items.Count>1 ? Picker.Items.Cast<Game>().ToList() : visibleGames.ToList();
                int index=rows.IndexOf(row);
                next=rows.Count<2?null:rows[index+1<rows.Count?index+1:index-1];
            }
            string previous=lib.Selected;
            lib.Selected=next==null?null:next.Key;
            if(hide) lib.HiddenGames.Add(row.Key);
            else lib.HiddenGames.Remove(row.Key);
            try { if(!preview) Save(); }
            catch {
                lib.Selected=previous;
                if(hide) lib.HiddenGames.Remove(row.Key);
                else lib.HiddenGames.Add(row.Key);
                throw;
            }
            loading=true;
            try {
                if(hide) visibleGames.Remove(row);
                else visibleGames=VisibleGames();
            } finally { loading=false; }
            if(next!=game) SelectGame(next);
            else ShowLibrary();
            if(visibleGames.Count==0) Picker.IsDropDownOpen=false;
            UpdateSearchResult();
        }
        void Populate(List<Game> items,string requested,string added,List<Output> outputs=null) {
            catalog=items;
            foreach(var entry in items) {
                Preferences saved;
                if(lib.Profiles.TryGetValue(entry.Key,out saved) && saved!=null &&
                   entry.Choices.Contains(saved.Game)) entry.Exe=saved.Game;
            }
            ReadProfiles();
            string prefix=added==null?null:added.TrimEnd('\\')+"\\";
            Game selected=null;
            if(requested!=null) selected=items.FirstOrDefault(g=>g.ShortcutId==requested);
            else if(prefix!=null)
                selected=items.Where(g=>prefix.StartsWith(g.Root+"\\",StringComparison.OrdinalIgnoreCase))
                    .OrderByDescending(g=>g.Root.Length).FirstOrDefault();
            // An explicit shortcut or re-adding this specific installation restores it.
            // Scanning a shared parent never brings back its hidden children.
            if(selected!=null) lib.HiddenGames.Remove(selected.Key);
            visibleGames=VisibleGames();
            if(selected==null && prefix!=null)
                selected=visibleGames.FirstOrDefault(g=>(g.Root+"\\").StartsWith(prefix,StringComparison.OrdinalIgnoreCase));
            bool notFound=selected==null && (added!=null || requested!=null);
            game=selected ?? visibleGames.FirstOrDefault(g=>g.Key==lib.Selected) ?? visibleGames.FirstOrDefault();
            prefs=game==null?new Preferences{Language=lib.Language}:lib.For(game,prefs);
            Refresh(true,outputs);
            if(notFound) Status(requested==null ?
                T("No game found in this folder."):
                T("The game for this shortcut is missing."),false);
            else if(requested!=null && !preview && !startup.Repeated) {
                Start(false);
                direct=session!=null;
            }
        }
        // A driver timing trial emits its own display notifications. Coalesce
        // cable changes and ignore changes during a trial or a game.
        void OnDisplaysChanged(object sender,EventArgs e) {
            View.Dispatcher.BeginInvoke(new Action(RecheckDisplay));
        }
        async void RecheckDisplay() {
            if(!View.IsLoaded || session!=null || advancedGlasses || restoring || Scanning) return;
            int serial=++displayEvent;
            await Task.Delay(1500);
            if(serial==displayEvent && View.IsLoaded && session==null && !restoring && !Scanning)
                Scan(null,displaysOnly:true);
        }
        public async void Scan(string requested,string added=null,bool displaysOnly=false) {
            if(preview || session!=null || advancedGlasses || restoring) return;
            ++displayEvent;
            if(scan!=null) scan.Cancel();
            var source=scan=new CancellationTokenSource();
            var folders=lib.Folders.ToArray();
            var gameFolders=lib.GameFolders.ToArray();
            try {
                ShowLibrary();
                Inspect();
                if(displaysOnly) Status(T("Checking displays…"),true);
                var items=displaysOnly ? catalog : await Task.Run(()=>Games.Discover(folders,source.Token,gameFolders));
                if(source.IsCancellationRequested) return;
                List<Output> outputs=null;
                int repair=0;
                if(packing!=null || displaysOnly) {
                    bool fr=Fr;
                    var inventory=await Task.Run(()=>Output.Read(fr,packing,true));
                    if(source.IsCancellationRequested) return;
                    string request=packing==null ? null : packing.Request(inventory);
                    if(request!=null && !attempted) {
                        attempted=restoring=true;
                        Busy(true);
                        B("Play").IsEnabled=false;
                        B("Play").Content=T("Play in 3D");
                        Status(T("Restoring frame packing… The display may blink."),true);
                        try {
                            repair=await Task.Run(()=>PackingPolicy.Restore(request));
                            if(source.IsCancellationRequested) return;
                            inventory=await Task.Run(()=>Output.Read(fr,packing,true));
                            if(source.IsCancellationRequested) return;
                            if(repair==0 && !packing.Verified(inventory)) repair=4;
                        } finally {
                            restoring=false;
                            Busy(false);
                        }
                    }
                    if(fr==Fr) outputs=inventory.Where(o=>o.Formats.Count!=0).ToList();
                }
                scan=null;
                if(displaysOnly) Refresh(true,outputs);
                else Populate(items,repair==0?requested:null,added,outputs);
                if(repair!=0) {
                    lastIssue="Frame packing recovery "+repair;
                    Status(repair==9?T("Check the projector’s desktop mode before playing."):
                        T("Frame packing unavailable. Check the projector connection."),false);
                }
            } catch(OperationCanceledException) {
            } catch(Exception ex) {
                if(!source.IsCancellationRequested) {
                    scan=null;
                    ShowLibrary();
                    Status(T("Scan interrupted. ")+ex.Message,false);
                }
            } finally { source.Dispose(); }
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
                CultureInfo.GetCultureInfo(T("en-US")))+" %";
        }
        string gameFgNotice,baseStatus="";
        bool gameFgLoss,baseOk;
        internal void ShowGameFrameGen(string phase) {
            switch(phase) {
                case "game-fg-likely":
                    gameFgNotice=T("Possible in-game frame generation."); break;
                case "game-fg-loss":
                    gameFgLoss=true;
                    gameFgNotice=T("Depth loss with possible frame generation. Try disabling it in the game."); break;
                case "game-fg-clear":
                    gameFgLoss=false;
                    gameFgNotice=null; break;
                default: return;
            }
            Status(baseStatus,baseOk);
        }
        void Status(string msg,bool ok) {
            baseStatus=msg;
            baseOk=ok;
            if(gameFgNotice!=null) {
                msg+="\n"+gameFgNotice;
                ok=false;
            }
            Text("State").Text=msg;
            Find<System.Windows.Shapes.Ellipse>("Lamp").Fill=
                new SolidColorBrush(ok?Color.FromRgb(100,243,208):Color.FromRgb(255,188,112));
        }
        void Refresh() { Refresh(true); }
        void Refresh(bool readDisplays,List<Output> outputs=null) {
            B("Lang").Content=T("Français");
            TranslateGlasses();
            ShowLibrary();
            Text("TargetLabel").Text=T("Output display");
            Text("ModeLabel").Text=T("3D format");
            Text("DepthLabel").Text=T("Stereo depth");
            Find<CheckBox>("Markers").Content=T("Objectives in the scene");
            Find<CheckBox>("AutoCalibrate").ToolTip=T("Use the learned profile or analyse gameplay in the background. Uncheck to restore the supplied profile.");
            B("Play").Content=T("Play in 3D");
            B("Demo").Content=T("Test 3D · 10 s");
            B("Refresh").Content=T("Refresh");
            B("Shortcut").Content=T("Create desktop shortcut");
            B("Report").Content=T("Export diagnostics");
            B("Remove").Content=T("Remove 3D");
            Amount();
            if(!readDisplays) {
                missing=true;
                Inspect();
                return;
            }
            loading=true;
            try {
                if(outputs==null) outputs=preview ? Output.Parse("2 123 0 1920 1080 24 1 1 1 1 0 1 1",Fr) : Output.Read(Fr,packing);
                Target.ItemsSource=outputs;
                Target.SelectedItem=PackingPolicy.Resolve(outputs,prefs,packing);
            } finally { loading=false; }
            Choose(prefs.Format);
        }
        string Label(string code) {
            switch(code.Split(':')[0]) {
                case "fp1080":return "Frame packing   ·   1080p   ·   24 Hz";
                case "fp720":return "Frame packing   ·   720p   ·   "+code.Split(':')[1]+" Hz";
                case "anaglyph":return T("Red / cyan anaglyph");
                case "katanga":return "Katanga   ·   VRScreenCap";
                case "sequential":return T("Shutter Glasses   ·   Leap Motion");
                case "fsbs":return code=="fsbs" ? T("Full-SBS   ·   Borderless window") :
                    code=="fsbs:desktop" ? T("Full-SBS   ·   Fit desktop") : "Full-SBS   ·   3840 × 1080   ·   60 Hz";
                case "leiasr":return T("LeiaSR   ·   Glasses-free");
                default:return (code.StartsWith("sbs")?T("Side by side"):T("Top and bottom"))+
                           "   ·   1080p   ·   "+code.Split(':')[1]+" Hz";
            }
        }
        List<string> modeCodes=new List<string>();
        void SetFormats(string selected,bool reveal) {
            loading=true;
            try {
                modeCodes=Screen==null?new List<string>():Screen.Formats.Where(f=>f!="sequential").ToList();
                if(reveal) modeCodes.Insert(0,"sequential");
                Mode.ItemsSource=modeCodes.Select(Label).ToList();
                Mode.SelectedIndex=modeCodes.IndexOf(selected);
            } finally { loading=false; }
        }
        // Only a Ctrl-click on the format picker exposes glasses, for that opening.
        // The saved format is independent of the items shown in this popup.
        internal void PrepareFormatMenu(ModifierKeys modifiers) {
            if(loading) return;
            bool reveal=(modifiers&ModifierKeys.Control)!=0 && !Scanning && !restoring && session==null &&
                Target.Items.Cast<Output>().Any(o=>o.Id=="window" && o.Formats.Contains("sequential"));
            if(reveal!=modeCodes.Contains("sequential")) SetFormats(missing?null:prefs.Format,reveal);
        }
        void Choose(string previous) {
            int index=Screen==null?-1:Screen.Selection(previous);
            string code=index<0?null:Screen.Formats[index];
            SetFormats(code,false);
            Chosen(code);
        }
        void Chosen(string code) {
            missing=Screen==null || code==null;
            if (!missing) {
                prefs.Target=Screen.Id;
                prefs.TargetEdid=Screen.Edid;
                prefs.Format=code;
            }
            ShowOutput();
            ShowLeia();
            Text("Hint").Text=missing?T("Choose an available display and format."):
                prefs.Format=="anaglyph"?T("Red and cyan glasses. Desktop mode stays unchanged."):
                prefs.Format=="fsbs"?T("Capture the 3840 × 1080 window in Full-SBS. Ctrl+Alt+End stops 3D."):
                prefs.Format=="fsbs:desktop"?T("Stream the main display in Full-SBS. Keep the game in focus. Ctrl+Alt+End stops 3D."):
                prefs.Format=="fsbs:60"?T("Set your XR glasses to 3D. Each eye gets 1920 × 1080."):
                prefs.Format=="katanga"?T("Start VRScreenCap once the mono preview appears. Ctrl+Alt+End stops 3D."):
                prefs.Format=="sequential"?T("Play directly or calibrate here. In game, Ctrl+Alt+T shows the card and Ctrl+Alt+End stops 3D."):
                prefs.Format=="leiasr"?LeiaHint():
                prefs.Format.EndsWith(":60")?T("60 Hz on launch. Check that the HDMI link is stable."):
                prefs.Format.StartsWith("fp")?T("Automatic 3D on a compatible projector."):
                T("Select the matching 3D format on the TV or projector.");
            Inspect();
        }
        StartupHistory History(bool report=false) {
            if(preview || game==null || !game.Eligible || catalog.Count(g=>g.Eligible &&
               Games.Same(Path.GetFileName(g.Exe),Path.GetFileName(game.Exe)))!=1) return new StartupHistory();
            return StartupHistory.Read(AppFiles.Log,game.Exe,report);
        }
        void Inspect() {
            bool complete=AppFiles.Complete();
            B("CalibrateGlasses").IsEnabled=AppFiles.RendererReady() && !Scanning && !missing && session==null;
            B("Play").Visibility=Visibility.Visible;
            B("Play").IsEnabled=B("Shortcut").IsEnabled=false;
            B("Remove").Visibility=B("Fix").Visibility=Visibility.Collapsed;
            canPause=diagnosticUpdate=false;
            installedMode=null;
            freshModes=false;
            startup=new StartupHistory();
            B("Play").Content=T("Play in 3D");
            check=Check.MissingGame;
            B("Demo").IsEnabled=AppFiles.RendererReady() && !missing && !Scanning;
            if(Scanning) { Status(T("Looking for installed games…"),true); return; }
            if(!complete && AppFiles.RendererReady()) {
                Status(T("Add-on missing. You can still run Test 3D."),false);
                return;
            }
            if(Blocked) {
                Status(game.Restricted?T("Protected game or managed installation. Library listing only."):
                    T("Capture requires a Windows x64 game."),false);
                return;
            }
            string issue="";
            if(game!=null) {
                try {
                    check=preview?Check.Legacy:Addon.Inspect(game.Exe,out issue);
                    if(!preview && check!=Check.MissingGame) {
                        var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                        B("Remove").Visibility=Show(owned!=null);
                        canPause=check==Check.Installed && owned!=null && owned.CanPause;
                        diagnosticUpdate=check==Check.Installed && owned!=null && owned.DiagnosticUpdate;
                        if((Ready || Paused || check==Check.Update) && owned!=null) installedMode=owned.Mode;
                        freshModes=check==Check.MissingReShade && Addon.CanChooseOnInstall(game.Exe);
                    }
                } catch(IOException) { AccessIssue(); return; }
                  catch(UnauthorizedAccessException) { AccessIssue(); return; }
            }
            if(Paused) {
                B("Play").Visibility=Visibility.Collapsed;
                B("Fix").Visibility=Visibility.Visible;
                B("Fix").Content=T("Resume 3D");
                Status(check==Check.RuntimePaused?
                    T("ReShade and SyPlay3D paused")+
                    (installedMode.HasValue?" · "+ModeName(installedMode.Value):"")+
                    T(". Start the game normally."):
                    T("Capture paused. Start the game normally to test ReShade alone."),false);
                return;
            }
            if(!complete) { Status(T("Missing files. Extract the entire archive."),false); return; }
            if(CanPrepare || (Ready && Review)) {
                B("Play").Visibility=Visibility.Collapsed;
                B("Fix").Visibility=Visibility.Visible;
                B("Fix").Content=check==Check.Update?T("Update capture add-on"):
                    CanPrepare?T("Prepare game for 3D"):
                    T("Review compatibility");
                Status(Review?T("Check that the game uses Direct3D 11 or 12 and has no anti-cheat."):
                    check==Check.Update?T("DirectX 12 depth detection. ReShade and your settings will be kept."):
                    check==Check.MissingReShade?
                        T("SyPlay3D will install ReShade and the capture add-on for this game."):
                        T("ReShade is ready. Only the capture add-on will be added."),false);
                return;
            }
            B("Play").IsEnabled=B("Shortcut").IsEnabled=!missing && Ready;
            if(Ready && !missing) {
                startup=History();
                if(startup.Repeated) {
                    B("Play").Content=T("Retry in 3D");
                    B("Shortcut").IsEnabled=false;
                    Status(T("The feed stalled on previous launches. ")+
                        (installedMode.HasValue?T("Manage → ReShade mode · ")+ModeName(installedMode.Value):
                                  T("Export diagnostics before retrying.")),false);
                    return;
                }
            }
            string message;
            switch(check) {
                case Check.MissingGame:
                    message=game==null && catalog.Count>0?T("Choose Manage → Hidden games to show a game again."):
                        T("Add a folder or choose an installed game."); break;
                case Check.BadSource:
                    message=issue+T(" is missing or incompatible in SyPlay3D. Extract the package again."); break;
                case Check.Blocked:
                    message=T("ReShade.ini prevents capture. Check the add-ons and SJ3D channel."); break;
                case Check.Conflict:
                    message=T("Conflict with ")+issue+T(". No files overwritten."); break;
                default:
                    message=missing?T("Saved display or mode unavailable."):
                        T("Ready to play in 3D")+
                        (installedMode.HasValue && installedMode!=CaptureMode.Standard?" · "+ModeName(installedMode.Value):""); break;
            }
            if(Ready && !missing && !preview && GameFrameGen.Configured(game.Exe,
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData))) {
                Status(T("Frame generation enabled in game settings. Turn it off for 3D."),false);
                return;
            }
            Status(message,Ready && !missing);
        }
        bool CanPrepare { get { return check==Check.MissingReShade || check==Check.CanInstall || check==Check.Update; } }
        void AccessIssue() {
            Status(T("Cannot access game files. Close the game, check folder permissions and refresh."),false);
        }
        void Browse(bool startup=false) {
            using(var dialog=new System.Windows.Forms.FolderBrowserDialog()) {
                dialog.Description=T("Choose a game folder, a folder containing several games, or a Steam library.");
                dialog.ShowNewFolderButton=false;
                if(dialog.ShowDialog()!=System.Windows.Forms.DialogResult.OK) {
                    if(startup) Scan(null);
                    return;
                }
                var dir=dialog.SelectedPath;
                if(!lib.RememberFolder(dir)) {
                    if(startup) Scan(null);
                    Status(T("Choose a local folder inside a drive, without junctions."),false);
                    return;
                }
                if(!preview) Save();
                Scan(null,dir);
            }
        }
        MenuItem RetrainItem() {
            var selected=game;
            string exe=selected.Exe;
            bool cancel=Retraining;
            var item=new MenuItem{Header=cancel ? T("Cancel retraining") :
                T("Retrain"),ToolTip=T("The current profile is kept until the new analysis succeeds.")};
            item.Click+=(s,e)=>Run(()=>{
                if(Scanning || session!=null || selected!=game || !Games.Same(exe,game.Exe) ||
                    !Find<Border>("LibraryPane").IsEnabled || !game.Eligible || Retraining!=cancel) return;
                ReadProfiles();
                if(!game.Local) {
                    Describe(game);
                    Status(T("Local profile unavailable."),false);
                    return;
                }
                string previous=prefs.RetrainExe;
                bool enabled=prefs.AutoCalibrate;
                prefs.RetrainExe=cancel?null:exe;
                prefs.AutoCalibrate=true;
                try { if(!preview) Save(); }
                catch { prefs.RetrainExe=previous; prefs.AutoCalibrate=enabled; throw; }
                Find<CheckBox>("AutoCalibrate").IsChecked=true;
                Describe(game);
                Status(cancel ? T("Retraining cancelled. Local profile kept.") :
                    T("Retraining next time you play. Your profile is kept until it succeeds."),true);
            });
            return item;
        }
        string ModeName(CaptureMode mode) {
            if(mode==CaptureMode.Compatibility) return T("Compatibility");
            if(mode==CaptureMode.CaptureOnly) return T("Capture only");
            return "Standard";
        }
        string ModeDescription(CaptureMode mode) {
            string version=mode==CaptureMode.Standard?"6.8.0":"6.9.0";
            return ModeName(mode)+" · ReShade "+version+(mode==CaptureMode.CaptureOnly?
                T("\nCapture stays active with ReShade effects disabled."):
                T("\nCapture and the ReShade effects runtime are active."));
        }
        CaptureMode DefaultMode { get { return freshModes ? prefs.WorkingMode??CaptureMode.Standard : CaptureMode.Standard; } }
        MenuItem ModeMenu() {
            var menu=new MenuItem{Header=T("ReShade mode")};
            var selected=game;
            string exe=game.Exe;
            var current=installedMode;
            foreach(CaptureMode mode in Enum.GetValues(typeof(CaptureMode))) {
                var item=new MenuItem{Tag=mode,Header=ModeName(mode)+
                    (prefs.WorkingMode==mode?T(" · Remembered"):""),
                    IsChecked=(current??DefaultMode)==mode,ToolTip=ModeDescription(mode)};
                item.Click+=(s,e)=>Run(()=>{
                    if(game!=selected || !Games.Same(game.Exe,exe)) return;
                    if(current.HasValue) ChangeMode(current.Value,mode);
                    else Prepare(mode);
                });
                menu.Items.Add(item);
            }
            return menu;
        }
        internal ContextMenu ManagementMenu() {
            var menu=new ContextMenu();
            if(game!=null && game.Eligible) {
                var files=new MenuItem{Header=T("Game executable")};
                foreach(var path in game.Choices) {
                    var item=new MenuItem{Header=path.Substring(game.Root.Length+1),IsChecked=Games.Same(game.Exe,path)};
                    item.Click+=(s,e)=>Run(()=>{
                        game.Exe=path;
                        ReadProfiles();
                        SelectGame(game);
                    });
                    files.Items.Add(item);
                }
                menu.Items.Add(files);
                if(installedMode.HasValue || freshModes) menu.Items.Add(ModeMenu());
                if(diagnosticUpdate) {
                    var update=new MenuItem{Header=T("Update capture add-on"),
                        ToolTip=T("Preserve and synchronize depth across DirectX 12 queues.")};
                    update.Click+=(s,e)=>UpdateDiagnostics();
                    menu.Items.Add(update);
                }
                if(canPause) {
                    var diagnostics=new MenuItem{Header=T("Startup diagnostics")};
                    var off=new MenuItem{Header=T("Pause ReShade and SyPlay3D")};
                    var sensor=new MenuItem{Header=T("Pause capture only")};
                    off.Click+=(s,e)=>ChangePause(Check.RuntimePaused);
                    sensor.Click+=(s,e)=>ChangePause(Check.CapturePaused);
                    diagnostics.Items.Add(off);
                    diagnostics.Items.Add(sensor);
                    menu.Items.Add(diagnostics);
                }
                // Official titles retain their approved badge even with a local override.
                if(game.Local && game.Official) menu.Items.Add(RetrainItem());
                bool driver=File.Exists(Path.Combine(Environment.SystemDirectory,"nvofapi64.dll"));
                var interpolation=new MenuItem {
                    Header=T("NVIDIA 3D interpolation · beta"),
                    IsCheckable=true,IsChecked=prefs.FrameGeneration,
                    IsEnabled=prefs.Format!="sequential" && (driver || prefs.FrameGeneration),
                    ToolTip=driver?
                        T("Uses NVIDIA Optical Flow when timing allows. May add latency and artifacts. Turn off in-game frame generation."):
                        T("NVIDIA Optical Flow driver not found.")
                };
                ToolTipService.SetShowOnDisabled(interpolation,true);
                var selected=prefs;
                interpolation.Click+=(s,e)=>selected.FrameGeneration=interpolation.IsChecked;
                menu.Items.Add(interpolation);
            }
            int hiddenCount=catalog.Count-visibleGames.Count;
            if((hiddenCount>0 || lib.Folders.Count>0 || lib.GameFolders.Count>0) && menu.Items.Count>0)
                menu.Items.Add(new Separator());
            if(hiddenCount>0) {
                var hidden=new MenuItem{Header=String.Format(T("Hidden games ({0})"),hiddenCount)};
                foreach(var entry in catalog.Except(visibleGames)) {
                    var restore=new MenuItem{Header=entry.Title.Replace("_","__"),
                        ToolTip=T("Show this game in the library again.")+"\n"+entry.Root};
                    restore.Click+=(s,e)=>Run(()=>SetHidden(entry,false));
                    hidden.Items.Add(restore);
                }
                menu.Items.Add(hidden);
            }
            if(lib.Folders.Count>0 || lib.GameFolders.Count>0) {
                var folders=new MenuItem{Header=T("Remove folder")};
                foreach(var path in lib.Folders.Concat(lib.GameFolders)) {
                    var remove=new MenuItem{Header=path.Replace("_","__"),
                        ToolTip=T("Stop scanning this folder. Files and settings are kept. Steam libraries may still be detected automatically.")};
                    remove.Click+=(s,e)=>Run(()=>{
                        lib.Folders.Remove(path);
                        lib.GameFolders.Remove(path);
                        if(!preview) Save();
                        Scan(null);
                    });
                    folders.Items.Add(remove);
                }
                menu.Items.Add(folders);
            }
            return menu;
        }
        void Manage() {
            var menu=ManagementMenu();
            menu.PlacementTarget=B("Manage");
            menu.Placement=System.Windows.Controls.Primitives.PlacementMode.Bottom;
            menu.IsOpen=true;
        }
        bool Confirm(string msg) {
            if(confirm!=null) return confirm(msg);
            return MessageBox.Show(View,msg,"SyPlay3D",MessageBoxButton.YesNo,MessageBoxImage.Question,
                MessageBoxResult.No)==MessageBoxResult.Yes;
        }
        bool Closed() {
            foreach(var exe in game.Choices) {
                var active=Process.GetProcessesByName(Path.GetFileNameWithoutExtension(exe));
                foreach(var p in active) p.Dispose();
                if(active.Length==0) continue;
                Status(T("First close ")+game.Title+".",false);
                return false;
            }
            return true;
        }
        void ChangeInstallation(Action action) {
            if(preview || game==null || Blocked || Scanning || session!=null || !Closed()) return;
            try { action(); }
            catch(UnauthorizedAccessException) { AccessIssue(); }
            catch(IOException) { AccessIssue(); }
            catch(InvalidOperationException) {
                Inspect();
                Status(T("Installation changed or game unavailable. Refresh the library."),false);
            }
        }
        void UpdateDiagnostics() {
            ChangeInstallation(()=>{
                Inspect();
                if(!diagnosticUpdate) return;
                var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                if(owned==null || !owned.DiagnosticUpdate) return;
                string msg=game.Title+"\n"+game.Exe+"\n\n"+
                    T("Improve DirectX 12 depth capture? Only the capture add-on and receipt will change. ReShade and your settings will be kept.");
                if(!Confirm(msg) || !Closed()) return;
                Addon.UpdateDiagnostics(game,owned);
                Inspect();
            });
        }
        void ChangeMode(CaptureMode previous,CaptureMode next) {
            if(previous==next) return;
            ChangeInstallation(()=>{
                Inspect();
                if(previous!=installedMode) return;
                var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                if(owned==null || owned.Mode!=previous) return;
                var state=check;
                string msg=game.Title+"\n"+game.Exe+"\n\n"+ModeDescription(next)+"\n\n"+
                    T("Apply to this game only? SyPlay3D will verify and replace its own ReShade copy, capture add-on and receipt. Your settings will be kept.");
                if(Paused) msg+=T("\nThe pause stays in effect until you choose Resume 3D.");
                if(!Confirm(msg) || !Closed()) return;
                Addon.ChangeMode(game,state,next,owned);
                Inspect();
            });
        }
        void ChangePause(Check next) {
            ChangeInstallation(()=>{
                Inspect();
                var previous=check;
                bool resume=next==Check.Installed;
                if(resume ? !Paused : !canPause) return;
                var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                if(owned==null) return;
                var mode=resume?previous:next;
                string msg=game.Title+"\n"+game.Exe+"\n\n";
                msg+=resume ? T("Resume 3D for future launches?") :
                    mode==Check.RuntimePaused ? T("Pause ReShade and SyPlay3D to play normally?") :
                    T("Pause capture? ReShade will remain active and the game may still crash.");
                msg+="\n\n"+Addon.PauseFile(mode,resume)+" → "+Addon.PauseFile(mode,!resume)+
                    T("\nThe game won't start automatically.");
                if(!resume) msg+=T("\nThe pause stays in effect until you choose Resume 3D.");
                if(!Confirm(msg) || !Closed()) return;
                Addon.ChangePause(game,previous,next,owned);
                Inspect();
            });
        }
        void Fix() {
            if(Paused) { ChangePause(Check.Installed); return; }
            Prepare(null);
        }
        void Prepare(CaptureMode? requested) {
            ChangeInstallation(()=>{
                Inspect();
                if(requested.HasValue && !freshModes) return;
                if(!CanPrepare && !(Ready && Review)) return;
                var state=check;
                var mode=requested??DefaultMode;
                string msg=game.Title+"\n"+game.Exe+"\n\n";
                if(Review) msg+=T("Confirm this game uses Direct3D 11 or 12 and has no anti-cheat. If unsure, choose No.\n\n");
                if(state==Check.Update) {
                    msg+=T("Update SyPlay3D capture for DirectX 12 depth, HUD and MSAA? Only SyPlay3D.addon64 and its receipt will change. ReShade and your settings will be kept.");
                } else if(CanPrepare) {
                    msg+=state==Check.MissingReShade?
                        ModeDescription(mode)+T("\nInstall ReShade and the SyPlay3D capture add-on next to this executable?"):
                        T("Add SyPlay3D capture to your existing ReShade installation?");
                    msg+=T("\nNo existing files will be overwritten. You can remove 3D from this launcher.");
                }
                if(!Confirm(msg) || !Closed()) return;
                if(CanPrepare) Addon.Install(game,state,mode);
                prefs.ReviewedExe=game.Exe;
                Inspect();
            });
        }
        void Remove() {
            ChangeInstallation(()=>{
                var owned=Addon.Owned(Path.GetDirectoryName(game.Exe));
                if(owned==null) { Inspect(); return; }
                string msg=game.Title+"\n"+Path.GetDirectoryName(game.Exe)+"\n\n"+
                    (owned.RuntimeAdded?T("Remove the capture add-on and ReShade installed by SyPlay3D?"):
                                        T("Remove SyPlay3D capture? Your existing ReShade will stay in place."))+
                    "\n\n"+String.Join(", ",owned.Files.Keys);
                if(owned.KeepConfig) msg+=T("\nReShade.ini will be kept.");
                if(!Confirm(msg) || !Closed()) return;
                Addon.Remove(game,owned);
                Inspect();
                if(CanPrepare) Status(owned.KeepConfig?
                    T("3D removed. ReShade.ini was kept."):
                    T("3D removed for this game."),true);
            });
        }
        void Shortcut() {
            string path=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
                                     String.Join("_",game.Title.Split(Path.GetInvalidFileNameChars()))+" - SyPlay3D.lnk");
            if(File.Exists(path)) { Status(T("Existing shortcut left unchanged."),false); return; }
            Save();
            dynamic shell=Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
            dynamic shortcut=shell.CreateShortcut(path);
            shortcut.TargetPath=Assembly.GetExecutingAssembly().Location;
            shortcut.Arguments="--play "+game.ShortcutId;
            shortcut.WorkingDirectory=AppFiles.Home;
            shortcut.Description=game.Title+" | SyPlay3D";
            shortcut.Save();
            Status(T("Desktop shortcut created."),true);
        }
        void Report() {
            var dialog=new SaveFileDialog{FileName="SyPlay3D.txt",Filter="Text|*.txt"};
            if (dialog.ShowDialog(View)!=true) return;
            var lines=new List<string>{"SyPlay3D "+Version, "OS "+Environment.OSVersion.Version,
                game!=null && game.Standalone ? "Non-Steam" : "Steam AppID "+(game==null?"-":game.SteamId),"Capture "+check,"Mode "+prefs.Format,"Depth "+prefs.Strength,
                "ReShade mode "+(installedMode.HasValue?installedMode.ToString():"-"),
                "Remembered mode "+(prefs.WorkingMode.HasValue?prefs.WorkingMode.ToString():"-"),
                "Markers "+prefs.Markers,"AutoCalibrate "+prefs.AutoCalibrate,
                "SyPlay3D interpolation "+prefs.FrameGeneration,"Last issue "+lastIssue};
            if(prefs.Format=="leiasr" && prefs.Leia!=null)
                lines.Add("LeiaSR "+(prefs.Leia.Enabled?prefs.Leia.Arguments().Trim():"display defaults"));
            if(game!=null && GameFrameGen.Configured(game.Exe,
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData)))
                lines.Add("In-game frame generation enabled in settings");
            foreach(Output o in Target.Items) lines.Add(o.Caption+" "+String.Join(", ",o.Formats));
            var history=History(true);
            if(history.Stops>0) lines.Add(String.Format(CultureInfo.InvariantCulture,
                "Startup stalls {0}, last 2D frames sent {1}, no new frames for {2}s before close",
                history.Stops,history.Sent,history.SilentSeconds));
            lines.AddRange(history.Recent);
            File.WriteAllLines(dialog.FileName,lines);
            Status(T("Diagnostics saved locally."),true);
        }

        string depthReason;
        internal void ShowDepth(string code) {
            switch(code) {
                case "NO_SCENE": depthReason=T("No usable scene depth"); break;
                case "INACCESSIBLE": depthReason=T("Depth unavailable to capture"); break;
                case "UNSAFE_STATE": depthReason=T("Depth state uncertain"); break;
                case "CHECKING":
                case "MISALIGNED": depthReason=T("Searching for depth"); break;
                case "INTERMITTENT": depthReason=T("Profile saved, intermittent relief"); break;
                case "INTERRUPTED": depthReason=T("Depth interrupted"); break;
                case "READY": depthReason=null; break;
                default: return;
            }
            Status(depthReason??T("Game connected"),depthReason==null);
        }
        internal void ShowCalibration(CalibrationUpdate p) {
            if(p.Phase=="SAVED" && Retraining) {
                prefs.RetrainExe=null;
                if(!preview) Run(Save);
            }
            if(game!=null && (p.Phase=="SAVED" || p.Phase=="LOADED" || p.Phase=="ERROR")) {
                ReadProfiles();
                Describe(game);
            }
            var bar=Find<ProgressBar>("CalibrationBar");
            bool noDepth=p.Phase=="NO_DEPTH";
            bool hud=p.Phase=="HUD" || (noDepth && p.Scenes>=p.Goal && p.Hud<p.Goal);
            bool ongoing=hud || noDepth || p.Phase=="WAIT" || p.Phase=="SCENES";
            bool ok=p.Phase=="SAVED" || p.Phase=="LOADED";
            string count=String.Format("{0}/{1} ",hud?p.Hud:p.Scenes,p.Goal)+(hud?"HUD":T("scenes"));
            string message;
            switch(p.Phase) {
                case "WAIT": message=T("Waiting for a scene"); break;
                case "NO_DEPTH": message=depthReason??(T("No depth · ")+count); break;
                case "SAVED": message=T("Profile saved and applied"); break;
                case "LOADED": message=T("Profile loaded"); break;
                case "INCONCLUSIVE": message=T("Analysis finished, insufficient data"); break;
                case "ERROR": message=T("Analysis stopped. Check diagnostics."); break;
                default:
                    message=count+"   ·   "+p.Pictures+"/"+p.Limit+T(" samples analysed"); break;
            }
            bar.Visibility=Show(ongoing);
            bar.Maximum=p.Goal;
            bar.Value=hud?p.Hud:p.Scenes;
            bar.Foreground=new SolidColorBrush(noDepth?Color.FromRgb(255,188,112):Color.FromRgb(101,238,209));
            if(View.TaskbarItemInfo==null) View.TaskbarItemInfo=new TaskbarItemInfo();
            View.TaskbarItemInfo.ProgressState=!ongoing?TaskbarItemProgressState.None:
                noDepth?TaskbarItemProgressState.Paused:TaskbarItemProgressState.Normal;
            View.TaskbarItemInfo.ProgressValue=bar.Value/bar.Maximum;
            calibrationSuccess=ok;
            calibrationSummary="AutoCalibrate · "+(ongoing?
                (noDepth?(depthReason??T("No depth")):count)+T(" · No profile saved"):
                message);
            Status("AutoCalibrate · "+message,ok || (ongoing && !noDepth));
        }
        internal void Busy(bool busy) {
            gameFgNotice=null;
            if(busy) { gameFgLoss=false; calibrationSummary=null; depthReason=null; }
            Find<ProgressBar>("CalibrationBar").Visibility=Visibility.Collapsed;
            if(View.TaskbarItemInfo!=null) View.TaskbarItemInfo.ProgressState=TaskbarItemProgressState.None;
            if(busy) {
                B("Play").Visibility=Visibility.Visible;
                B("Fix").Visibility=Visibility.Collapsed;
            }
            Find<StackPanel>("PreferencesPane").IsEnabled=!busy;
            Find<Border>("LibraryPane").IsEnabled=!busy;
            foreach(string name in new[]{"Demo","Refresh","Lang","Browse","Shortcut","Remove","Fix"})
                B(name).IsEnabled=!busy;
            B("Play").IsEnabled=true;
            B("Play").Content=busy?T("Stop 3D"):T("Play in 3D");
        }
        public void Start(bool demo) {
            if(session!=null || advancedGlasses || preview || Scanning || restoring) return;
            Inspect();
            if (missing || !(demo?B("Demo"):B("Play")).IsEnabled) return;
            if (RendererRunning()) return;
            Save();
            if(!demo && prefs.RetrainExe!=null) { ReadProfiles(); Describe(game); }
            string arguments=Screen.Arguments(prefs,demo,Process.GetCurrentProcess().Id,Retraining,glasses);
            if(!demo && game.Standalone) arguments+=" --local-profile "+game.ProfileName;
            interpolationUnavailable=false;
            var selected=game;
            var activeMode=installedMode;
            var active=new Session(View.Dispatcher,arguments,()=>Session.StartGame(game,demo,prefs.Format),
                phase=>{
                    if (phase=="leia:panel" || phase=="leia:image") {
                        LeiaCapability(phase=="leia:panel");
                        return;
                    }
                    if (phase.StartsWith("leap:",StringComparison.Ordinal)) {
                        LeapStatus(phase.Substring(5));
                        return;
                    }
                    if (phase=="katanga") {
                        Status(T("Stereo pair ready · Open VRScreenCap"),true);
                        return;
                    }
                    if (phase.StartsWith("game-fg-",StringComparison.Ordinal)) {
                        if(!demo) ShowGameFrameGen(phase);
                        return;
                    }
                    if (phase.StartsWith("depth:",StringComparison.Ordinal)) {
                        ShowDepth(phase.Substring(6));
                        return;
                    }
                    if (phase=="framegen-unavailable") {
                        interpolationUnavailable=true;
                        Status(T("NVIDIA interpolation unavailable · Standard 3D"),false);
                        return;
                    }
                    if (phase=="waiting") Status(demo?T("Preparing test…"):
                        T("Waiting for ")+game.Title+"…",true);
                    else {
                        Status(demo?T("Test running · 10 seconds"):T("Game connected"),true);
                        if (!demo) View.WindowState=WindowState.Minimized;
                    }
                },Finish,ShowCalibration,producer=>{
                    if(!demo && selected==game && activeMode.HasValue && prefs.RememberMode(producer,activeMode.Value))
                        Run(Save);
                });
            active.Start();
            session=active;
            Busy(true);
            Status(T("Starting renderer…"),true);
        }
        void Finish(int code) {
            session=null;
            if ((closing && code!=9) || (direct && code==0 && !gameFgLoss && !History().Repeated)) { View.Close(); return; }
            closing=false;
            direct=false;
            Busy(false);
            View.WindowState=WindowState.Normal;
            ReadProfiles();
            Run(Refresh);
            lastIssue=code==0?"":"engine "+code;
            switch(code) {
                case 0:
                    if(startup.Repeated) return;
                    if (gameFgLoss) {
                        lastIssue="Possible in-game frame generation with depth loss";
                        Status(T("Depth dropped while frame generation appeared active. Try disabling it in the game."),false);
                        return;
                    }
                    if (interpolationUnavailable) {
                        lastIssue="FrameGen unavailable";
                        Status(T("Standard 3D session · NVIDIA interpolation unavailable"),false);
                        return;
                    }
                    if (depthReason!=null) { Status(depthReason,false); return; }
                    Status(calibrationSummary??T("Session ended."),
                               calibrationSummary==null || calibrationSuccess); return;
                case 3: Status(T("Display unavailable. Check your connection."),false);return;
                case 4: Status(T("Game connection timed out. Check ReShade."),false);return;
                case 5: Status(T("Incompatible add-on version."),false);return;
                case 6: Status(T("Another game is connected."),false);return;
                case 7: Status(T("Game could not start."),false);return;
                case 8: Status(T("Connected but no frames received. Check the add-on."),false);return;
                case 9: Status(T("Display mode not restored. Reconnect the same display and restart the renderer."),false);return;
                case 10: Status(T("LeiaSR unavailable. Check your display software, then refresh."),false);return;
                case 11: Status(T("Katanga unavailable. Close other stereo senders and check the GPU log."),false);return;
                default: Status(T("Renderer failed. Check format and files."),false);return;
            }
        }
        [STAThread]
        public static int Main(string[] args) {
            try {
                bool acquired;
                using(var mutex=new Mutex(true,@"Local\SyPlay3D.Launcher",out acquired)) {
                    if(!acquired) {
                        MessageBox.Show("SyPlay3D est déjà ouvert. / SyPlay3D is already running.","SyPlay3D");
                        return 0;
                    }
                    var app=new Application();
                    var legacy=Preferences.Load(AppFiles.Settings);
                    var library=LibrarySettings.Load(AppFiles.Library,legacy);
                    var packing=PackingPolicy.Load(Path.Combine(AppFiles.Data,"FramePacking.json"));
                    var launcher=new Launcher(library,packing:packing);
                    SystemEvents.DisplaySettingsChanged+=launcher.OnDisplaysChanged;
                    launcher.View.Closed+=(s,e)=>SystemEvents.DisplaySettingsChanged-=launcher.OnDisplaysChanged;
                    string requested=args.Length==1 && args[0]=="--play" ? "1091500" :
                        args.Length==2 && args[0]=="--play" ? args[1] : null;
                    EventHandler once=null;
                    once=(s,e)=>{
                        launcher.View.ContentRendered-=once;
                        if(args.Length==1 && args[0]=="--add-folder") launcher.Run(()=>launcher.Browse(true));
                        else launcher.Scan(requested);
                    };
                    launcher.View.ContentRendered+=once;
                    return app.Run(launcher.View);
                }
            } catch(Exception ex) {
                MessageBox.Show(ex.GetBaseException().Message,"SyPlay3D",MessageBoxButton.OK,MessageBoxImage.Error);
                return 1;
            }
        }
    }
}
