using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using Microsoft.Win32;

namespace SyPlay {
    // The window's frame: the game chosen above, four pages below, and the ways to go from one to the other with the
    // mouse, the keyboard or a controller. The pages about a game are filled in Manage.cs.
    internal sealed partial class Launcher {
        ListBox Picker { get { return Find<ListBox>("Games"); } }
        TextBox Search { get { return Find<TextBox>("Search"); } }
        bool tidy;                      // the library shows its folders and hidden games instead of the covers

        void BindLibrary() {
            Chrome.Dress(View);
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
            Picker.MouseDoubleClick+=(s,e)=>{
                var at=e.OriginalSource as DependencyObject;
                if(e.ChangedButton!=MouseButton.Left || at==null || Above<ButtonBase>(at)!=null) return;
                var item=Above<ListBoxItem>(at);
                if(item!=null && item.DataContext==game) MainAction();
            };
            Picker.SizeChanged+=(s,e)=>Picker.Tag=Pitch(Picker.ActualWidth);
            Picker.PreviewKeyDown+=(s,e)=>{ if(Keyboard.Modifiers==ModifierKeys.None) e.Handled=GridKey(e.Key); };
            Search.TextChanged+=(s,e)=>Filter();
            Search.PreviewKeyDown+=(s,e)=>{
                if(e.Key==Key.Enter && Picker.Items.Count>0) {
                    if(!Picker.Items.Contains(game)) Picker.SelectedIndex=0;
                    FocusPage();
                    e.Handled=true;
                } else if(e.Key==Key.Down && Picker.Items.Count>0) { FocusPage(); e.Handled=true; }
            };
            Find<StackPanel>("LaunchActions").PreviewKeyDown+=(s,e)=>{ if(e.Key==Key.Down) { FocusPage(); e.Handled=true; } };
            View.KeyDown+=(s,e)=>{ if(!e.Handled) e.Handled=WindowKey(e.Key,Keyboard.Modifiers); };
            Pages.SelectionChanged+=(s,e)=>{
                // The lists inside the pages speak here too.
                if(e.OriginalSource!=Pages) return;
                ShowTools();
                ShowManage();
            };
            ((FrameworkElement)View.Content).SizeChanged+=(s,e)=>Fit(e.NewSize.Width,e.NewSize.Height);
            On("Browse",()=>Browse());
            On("Refresh",()=>Scan(null));
            On("Tidy",()=>{ tidy=!tidy; ShowTools(); });
            On("ChangeOutput",()=>{ Go("ScreenTab"); FocusPage(); });
            On("CoversNow",FindCovers);
            On("CoversFind",FindCovers);
            On("CoversNot",()=>{ coversSaid=null; lib.CoversAsked=true; if(!preview) Save(); ShowCovers(); });
            On("CoverChoose",ChooseCover);
        }
        // The parts whose size follows the window's, and nothing else.
        void Fit(double wide,double high) {
            if(Shown("CardPane")) return;
            // A whole number: between two rows of pixels, its lower edge would show as a line.
            Find<Grid>("HeroPane").Height=Math.Round(Math.Max(300,Math.Min(440,Math.Min(wide*.283,high*.42))));
            Find<Grid>("SearchPane").Width=Math.Max(110,Math.Min(320,wide-840));
            Text("Store").Visibility=Show(wide>=1040);
        }
        static T Above<T>(DependencyObject node) where T:DependencyObject {
            while(node!=null && !(node is T)) node=node is Visual ? VisualTreeHelper.GetParent(node) : LogicalTreeHelper.GetParent(node);
            return node as T;
        }

        // ---------------------------------------------------------------- the pages

