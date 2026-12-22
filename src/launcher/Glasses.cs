using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;

namespace SyPlay {
    internal sealed partial class Launcher {
        // Return to the game's previous display when leaving glasses mode.
        readonly Dictionary<Preferences,Preferences> displays=new Dictionary<Preferences,Preferences>();
        ShutterOptions glasses=new ShutterOptions();
        bool playAfterCard, cardReady, advancedGlasses;

        // The Leap Motion's preparation (LeapTool.cs). The checks give answers in SyPlayLeap's place.
        internal Func<string,KeyValuePair<int,string>> leapRun=null;
        const string LeapWriting="Writing to the Leap Motion · Do not unplug it";
        string leapState="";                 // SyPlayLeap's last word about what is plugged in
        // Prepared by itself already, since the Leap was last seen otherwise than as its maker made it.
        bool leapTried;
        bool leapAsking, leapWriting, leapClose;
        int leapWaits;

        RadioButton Radio(string name) { return Find<RadioButton>(name); }
        bool GlassesSelected { get { return !missing && prefs.Format=="sequential"; } }

        void BindGlasses() {
            On("OtherOutputs",()=>SwitchOutput(false));
            On("AdvancedGlasses",()=>OpenGlasses(module=>module.View.ShowDialog()));
            On("PrepareLeap",()=>CheckLeap(true));
            foreach(string name in new[]{"Beat60","Beat48","Light2","Light16"})
                Radio(name).Checked+=(s,e)=>ChangeGlasses();
            Find<CheckBox>("Boost").Click+=(s,e)=>ChangeGlasses();
            On("CalibrateGlasses",StartCard);
            On("Earlier",()=>AdjustCard(0xBC));
            On("Later",()=>AdjustCard(0xBE));
            On("SwapEyes",()=>AdjustCard('X'));
            On("Done",()=>StopCard(false));
            On("CardPlay",()=>StopCard(true));
        }

        void TranslateGlasses() {
            B("OtherOutputs").Content=T("Use another screen");
            B("AdvancedGlasses").Content=T("Fine tuning…");
            B("AdvancedGlasses").ToolTip=T("Blind comparison, projector timing and diagnostics");
            B("PrepareLeap").Content=T("Prepare Leap Motion…");
            Text("GlassesDisplay").Text=T("Shutter glasses");
            Text("GlassesHelp").Text=T("On the main screen. The Leap Motion gives them their rhythm.");
            Text("GlassesLabel").Text=T("Settings of the glasses");
            Text("GlassesEverywhere").Text=T("the same for every game");
            Text("BeatLabel").Text=T("Rate of the glasses");
            Text("BeatText").Text=T("How often each eye opens, each second. 60 flickers less.");
            Text("LightLabel").Text=T("Picture");
            Radio("Light2").Content=T("Brighter");
            Radio("Light16").Content=T("Less ghosting");
            Radio("Light2").ToolTip=T("Each eye's picture is lit for 2 refreshes of the screen.");
            Radio("Light16").ToolTip=T("Each eye's picture is lit for 1.6 refreshes of the screen.");
            Text("BoostLabel").Text=T("Brighter SDR games");
            Text("BoostText").Text=T("Makes up for the light the glasses take, when Windows is in HDR.");
            AutomationProperties.SetName(Find<CheckBox>("Boost"),Text("BoostLabel").Text);
            AutomationProperties.SetHelpText(Find<CheckBox>("Boost"),Text("BoostText").Text);
            B("CalibrateGlasses").Content=T("Calibrate the glasses");
            B("CalibrateGlasses").ToolTip=T("Optional. Show a flashing full-screen card. Ctrl+Alt+End closes it.");
            B("SwapEyes").Content=T("Swap eyes");
            B("Earlier").ToolTip=T("Earlier by 0.1 ms");
            B("Later").ToolTip=T("Later by 0.1 ms");
            B("Done").Content=T("Done");
            Text("CardHelp").Text=T("Check one eye at a time. Aim for white on the left and black on the right. Adjust until the dark lens lets through as little light as possible.");
        }

