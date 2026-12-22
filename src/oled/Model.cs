using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;

namespace SyPlay.Oled {
    internal enum Level { Good, Info, Warn, Bad }

    internal sealed class Screen {
        public int Index, Width, Height, Hz;
        public bool Main;
        public string Device="", Refresh="";
    }

    // What `sj3d_engine --screens` prints, one screen a line.
    internal static class Screens {
        static readonly Regex Line=new Regex(
            @"^screen (\d+): (\d+)x(\d+) at (\d+) Hz(, the main one)?; variable refresh: (.*?)(?:; device (.+))?$");
        public static List<Screen> Parse(string text) {
            var list=new List<Screen>();
            foreach(var raw in (text ?? "").Split('\n')) {
                var m=Line.Match(raw.Trim());
                if(!m.Success) continue;
                list.Add(new Screen{Index=int.Parse(m.Groups[1].Value),Width=int.Parse(m.Groups[2].Value),
                    Height=int.Parse(m.Groups[3].Value),Hz=int.Parse(m.Groups[4].Value),Main=m.Groups[5].Success,
                    Refresh=m.Groups[6].Value,Device=m.Groups[7].Success ? m.Groups[7].Value.Trim() : ""});
            }
            return list;
        }
        // The engine shows the picture on the main screen, and never changes its mode.
        public static Screen Picture(List<Screen> all) { return all.FirstOrDefault(s=>s.Main); }
        public static List<Screen> Clocks(List<Screen> all) { return all.Where(s=>!s.Main).ToList(); }
        // Refreshes of the picture's screen in one beat of glasses that beat 60 times a second.
        public static int PerBeat(int hz) { return hz/60; }
        // 360 Hz is the only rate the relief was seen at.
        public static Level Verdict(int hz) { return hz==360 ? Level.Good : hz>=240 ? Level.Warn : Level.Bad; }
    }

    // What the engine's journal has said since it started.
    internal sealed class Health {
        public bool Started, Relief, Shown, Card, Measured, RefreshActive, ClockGone;
        public bool RightFirst=true;
        public string Game, Depth, Failure;
        public string LeapWhy;         // why the Leap does not beat the glasses; null: it does, or is not asked to
        public string Refresh="", Above="";
        public double OledHz, ClockHz, PairsPerSecond, OffsetMs=1.5;
        public int Hitches, Pictures;
        public int SeenInTime, Seen;   // pictures seen at the refresh they were made for, of those told

        static readonly Regex Stamp=new Regex(@"^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\s+");
        static readonly Regex Turn=new Regex(
            @"^sequential: (relief|flat), OLED ([\d.]+) Hz, clock ([\d.]+) Hz, slide [-+\d.]+ ms/s, slot [\d.]+ ms, "+
            @"hitches (\d+) of (\d+) pictures(?: \([^)]*\))?, (\d+) pairs, \d+ let go \| shown ([\d.]+) s");
        static readonly Regex Reached=new Regex(
            @"^sequential: reaches the screen: .*; seen before the moment meant (\d+), at it (\d+), "+
            @"one refresh after (\d+), later (\d+)$");
        static readonly Regex Begin=new Regex(@"^sequential: on .*; offset ([-+][\d.]+) ms, .*?(right|left) eye first");
        static readonly Regex Moved=new Regex(@"^sequential: offset ([-+][\d.]+) ms, (right|left) eye first");
        static readonly Regex Linked=new Regex(@"^(.+?\.exe) connected\b",RegexOptions.IgnoreCase);

        const string LeapSilent="sequential: the Leap does not beat the glasses: ";

        static double Number(string text) { return double.Parse(text,CultureInfo.InvariantCulture); }

