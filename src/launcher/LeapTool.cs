using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SyPlay {
    // What the launcher does by itself about a Leap Motion that is not ready for the glasses.
    internal enum LeapStep { Nothing, Ask, Prepare, Wait }

    // SyPlayLeap.exe (src/leap) prepares the Leap Motion: it is the only program that writes to one. The launcher
    // asks it where the Leap stands, shows the warning, and has it prepare; it reads the last line the tool says
    // and its exit code, and never stops it.
    internal static class LeapTool {
        // The checks turn this off before anything else: no check may start the program that writes to a device.
        internal static bool Real=true;
        // How many programs were started from here.
        internal static int Started;
        static readonly KeyValuePair<int,string> Absent=new KeyValuePair<int,string>(4,"absent");

        // The warning read before the first write: the title, what is done, five points, at whose risk.
        public static readonly string[] Warning={
            "Prepare this Leap Motion for shutter glasses",
            "SyPlay3D will write a small program (9 KB) to the free firmware slot of this Leap Motion.",
            "This is not endorsed by the device's maker. It has been proven on one Leap Motion Controller (2013 model, firmware 1.7.0). Yours may differ.",
            "The firmware the device runs is not modified. Whatever the free slot held before (possibly an older copy of the maker's firmware, which the device does not use) is erased for good. Each time you unplug it, it starts on its maker's firmware and works with its own software. SyPlay3D then prepares it again by itself, in about ten seconds.",
            "Do not unplug it while it is being written.",
            "The risk: if this program stopped in its very first milliseconds on your device, the Leap would no longer start. Repairing it would mean opening it and rewriting its memory with an SPI clip.",
            "A copy of the device's factory registers is kept on this PC first.",
            "You do this at your own risk."};

        // `state`: what `SyPlayLeap state` said. `tried`: it was already prepared by itself since it was last seen
        // otherwise than as its maker made it. After a failure, and before the first agreement, only the player asks.
        public static LeapStep Next(string state,bool tried) {
            if(state=="stock new" || state=="stock failed") return LeapStep.Ask;
            if(state=="stock accepted") return tried ? LeapStep.Nothing : LeapStep.Prepare;
            return state=="busy" ? LeapStep.Wait : LeapStep.Nothing;
        }
        // The Leap runs its maker's firmware.
        public static bool Stock(string state) { return state!=null && state.StartsWith("stock ",StringComparison.Ordinal); }
        // The button is offered: this Leap can be prepared, now or once what holds it is closed.
        public static bool Offer(string state) { return Stock(state) && state!="stock unsupported"; }
        // The status line for a state, as an English key. Null: the line the engine's word gave is kept.
        public static string Words(string state) {
            switch(state) {
                case "stock new": return "Leap Motion needs preparation · Flat view";
                case "stock failed": return "Leap Motion preparation failed · Prepare it again when ready";
                case "stock unsupported": return "This Leap Motion model is not supported";
                case "stock blocked": return "Close the Leap Motion software, then try again";
                case "several": return "Plug in a single Leap Motion";
                default: return null;
            }
        }

        // The exit code and the last line said. (4, "absent") when the tool is not there, as when no Leap is.
        // It is waited for, however long it takes: nothing here stops it.
        public static KeyValuePair<int,string> Run(string arguments) {
            // Never without a command: alone, the tool speaks to a person at a console.
            if(arguments!="state" && arguments!="prepare" && arguments!="prepare --accept")
                throw new InvalidOperationException("SyPlayLeap "+arguments);
            return Real ? Run(AppFiles.LeapTool,arguments) : Absent;
        }
        internal static KeyValuePair<int,string> Run(string program,string arguments) {
            if(!File.Exists(program)) return Absent;
            if(!Real && string.Equals(Path.GetFileName(program),Path.GetFileName(AppFiles.LeapTool),StringComparison.OrdinalIgnoreCase))
                return Absent;
            var info=AppFiles.Hidden(program,arguments);
            info.RedirectStandardOutput=true;
            try {
                using(var tool=Process.Start(info)) {
                    ++Started;
                    string last="";
                    for(string line; (line=tool.StandardOutput.ReadLine())!=null;)
                        if(!string.IsNullOrWhiteSpace(line)) last=line.Trim();
                    tool.WaitForExit();
                    return new KeyValuePair<int,string>(tool.ExitCode,last);
                }
            } catch(System.ComponentModel.Win32Exception) { return Absent; }
        }
    }

    // The warning's window. Nothing goes on until its box is ticked: Prepare stays off until then.
    internal sealed class LeapConsent {
        public readonly Window View;
        public readonly CheckBox Read;
        public readonly Button Prepare, Cancel;
        public bool Accepted;

        static Brush Paint(byte r,byte g,byte b) { return new SolidColorBrush(Color.FromRgb(r,g,b)); }

        // `owner`: the launcher's window, whose look is taken. `T`: the words in the language of the moment.
        public LeapConsent(Window owner,Func<string,string> T) {
            View=new Window{Title="SyPlay3D",Width=640,SizeToContent=SizeToContent.Height,ResizeMode=ResizeMode.NoResize,
                Background=owner.Background,Foreground=owner.Foreground,FontFamily=owner.FontFamily,FontSize=owner.FontSize,
                Resources=owner.Resources,ShowInTaskbar=false,UseLayoutRounding=true,
                WindowStartupLocation=owner.IsLoaded ? WindowStartupLocation.CenterOwner : WindowStartupLocation.CenterScreen};
            if(owner.IsLoaded) View.Owner=owner;
            Chrome.Dress(View);
            var page=new StackPanel{Margin=new Thickness(26,20,26,18)};
            var soft=Paint(0xC9,0xD6,0xE8);
            page.Children.Add(new TextBlock{Text=T(LeapTool.Warning[0]),FontSize=19,FontWeight=FontWeights.SemiBold,
                Foreground=Paint(0x80,0xF3,0xD8),TextWrapping=TextWrapping.Wrap});
            page.Children.Add(new TextBlock{Text=T(LeapTool.Warning[1]),TextWrapping=TextWrapping.Wrap,Margin=new Thickness(0,12,0,4)});
            for(int i=2;i<LeapTool.Warning.Length-1;++i) {
                // The risk stands out from the rest.
                bool risk=i==5;
                var row=new DockPanel{Margin=new Thickness(0,8,0,0)};
                var dot=new TextBlock{Text="•",Width=18,Foreground=risk ? Paint(0xFF,0xBC,0x70) : soft};
                DockPanel.SetDock(dot,Dock.Left);
                row.Children.Add(dot);
                row.Children.Add(new TextBlock{Text=T(LeapTool.Warning[i]),TextWrapping=TextWrapping.Wrap,
                    Foreground=risk ? Paint(0xFF,0xBC,0x70) : soft,FontWeight=risk ? FontWeights.SemiBold : FontWeights.Normal});
                page.Children.Add(row);
            }
            page.Children.Add(new TextBlock{Text=T(LeapTool.Warning[LeapTool.Warning.Length-1]),FontWeight=FontWeights.SemiBold,
                TextWrapping=TextWrapping.Wrap,Margin=new Thickness(0,14,0,0)});
            Read=new CheckBox{Content=T("I have read this and I accept the risk"),Foreground=owner.Foreground,
                VerticalContentAlignment=VerticalAlignment.Center,Margin=new Thickness(0,16,0,0)};
            page.Children.Add(Read);
            Prepare=new Button{Content=T("Prepare"),IsEnabled=false,MinWidth=120,Margin=new Thickness(10,0,0,0),
                Background=Paint(0x65,0xEE,0xD1),Foreground=Paint(0x0B,0x20,0x31)};
            Cancel=new Button{Content=T("Cancel"),IsCancel=true,MinWidth=120};
            var actions=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Right,
                Margin=new Thickness(0,18,0,0)};
            actions.Children.Add(Cancel);
            actions.Children.Add(Prepare);
            page.Children.Add(actions);
            View.Content=page;
            Read.Click+=(s,e)=>Prepare.IsEnabled=Read.IsChecked==true;
            Prepare.Click+=(s,e)=>{
                if(Read.IsChecked!=true) return;
                Accepted=true;
                View.Close();
            };
            Cancel.Click+=(s,e)=>View.Close();
        }
    }
}