        internal void OpenGlasses(Action<Oled.Module> show) {
            if(advancedGlasses || !GlassesSelected || Scanning || restoring || session!=null) return;
            if(!preview && RendererRunning()) return;
            advancedGlasses=true;
            ++displayEvent;
            Oled.Module module=null;
            try {
                Oled.Texts.Language=prefs.Language;
                module=new Oled.Module(preview,glasses);
                if(View.IsLoaded) module.View.Owner=View;
                Chrome.Dress(module.View);
                module.ChooseLeap();
                module.Show(2);
                show(module);
            } finally {
                advancedGlasses=false;
                if(module!=null) {
                    if(!preview) module.Leave();
                    lib.Language=prefs.Language=Oled.Texts.Language;
                    if(!preview) Run(Save);
                    Refresh();
                }
            }
        }

        void SwitchOutput(bool shutter) {
            if(Scanning || session!=null || restoring) return;
            Preferences back;
            var outputs=Target.Items.Cast<Output>();
            var desktop=outputs.First(o=>o.Id=="window");
            if(shutter) {
                if(!missing && !GlassesSelected)
                    displays[prefs]=new Preferences{Target=prefs.Target,TargetEdid=prefs.TargetEdid,Format=prefs.Format};
                back=new Preferences{Target="window",Format="sequential"};
            } else if(!displays.TryGetValue(prefs,out back)) {
                back=new Preferences{Target="window",Format="anaglyph"};
            }
            var output=PackingPolicy.Resolve(outputs,back,packing);
            bool available=output!=null && output.Formats.Contains(back.Format);
            loading=true;
            try { Target.SelectedItem=available?output:desktop; }
            finally { loading=false; }
            Choose(available?back.Format:"anaglyph");
        }

        void ShowOutput() {
            bool shutter=GlassesSelected;
            Find<StackPanel>("DisplayPane").Visibility=Show(!shutter);
            Find<Border>("ShutterPane").Visibility=Find<StackPanel>("GlassesPane").Visibility=Show(shutter);
            ShowLeap();
            loading=true;
            try {
                if(!shutter) return;
                if(!preview) glasses=ShutterOptions.Load(AppFiles.Captures);
                Radio(glasses.At48?"Beat48":"Beat60").IsChecked=true;
                Radio(glasses.ShortLight?"Light16":"Light2").IsChecked=true;
                Find<CheckBox>("Boost").IsChecked=glasses.Boost;
            } finally { loading=false; }
        }

        void ChangeGlasses() {
            if(loading || !GlassesSelected || session!=null) return;
            glasses.At48=Radio("Beat48").IsChecked==true;
            glasses.ShortLight=Radio("Light16").IsChecked==true;
            glasses.Boost=Find<CheckBox>("Boost").IsChecked==true;
            ShowOutputWords();
            if(!preview && !glasses.Save(AppFiles.Captures))
                Status(T("Glasses settings could not be saved."),false);
        }

        bool RendererRunning() {
            foreach(string name in new[]{"sj3d_engine","sj3d_source"}) {
                if(Session.Others(name)==0) continue;
                Status(GlassesSelected?T("Stop the other 3D session with Ctrl+Alt+End, then try again."):
                    T("A renderer or test is already running."),false);
                return true;
            }
            return false;
        }

        // What the engine says of the Leap.
        void LeapStatus(string state) {
            // While SyPlayLeap writes, the Leap leaves and comes back: that is the writing itself.
            if(leapWriting) return;
            if(state=="ready") {
                leapState="ready";
                ShowLeap();
                Status(T("Leap Motion synchronized"),true);
            } else if(state!="being set") Status(state=="busy" ? T("Leap Motion busy · Flat view") :
                state=="unprepared" ? T("Leap Motion needs preparation · Flat view") :
                state=="missing or invalid emitter.img" ? T("Check emitter.img · Flat view") :
                state=="device error" ? T("Leap Motion stopped responding · Flat view") :
                T("Leap Motion absent · Flat view"),false);
            // Anything but its maker's firmware: the next time it is seen so, it is prepared by itself again.
            if(state!="unprepared" && state!="being set") leapTried=false;
            if(state=="unprepared") CheckLeap();
        }

