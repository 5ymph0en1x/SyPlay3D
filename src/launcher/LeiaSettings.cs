using System;
using System.Collections.Generic;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;

namespace SyPlay {
    // Store percentages as integers so UI, JSON and command line agree across locales.
    public sealed class LeiaPreferences {
        public bool Enabled { get; set; }
        public int Mode { get; set; }
        public int Strength { get; set; }
        public int Contrast { get; set; }
        public int Squeeze { get; set; }
        public int Lift { get; set; }

        public LeiaPreferences() {
            Strength=130;
            Contrast=97;
            Squeeze=95;
            Lift=2;
        }
        internal void Normalize() {
            if(Mode<0 || Mode>3) Mode=0;
            Strength=Math.Max(0,Math.Min(300,Strength));
            Contrast=Math.Max(50,Math.Min(100,Contrast));
            Squeeze=Math.Max(70,Math.Min(100,Squeeze));
            Lift=Math.Max(0,Math.Min(10,Lift));
        }
        internal string Arguments() {
            if(!Enabled) return "";
            Normalize();
            return String.Format(CultureInfo.InvariantCulture,
                " --leia-mode {0} --leia-strength {1:0.00} --leia-contrast {2:0.00} --leia-squeeze {3:0.00} --leia-lift {4:0.00}",
                new[]{"panel","off","static","dynamic"}[Mode],Strength/100.0,Contrast/100.0,Squeeze/100.0,Lift/100.0);
        }
    }

    internal sealed partial class Launcher {
        readonly Dictionary<string,bool> leiaPanels=new Dictionary<string,bool>();
        bool loadingLeia, leiaExpanded;
        LeiaPreferences leia;
        Slider Level(string name) { return Find<Slider>(name); }

        void BindLeia() {
            Find<CheckBox>("LeiaEnable").Click+=(s,e)=>{
                if(loadingLeia || leia==null) return;
                leia.Enabled=Find<CheckBox>("LeiaEnable").IsChecked==true;
                if(!leia.Enabled) leiaExpanded=false;
                ShowLeiaControls();
                Text("Hint").Text=LeiaHint();
            };
            On("LeiaAdjust",()=>{ leiaExpanded=!leiaExpanded; ShowLeiaControls(); });
            On("LeiaReset",()=>{
                prefs.Leia=new LeiaPreferences{Enabled=true};
                ShowLeia();
                leiaExpanded=true;
                ShowLeiaControls();
            });
            Find<ComboBox>("LeiaMode").SelectionChanged+=(s,e)=>ChangeLeia();
            foreach(string name in new[]{"LeiaStrength","LeiaContrast","LeiaSqueeze","LeiaLift"})
                Level(name).ValueChanged+=(s,e)=>ChangeLeia();
        }
        string LeiaHint() {
            return leia!=null && leia.Enabled ?
                T("Borderless mode. Ctrl+Alt+G compares with the original. Ctrl+Alt+End stops 3D.") :
                T("Use borderless mode. Ctrl+Alt+End stops 3D.");
        }
        void ShowLeia() {
            bool visible=!missing && prefs.Format=="leiasr";
            Find<Border>("LeiaPane").Visibility=Show(visible);
            if(!visible) { leia=null; leiaExpanded=false; return; }
            if(prefs.Leia==null) prefs.Leia=new LeiaPreferences();
            if(leia!=prefs.Leia) leiaExpanded=false;
            leia=prefs.Leia;
            leia.Normalize();
            loadingLeia=true;
            try {
                var enable=Find<CheckBox>("LeiaEnable");
                Text("LeiaName").Text=T("Reduce ghosting");
                System.Windows.Automation.AutomationProperties.SetName(enable,Text("LeiaName").Text);
                enable.IsChecked=leia.Enabled;
                enable.ToolTip=T("Reduce double edges in the image and HUD. Uncheck to restore the display defaults.");
                B("LeiaReset").Content=T("Preset");
                B("LeiaReset").ToolTip=T("Restore the suggested anti-crosstalk settings.");
                Text("LeiaImage").Text=T("SDR image");
                Text("LeiaModeLabel").Text=T("Panel correction");
                var mode=Find<ComboBox>("LeiaMode");
                mode.ItemsSource=new[]{T("Display default"),T("Off"),T("Static"),T("Dynamic")};
                mode.SelectedIndex=leia.Mode;
                SetLeiaLevel("LeiaStrength",leia.Strength,T("Strength"),T("Scales both measured crosstalk factors. Higher values can clip dark detail."));
                SetLeiaLevel("LeiaContrast",leia.Contrast,T("Panel contrast"),T("Relative to the panel calibration. 100% keeps the original contrast."));
                SetLeiaLevel("LeiaSqueeze",leia.Squeeze,T("Image contrast"),T("Lower values leave more room for correction around bright text. 100% keeps the original range."));
                SetLeiaLevel("LeiaLift",leia.Lift,T("Black lift"),T("Raising black can reduce ghosts in shadows. 0% keeps the original black level."));
            } finally { loadingLeia=false; }
            ShowLeiaControls();
            LeiaValues();
        }
        void SetLeiaLevel(string name,int value,string label,string tip) {
            var slider=Level(name);
            slider.Value=value;
            slider.ToolTip=Text(name+"Label").ToolTip=tip;
            Text(name+"Label").Text=label;
            System.Windows.Automation.AutomationProperties.SetName(slider,label);
        }
        void ChangeLeia() {
            if(loadingLeia || leia==null) return;
            leia.Mode=Find<ComboBox>("LeiaMode").SelectedIndex;
            leia.Strength=(int)Level("LeiaStrength").Value;
            leia.Contrast=(int)Level("LeiaContrast").Value;
            leia.Squeeze=(int)Level("LeiaSqueeze").Value;
            leia.Lift=(int)Level("LeiaLift").Value;
            LeiaValues();
        }
        void LeiaValues() {
            Text("LeiaStrengthValue").Text=(leia.Strength/100.0).ToString("0.00",CultureInfo.GetCultureInfo(T("en-US")))+" ×";
            Text("LeiaContrastValue").Text=leia.Contrast+" %";
            Text("LeiaSqueezeValue").Text=leia.Squeeze+" %";
            Text("LeiaLiftValue").Text=leia.Lift+" %";
        }
        internal void LeiaCapability(bool available) {
            if(leia==null || prefs.Target==null) return;
            leiaPanels[prefs.Target]=available;
            ShowLeiaControls();
        }
        void ShowLeiaControls() {
            bool panel;
            bool known=leiaPanels.TryGetValue(prefs.Target,out panel);
            Text("LeiaSupport").Text=!leia.Enabled?T("Display defaults"):
                panel?T("Panel + image"):known?T("Image only"):T("Panel detected at launch");
            B("LeiaAdjust").Visibility=Show(leia.Enabled);
            B("LeiaAdjust").Content=leiaExpanded?T("Close"):T("Adjust…");
            Find<StackPanel>("LeiaAdvanced").Visibility=B("LeiaReset").Visibility=Show(leia.Enabled && leiaExpanded);
            Find<StackPanel>("LeiaPanelControls").Visibility=Show(panel);
            Text("LeiaPanelHelp").Visibility=Show(!panel);
            Text("LeiaPanelHelp").Text=known?
                T("This runtime manages the panel automatically. You can still adjust the SDR image."):
                T("Run Test 3D or play to detect whether this display supports panel adjustments.");
        }
    }
}