        TabControl Pages { get { return Find<TabControl>("Pages"); } }
        TabItem Page(string name) { return Find<TabItem>(name); }
        bool At(string name) { return Pages.SelectedItem==Page(name); }
        internal void Go(string name) {
            if(!Pages.IsEnabled || !Page(name).IsEnabled) return;
            if(name=="LibraryTab") tidy=false;
            Pages.SelectedItem=Page(name);
            ShowTools();
        }
        // The next page that can be opened, round and round.
        void Turn(int step) {
            var tabs=Pages.Items.Cast<TabItem>().ToList();
            int at=tabs.IndexOf((TabItem)Pages.SelectedItem);
            for(int i=1;i<tabs.Count;++i) {
                var tab=tabs[(at+step*i+tabs.Count*i)%tabs.Count];
                if(!tab.IsEnabled) continue;
                Go(tab.Name);
                FocusPage();
                return;
            }
        }
        void ShowTools() {
            bool library=At("LibraryTab");
            Find<StackPanel>("LibraryTools").Visibility=Show(library);
            Find<DockPanel>("GridPane").Visibility=Show(!tidy);
            Find<ScrollViewer>("TidyPane").Visibility=Show(tidy);
            B("Tidy").Content=T(tidy ? "Back to the covers" : "Folders and hidden games");
            Search.IsEnabled=!tidy && !Scanning && visibleGames.Count>0;
        }
        // The keyboard goes to the page on screen: the cover chosen, or the first thing to change.
        internal void FocusPage() {
            if(!View.IsVisible) return;
            View.UpdateLayout();
            if(At("LibraryTab") && !tidy) {
                var cover=Picker.SelectedItem==null ? null : (ListBoxItem)Picker.ItemContainerGenerator.ContainerFromItem(Picker.SelectedItem);
                if(cover!=null) { Picker.ScrollIntoView(Picker.SelectedItem); cover.Focus(); }
                else if(Search.IsEnabled) Search.Focus();
                else B("Browse").Focus();
                return;
            }
            var content=((TabItem)Pages.SelectedItem).Content as UIElement;
            if(content==null || !content.MoveFocus(new TraversalRequest(FocusNavigationDirection.First))) ((TabItem)Pages.SelectedItem).Focus();
        }

        // ---------------------------------------------------------------- keys

