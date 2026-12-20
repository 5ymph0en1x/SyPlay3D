using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Linq;
using System.Windows;
using System.Windows.Controls;

namespace SyPlay {
    internal sealed partial class Launcher {
        // Return to the game's previous display when leaving glasses mode.
        readonly Dictionary<Preferences,Preferences> displays=new Dictionary<Preferences,Preferences>();
        ShutterOptions glasses=new ShutterOptions();
        bool playAfterCard, cardReady, advancedGlasses;

        RadioButton Radio(string name) { return Find<RadioButton>(name); }
        bool GlassesSelected { get { return !missing && prefs.Format=="sequential"; } }

        void BindGlasses() {
            On("OtherOutputs",()=>SwitchOutput(false));
            On("AdvancedGlasses",()=>OpenGlasses(module=>module.View.ShowDialog()));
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
            B("OtherOutputs").Content=T("←  Other outputs");
            B("AdvancedGlasses").Content=T("Advanced…");
            B("AdvancedGlasses").ToolTip=T("Blind comparison, projector timing and diagnostics");
            Text("GlassesDisplay").Text=T("Leap Motion  ·  Primary display at fixed refresh");
            Text("BeatLabel").Text=T("Beat rate");
            Text("LightLabel").Text=T("Lit refreshes");
            Radio("Light16").Content=Fr?"1,6":"1.6";
            Text("BoostLabel").Text=T("Brightness");
            Find<CheckBox>("Boost").Content=T("SDR boost");
            Find<CheckBox>("Boost").ToolTip=T("Compensate for light lost through the glasses when playing SDR games in Windows HDR.");
            Text("CardLabel").Text=T("Flashing test card");
            B("CalibrateGlasses").Content=T("Calibrate glasses");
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
            Find<Grid>("DisplayPane").Visibility=Show(!shutter);
            Find<StackPanel>("ShutterPane").Visibility=Show(shutter);
            Find<CheckBox>("AutoCalibrate").Content=shutter?T("AutoCalibrate · Game depth"):"AutoCalibrate";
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
            if(!preview && !glasses.Save(AppFiles.Captures))
                Status(T("Glasses settings could not be saved."),false);
        }

        bool RendererRunning() {
            foreach(string name in new[]{"sj3d_engine","sj3d_source"}) {
                var processes=Process.GetProcessesByName(name);
                foreach(var process in processes) process.Dispose();
                if(processes.Length==0) continue;
                Status(GlassesSelected?T("Stop the other 3D session with Ctrl+Alt+End, then try again."):
                    T("A renderer or test is already running."),false);
                return true;
            }
            return false;
        }

        void LeapStatus(string state) {
            if(state=="ready") Status(T("Leap Motion synchronized"),true);
            else if(state!="being set") Status(state=="busy" ? T("Leap Motion busy · Flat view") :
                state=="unprepared" ? T("Leap Motion needs preparation · Flat view") :
                state=="missing or invalid emitter.img" ? T("Check emitter.img · Flat view") :
                state=="device error" ? T("Leap Motion stopped responding · Flat view") :
                T("Leap Motion absent · Flat view"),false);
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
            Text("CardTitle").Text=T("Glasses calibration")+"   ·   "+(glasses.At48?"48":"60")+" Hz";
            B("CardPlay").ToolTip=game==null?null:game.Title;
            ShowCard(true);
            Status(T("Starting renderer…"),true);
        }

        void ShowCard(bool visible) {
            Find<StackPanel>("MainPane").Visibility=Find<Grid>("LaunchActions").Visibility=
                Find<WrapPanel>("Footer").Visibility=Show(!visible);
            Find<StackPanel>("CardPane").Visibility=Show(visible);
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