        public void Apply(string line) {
            if(string.IsNullOrEmpty(line)) return;
            var stamp=Stamp.Match(line);
            if(!stamp.Success) return;
            string said=line.Substring(stamp.Length).Trim();
            try { Read(said); } catch(FormatException) {} catch(OverflowException) {}
        }
        void Read(string said) {
            Match m;
            if((m=Turn.Match(said)).Success) {
                Relief=m.Groups[1].Value=="relief";
                OledHz=Number(m.Groups[2].Value);
                ClockHz=Number(m.Groups[3].Value);
                Hitches=int.Parse(m.Groups[4].Value);
                Pictures=int.Parse(m.Groups[5].Value);
                double shown=Number(m.Groups[7].Value);
                PairsPerSecond=shown>=0.5 ? int.Parse(m.Groups[6].Value)/shown : 0;
                Measured=true;
            } else if((m=Reached.Match(said)).Success) {
                SeenInTime=int.Parse(m.Groups[2].Value);
                Seen=SeenInTime+int.Parse(m.Groups[1].Value)+int.Parse(m.Groups[3].Value)+int.Parse(m.Groups[4].Value);
            } else if((m=Begin.Match(said)).Success) {
                Started=true;
                OffsetMs=Number(m.Groups[1].Value);
                RightFirst=m.Groups[2].Value=="right";
            } else if((m=Moved.Match(said)).Success) {
                OffsetMs=Number(m.Groups[1].Value);
                RightFirst=m.Groups[2].Value=="right";
            } else if((m=Linked.Match(said)).Success) Game=m.Groups[1].Value;
            else if(said.StartsWith("sequential: variable refresh: ",StringComparison.Ordinal)) {
                Refresh=said.Substring("sequential: variable refresh: ".Length);
                RefreshActive=Refresh.StartsWith("active",StringComparison.Ordinal);
            } else if(said.StartsWith("sequential: the output's window is ",StringComparison.Ordinal)) {
                string where=said.Substring("sequential: the output's window is ".Length);
                // Hidden, it is written as under "(hidden)": under nothing.
                Above=where=="on top" || where.Contains("(hidden)") ? "" :
                      where.StartsWith("under ",StringComparison.Ordinal) ? where.Substring(6) : where;
            } else if(said=="sequential: the game is in front, the output is shown") Shown=true;
            else if(said=="sequential: the card is shown, game or not") { Shown=true; Card=true; }
            else if(said=="sequential: the card is shown") Card=true;
            else if(said=="sequential: the card is put away") Card=false;
            else if(said=="sequential: the output is hidden") Shown=false;
            else if(said=="sequential: the clocks hold together: relief") Relief=true;
            else if(said=="sequential: flat, the same picture in both eyes") Relief=false;
            else if(said=="sequential: the glasses' screen is gone") ClockGone=true;
            else if(said=="sequential: the glasses' screen is back") ClockGone=false;
            else if(said=="sequential: the Leap beats the glasses") LeapWhy=null;
            else if(said.StartsWith(LeapSilent,StringComparison.Ordinal)) LeapWhy=said.Substring(LeapSilent.Length);
            else if(said.StartsWith("sequential: stopped: ",StringComparison.Ordinal))
                Failure=said.Substring("sequential: stopped: ".Length);
            else if(said=="sequential: display lost or geometry changed") Failure=said.Substring("sequential: ".Length);
            else if(said=="the game has closed") { Game=null; Depth=null; Measured=false; Shown=false; Seen=SeenInTime=0; }
            else if(said.StartsWith("depth status: ",StringComparison.Ordinal))
                Depth=said.Substring("depth status: ".Length).Trim();
        }
    }

    // What the Leap Motion plugged in runs. In this order: from Ready on, it serves.
    internal enum LeapState { Absent, Makers, Ready, Beating }

    internal static class Leap {
        // From the names Windows gives the USB devices present.
        public static LeapState State(IEnumerable<string> devices) {
            var found=LeapState.Absent;
            foreach(var device in devices) {
                string name=device.ToUpperInvariant();
                var now=name.Contains("VID_F182&PID_0B01") ? LeapState.Beating : name.Contains("VID_F182&PID_0B00") ? LeapState.Ready :
                        name.Contains("VID_F182&PID_0003") ? LeapState.Makers : LeapState.Absent;
                if(now>found) found=now;
            }
            return found;
        }
        public static LeapState Now() { return State(Native.UsbDevices()); }
    }

    internal sealed class Note {
        public Level Level;
        public string Text;
    }