        // SyPlayLeap is asked away from the window's thread, and answers on it. A launcher drawn for the checks
        // never starts it: it has the answers it was given, or none.
        void AskLeap(string arguments,Action<KeyValuePair<int,string>> then) {
            var none=new KeyValuePair<int,string>(4,"absent");
            if(leapRun!=null || preview) {
                then(leapRun!=null ? leapRun(arguments) : none);
                return;
            }
            Task.Run(()=>LeapTool.Run(arguments)).ContinueWith(done=>View.Dispatcher.BeginInvoke(new Action(()=>
                then(done.IsFaulted ? none : done.Result))));
        }

        // Where the Leap stands, then what follows from it. `asked`: by the player, with the button.
        internal void CheckLeap(bool asked=false) {
            if(leapAsking || leapWriting) return;
            leapAsking=true;
            ShowLeap();
            AskLeap("state",said=>{
                leapAsking=false;
                LeapIs(said.Value,asked);
            });
        }

        void LeapIs(string state,bool asked) {
            leapState=state;
            if(!LeapTool.Stock(state) && state!="busy") leapTried=false;
            ShowLeap();
            string words=LeapTool.Words(state);
            if(words!=null) Status(T(words),false);
            var step=LeapTool.Next(state,leapTried && !asked);
            if(step!=LeapStep.Wait) leapWaits=0;
            if(step==LeapStep.Prepare) {
                // The agreement is kept by the tool, for this device and this image.
                leapTried=true;
                WriteLeap("prepare");
            } else if(step==LeapStep.Ask && asked) {
                if(AcceptLeap()) WriteLeap("prepare --accept");
            } else if(step==LeapStep.Wait) {
                // Another copy of the tool is at work: looked at again when it may be over.
                Status(T(LeapWriting),true);
                if(preview || leapRun!=null || ++leapWaits>60) return;
                var later=new System.Windows.Threading.DispatcherTimer{Interval=TimeSpan.FromSeconds(2)};
                later.Tick+=(s,e)=>{
                    later.Stop();
                    if(View.IsLoaded && GlassesSelected) CheckLeap();
                };
                later.Start();
            }
        }

        // The warning, read and accepted. With the checks' own answer in its place; never a window for them.
        bool AcceptLeap() {
            if(confirm!=null) return confirm(string.Join("\n\n",LeapTool.Warning.Select(T)));
            if(preview) return false;
            var consent=new LeapConsent(View,T);
            consent.View.ShowDialog();
            return consent.Accepted;
        }

        // Has SyPlayLeap write to the Leap. It is never stopped: the window waits for its last word.
        void WriteLeap(string arguments) {
            leapWriting=true;
            ShowLeap();
            Status(T(LeapWriting),true);
            AskLeap(arguments,done=>{
                leapWriting=false;
                if(done.Key==0) {
                    leapTried=false;
                    leapState="ready";
                    ShowLeap();
                    Status(T("Leap Motion ready"),true);
                } else {
                    lastIssue="Leap Motion "+done.Key+" "+done.Value;
                    ShowLeap();
                    if(done.Key==5)
                        Status(T("Leap Motion did not come back · Unplug it, plug it in again · See SHUTTER.md"),false);
                    else {
                        // The tool kept what happened: its word says what is left to the player.
                        Status(T(done.Key==4 ? "Leap Motion absent · Flat view" :
                                 "Leap Motion preparation failed · Prepare it again when ready"),false);
                        CheckLeap();
                    }
                }
                // Asked to close meanwhile: now that the tool has said its last word.
                bool close=leapClose;
                leapClose=false;
                if(close && View.IsVisible) View.Close();
            });
        }

        void ShowLeap() {
            var button=B("PrepareLeap");
            button.Visibility=Show(GlassesSelected && LeapTool.Offer(leapState));
            button.IsEnabled=!leapWriting && !leapAsking;
            ShowOutputWords();
        }

