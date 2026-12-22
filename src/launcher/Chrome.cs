using System;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;

namespace SyPlay {
    // Windows draws the title bar: it is asked for the window's own colours. An older Windows leaves it as it was.
    internal static class Chrome {
        [DllImport("dwmapi.dll")]
        static extern int DwmSetWindowAttribute(IntPtr window,int attribute,ref int value,int size);
        const int Dark=20, DarkBefore2004=19, Caption=35, Words=36;

        internal static int Reference(Color color) { return color.R|color.G<<8|color.B<<16; }
        internal static void Dress(Window window) {
            var back=window.Background as SolidColorBrush;
            var front=window.Foreground as SolidColorBrush;
            Action dress=()=>{
                var handle=new WindowInteropHelper(window).Handle;
                if(handle==IntPtr.Zero) return;
                try {
                    int yes=1;
                    if(DwmSetWindowAttribute(handle,Dark,ref yes,4)!=0) DwmSetWindowAttribute(handle,DarkBefore2004,ref yes,4);
                    if(back==null || front==null) return;
                    int colour=Reference(back.Color);
                    DwmSetWindowAttribute(handle,Caption,ref colour,4);
                    colour=Reference(front.Color);
                    DwmSetWindowAttribute(handle,Words,ref colour,4);
                } catch(DllNotFoundException) {} catch(EntryPointNotFoundException) {}
            };
            if(new WindowInteropHelper(window).Handle!=IntPtr.Zero) dress();
            else window.SourceInitialized+=(s,e)=>dress();
        }
    }
}