    // The journal in plain words: what is wrong first, or one good word.
    internal static partial class Advice {
        public static List<Note> For(Health h,bool running) {
            var notes=new List<Note>();
            if(!running) return notes;
            Action<Level,string> say=(level,text)=>notes.Add(new Note{Level=level,Text=text});
            if(h.Failure!=null) say(Level.Bad,Texts.Failed(h.Failure));
            if(!h.Started) { say(Level.Info,Texts.Starting); return notes; }
            if(h.ClockGone) say(Level.Bad,Texts.ClockGone);
            if(h.LeapWhy=="being set") say(Level.Info,Texts.LeapSetting);
            else if(h.LeapWhy!=null) say(Level.Bad,Texts.LeapGone(h.LeapWhy));
            if(h.RefreshActive) say(Level.Bad,Texts.GSync);
            if(h.Card) say(Level.Info,Texts.CardShown);
            else if(h.Game==null) say(Level.Info,Texts.NoGame);
            else if(!h.Shown) say(Level.Info,Texts.GameBehind);
            bool playing=h.Shown && !h.Card && h.Game!=null;
            if(h.Shown && h.Above!="") say(Level.Warn,Texts.Under(h.Above));
            if(playing && h.Depth!=null && h.Depth!="READY") say(Level.Warn,Texts.NoDepth(h.Depth));
            if(h.Shown && h.Measured) {
                if(!h.Relief && !h.ClockGone && h.LeapWhy==null) say(Level.Warn,Texts.Flat);
                if(playing && h.PairsPerSecond>0 && h.PairsPerSecond<(h.ClockHz>0 ? h.ClockHz*.95 : 57)) say(Level.Warn,Texts.Slow(h.PairsPerSecond));
                // When the pictures were seen is what counts; the late ones only say it in part,
                // and serve when the engine could not tell. More than one late in two hundred shows.
                if(h.Seen>0) {
                    if(h.SeenInTime<h.Seen*.98) say(Level.Warn,Texts.OffTime(h.Seen-h.SeenInTime,h.Seen));
                } else if(h.Pictures>0 && h.Hitches*200>h.Pictures) say(Level.Warn,Texts.Hitched(h.Hitches,h.Pictures));
            }
            if(playing && h.Measured && h.Relief && notes.Count==0) say(Level.Good,Texts.AllGood);
            return notes;
        }
    }

    // Why the engine left: its fault in its own words, when it was not asked to leave.
    internal static partial class Advice {
        public static string Left(Health h,string said,int code,bool asked) {
            // The glasses' screen kept the session's mode: said whoever stopped the engine.
            if(code==9) return Texts.ModeNotRestored;
            if(asked) return null;
            if(h.Failure!=null) return Texts.Failed(h.Failure);
            if(code==0) return null;
            return said!=null ? Texts.EngineSaid(said) : Texts.LeftWith(code);
        }
    }

    internal sealed class Plan {
        public int ClockScreen;     // as the engine numbers them; 0 with Leap or Simulated
        public bool Leap, Simulated, CreateMode, Card;
        public ShutterOptions Options;
    }

    internal static class Command {
        public static string Line(Plan p) {
            var parts=new List<string>{"--signal sequential"};
            parts.Add(p.Leap ? "--clock-leap" : p.Simulated ? "--clock-simulated 60" : "--clock-screen "+p.ClockScreen);
            if(p.CreateMode && !p.Simulated && !p.Leap) parts.Add("--create-mode");
            if(p.Card) parts.Add("--seq-card");
            parts.Add("--stats --full-quality");
            return string.Join(" ",parts)+(p.Options==null ? "" : p.Options.Arguments(p.Leap));
        }
    }

    // The engine's sequential.ini, for what the module shows before the engine runs.
    internal sealed class Calibration {
        public double OffsetMs=1.5;
        public bool RightFirst=true;
        // Nothing kept: the engine's own start, which for the Leap goes by the screen's rate
        // (leap_offset in src/core/sequential.h).
        public static Calibration Read(string text,bool leap=false,int hz=360) {
            var c=new Calibration();
            if(leap) c.OffsetMs=2000.0/Math.Max(hz,1)-1.3;
            foreach(var raw in (text ?? "").Split('\n')) {
                var pair=raw.Trim().Split('=');
                if(pair.Length!=2) continue;
                double number;
                if(!double.TryParse(pair[1],NumberStyles.Float,CultureInfo.InvariantCulture,out number)) continue;
                if(pair[0]=="offset_ms") c.OffsetMs=number;
                else if(pair[0]=="swapped") c.RightFirst=number!=0;
            }
            return c;
        }
    }

    // Both windows use the launcher's exact engine and calibration locations.
    internal static class Files {
        public static readonly string Bin=AppFiles.Bin;
        public static readonly string Engine=AppFiles.Engine;
        public static readonly string Captures=AppFiles.Captures;
        public static readonly string Log=AppFiles.Log;
        // Where the engine puts its journal aside once it is full (src/core/journal_file.h).
        public static readonly string PreviousLog=Path.Combine(Captures,"engine.previous.log");
        public static readonly string Ini=Path.Combine(Captures,"sequential.ini");
        // A calibration of its own for the glasses a Leap Motion beats.
        public static readonly string LeapIni=Path.Combine(Captures,"sequential-leap.ini");
        public static readonly string Leap48Ini=Path.Combine(Captures,"sequential-leap-48.ini");
        // What prepares the Leap Motion (src/leap): the launcher's own. Not there: the page says so.
        public static readonly string LeapTool=AppFiles.LeapTool;
    }
}
