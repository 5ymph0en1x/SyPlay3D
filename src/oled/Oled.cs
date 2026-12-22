using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Threading;

namespace SyPlay.Oled {
    // The window: six steps on the left, the step's page on the right. It only shows and
    // asks; what is decided is in Model.cs, what is said in Texts.cs.
    internal sealed class Module {
        public readonly Window View;
        readonly bool preview;            // drawn for a check: no engine, no clock
        readonly Engine engine=new Engine();
        Health health=new Health();
        bool shownRunning;                // preview only
        List<Screen> screens;             // null: not read yet
        Screen clock;                     // the screen whose glasses beat
        bool simulated, choseSimulated, createMode, leap, chose;
        readonly ShutterOptions options;
        StackPanel comfort;
        bool blind, first48, second;
        bool At48 { get { return blind ? first48!=second : options.At48; } }
        LeapState leapState;
        // The Leap's preparation: the checks give answers in SyPlayLeap's place, and a window drawn for them
        // never starts it.
        internal Func<string,KeyValuePair<int,string>> leapRun=null;
        bool asking, preparing;           // SyPlayLeap is asked where the Leap stands; it writes to it
        readonly List<Action<bool>> afterStop=new List<Action<bool>>();
        int step;
        readonly bool[] visited=new bool[6];
        bool cardSeen, askedToStop, leaving, closing, dirty;
        string lastSaid;
        int phase, ticks;

        static readonly Brush Soft=Paint("#A9B8CF"), Faint=Paint("#6F8099"), Surface=Paint("#131C2B"),
            Edge=Paint("#24324A"), LeftEye=Paint("#318EF3"), RightEye=Paint("#64F3D0"), Good=Paint("#64F3D0"),
            Warn=Paint("#F3C664"), Bad=Paint("#F37070"), Info=Paint("#8FB6F0"), White=Paint("#F5F8FF"),
            Chosen=Paint("#16233A");
        static readonly FontFamily Glyphs=new FontFamily("Segoe MDL2 Assets");
        const string Tick="\uE73E", Alert="\uE7BA", Cross="\uEA39", About="\uE946", Ring="\uEA3A", Playing="\uE768";

        readonly ContentControl host;
        readonly StackPanel rail;
        readonly TextBlock status, engineState, brand;
        readonly Button language;
        readonly TextBlock[] stepLabels=new TextBlock[6];
        Func<string> saying;              // the status line, said again when the language changes
        readonly System.Windows.Shapes.Ellipse engineDot;
        readonly Button back, next;
        readonly FrameworkElement[] pages=new FrameworkElement[6];
        readonly Button[] stepButtons=new Button[6];
        readonly TextBlock[] stepGlyphs=new TextBlock[6];

        // What changes on the pages.
        readonly Border[] beatCells=new Border[6];
        Border lensLeft, lensRight;
        TextBlock lensLeftText, lensRightText;
        TextBlock pictureLine, offsetText, eyeText, cardNote;
        StackPanel pictureVerdict, clockList, modeHost, fixedState, linkState, notes;
        Button cardButton, earlier, later, swap, play;
        readonly TextBlock[] tiles=new TextBlock[5];

        static Brush Paint(string hex) {
            var brush=(SolidColorBrush)new BrushConverter().ConvertFromString(hex);
            brush.Freeze();
            return brush;
        }
        static Brush Wash(Brush colour,double strength) {
            var brush=new SolidColorBrush(((SolidColorBrush)colour).Color){Opacity=strength};
            brush.Freeze();
            return brush;
        }
        T Find<T>(string name) where T:class { return (T)View.FindName(name); }

        public Module(bool preview=false,ShutterOptions shared=null) {
            this.preview=preview;
            options=shared ?? (preview ? new ShutterOptions() : ShutterOptions.Load(Files.Captures));
            using(var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("Oled.xaml"))
                View=(Window)XamlReader.Load(stream);
            brand=Find<TextBlock>("Brand");
            language=Find<Button>("LangButton");
            language.Click+=(s,e)=>SwitchLanguage();
            Find<Button>("ReturnButton").Click+=(s,e)=>View.Close();
            host=Find<ContentControl>("Host");
            rail=Find<StackPanel>("Rail");
            status=Find<TextBlock>("Status");
            engineState=Find<TextBlock>("EngineState");
            engineDot=Find<System.Windows.Shapes.Ellipse>("EngineDot");
            back=Find<Button>("BackButton");
            next=Find<Button>("NextButton");
            back.Click+=(s,e)=>Show(step-1);
            next.Click+=(s,e)=>Show(step+1);
            for(int i=0;i<6;++i) {
                int index=i;
                stepGlyphs[i]=new TextBlock{FontFamily=Glyphs,FontSize=14,Width=24,VerticalAlignment=VerticalAlignment.Center};
                var row=new StackPanel{Orientation=Orientation.Horizontal};
                row.Children.Add(stepGlyphs[i]);
                row.Children.Add(stepLabels[i]=new TextBlock{VerticalAlignment=VerticalAlignment.Center});
                stepButtons[i]=new Button{Style=(Style)View.FindResource("Step"),Content=row};
                stepButtons[i].Click+=(s,e)=>Show(index);
                rail.Children.Add(stepButtons[i]);
            }
            if(!preview) leapState=Leap.Now();
            Build();
            Show(0);
            if(preview) return;

            engine.Journal+=line=>View.Dispatcher.BeginInvoke(new Action(()=>{ health.Apply(line); dirty=true; }));
            engine.Said+=line=>View.Dispatcher.BeginInvoke(new Action(()=>lastSaid=line));
            engine.Exited+=()=>View.Dispatcher.BeginInvoke(new Action(Exited));
            var timer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(300)};
            timer.Tick+=(s,e)=>{
                if(++ticks%2==0) { phase=(phase+1)%6; Beat(); }
                if(ticks%5==0) LeapIs(Leap.Now());
                if(dirty) { dirty=false; Refresh(); }
            };
            View.Loaded+=(s,e)=>timer.Start();
            View.Closed+=(s,e)=>timer.Stop();
            View.Closing+=(s,e)=>{
                // The Leap is being written to: that is let finish.
                if(preparing) { e.Cancel=true; return; }
                if(!engine.Running) return;
                // The engine first: it gives the glasses' screen its mode back on leaving.
                // Asked again meanwhile, the window still waits for it.
                e.Cancel=true;
                if(closing) return;
                closing=true;
                StopEngine(stopped=>{
                    closing=false;
                    if(stopped) View.Close();
                });
            };
            View.ContentRendered+=(s,e)=>ReadScreens();
        }