        // What the large button does now: play, prepare, update, resume or stop.
        Button Large { get { return B("Play").Visibility==Visibility.Visible ? B("Play") : B("Fix"); } }
        void MainAction() {
            var button=Large;
            if(button.IsEnabled && button.Visibility==Visibility.Visible) button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        // The covers follow the arrows line after line, as they are read; above the first line is the large button.
        internal bool GridKey(Key key) {
            int count=Picker.Items.Count,at=Picker.SelectedIndex;
            if(key==Key.Enter) { if(at>=0) MainAction(); return true; }
            if(count==0) return false;
            int row=Across(),next;
            switch(key) {
                case Key.Left: next=at-1; break;
                case Key.Right: next=at+1; break;
                case Key.Up: next=at-row; break;
                case Key.Down: next=at+row<count || at/row==(count-1)/row ? at+row : count-1; break;
                case Key.Home: next=0; break;
                case Key.End: next=count-1; break;
                default: return false;
            }
            if(key==Key.Up && next<0) { if(Large.IsEnabled) Large.Focus(); return true; }
            if(at<0) next=0;
            if(next<0 || next>=count) return true;
            Picker.SelectedIndex=next;
            FocusPage();
            return true;
        }
        // From one cover to the next: 141, or what spreads a full row over the width. A cover is 123 wide, 28 from each edge.
        internal static double Pitch(double width) {
            int across=(int)((width-56-123)/141)+1;
            return across<2 ? 141 : (width-56-123)/(across-1);
        }
        int Across() {
            double top=0;
            for(int i=0;i<Picker.Items.Count;++i) {
                var cover=Picker.ItemContainerGenerator.ContainerFromIndex(i) as ListBoxItem;
                if(cover==null || !cover.IsArrangeValid) break;
                double y=cover.TranslatePoint(new Point(),Picker).Y;
                if(i==0) top=y;
                else if(y>top+1) return i;
            }
            return Math.Max(1,Picker.Items.Count);
        }
        internal bool WindowKey(Key key,ModifierKeys with) {
            if(key==Key.F5 && with==ModifierKeys.None) { if(B("Refresh").IsEnabled) Scan(null); return true; }
            if(key==Key.F && with==ModifierKeys.Control) {
                Go("LibraryTab");
                if(View.IsVisible) View.UpdateLayout();
                Search.Focus();
                Search.SelectAll();
                return true;
            }
            if(key!=Key.Escape || with!=ModifierKeys.None || Shown("CardPane") || !Pages.IsEnabled) return false;
            // One step back at a time: the search, the folders, then the covers.
            if(At("LibraryTab") && !tidy && Search.Text=="") return false;
            Search.Clear();
            Go("LibraryTab");
            FocusPage();
            return true;
        }
        bool Shown(string name) { return Find<FrameworkElement>(name).Visibility==Visibility.Visible; }

        // ---------------------------------------------------------------- the search

        void Filter() {
            string query=Search.Text.Trim();
            loading=true;
            try {
                Picker.Items.Filter=query.Length==0 ? null : new Predicate<object>(item=>{
                    var g=(Game)item;
                    return (g.Title+" "+g.SteamId+" "+System.IO.Path.GetFileName(g.Exe)).IndexOf(query,StringComparison.CurrentCultureIgnoreCase)>=0;
                });
                // Out of the results, the game stays the one above.
                Picker.SelectedItem=game!=null && Picker.Items.Contains(game) ? game : null;
            } finally { loading=false; }
            Text("SearchHint").Visibility=Show(Search.Text.Length==0);
            ShowEmpty();
        }
        void ShowEmpty() {
            Text("EmptyLibrary").Text=T(Scanning ? "Looking for your games…" : catalog.Count==0 ? "No game yet. Add the folder of a game, a folder holding several, or a Steam library." :
                visibleGames.Count==0 ? "Every game is hidden. Folders and hidden games, above, brings them back." : "No game has this name.");
            Text("EmptyLibrary").Visibility=Show(Picker.Items.Count==0);
        }

        // ---------------------------------------------------------------- the pictures

        // Read away from the window; at once for the checks, whose window is never shown.
        void Later<TResult>(Func<TResult> read,Action<TResult> then) {
            if(preview) { then(read()); return; }
            Task.Run(read).ContinueWith(done=>{
                if(done.Exception==null) View.Dispatcher.BeginInvoke(DispatcherPriority.Background,new Action(()=>then(done.Result)));
            });
        }
        internal static Painting Paint(Game item) {
            var cover=Artwork.Load(item,Picture.Cover,320);
            var icon=cover==null || Artwork.Find(item,Picture.Hero)==null ? Artwork.Icon(item.Exe) : null;
            return new Painting{Cover=cover,Icon=icon,Shade=Artwork.Shade(icon)};
        }
        void LoadCovers() {
            foreach(var entry in visibleGames.Where(g=>!g.Asked).ToList()) {
                var item=entry;
                item.Asked=true;
                Later(()=>Paint(item),painting=>{
                    item.Painting=painting;
                    if(item==game) ShowHero(true);
                    ShowCovers();
                });
            }
        }
        void Repaint(Game item) {
            item.Asked=false;
            LoadCovers();
        }

        Game heroOf;
        int heroTurn;
        // Where the game chosen comes from, and what is known of it.
        void ShowGameLine() {
            Text("GameDetail").Text=game.Detail;
            Text("GameSource").Text=game.Source;
            Find<StackPanel>("GameLine").ToolTip=game.Tip;
        }
        void ShowHero(bool again=false) {
            Text("HeroTitle").Text=game==null ? "" : game.Title;
            Find<StackPanel>("GameLine").Visibility=Show(game!=null);
            Find<Image>("HeroEmpty").Visibility=Show(game==null);
            if(game!=null) ShowGameLine();
            if(game==heroOf && !again) return;
            heroOf=game;
            int turn=++heroTurn;
            var picture=Find<Image>("HeroPicture");
            var logo=Find<Image>("HeroLogo");
            var icon=Find<Image>("HeroIcon");
            var shown=game;
            bool wide=shown!=null && Artwork.Find(shown,Picture.Hero)!=null;
            bool named=shown!=null && Artwork.Find(shown,Picture.Logo)!=null;
            Text("HeroTitle").Visibility=Show(!named);
            if(!again) logo.Source=null;
            // The game's own colour, until its picture is there or when it has none.
            if(!wide) picture.Source=null;
            icon.Source=shown==null || wide || shown.Painting==null ? null : shown.Painting.Icon;
            Find<Rectangle>("HeroShade").Fill=shown==null || shown.Painting==null ? null : shown.Shade;
            AutomationProperties.SetName(logo,shown==null ? "" : shown.Title);
            if(!wide && !named) return;
            int width=(int)Math.Min(1920,Math.Max(1100,View.Width)*1.5);
            Later(()=>new[]{Artwork.Load(shown,Picture.Hero,width),Artwork.Load(shown,Picture.Logo,640)},pictures=>{
                if(turn!=heroTurn) return;
                // Some logos are drawn for a light picture: lost on this one, they leave their place to the title.
                logo.Source=Artwork.Bright(pictures[1]) ? pictures[1] : null;
                Text("HeroTitle").Visibility=Show(logo.Source==null);
                if(picture.Source==pictures[0]) return;
                picture.Source=pictures[0];
                if(!preview && !again && SystemParameters.ClientAreaAnimation)
                    picture.BeginAnimation(UIElement.OpacityProperty,new DoubleAnimation(.25,1,TimeSpan.FromMilliseconds(220)));
            });
        }

        // The menu of the cover chosen: a right click chooses it first.
        ContextMenu CoverMenu() {
            if(game==null) return null;
            var menu=new ContextMenu();
            Action<string,Action> add=(words,action)=>{
                var item=new MenuItem{Header=T(words)};
                item.Click+=(s,e)=>Run(action);
                menu.Items.Add(item);
            };
            var current=game;
            add("Choose a cover…",ChooseCover);
            if(Artwork.HasOwn(game)) add("Remove this cover",()=>{
                if(Artwork.Forget(current)) { Repaint(current); ShowLibrary(); }
            });
            menu.Items.Add(new Separator());
            add("Hide from the library",()=>SetHidden(current,true));
            return Dressed(menu);
        }
        void ChooseCover() {
            if(game==null || preview) return;
            var current=game;
            var dialog=new OpenFileDialog{Title=current.Title,Filter=T("Pictures")+"|*.jpg;*.jpeg;*.png;*.bmp",CheckFileExists=true};
            if(dialog.ShowDialog(View)!=true) return;
            SetCover(current,dialog.FileName);
        }
        internal void SetCover(Game item,string path) {
            if(!Artwork.Choose(item,path)) { Status(T("This picture cannot be used."),false); return; }
            Repaint(item);
            ShowLibrary();
        }

        // ---------------------------------------------------------------- the covers Steam does not keep here

        bool seeking;
        string coversSaid;              // what the last search gave, until it is closed
        List<Game> Coverless { get { return visibleGames.Where(g=>g.Painting!=null && g.Painting.Cover==null).ToList(); } }
        void ShowCovers() {
            int missing=Coverless.Count;
            Find<Border>("CoversStrip").Visibility=Show(!Scanning && (seeking || coversSaid!=null || (missing>0 && !lib.CoversAsked)));
            Text("CoversText").Text=coversSaid ?? (missing==1 ? T("1 game has no cover on this PC. Only its title is sent to Steam.") :
                String.Format(T("{0} games have no cover on this PC. Only their titles are sent to Steam."),missing));
            B("CoversNow").Content=T("Find them on Steam");
            B("CoversNow").Visibility=Show(coversSaid==null);
            B("CoversNot").Content=T(coversSaid==null ? "No thanks" : "Close");
            B("CoversNot").Visibility=Show(!seeking);
            Text("CoversName").Text=T("Covers");
            Text("CoversHelp").Text=coversSaid ?? (missing==0 ? T("Every game has its cover.") : Text("CoversText").Text);
            B("CoversFind").Content=T("Find them on Steam");
            B("CoversFind").Visibility=Show(missing>0 || seeking);
            B("CoversFind").IsEnabled=B("CoversNow").IsEnabled=!seeking;
        }
        internal void FindCovers() {
            var games=Coverless;
            if(seeking || games.Count==0) return;
            seeking=true;
            int found=0,answered=0,done=0;
            Action<int> say=n=>{ coversSaid=String.Format(T("Asking Steam… {0} of {1}"),n,games.Count); ShowCovers(); };
            say(1);
            Action<Game,bool,bool> one=(item,spoke,has)=>{
                ++done;
                if(spoke) ++answered;
                if(has) { ++found; Repaint(item); }
                if(done<games.Count) { say(done+1); return; }
                seeking=false;
                if(answered>0) lib.CoversAsked=true;
                coversSaid=answered==0 ? T("No answer from Steam. Try again later.") :
                    found==games.Count ? T(found==1 ? "Cover found." : "Every cover was found.") :
                    String.Format(T("Found: {0} of {1}. For the others, right-click a cover to choose a picture."),found,games.Count);
                if(!preview) Run(Save);
                ShowCovers();
            };
            Action seek=()=>{
                foreach(var entry in games) {
                    var item=entry;
                    bool spoke=true,has=false;
                    try { has=Artwork.Ask(item); }
                    catch(WebException) { spoke=false; } catch(IOException) { spoke=false; }
                    catch(Exception) {}
                    bool heard=spoke,got=has;
                    if(preview) one(item,heard,got);
                    else View.Dispatcher.BeginInvoke(new Action(()=>one(item,heard,got)));
                    // One line in the queue at a time, for a store that is asked politely.
                    if(!preview) System.Threading.Thread.Sleep(150);
                }
            };
            if(preview) seek();
            else Task.Run(seek);
        }

        // ---------------------------------------------------------------- the controller

        Gamepad pad;
        bool front;                     // one of the launcher's windows is the active one
        // From Main only: a launcher drawn for the checks reads no controller.
        internal void Couch(Application app) {
            pad=new Gamepad(buttons=>View.Dispatcher.BeginInvoke(new Action(()=>OnPad(buttons))),
                there=>View.Dispatcher.BeginInvoke(new Action(ShowPad)));
            app.Activated+=(s,e)=>{ front=true; WantPad(); };
            app.Deactivated+=(s,e)=>{ front=false; WantPad(); };
            View.Closed+=(s,e)=>pad.Stop();
        }
        void WantPad() { if(pad!=null) pad.Wanted=front && session==null; }

        internal void ShowPad() {
            bool there=pad!=null && pad.Present;
            Find<Border>("PadPane").Visibility=Show(there);
            if(there) FillPad(pad.PlayStation);
        }
        internal void FillPad(bool playStation) {
            var hints=Find<StackPanel>("PadHints");
            hints.Children.Clear();
            foreach(string[] hint in new[]{new[]{"A","✕","Choose"},new[]{"B","○","Back"},new[]{"LB  RB","L1  R1","Change page"},new[]{"Start","Options","Play in 3D"}}) {
                hints.Children.Add(new Border{Background=new SolidColorBrush(Color.FromRgb(0x2C,0x3D,0x56)),CornerRadius=new CornerRadius(9),Padding=new Thickness(8,1,8,2),
                    MinWidth=24,Margin=new Thickness(hints.Children.Count==0?0:26,0,8,0),
                    Child=new TextBlock{Text=hint[playStation?1:0],FontSize=12,FontWeight=FontWeights.SemiBold,TextAlignment=TextAlignment.Center}});
                hints.Children.Add(new TextBlock{Text=T(hint[2]),FontSize=13,Foreground=new SolidColorBrush(Color.FromRgb(0xBD,0xCC,0xDF)),VerticalAlignment=VerticalAlignment.Center});
            }
        }

        // Speaks as the keyboard does, so that what works with one works with the other.
        internal void OnPad(Pad buttons) {
            if(session!=null) return;
            var window=Application.Current==null ? null : Application.Current.Windows.OfType<Window>().FirstOrDefault(w=>w.IsActive);
            if(window==null) return;
            bool here=window==View;
            if((buttons&Pad.Play)!=0) { if(here && !Shown("CardPane")) MainAction(); return; }
            if((buttons&(Pad.Previous|Pad.Next))!=0) { if(here && Pages.IsEnabled) Turn((buttons&Pad.Next)!=0?1:-1); return; }
            if((buttons&Pad.Back)!=0) { Press(window,Key.Escape); return; }
            var focus=Keyboard.FocusedElement as FrameworkElement;
            if((buttons&Pad.Choose)!=0) { ChooseWithPad(window,focus); return; }
            var way=(buttons&Pad.Up)!=0 ? Key.Up : (buttons&Pad.Down)!=0 ? Key.Down : (buttons&Pad.Left)!=0 ? Key.Left : Key.Right;
            // A closed list and a slider would take these for a change: the stick only goes past them.
            bool sideways=way==Key.Left || way==Key.Right;
            var list=focus as ComboBox;
            if((list!=null && !list.IsDropDownOpen) || (focus is Slider && !sideways) || (focus is TextBox && !sideways && focus!=Search)) {
                focus.MoveFocus(new TraversalRequest(way==Key.Up ? FocusNavigationDirection.Up : way==Key.Down ? FocusNavigationDirection.Down :
                    way==Key.Left ? FocusNavigationDirection.Left : FocusNavigationDirection.Right));
                return;
            }
            if(focus==null || focus==window) { Enter(window); return; }
            Press(window,way);
        }
        // Nothing has the keyboard yet: the first move only brings it in.
        void Enter(Window window) {
            var inside=window.Content as UIElement;
            if(window==View) FocusPage();
            else if(inside!=null) inside.MoveFocus(new TraversalRequest(FocusNavigationDirection.First));
        }
        void ChooseWithPad(Window window,FrameworkElement focus) {
            var list=focus as ComboBox;
            if(focus==null || focus==window) Enter(window);
            else if(list!=null && !list.IsDropDownOpen) list.IsDropDownOpen=true;
            else if(focus is ButtonBase) { Press(window,Key.Space); Press(window,Key.Space,true); }
            else Press(window,Key.Enter);
        }
        static void Press(Window window,Key key,bool up=false) {
            var from=PresentationSource.FromVisual(window);
            if(from==null) return;
            InputManager.Current.ProcessInput(new KeyEventArgs(Keyboard.PrimaryDevice,from,Environment.TickCount,key){
                RoutedEvent=up ? Keyboard.PreviewKeyUpEvent : Keyboard.PreviewKeyDownEvent});
        }

        // ---------------------------------------------------------------- the window

        // Its size is remembered, if it still fits the screen. The card of the glasses makes it small for a moment.
        internal void Frame() {
            var room=SystemParameters.WorkArea;
            View.Width=Math.Min(room.Width,lib.Width>=View.MinWidth ? lib.Width : View.Width);
            View.Height=Math.Min(room.Height,lib.Height>=View.MinHeight ? lib.Height : View.Height);
            if(lib.Maximized) View.WindowState=WindowState.Maximized;
        }
        void KeepFrame() {
            var place=View.WindowState==WindowState.Normal && !cardFrame.HasValue ? new Size(View.ActualWidth,View.ActualHeight) :
                cardFrame.HasValue ? cardFrame.Value.Size : View.RestoreBounds.Size;
            if(place.Width>=View.MinWidth && place.Height>=View.MinHeight && !Double.IsInfinity(place.Width)) {
                lib.Width=(int)place.Width;
                lib.Height=(int)place.Height;
            }
            if(View.WindowState!=WindowState.Minimized) lib.Maximized=View.WindowState==WindowState.Maximized;
        }
        Rect? cardFrame;
        bool cardMaximized;
        void Compact(bool small) {
            if(preview || !View.IsLoaded || small==cardFrame.HasValue) return;
            if(small) {
                cardMaximized=View.WindowState==WindowState.Maximized;
                View.WindowState=WindowState.Normal;
                var before=new Rect(View.Left,View.Top,View.ActualWidth,View.ActualHeight);
                cardFrame=before;
                View.MinWidth=View.MinHeight=0;
                View.Width=708;
                View.SizeToContent=SizeToContent.Height;
                View.Left=before.Left+(before.Width-708)/2;
            } else {
                var before=cardFrame.Value;
                cardFrame=null;
                View.SizeToContent=SizeToContent.Manual;
                View.Width=before.Width;
                View.Height=before.Height;
                View.MinWidth=960;
                View.MinHeight=620;
                View.Left=before.Left;
                View.Top=before.Top;
                if(cardMaximized) View.WindowState=WindowState.Maximized;
            }
        }

        // ---------------------------------------------------------------- what changes from one evening to the next

        internal static string ReliefWord(int strength) {
            return strength<=10 ? "Gentle" : strength<=20 ? "Natural" : strength<=30 ? "Strong" : "Very strong";
        }
        void Amount() {
            Text("Amount").Text=(prefs.Strength/10.0).ToString("0.0",CultureInfo.GetCultureInfo(T("en-US")))+" %";
            Text("DepthWord").Text=T(ReliefWord(prefs.Strength));
            AutomationProperties.SetHelpText(Find<Slider>("Strength"),Text("DepthWord").Text+", "+Text("Amount").Text);
            // The planes behind the cover stand as far apart as the relief is strong.
            double near=1.6+prefs.Strength*.11;
            View.Resources["PlaneNear"]=new Thickness(14-near,4+near,0,0);
            View.Resources["PlaneFar"]=new Thickness(14-2*near,4+2*near,0,0);
        }
        void ShowOutputWords() {
            Text("OutputText").Text=missing ? T("No screen chosen") :
                GlassesSelected ? String.Format(T(leapState=="ready" ? "Glasses ready, {0} Hz" : "Shutter glasses, {0} Hz"),glasses.At48?48:60) :
                Regex.Replace(Label(prefs.Format),@"\s+·\s+",", ");
            Text("OutputText").ToolTip=missing || Screen==null ? null : Screen.Caption;
            B("ChangeOutput").Content=T(GlassesSelected ? "Adjust" : "Change");
        }
    }
}