        // Asked to close while SyPlayLeap writes: the window stays to say how it went, and closes then. Asked
        // again, it closes and the tool finishes alone. Either way nothing stops the tool.
        internal bool LeapKeepsOpen() {
            if(!leapWriting || leapClose) return false;
            leapClose=true;
            return true;
        }

        void StartCard() {
            if(advancedGlasses || session!=null || Scanning || restoring || !GlassesSelected) return;
            Inspect();
            if(!B("CalibrateGlasses").IsEnabled) return;
            if(!preview) {
                if(RendererRunning()) return;
                var active=new Session(View.Dispatcher,glasses.CardArguments(Process.GetCurrentProcess().Id),
                    null,CardUpdate,FinishCard);
                active.Start();
                session=active;
            }
            playAfterCard=cardReady=false;
            B("CardPlay").Content=B("Play").Content;
            B("CardPlay").Visibility=Show(B("Play").IsEnabled);
            B("Done").IsEnabled=true;
            B("CardPlay").IsEnabled=Find<DockPanel>("CardControls").IsEnabled=false;
            Text("Offset").Text="…";
            Text("EyeOrder").Text="";
            Text("CardTitle").Text=T("Glasses calibration")+", "+(glasses.At48?"48":"60")+" Hz";
            B("CardPlay").ToolTip=game==null?null:game.Title;
            ShowCard(true);
            Status(T("Starting renderer…"),true);
        }

        void ShowCard(bool visible) {
            Find<Grid>("HeroPane").Visibility=Find<TabControl>("Pages").Visibility=Show(!visible);
            Find<StackPanel>("CardPane").Visibility=Show(visible);
            Compact(visible);
            if(visible) {
                Find<StackPanel>("LibraryTools").Visibility=Find<Border>("PadPane").Visibility=Visibility.Collapsed;
            } else {
                ShowTools();
                ShowPad();
            }
            if(!visible) {
                B("CardPlay").Visibility=Visibility.Collapsed;
                View.Topmost=false;
            }
        }

        internal void CardUpdate(string phase) {
            if(phase.StartsWith("leap:",StringComparison.Ordinal)) {
                LeapStatus(phase.Substring(5));
                return;
            }
            if(!phase.StartsWith("card:",StringComparison.Ordinal)) return;
            string[] fields=phase.Substring(5).Split(' ');
            double offset;
            if(fields.Length!=2 || (fields[1]!="0" && fields[1]!="1") ||
               !double.TryParse(fields[0],NumberStyles.Float,CultureInfo.InvariantCulture,out offset) ||
               double.IsNaN(offset) || double.IsInfinity(offset)) return;
            Text("Offset").Text=offset.ToString("+0.0;-0.0;0.0",CultureInfo.GetCultureInfo(T("en-US")))+" ms";
            Text("EyeOrder").Text=fields[1]=="1"?T("Right eye first"):T("Left eye first");
            if(cardReady) return;
            cardReady=true;
            Find<DockPanel>("CardControls").IsEnabled=B("CardPlay").IsEnabled=true;
            // The renderer shows the card without taking focus. Keep these controls above it.
            if(!preview) {
                View.Topmost=true;
                View.Activate();
            }
        }

        void AdjustCard(int key) {
            if(session!=null && !session.AdjustCard(key)) Status(T("Glasses calibration unavailable."),false);
        }

        void StopCard(bool play) {
            if(!B("Done").IsEnabled || (play && (!cardReady || !B("Play").IsEnabled))) return;
            playAfterCard=play;
            B("Done").IsEnabled=B("CardPlay").IsEnabled=Find<DockPanel>("CardControls").IsEnabled=false;
            if(preview) FinishCard(0);
            else if(session!=null) session.Stop();
        }

        void FinishCard(int code) {
            session=null;
            ShowCard(false);
            if(closing) { View.Close(); return; }
            Inspect();
            if(code!=0) {
                lastIssue="glasses "+code;
                Status(code==12?T("Glasses settings could not be saved."):T("Glasses calibration unavailable."),false);
                return;
            }
            // Only launch on an explicit click, after the engine has saved and released the Leap.
            if(playAfterCard) Run(()=>Start(false));
        }
    }
}