        // Everything that carries words, in the language of the moment.
        void Build() {
            View.Title=Texts.Title;
            brand.Text=Texts.Title;
            back.Content=Texts.Back;
            next.Content=Texts.Next;
            language.Content=Texts.OtherLanguage;
            Find<Button>("ReturnButton").Content=Texts.ReturnToLauncher;
            for(int i=0;i<6;++i) stepLabels[i].Text=Texts.Steps[i];
            pages[0]=Principle();
            pages[1]=TwoScreens();
            pages[2]=Glasses();
            pages[3]=Card();
            pages[4]=Game();
            pages[5]=Play();
            status.Text=saying==null ? "" : saying() ?? "";
        }

        // The other language, at once: the pages are made again, and what was read,
        // chosen and said stays.
        public void SwitchLanguage() {
            Texts.Language=Texts.Language=="fr" ? "en" : "fr";
            Build();
            if(screens!=null) SetScreens(screens);
            Show(step);
        }

        // ---- building blocks ----

        static TextBlock Say(string text,Brush colour=null,double size=14,bool strong=false,double above=0) {
            return new TextBlock{Text=text,Foreground=colour ?? White,FontSize=size,TextWrapping=TextWrapping.Wrap,
                LineHeight=Math.Round(size*1.45),FontWeight=strong ? FontWeights.SemiBold : FontWeights.Normal,
                Margin=new Thickness(0,above,0,0)};
        }
        static StackPanel Page(string title,string lead) {
            var page=new StackPanel();
            page.Children.Add(Say(title,null,23,true));
            page.Children.Add(Say(lead,Soft,14,false,6));
            return page;
        }
        static Border Panel(UIElement inside,double above=12) {
            return new Border{Background=Surface,BorderBrush=Edge,BorderThickness=new Thickness(1),
                CornerRadius=new CornerRadius(10),Padding=new Thickness(15,12,15,13),
                Margin=new Thickness(0,above,0,0),Child=inside};
        }
        static Border WhyBox(string text,string title=null,double above=14) {
            var inside=new StackPanel();
            inside.Children.Add(Say(title ?? Texts.Why,null,13,true));
            inside.Children.Add(Say(text,Soft,13,false,2));
            return new Border{BorderBrush=Paint("#3A5070"),BorderThickness=new Thickness(2,0,0,0),
                Padding=new Thickness(12,1,0,2),Margin=new Thickness(0,above,0,0),Child=inside};
        }
        static Grid StateLine(Level level,string text,double above=0) {
            var grid=new Grid{Margin=new Thickness(0,above,0,0)};
            grid.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(26)});
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            var glyph=new TextBlock{FontFamily=Glyphs,FontSize=15,Margin=new Thickness(0,3,0,0),
                Text=level==Level.Good ? Tick : level==Level.Warn ? Alert : level==Level.Bad ? Cross : About,
                Foreground=level==Level.Good ? Good : level==Level.Warn ? Warn : level==Level.Bad ? Bad : Info};
            var words=Say(text,level==Level.Info ? Soft : White);
            Grid.SetColumn(words,1);
            grid.Children.Add(glyph);
            grid.Children.Add(words);
            return grid;
        }
        static Grid Bullet(string text,double above=4) {
            var grid=new Grid{Margin=new Thickness(0,above,0,0)};
            grid.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(18)});
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.Children.Add(Say("•",Faint));
            var words=Say(text,Soft);
            Grid.SetColumn(words,1);
            grid.Children.Add(words);
            return grid;
        }
        static void Fill(StackPanel panel,params UIElement[] children) {
            panel.Children.Clear();
            foreach(var child in children) panel.Children.Add(child);
        }

        // One beat of the glasses: six refreshes of the screen, the two lenses above them.
        Grid BeatStrip(bool alive,string leftWords,string rightWords) {
            var grid=new Grid{Margin=new Thickness(0,14,0,0)};
            for(int i=0;i<6;++i) grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
            grid.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
            for(int side=0;side<2;++side) {
                var words=new TextBlock{Text=side==0 ? leftWords : rightWords,FontSize=12,
                    HorizontalAlignment=HorizontalAlignment.Center,Foreground=side==0 ? LeftEye : RightEye};
                var lens=new Border{CornerRadius=new CornerRadius(7),Padding=new Thickness(0,4,0,5),
                    Margin=new Thickness(2,0,2,4),Background=Wash(side==0 ? LeftEye : RightEye,.18),
                    BorderThickness=new Thickness(1),BorderBrush=Brushes.Transparent,Child=words};
                Grid.SetColumn(lens,side*3);
                Grid.SetColumnSpan(lens,3);
                grid.Children.Add(lens);
                if(!alive) continue;
                if(side==0) { lensLeft=lens; lensLeftText=words; } else { lensRight=lens; lensRightText=words; }
            }
            for(int i=0;i<6;++i) {
                bool dark=i%3==2, left=i<3;
                var cell=new Border{CornerRadius=new CornerRadius(7),Height=40,Margin=new Thickness(2,0,2,0),
                    BorderThickness=new Thickness(1),BorderBrush=dark ? Edge : Brushes.Transparent,
                    Background=dark ? Brushes.Transparent : Wash(left ? LeftEye : RightEye,.24),
                    Child=new TextBlock{Text=dark ? Texts.CellDark : left ? Texts.CellLeft : Texts.CellRight,
                        FontSize=13,FontWeight=dark ? FontWeights.Normal : FontWeights.SemiBold,
                        Foreground=dark ? Faint : left ? LeftEye : RightEye,
                        HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center}};
                Grid.SetRow(cell,1);
                Grid.SetColumn(cell,i);
                grid.Children.Add(cell);
                if(alive) beatCells[i]=cell;
            }
            return grid;
        }
        // The principle in slow motion: the refresh being shown, and the lens that is open.
        void Beat() {
            if(beatCells[0]==null) return;
            for(int i=0;i<6;++i) {
                beatCells[i].Opacity=i==phase ? 1 : .38;
                beatCells[i].BorderBrush=i==phase ? White : i%3==2 ? Edge : Brushes.Transparent;
            }
            bool leftOpen=phase<3;
            lensLeft.Opacity=leftOpen ? 1 : .38;
            lensRight.Opacity=leftOpen ? .38 : 1;
            lensLeftText.Text=Texts.LeftLens+" · "+(leftOpen ? Texts.Open : Texts.Shut);
            lensRightText.Text=Texts.RightLens+" · "+(leftOpen ? Texts.Shut : Texts.Open);
        }

        // ---- the six pages ----

        FrameworkElement Principle() {
            var page=Page(Texts.Steps[0],Texts.PrincipleLead);
            page.Children.Add(BeatStrip(true,"",""));
            page.Children.Add(Say(Texts.PrincipleStrip,Soft,13,false,10));
            page.Children.Add(Say(Texts.SlowMotion,Faint,12,false,3));
            var roles=new UniformGrid{Columns=3,Margin=new Thickness(-5,4,-5,0)};
            string[][] said={new[]{Texts.RoleScreenTitle,Texts.RoleScreen},
                             leap ? new[]{Texts.RoleLeapTitle,Texts.RoleLeap} : new[]{Texts.RoleClockTitle,Texts.RoleClock},
                             new[]{Texts.RoleEngineTitle,Texts.RoleEngine}};
            foreach(var role in said) {
                var inside=new StackPanel();
                inside.Children.Add(Say(role[0],null,14,true));
                inside.Children.Add(Say(role[1],Soft,13,false,3));
                var panel=Panel(inside,10);
                panel.Margin=new Thickness(5,10,5,0);
                roles.Children.Add(panel);
            }
            page.Children.Add(roles);
            page.Children.Add(leap ? WhyBox(Texts.PrincipleWhyLeap,Texts.PrincipleWhyLeapTitle) :
                                     WhyBox(Texts.PrincipleWhy,Texts.PrincipleWhyTitle));
            phase=1;
            Beat();
            return page;
        }

        FrameworkElement TwoScreens() {
            var page=Page(Texts.Steps[1],Texts.ScreensLead);
            var picture=new StackPanel();
            picture.Children.Add(Say(Texts.PictureTitle,null,14,true));
            picture.Children.Add(pictureLine=Say(Texts.Reading,Soft,14,false,4));
            picture.Children.Add(pictureVerdict=new StackPanel{Margin=new Thickness(0,6,0,0)});
            page.Children.Add(Panel(picture,16));
            var clocks=new StackPanel();
            clocks.Children.Add(Say(Texts.ClockTitle,null,14,true));
            clocks.Children.Add(clockList=new StackPanel{Margin=new Thickness(0,6,0,0)});
            page.Children.Add(Panel(clocks));
            var reread=new Button{Content=Texts.Reread,HorizontalAlignment=HorizontalAlignment.Left,
                Margin=new Thickness(0,12,0,0)};
            reread.Click+=(s,e)=>ReadScreens();
            page.Children.Add(reread);
            page.Children.Add(WhyBox(Texts.ScreensWhy));
            return page;
        }

        void Choices() {
            comfort.Children.Clear();
            var row=new WrapPanel();
            comfort.Children.Add(row);
            if(leap) {
                var rate=new CheckBox{Content=blind ? Texts.Second : Texts.At48,IsChecked=blind ? second : options.At48,
                    Margin=new Thickness(0,0,16,6)};
                rate.Click+=(s,e)=>{
                    if(blind) second=rate.IsChecked==true;
                    else options.At48=rate.IsChecked==true;
                    SaveOptions();
                };
                row.Children.Add(rate);
                var compare=new Button{Content=blind ? Texts.Reveal : Texts.Blind,Margin=new Thickness(0,0,0,6)};
                compare.Click+=(s,e)=>{
                    if(blind) {
                        options.At48=At48;
                        blind=false;
                        Tell(()=>Texts.Result(first48));
                        SaveOptions();
                    } else {
                        first48=new Random().Next(2)==0;
                        blind=true;
                        second=false;
                        Tell(()=>Texts.Compare);
                    }
                    Choices();
                    Refresh();
                };
                row.Children.Add(compare);
            }
            var light=new CheckBox{Content=Texts.ShortLight,IsChecked=options.ShortLight,Margin=new Thickness(0,2,0,6)};
            light.Click+=(s,e)=>{ options.ShortLight=light.IsChecked==true; SaveOptions(); };
            comfort.Children.Add(light);
            var boost=new CheckBox{Content=Texts.Boost,IsChecked=options.Boost};
            boost.Click+=(s,e)=>{ options.Boost=boost.IsChecked==true; SaveOptions(); };
            comfort.Children.Add(boost);
        }

        void SaveOptions() {
            if(!preview && !blind) options.Save(Files.Captures);
            Refresh();
        }

        FrameworkElement Glasses() {
            var page=Page(Texts.Steps[2],leap ? Texts.GlassesLeadLeap : Texts.GlassesLead);
            page.Children.Add(Panel(modeHost=new StackPanel(),16));
            comfort=new StackPanel{Margin=new Thickness(0,10,0,0)};
            page.Children.Add(comfort);
            Choices();
            var list=new StackPanel{Margin=new Thickness(0,12,0,0)};
            foreach(var line in leap ? Texts.GlassesListLeap : Texts.GlassesList) list.Children.Add(Bullet(line));
            page.Children.Add(list);
            page.Children.Add(leap ? WhyBox(Texts.GlassesWhyLeap,Texts.GlassesWhyLeapTitle) :
                                     WhyBox(Texts.GlassesWhy,Texts.GlassesWhyTitle));
            return page;
        }

        FrameworkElement Card() {
            var page=Page(Texts.Steps[3],Texts.CardLead);
            page.Children.Add(BeatStrip(false,Texts.LeftOpen,Texts.RightOpen));
            page.Children.Add(Say(Texts.BeatCaption,Faint,12,false,6));
            var row=new DockPanel{Margin=new Thickness(0,16,0,0)};
            swap=new Button{Content=Texts.Swap};
            DockPanel.SetDock(swap,Dock.Right);
            swap.Click+=(s,e)=>engine.Send(Key.Swap);
            row.Children.Add(swap);
            eyeText=Say("",Soft,13);
            eyeText.VerticalAlignment=VerticalAlignment.Center;
            eyeText.Margin=new Thickness(0,0,12,0);
            DockPanel.SetDock(eyeText,Dock.Right);
            row.Children.Add(eyeText);
            var offset=new StackPanel{Orientation=Orientation.Horizontal};
            var label=Say(Texts.OffsetLabel,Soft);
            label.VerticalAlignment=VerticalAlignment.Center;
            label.Margin=new Thickness(0,0,12,0);
            earlier=new Button{Content="−",Style=(Style)View.FindResource("Round")};
            later=new Button{Content="+",Style=(Style)View.FindResource("Round")};
            earlier.Click+=(s,e)=>engine.Send(Key.Earlier);
            later.Click+=(s,e)=>engine.Send(Key.Later);
            offsetText=new TextBlock{FontSize=17,FontWeight=FontWeights.SemiBold,Width=92,
                TextAlignment=TextAlignment.Center,VerticalAlignment=VerticalAlignment.Center};
            offset.Children.Add(label);
            offset.Children.Add(earlier);
            offset.Children.Add(offsetText);
            offset.Children.Add(later);
            row.Children.Add(offset);
            page.Children.Add(row);
            var hints=new StackPanel{Margin=new Thickness(0,12,0,0)};
            foreach(var line in Texts.CardHints) hints.Children.Add(Bullet(line));
            page.Children.Add(hints);
            page.Children.Add(WhyBox(leap ? Texts.CardWhyLeap : Texts.CardWhy));
            var bottom=new StackPanel{Orientation=Orientation.Horizontal,Margin=new Thickness(0,16,0,0)};
            cardButton=new Button{Style=(Style)View.FindResource("Primary")};
            cardButton.Click+=(s,e)=>{
                if(engine.Running) engine.Send(Key.Card);
                else StartEngine(true);
            };
            cardNote=Say("",Soft,13);
            cardNote.VerticalAlignment=VerticalAlignment.Center;
            cardNote.Margin=new Thickness(14,0,0,0);
            cardNote.MaxWidth=420;
            bottom.Children.Add(cardButton);
            bottom.Children.Add(cardNote);
            page.Children.Add(bottom);
            return page;
        }

        FrameworkElement Game() {
            var page=Page(Texts.Steps[4],Texts.GameLead);
            var fix=new StackPanel();
            fix.Children.Add(Say(Texts.FixedTitle,null,14,true));
            fix.Children.Add(Say(Texts.FixedBody,Soft,13,false,3));
            fix.Children.Add(Say(Texts.FixedHow,Faint,12,false,5));
            fix.Children.Add(fixedState=new StackPanel{Margin=new Thickness(0,7,0,0)});
            page.Children.Add(Panel(fix,14));
            var pace=new StackPanel();
            pace.Children.Add(Say(Texts.PaceTitle,null,14,true));
            pace.Children.Add(Say(Texts.PaceBody,Soft,13,false,3));
            page.Children.Add(Panel(pace,10));
            var capture=new StackPanel();
            capture.Children.Add(Say(Texts.CaptureTitle,null,14,true));
            capture.Children.Add(Say(Texts.CaptureBody,Soft,13,false,3));
            capture.Children.Add(linkState=new StackPanel{Margin=new Thickness(0,7,0,0)});
            page.Children.Add(Panel(capture,10));
            page.Children.Add(Say(Texts.GameNote,Faint,12,false,10));
            return page;
        }

        FrameworkElement Play() {
            var page=Page(Texts.Steps[5],Texts.PlayLead);
            var row=new StackPanel{Orientation=Orientation.Horizontal,Margin=new Thickness(0,16,0,0)};
            play=new Button{Style=(Style)View.FindResource("Primary"),MinWidth=120};
            play.Click+=(s,e)=>{
                if(engine.Running) StopEngine(null);
                else StartEngine(false);
            };
            row.Children.Add(play);
            page.Children.Add(row);
            var grid=new UniformGrid{Columns=5,Margin=new Thickness(-4,6,-4,0)};
            string[] names={Texts.TileState,Texts.TilePairs,Texts.TileInTime,Texts.TileScreen,Texts.TileGlasses};
            for(int i=0;i<5;++i) {
                var inside=new StackPanel();
                inside.Children.Add(Say(names[i],Faint,12));
                inside.Children.Add(tiles[i]=new TextBlock{FontSize=17,FontWeight=FontWeights.SemiBold,
                    Margin=new Thickness(0,4,0,0),TextTrimming=TextTrimming.CharacterEllipsis});
                var tile=Panel(inside,10);
                tile.Padding=new Thickness(12,10,10,11);
                tile.Margin=new Thickness(4,10,4,0);
                grid.Children.Add(tile);
            }
            page.Children.Add(grid);
            page.Children.Add(notes=new StackPanel{Margin=new Thickness(0,16,0,0),MinHeight=70});
            page.Children.Add(Say(Texts.Keys,Faint,12,false,12));
            return page;
        }

        // ---- what is shown ----

        bool Running { get { return preview ? shownRunning : engine.Running; } }

        public void Show(int wanted) {
            step=Math.Max(0,Math.Min(5,wanted));
            visited[step]=true;
            host.Content=pages[step];
            back.Visibility=step==0 ? Visibility.Hidden : Visibility.Visible;
            next.Visibility=step==5 ? Visibility.Hidden : Visibility.Visible;
            Refresh();
        }

        // How far the page goes beyond the room it has: for the checks.
        public double Overflow() {
            var page=pages[step];
            page.Measure(new Size(host.ActualWidth,double.PositiveInfinity));
            var room=(FrameworkElement)host.Parent;
            return Math.Max(0,page.DesiredSize.Height-(room.ActualHeight-back.ActualHeight-12));
        }

        // A state to draw without an engine: for the checks.
        public void Pretend(Health shown,bool running) {
            health=shown;
            shownRunning=running;
            Refresh();
        }

        public void SetScreens(List<Screen> all) {
            screens=all;
            var others=Screens.Clocks(all);
            // A Leap that runs our program is there for the glasses: taken, and let go when it
            // is unplugged, unless the person chose.
            if(!chose) Follow(leapState>=LeapState.Ready);
            if(clock!=null) clock=others.FirstOrDefault(s=>s.Index==clock.Index);
            // The simulated clock stays only if it was chosen: taken for want of a screen,
            // it gives way to the glasses' screen when that one is switched on.
            if(clock==null && !leap && !(simulated && choseSimulated)) {
                clock=others.FirstOrDefault();
                simulated=clock==null;
            }
            var picture=Screens.Picture(all);
            pictureLine.Text=picture==null ? Texts.NoScreens : Texts.ScreenLine(picture);
            pictureVerdict.Children.Clear();
            if(picture!=null) pictureVerdict.Children.Add(StateLine(Screens.Verdict(picture.Hz),Texts.PictureVerdict(picture.Hz)));
            clockList.Children.Clear();
            foreach(var other in others) {
                var choice=other;
                var radio=new RadioButton{GroupName="clock",Content=Say(Texts.ScreenLine(other)),
                    IsChecked=!simulated && !leap && clock==other};
                radio.Checked+=(s,e)=>{
                    Follow(false);
                    chose=true;
                    clock=choice;
                    simulated=choseSimulated=createMode=false;
                    Refresh();
                };
                clockList.Children.Add(radio);
            }
            if(leap || leapState>=LeapState.Ready || leapState==LeapState.Makers) {
                var about=new StackPanel();
                about.Children.Add(Say(Texts.LeapName));
                about.Children.Add(Say(Texts.LeapNote,Faint,12,false,1));
                var box=new RadioButton{GroupName="clock",Content=about,IsChecked=leap};
                box.Checked+=(s,e)=>ChooseLeap();
                clockList.Children.Add(box);
            }
            var words=new StackPanel();
            words.Children.Add(Say(Texts.Simulated));
            words.Children.Add(Say(Texts.SimulatedNote,Faint,12,false,1));
            var pretend=new RadioButton{GroupName="clock",Content=words,IsChecked=simulated};
            pretend.Checked+=(s,e)=>ChooseSimulated();
            clockList.Children.Add(pretend);
            if(others.Count==0) clockList.Children.Add(StateLine(Level.Info,Texts.NoClockScreen,6));
            Refresh();
        }

        // The pages that speak of the clock are made again when it is of another kind.
        void Follow(bool byLeap) {
            if(leap==byLeap) return;
            leap=byLeap;
            blind=false;
            if(leap) { clock=null; simulated=choseSimulated=createMode=false; }
            pages[0]=Principle();
            pages[2]=Glasses();
            pages[3]=Card();
            host.Content=pages[step];
        }
        public void ChooseLeap() {
            Follow(true);
            chose=true;
            Refresh();
        }
        void LeapIs(LeapState now) {
            if(now==leapState) return;
            leapState=now;
            if(screens!=null) SetScreens(screens);
            else dirty=true;
        }
        // A Leap to draw without one: for the checks.
        public void PretendLeap(LeapState now) { LeapIs(now); }

        bool LeapToolThere { get { return leapRun!=null || (!preview && File.Exists(Files.LeapTool)); } }
        // SyPlayLeap is asked away from the window's thread, and answers on it.
        void AskLeap(string arguments,Action<KeyValuePair<int,string>> then) {
            var none=new KeyValuePair<int,string>(4,"absent");
            if(leapRun!=null || preview) {
                then(leapRun!=null ? leapRun(arguments) : none);
                return;
            }
            Task.Run(()=>Engine.AskLeap(arguments)).ContinueWith(done=>View.Dispatcher.BeginInvoke(new Action(()=>
                then(done.IsFaulted ? none : done.Result))));
        }
        // Prepares a Leap whose preparation was accepted. The warning is the main window's: nothing is accepted
        // here, and a Leap never accepted, or one that failed, is sent there.
        void Prepare() {
            if(asking || preparing || !LeapToolThere) return;
            asking=true;
            Refresh();
            AskLeap("state",said=>{
                asking=false;
                string state=said.Value;
                if(state!="stock accepted") {
                    Tell(state=="stock new" || state=="stock failed" ? (Func<string>)(()=>Texts.LeapAskFirst) :
                         state=="ready" || state=="emitting" ? ()=>Texts.LeapReady :
                         state=="busy" ? ()=>Texts.LeapPreparing :
                         state=="absent" ? (Func<string>)(()=>Texts.LeapAbsent) : ()=>Texts.LeapPrepareFailed(state));
                    if(!preview) LeapIs(Leap.Now());
                    Refresh();
                    return;
                }
                preparing=true;
                Tell(()=>Texts.LeapPreparing);
                Refresh();
                AskLeap("prepare",done=>{
                    preparing=false;
                    string words=done.Value;
                    Tell(done.Key==0 ? (Func<string>)(()=>Texts.LeapReady) : ()=>Texts.LeapPrepareFailed(words));
                    if(!preview) LeapIs(Leap.Now());
                    Refresh();
                });
            });
        }

        public void ChooseSimulated() {
            Follow(false);
            chose=true;
            simulated=choseSimulated=true;
            clock=null;
            Refresh();
        }
        // What makes the glasses beat, as chosen: for the checks.
        public string Clock { get { return leap ? "leap" : simulated ? "simulated" : clock==null ? "none" : "screen "+clock.Index; } }

        bool? ModeThere() { return clock==null ? null : Native.HasMode(clock.Device,1280,1470,60); }

        void Refresh() {
            bool running=Running;
            // The rail.
            Level?[] marks=new Level?[6];
            if(visited[0]) marks[0]=Level.Good;
            var picture=screens==null ? null : Screens.Picture(screens);
            if(picture!=null) marks[1]=Screens.Verdict(picture.Hz)==Level.Good && !simulated ? Level.Good :
                                       Screens.Verdict(picture.Hz)==Level.Bad ? Level.Bad : Level.Warn;
            bool? mode=ModeThere();
            if(leap) marks[2]=leapState>=LeapState.Ready ? Level.Good : Level.Warn;
            else if(screens!=null) marks[2]=simulated ? Level.Warn : mode==true ? Level.Good :
                                       mode==false && !createMode ? Level.Warn : (Level?)null;
            comfort.IsEnabled=!running;
            comfort.Visibility=simulated && !leap ? Visibility.Collapsed : Visibility.Visible;
            string calibrated=leap ? (At48 ? Files.Leap48Ini : Files.LeapIni) : Files.Ini;
            if(cardSeen || File.Exists(calibrated)) marks[3]=Level.Good;
            if(running && health.Started) marks[4]=health.RefreshActive ? Level.Bad : health.Game!=null ? Level.Good : (Level?)null;
            for(int i=0;i<6;++i) {
                var mark=marks[i];
                stepGlyphs[i].Text=i==5 && running ? Playing : mark==Level.Good ? Tick : mark==Level.Warn ? Alert :
                                   mark==Level.Bad ? Cross : Ring;
                stepGlyphs[i].Foreground=i==5 && running ? Good : mark==Level.Good ? Good : mark==Level.Warn ? Warn :
                                         mark==Level.Bad ? Bad : Faint;
                stepButtons[i].Background=i==step ? Chosen : Brushes.Transparent;
                stepButtons[i].Foreground=i==step ? White : Soft;
            }
            engineState.Text=running ? Texts.EngineRunning : Texts.EngineStopped;
            engineDot.Fill=running ? Good : Faint;

            // The glasses' mode.
            if(leap) {
                Fill(modeHost,leapState==LeapState.Absent ? StateLine(Level.Warn,Texts.LeapAbsent) :
                              leapState==LeapState.Makers ? StateLine(Level.Warn,Texts.LeapToPrepare) : StateLine(Level.Good,Texts.LeapReady));
                if(preparing) modeHost.Children.Add(StateLine(Level.Info,Texts.LeapPreparing,6));
                else if(leapState==LeapState.Makers && !LeapToolThere) modeHost.Children.Add(StateLine(Level.Info,Texts.LeapNoTool,6));
                else if(leapState==LeapState.Makers) {
                    var prepare=new Button{Content=Texts.LeapPrepare,HorizontalAlignment=HorizontalAlignment.Left,
                        Margin=new Thickness(26,10,0,0),IsEnabled=!asking};
                    prepare.Click+=(s,e)=>Prepare();
                    modeHost.Children.Add(prepare);
                }
            } else if(simulated) Fill(modeHost,StateLine(Level.Warn,Texts.ModeSimulated));
            else if(clock==null) Fill(modeHost,StateLine(Level.Info,screens==null ? Texts.Reading : Texts.ModeNoClock));
            else if(mode==true) Fill(modeHost,Say(Texts.ScreenLine(clock),Soft,13),StateLine(Level.Good,Texts.ModeThere,6));
            else if(mode==null) Fill(modeHost,Say(Texts.ScreenLine(clock),Soft,13),StateLine(Level.Info,Texts.ModeUnknown,6));
            else {
                var create=new Button{Content=Texts.ModeCreate,HorizontalAlignment=HorizontalAlignment.Left,
                    Margin=new Thickness(26,10,0,0)};
                create.Click+=(s,e)=>{ createMode=true; Refresh(); };
                if(createMode) Fill(modeHost,Say(Texts.ScreenLine(clock),Soft,13),StateLine(Level.Warn,Texts.ModeMissing,6),
                                    StateLine(Level.Info,Texts.ModeWillCreate,6));
                else Fill(modeHost,Say(Texts.ScreenLine(clock),Soft,13),StateLine(Level.Warn,Texts.ModeMissing,6),create);
            }

            // The calibration: the engine's word while it runs, what it kept otherwise.
            double offset=health.OffsetMs;
            bool rightFirst=health.RightFirst;
            if(!(running && health.Started)) {
                string kept=null;
                try { if(File.Exists(calibrated)) kept=File.ReadAllText(calibrated); }
                catch(IOException) {} catch(UnauthorizedAccessException) {}
                var calibration=Calibration.Read(kept,leap,picture==null ? 360 : picture.Hz);
                offset=calibration.OffsetMs;
                rightFirst=calibration.RightFirst;
            }
            bool live=running && health.Started;
            if(health.Card) cardSeen=true;
            offsetText.Text=Texts.Offset(offset);
            eyeText.Text=rightFirst ? Texts.RightFirstText : Texts.LeftFirst;
            earlier.IsEnabled=later.IsEnabled=swap.IsEnabled=live;
            cardButton.Content=live && health.Card ? Texts.HideCard : Texts.ShowCard;
            cardButton.IsEnabled=!running || live;
            cardNote.Text=!running ? Texts.CardNeedsEngine : !health.Started ? Texts.Starting :
                          health.Card ? Texts.CardShown : "";

            // The game.
            string refresh=live && health.Refresh!="" ? health.Refresh : picture!=null ? picture.Refresh : "";
            bool active=refresh.StartsWith("active",StringComparison.Ordinal);
            Fill(fixedState,StateLine(active ? Level.Bad : refresh=="" || refresh=="not known" ? Level.Info : Level.Good,
                                      Texts.FixedState+Texts.Refresh(refresh)+"."));
            Fill(linkState,StateLine(!live ? Level.Info : health.Game!=null ? Level.Good : Level.Info,
                                     !live ? Texts.GameUnknown : health.Game!=null ? Texts.GameLinked+health.Game : Texts.GameNotLinked));

            // Playing.
            play.Content=running ? Texts.Stop : Texts.Start;
            play.IsEnabled=!askedToStop;
            tiles[0].Text=!running ? Texts.StateStopped : !health.Started ? Texts.StateStarting : health.Card ? Texts.StateCard :
                          !health.Shown ? Texts.StateWaiting : health.Relief ? Texts.StateRelief : Texts.StateFlat;
            tiles[0].Foreground=running && health.Started && health.Shown && health.Relief ? Good : White;
            bool measured=live && health.Measured;
            tiles[1].Text=measured && health.Shown && !health.Card && health.PairsPerSecond>0 ?
                          Math.Round(health.PairsPerSecond).ToString() : Texts.Dash;
            tiles[2].Text=measured ? Texts.Share(health.SeenInTime,health.Seen) : Texts.Dash;
            tiles[3].Text=measured ? Texts.Hz(health.OledHz) : Texts.Dash;
            tiles[4].Text=measured ? Texts.Hz(health.ClockHz) : Texts.Dash;
            if(blind) tiles[1].Text=tiles[4].Text=second ? "B" : "A";
            notes.Children.Clear();
            foreach(var note in Advice.For(health,running))
                if(!blind || note.Text!=Texts.Slow(health.PairsPerSecond)) notes.Children.Add(StateLine(note.Level,note.Text,4));
        }

        // ---- the engine ----

        // What the status line says, kept as a question so that it follows the language.
        void Tell(Func<string> words) {
            saying=words;
            status.Text=words==null ? "" : words() ?? "";
        }

        void ReadScreens() {
            if(!File.Exists(Files.Engine)) { Tell(()=>Texts.EngineMissing); return; }
            pictureLine.Text=Texts.Reading;
            Task.Run(()=>Engine.Ask("--screens",15000)).ContinueWith(read=>View.Dispatcher.BeginInvoke(new Action(()=>{
                SetScreens(Screens.Parse(read.IsFaulted ? "" : read.Result));
            })));
        }

        void StartEngine(bool card) {
            if(engine.Running) return;
            if(!File.Exists(Files.Engine)) { Tell(()=>Texts.EngineMissing); return; }
            if(engine.OtherRunning()) { Tell(()=>Texts.OtherEngine); return; }
            if(leap && leapState<LeapState.Ready) {
                bool absent=leapState==LeapState.Absent;
                Tell(()=>absent ? Texts.LeapAbsent : Texts.LeapToPrepare);
                Show(2);
                return;
            }
            if(!leap && !simulated && clock==null) { Tell(()=>Texts.ModeNoClock); Show(1); return; }
            Tell(null);
            health=new Health();
            lastSaid=null;
            leaving=false;
            var plan=new Plan{ClockScreen=clock==null ? 0 : clock.Index,Leap=leap,Simulated=simulated,
                CreateMode=createMode && ModeThere()==false,Card=card,
                Options=new ShutterOptions{At48=At48,ShortLight=options.ShortLight,Boost=options.Boost}};
            try { engine.Start(Command.Line(plan)); }
            catch(Exception e) {
                string message=e.GetBaseException().Message;
                Tell(()=>Texts.EngineSaid(message));
            }
            createMode=false;
            Refresh();
        }

        // One stop at a time; whoever asks while it is under way is told with the others.
        void StopEngine(Action<bool> then) {
            if(then!=null) afterStop.Add(then);
            if(askedToStop) return;
            askedToStop=true;
            leaving=true;
            Tell(()=>Texts.Stopping);
            Refresh();
            Task.Run(()=>engine.Stop(12000)).ContinueWith(stop=>View.Dispatcher.BeginInvoke(new Action(()=>{
                bool stopped=!stop.IsFaulted && stop.Result;
                askedToStop=false;
                if(!stopped) { leaving=false; Tell(()=>Texts.StillRunning); }
                var told=afterStop.ToArray();
                afterStop.Clear();
                Refresh();
                foreach(var each in told) each(stopped);
            })));
        }

        // The engine has left. Asked to, there is nothing to say but a mode not given
        // back; on its own, its fault in its own words.
        void Exited() {
            var last=health;
            string said=lastSaid;
            int code=engine.ExitCode;
            bool asked=leaving;
            leaving=false;
            Tell(()=>Advice.Left(last,said,code,asked));
            health=new Health();
            Refresh();
        }

        // Something went wrong in the window itself: the engine is still asked to leave.
        public void Leave() { engine.Stop(12000); }
    }
}
