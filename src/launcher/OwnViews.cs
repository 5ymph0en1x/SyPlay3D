using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace SyPlay {
    // An Unreal Engine game told to (-emulatestereo) draws both eyes itself. Possible: SyPlay3D knows how it frames
    // them. Try: it has the option, and that is all that is known.
    internal enum ViewsCase { Unknown, Possible, Try, Impossible }

    // What the engine read in a game's program, with the code that acts in the game. The program is not run, and
    // nothing of it is changed. The answer holds for that file as it was, and for the SyPlay3D that read it.
    public sealed class ViewsAnswer {
        internal const string Prefix="SYPLAY VIEWS OF ";
        static readonly Regex Known=new Regex(
            @"\Aargument=(yes|no) rectangle=(yes|no|several) framing=(long|short|no) spacing=(yes|no)\z",RegexOptions.CultureInvariant);
        // What the engine says about a program, whole; null when it said nothing in time. The checks put their own.
        internal static Func<string,string> Engine=program=>Listen(AppFiles.Engine,"--views-of \""+program+"\"",20000);

        public string Exe { get; set; }
        public long Size { get; set; }
        public long Written { get; set; }       // LastWriteTimeUtc.Ticks
        public string By { get; set; }          // Launcher.Version
        public string Line { get; set; }        // what follows "SYPLAY VIEWS OF "

        // One state of one program. Null when it cannot be looked at.
        internal static string Stamp(string exe) {
            if(String.IsNullOrEmpty(exe)) return null;
            try {
                var file=new FileInfo(exe);
                return file.Exists ? Stamp(exe,file.Length,file.LastWriteTimeUtc.Ticks) : null;
            } catch(IOException) {} catch(UnauthorizedAccessException) {} catch(System.Security.SecurityException) {}
              catch(ArgumentException) {} catch(NotSupportedException) {}
            return null;
        }
        static string Stamp(string exe,long size,long written) {
            return String.Format(CultureInfo.InvariantCulture,"{0}|{1}|{2}",exe.ToUpperInvariant(),size,written);
        }
        internal bool For(string exe) {
            return By==Launcher.Version && !String.IsNullOrEmpty(Exe) && Stamp(Exe,Size,Written)==Stamp(exe);
        }
        internal ViewsCase Case {
            get {
                if(Line=="unreadable") return ViewsCase.Impossible;
                var said=Known.Match(Line??"");
                if(!said.Success) return ViewsCase.Unknown;
                if(said.Groups[1].Value=="no") return ViewsCase.Impossible;
                return said.Groups[2].Value=="yes" && said.Groups[3].Value!="no" ? ViewsCase.Possible : ViewsCase.Try;
            }
        }
        // `line`: the engine's, with or without its first words. Null for any other text.
        internal static ViewsAnswer Read(string exe,string line) {
            if(line==null) return null;
            if(line.StartsWith(Prefix,StringComparison.Ordinal)) line=line.Substring(Prefix.Length);
            var answer=new ViewsAnswer{Exe=exe,By=Launcher.Version,Line=line};
            if(answer.Case==ViewsCase.Unknown || Stamp(exe)==null) return null;
            var file=new FileInfo(exe);
            answer.Size=file.Length;
            answer.Written=file.LastWriteTimeUtc.Ticks;
            return answer;
        }
        // Takes seconds with a cold disk and a large game: never on the window's thread.
        internal static ViewsAnswer Ask(string exe) {
            string before=Stamp(exe);
            string said=before==null ? null : Engine(exe);
            if(said==null) return null;
            foreach(string line in said.Split('\n')) {
                if(!line.StartsWith(Prefix,StringComparison.Ordinal)) continue;
                var answer=Read(exe,line.Trim());
                // Updated while it was read: neither the old program nor the new one.
                return Stamp(exe)==before ? answer : null;
            }
            return null;
        }
        // The process reading a program now, 0 when there is none: it is no 3D session (Session.Others).
        internal static volatile int Reading;
        // Everything a program of ours says. After `patience` milliseconds that very process is stopped, and no other.
        internal static string Listen(string program,string arguments,int patience) {
            var info=AppFiles.Hidden(program,arguments);
            info.RedirectStandardOutput=true;
            try {
                using(var child=Process.Start(info)) {
                    Reading=child.Id;
                    var said=child.StandardOutput.ReadToEndAsync();
                    if(!child.WaitForExit(patience)) {
                        try { child.Kill(); } catch(InvalidOperationException) {} catch(System.ComponentModel.Win32Exception) {}
                        return null;
                    }
                    // Whatever its exit code: the line is what counts, and it is checked whole.
                    return said.Result;
                }
            } catch(System.ComponentModel.Win32Exception) { return null; }
              finally { Reading=0; }
        }
    }

    // All that is remembered of a game's own two views, in its preferences: what its program says, what the player
    // chose, what was seen in the game, and the lines added to its settings (GameIni.cs).
    public sealed class ViewsRecord {
        public ViewsAnswer Answer { get; set; }
        public string Route { get; set; }       // ReliefRoute, null: never chosen
        public string Sharpness { get; set; }   // EyeSharpness, null: never chosen
        // What was seen holds for this state of the program (ViewsAnswer.Stamp): an update starts again from nothing.
        public string Program { get; set; }
        public bool Two { get; set; }           // both eyes were seen, each with its scenery
        public bool Apart { get; set; }         // the interface was seen apart from the picture
        public bool Alone { get; set; }         // told to draw two views, it drew none
        public bool Started { get; set; }       // a start in two eyes, whose end is not known yet
        public int Failed { get; set; }         // such starts that ended at once, in a row
        public bool Proposed { get; set; }      // a sharper level was proposed
        // Game.ini, for a window larger than the screen: kept under the names of 0.5.20.
        internal readonly IniRecord Window=new IniRecord();
        public string GameIni { get { return Window.Word; } set { Window.Word=value; } }
        public string IniProject { get { return Window.Project; } set { Window.Project=value; } }
        public string IniWritten { get { return Window.Written; } set { Window.Written=value; } }
        public string IniOriginal { get { return Window.Original; } set { Window.Original=value; } }
        public string IniKept { get { return Window.Kept; } set { Window.Kept=value; } }
        // Engine.ini, for the game's depth blur. Its "yes" outlives the line, which is there for two eyes only.
        // The words on Lumen's reflections and on what is seen through water are beside it: one file, written once for all.
        IniRecord blur;
        public IniRecord Blur { get { return blur??(blur=new IniRecord()); } set { blur=value; } }
        public string Reflections { get; set; }
        public string Refractions { get; set; }
        internal string Word(GameIni line) {
            return line==SyPlay.GameIni.Blur ? Blur.Word : line==SyPlay.GameIni.Reflections ? Reflections : Refractions;
        }
        internal void Say(GameIni line,string word) {
            if(line==SyPlay.GameIni.Blur) Blur.Word=word;
            else if(line==SyPlay.GameIni.Reflections) Reflections=word;
            else Refractions=word;
        }
        // What this game's Engine.ini is to say in two eyes, whether the player has been asked or not.
        internal List<GameIni> EngineLines(string exe) {
            var lines=new List<GameIni>();
            if(Blur.Word!="no") lines.Add(SyPlay.GameIni.Blur);
            if(Reflections=="yes" || (Reflections==null && SyPlay.GameIni.Sparkles(exe))) lines.Add(SyPlay.GameIni.Reflections);
            if(Refractions=="yes" || (Refractions==null && SyPlay.GameIni.Smears(exe))) lines.Add(SyPlay.GameIni.Refractions);
            return lines;
        }
        internal bool Wrote { get { return Window.Written!=null || Blur.Written!=null; } }

        // Both eyes were seen, by this very program.
        internal bool Seen(string exe) { return Two && Program!=null && Program==ViewsAnswer.Stamp(exe); }
        internal bool Held { get { return Alone || Failed>=(Two?2:1); } }
        // True when the program is another than the one these notes are about.
        internal bool Meet(string exe) {
            string now=ViewsAnswer.Stamp(exe);
            if(now==null || now==Program) return false;
            bool changed=Program!=null;
            Program=now;
            Two=Apart=Alone=Started=Proposed=false;
            Failed=0;
            return changed;
        }
        internal void Learn(ViewsAnswer answer) {
            if(answer==null) return;
            Answer=answer;
            Meet(answer.Exe);
        }
        // True when that says something new.
        internal bool SeenTwo() {
            if(Two && !Alone && !Started && Failed==0) return false;
            Two=true;
            Alone=Started=false;
            Failed=0;
            return true;
        }
        // The start noted has ended: at once (`failed`), after having `lasted`, or nobody knows how.
        internal bool End(bool failed,bool lasted) {
            if(!Started) return false;
            Started=false;
            if(failed) ++Failed;
            else if(lasted) Failed=0;
            return failed;
        }
        internal void Forgive() { Alone=Started=false; Failed=0; }
    }

    // How the relief of a game is made.
    internal static class ReliefRoute {
        public const string Auto="auto", Game="game", Depth="depth";
        public static string Of(Preferences p) {
            string route=p.Views.Route;
            // The check box of 0.5.13 to 0.5.19, until the player chooses here.
            return route==Auto || route==Game || route==Depth ? route : p.OwnViews ? Game : Depth;
        }
        public static void Choose(Preferences p,string route) {
            p.Views.Route=route;
            p.OwnViews=route==Game;     // for an earlier SyPlay3D reading the same file
        }
        // Unknown when the answer kept is not about p.Game as it is now.
        public static ViewsCase Case(Preferences p) {
            var answer=p.Views.Answer;
            return answer!=null && answer.For(p.Game) ? answer.Case : ViewsCase.Unknown;
        }
        public static bool TwoEyes(Preferences p) {
            string route=Of(p);
            return route==Game || (route==Auto && Case(p)==ViewsCase.Possible && !p.Views.Held);
        }
        // The same for a game that is not the one chosen: its program is read again at each new SyPlay3D, once it is chosen.
        // Until then, what was seen of it answers.
        public static bool Eyes(Preferences p,string exe) {
            return TwoEyes(p) || (Of(p)==Auto && p.Views.Seen(exe) && !p.Views.Held && Case(p)==ViewsCase.Unknown);
        }
    }

    internal struct Pixels {
        public readonly int Width, Height;
        public Pixels(int width,int height) { Width=width; Height=height; }
        public bool Known { get { return Width>0 && Height>0; } }
        // Never smaller, and larger one way at least.
        public bool Exceeds(Pixels other) {
            return Width>=other.Width && Height>=other.Height && (Width>other.Width || Height>other.Height);
        }
        public Pixels Times(int n) { return new Pixels(n*Width,n*Height); }
    }

    // How many pixels the game draws for each eye. The game's window holds both, side by side: it is twice an eye
    // each way, so that the interface, drawn over the whole window, keeps its shape.
    internal static class EyeSharpness {
        public const string Light="light", Exact="exact", Maximum="maximum";
        // The main screen, where the game runs. The checks put their own.
        internal static Func<Pixels> Screen=Session.MainScreen;

        public static string Of(Preferences p) {
            string level=p.Views.Sharpness;
            return level==Light || level==Exact || level==Maximum ? level : p.OwnViewsDouble ? Maximum : Light;
        }
        public static void Choose(Preferences p,string level) {
            p.Views.Sharpness=level;
            p.OwnViewsDouble=level==Maximum;    // for an earlier SyPlay3D reading the same file
            // A refusal was about the level chosen then: a new choice may be asked about.
            if(p.Views.GameIni=="no") p.Views.GameIni=null;
        }
        // The size an eye is shown at, by output: layout.cpp's, the whole eye for the formats that squeeze it.
        public static Pixels Eye(string format,Pixels screen) {
            switch((format??"").Split(':')[0]) {
                case "fp720": return new Pixels(1280,720);
                case "fp1080": case "sbs1080": case "tab1080": case "anaglyph": return new Pixels(1920,1080);
                case "fsbs":
                    if(format!="fsbs:desktop") return new Pixels(1920,1080);
                    // desktop_sbs: 16:9, in half of the desktop.
                    int half=screen.Width/2;
                    return new Pixels(Math.Min(half,(int)Math.Round(screen.Height*16.0/9)),
                                      Math.Min(screen.Height,(int)Math.Round(half*9.0/16)));
                default: return screen;         // glasses, Katanga, LeiaSR: the main screen
            }
        }
        // The window asked of the game. Unknown: none is, it keeps its own. Exact is one only when it gives more than Light.
        public static Pixels Window(string level,string format,Pixels screen) {
            if(!screen.Known || level==Light) return default(Pixels);
            if(level==Maximum) return screen.Times(2);
            var window=Eye(format,screen).Times(2);
            return window.Exceeds(screen) ? window : default(Pixels);
        }
        public static Pixels PerEye(string level,string format,Pixels screen) {
            return level==Exact ? Eye(format,screen) :
                level==Maximum ? new Pixels(screen.Width,2*screen.Height) : new Pixels(screen.Width/2,screen.Height);
        }
        // The level a start really takes. Exact stays in force once chosen, even after an update of the game made
        // "seen apart" be forgotten: the engine itself waits for the interface before it makes an eye smaller.
        public static string InForce(Preferences p,Pixels screen) {
            string level=Of(p);
            return Window(level,p.Format,screen).Known ? level : Light;
        }
        // For a program that is recognised, at once. For another, once its interface was seen apart.
        public static bool Offered(Preferences p,Pixels screen) {
            return (p.Views.Apart || ReliefRoute.Case(p)==ViewsCase.Possible) && Window(Exact,p.Format,screen).Known;
        }
    }

    // One start in the game's two eyes.
    internal sealed class EyesStart {
        public bool TwoEyes;
        public bool Open;           // the game was open already: nothing was started
        public string Level=EyeSharpness.Light;
        public Pixels Window;       // unknown: none is asked of the game
        public string Notice;       // what the player should know about it, an English key
        public bool Asked;          // the player has had a question already: one a start is enough
        public bool Exact { get { return TwoEyes && Level==EyeSharpness.Exact && Window.Known; } }
        internal void Take(string level,string format,Pixels screen) {
            Level=level;
            Window=EyeSharpness.Window(level,format,screen);
        }
    }

    // The game's process, looked at from time to time. Its time runs from when it is first seen: Steam may take a
    // while to start it, or start it a second time.
    internal sealed class StartWatch {
        const int Seconds=90;
        bool seen, running;
        DateTime first, last;
        // `direct`: started from here, so it ran, even if it was gone before the first look.
        public StartWatch(bool direct,DateTime now) { seen=direct; first=last=now; }
        public void Look(bool alive,DateTime now) {
            running=alive;
            if(!alive) return;
            if(!seen) first=now;
            seen=true;
            last=now;
        }
        public bool Lasted { get { return seen && (last-first).TotalSeconds>Seconds; } }
        public bool Failed { get { return seen && !running && !Lasted; } }
    }

    internal sealed partial class Launcher {
        const string EyesNotTold="The game is running without its two eyes. Close it, then play again from here.";
        const string EyesSteam="For a Steam game, add -emulatestereo to its launch options in Steam: it is recognised by itself.";
        const string EyesBlind="One eye loses its scenery: turn off DLSS, FSR or XeSS in the game.";
        const string EyesAloneAuto="This game does not draw both eyes. Start it again: SyPlay3D will use depth.";
        const string EyesAlone="This game does not draw both eyes. Choose Depth in Relief, then start it again.";
        const string EyesSplit="The game's interface stays cut in two: try HDR.";
        const string EyesClosed="The game closed while starting with its two eyes.";
        const string EyesClosedAuto="The game closed while starting with its two eyes. Next time, SyPlay3D will use depth.";
        const string EyesHeldAlone="This game does not draw both eyes: it starts in depth.";
        const string EyesHeldClosed="The game closed while starting with its two eyes: it starts in depth.";
        const string EyesReading="Reading the game's program…";
        const string EyesIniUnsafe="Game.ini cannot be prepared for a larger window: this start is in Light.";
        const string EyesBlurUnsafe="Engine.ini cannot be prepared: colours may go wrong in the right eye.";
        const string EyesAsync="Turn off Async compute in the game's graphics options: with it, the right eye loses the sunlight.";

        // Reads a program, then gives its answer on the window's thread. The checks put their own.
        internal Action<string,Action<ViewsAnswer>> viewsAsk=null;
        // Programs read since the launcher was opened: one without an answer is asked again next time only.
        readonly HashSet<string> viewsAsked=new HashSet<string>();
        string viewsReading;            // the program being read now, one at a time
        bool startWhenRead;             // a shortcut asked for the game before its program was read

        // What is said over every state, until the next start or the next choice: English keys.
        string eyesNotice, eyesSplit, eyesHeld;
        bool eyesAsked, eyesSteamless, eyesTwo;
        string eyesLevel;
        StartWatch eyesWatch;
        DispatcherTimer eyesTimer;
        bool eyesOutdated;              // two eyes are chosen, and the capture beside the game is not this one

        // The most useful of them: one line, never a list.
        string EyesNotice { get { return (eyesNotice==EyesAsync && !AsyncOn ? null : eyesNotice)??eyesSplit??eyesHeld; } }
        // As the game's own file says it now: gone as soon as the player has turned it off.
        bool AsyncOn { get { return game!=null && GameIni.AsyncCompute(game.Exe); } }

        void BindEyes() {
            On("RetryEyes",()=>{
                if(game==null || session!=null || Scanning) return;
                prefs.Views.Forgive();
                EyesChanged();
            });
        }
        // What was said of the last session is about one game and one choice.
        void ForgetEyes() {
            eyesNotice=eyesSplit=null;
            startWhenRead=false;
        }
        void EyesChanged() {
            ForgetEyes();
            Inspect();
        }
        // Something to do outside the game: the window stays in sight.
        bool EyesCall { get { return eyesNotice==EyesNotTold || eyesNotice==EyesSteam; } }

        // An answer is on its way, or will be once the program being read is done with.
        bool AnswerExpected {
            get {
                if(game==null || !game.Eligible || Scanning || ReliefRoute.Case(prefs)!=ViewsCase.Unknown ||
                   (viewsAsk==null && (preview || !AppFiles.RendererReady()))) return false;
                string stamp=ViewsAnswer.Stamp(game.Exe);
                return stamp!=null && (stamp==viewsReading || !viewsAsked.Contains(stamp));
            }
        }
        // Only the game on screen, never one refused for its protection, never while something is being played.
        void ReadViews() {
            if(viewsReading!=null || session!=null || !AnswerExpected) return;
            var of=prefs;
            string exe=game.Exe;
            viewsReading=ViewsAnswer.Stamp(exe);
            viewsAsked.Add(viewsReading);
            if(viewsAsk!=null) { viewsAsk(exe,answer=>ViewsRead(of,exe,answer)); return; }
            Task.Run(()=>ViewsAnswer.Ask(exe)).ContinueWith(done=>View.Dispatcher.BeginInvoke(new Action(()=>
                ViewsRead(of,exe,done.IsFaulted ? null : done.Result))));
        }
        // A reading has ended, null without an answer. `of`: the preferences of the game it was asked for, which may
        // no longer be the one on screen.
        internal void ViewsRead(Preferences of,string exe,ViewsAnswer answer) {
            viewsReading=null;
            if(answer!=null && Games.Same(answer.Exe,exe) && Games.Same(of.Game,exe)) {
                of.Views.Learn(answer);
                if(!preview) Run(Save);
            }
            if(session!=null || Scanning) return;
            if(of!=prefs) { ReadViews(); return; }
            if(ReliefRoute.Of(prefs)==ReliefRoute.Auto) Inspect();
            else ShowManage();
            StartRead();
        }
        // The game a shortcut asked for, once its program has been read. The answer may have come while the displays
        // were being looked at again: this is called after that too.
        void StartRead() {
            if(!startWhenRead || AnswerExpected) return;
            startWhenRead=false;
            if(!startup.Repeated) StartDirect();
        }

        // What must be known of the game on screen before anything is said of it. No session is open here.
        void MeetGame() {
            var views=prefs.Views;
            views.Meet(game.Exe);
            // A note that still stands: the launcher or the PC went down with that start.
            if(views.Started) views.End(!Session.Running(game.Exe),false);
            ReadViews();
        }

        // Automatic, a game that can draw both eyes, and something held against it: depth, why, and a way back.
        void HoldEyes() {
            if(ReliefRoute.Of(prefs)!=ReliefRoute.Auto || ReliefRoute.Case(prefs)!=ViewsCase.Possible || !prefs.Views.Held) return;
            eyesHeld=prefs.Views.Alone ? EyesHeldAlone : EyesHeldClosed;
            B("RetryEyes").Visibility=Visibility.Visible;
        }

        string EyeSize(string level,Pixels screen) {
            var eye=EyeSharpness.PerEye(level,prefs.Format,screen);
            // Light leaves the game its own resolution, which is not known here.
            return eye.Known ? String.Format(T(level==EyeSharpness.Light?"about {0} × {1} per eye":"{0} × {1} per eye"),eye.Width,eye.Height) : "";
        }
        // What a way or a level is, or why it cannot be chosen: said on the Relief page.
        string WayTip(string route) {
            if(route==ReliefRoute.Auto) return T("Takes the game's own two eyes when its program can draw them, depth otherwise.");
            if(route==ReliefRoute.Depth) return T("Builds both eyes from one picture and its depth.");
            switch(ReliefRoute.Case(prefs)) {
                case ViewsCase.Possible: return T("This game can draw both eyes itself. If one eye loses its scenery, turn off DLSS, FSR and XeSS in the game.");
                case ViewsCase.Try: return T("This game knows the option, but SyPlay3D does not recognise how it frames its views. It may still work.");
                case ViewsCase.Impossible: return T("This game cannot draw both eyes: its program does not have Unreal's option, or cannot be read.");
                default: return AnswerExpected ? T(EyesReading) : T("The game's program could not be read this time.");
            }
        }
        string LevelTip(string level,Pixels screen) {
            const string behind="The game runs in a window larger than the screen, behind the 3D picture: use its menus with keyboard or controller.";
            if(level==EyeSharpness.Light) return T("The game keeps its own resolution, shared between the two eyes. Lightest on the graphics card.");
            if(level==EyeSharpness.Maximum) return T("Each eye gets twice the pixels of the screen's height. Heavy on the graphics card.")+" "+T(behind);
            if(!EyeSharpness.Window(EyeSharpness.Exact,prefs.Format,screen).Known) return T("On this output, Exact would give no more than Light.");
            if(!EyeSharpness.Offered(prefs,screen) && EyeSharpness.Of(prefs)!=EyeSharpness.Exact)
                return T("For Exact, play once in Light first: SyPlay3D must see that it can take the interface off the picture. If Exact stays locked, try HDR.");
            return T("Each eye is drawn at the very size it is shown.")+" "+
                (prefs.Views.Apart ? "" : T("Until SyPlay3D has taken the interface off the picture, it costs as much as Maximum.")+" ")+T(behind);
        }

        // What a start in two eyes will be, with the player's word where a file of the game must change.
        internal EyesStart PrepareEyes() {
            var start=new EyesStart();
            if(game==null) return start;
            bool open=Session.Running(game.Exe);
            if(!ReliefRoute.TwoEyes(prefs)) {
                if(!open) SettleEngine(start);
                return start;
            }
            start.TwoEyes=true;
            start.Open=open;
            var screen=EyeSharpness.Screen();
            start.Take(EyeSharpness.InForce(prefs,screen),prefs.Format,screen);
            // Open already: nothing is started, and its files are left alone.
            if(start.Window.Known && !start.Open && !AllowWindow(start)) start.Take(EyeSharpness.Light,prefs.Format,screen);
            if(!open) SettleEngine(start);
            if(start.Notice==null && AsyncOn) start.Notice=EyesAsync;
            return start;
        }
        // What goes wrong in the second view is turned off for the game's two eyes, with the player's word, and given
        // back with depth. One question at most, whatever it is about.
        void SettleEngine(EyesStart start) {
            var views=prefs.Views;
            var record=views.Blur;
            string path=GameIni.Blur.Locate(game.Exe);
            if(path==null) return;
            try {
                var wanted=start.TwoEyes ? views.EngineLines(game.Exe) : new List<GameIni>();
                bool ours=GameIni.Blur.Ours(record), changed=record.Written!=null && !ours;
                if(wanted.Count>0) {
                    if(GameIni.Together(wanted.ToArray()).State(path)==IniState.Unsafe) throw new IOException(path);
                    // Changed since by someone else, it is asked again.
                    var ask=wanted.Where(line=>(changed || views.Word(line)!="yes") && line.State(path)!=IniState.Conforming).ToArray();
                    if(ask.Length>0) {
                        if(start.Asked && changed) return;
                        bool yes=!start.Asked && AskEngine(path,ask);
                        start.Asked=true;
                        if(!yes) wanted=wanted.Except(ask).ToList();
                    }
                }
                if(wanted.Count==0) { GiveEngineBack(); return; }
                var lines=GameIni.Together(wanted.ToArray());
                // Another choice since it was written: from the original again.
                if(ours) {
                    if((record.Lines??GameIni.Blur.Name)==lines.Name) return;
                    GiveEngineBack();
                }
                if(lines.State(path)==IniState.Conforming) return;
                string word=record.Word;
                lines.Write(record,path,()=>{
                    record.Word=word;       // "yes" to another line is not one to the blur's
                    if(!preview) Save();
                });
                return;
            } catch(IOException) {} catch(UnauthorizedAccessException) {} catch(InvalidOperationException) {}
            if(start.TwoEyes && start.Notice==null && views.EngineLines(game.Exe).Count>0) start.Notice=EyesBlurUnsafe;
        }
        void GiveEngineBack() {
            var views=prefs.Views;
            string word=views.Blur.Word;
            var end=GameIni.Blur.GiveBack(views.Blur);
            if(end==IniReturn.Nothing) return;
            // Changed since: what stands there is the player's, and a new line would be asked about.
            if(end==IniReturn.Returned || word=="no") views.Blur.Word=word;
            if(end==IniReturn.Changed && views.Reflections!="no") views.Reflections=null;
            if(end==IniReturn.Changed && views.Refractions!="no") views.Refractions=null;
            if(!preview) Save();
        }
        bool AskEngine(string path,params GameIni[] lines) {
            string msg=game.Title+"\n"+path;
            foreach(var line in lines)
                msg+="\n\n"+T(line==GameIni.Blur ?
                    "In two eyes, Unreal can draw a game's depth blur wrong in the right eye: neon colours that come and go. One line in this file of the game turns the blur off:" :
                    line==GameIni.Reflections ?
                    "In two eyes, Unreal can draw a game's Lumen reflections wrong in the right eye: sparks of colour on metal and wet ground. One line in this file of the game turns these reflections off:" :
                    "In two eyes, Unreal can keep old pictures where the right eye looks through water or glass: trails that pile up. One line in this file of the game turns off the smoothing that does it:")+
                    "\n\n"+line.Section+"\n"+line.Line;
            bool yes=Confirm(msg+"\n\n"+
                T(File.Exists(path)?"Change the file? The original is kept beside it, and comes back with Depth or Remove 3D. If you choose No, the game stays as it is.":
                    "Create the file? Depth and Remove 3D take it away. If you choose No, the game stays as it is."));
            foreach(var line in lines) prefs.Views.Say(line,yes ? "yes" : "no");
            return yes;
        }
        // Unreal keeps a window within the screen unless its borderless mode is asked for, in the player's Game.ini.
        bool AllowWindow(EyesStart start) {
            string path=GameIni.Window.Locate(game.Exe);
            // Not laid out as Unreal's packaged games are: there is no such file, and the window is asked for all the same.
            if(path==null) return true;
            var views=prefs.Views;
            var state=GameIni.Window.State(path);
            if(state==IniState.Conforming) return true;
            if(state==IniState.Missing) {
                // One yes a game. It was given for the file as it was: changed since by someone else, it is asked again.
                if(views.GameIni!="yes" || views.IniWritten!=null) {
                    string msg=game.Title+"\n"+path+"\n\n"+
                        T("A window larger than the screen needs one line in this file of the game:")+"\n\n"+
                        GameIni.Window.Section+"\n"+GameIni.Window.Line+"\n\n"+
                        T(File.Exists(path)?"Add it? The original is kept beside it, and Remove 3D gives it back. If you choose No, this game stays in Light.":
                            "Create the file? Remove 3D takes it away. If you choose No, this game stays in Light.");
                    start.Asked=true;
                    if(!Confirm(msg)) {
                        EyeSharpness.Choose(prefs,EyeSharpness.Light);
                        views.GameIni="no";
                        return false;
                    }
                }
                try {
                    GameIni.Window.Write(views.Window,path,()=>{ if(!preview) Save(); });
                    return true;
                } catch(IOException) {} catch(UnauthorizedAccessException) {} catch(InvalidOperationException) {}
            }
            start.Notice=EyesIniUnsafe;
            return false;
        }

        // A session begins. `steamless`: its game is Steam's, and steam.exe was not found to pass it the argument.
        internal void BeginEyes(EyesStart start,bool steamless) {
            eyesNotice=start.Notice;
            eyesSplit=eyesHeld=null;
            eyesAsked=start.TwoEyes;
            eyesSteamless=steamless;
            eyesLevel=start.Level;
            eyesTwo=false;
            B("RetryEyes").Visibility=Visibility.Collapsed;
            Status(baseStatus,baseOk);
        }
        // The game has just been started in two eyes: noted at once, on the disk too, for it may take the PC down.
        internal void NoteEyes(bool direct) {
            string exe=game.Exe;
            prefs.Views.Started=true;
            if(!preview) Run(Save);
            eyesWatch=new StartWatch(direct,DateTime.UtcNow);
            eyesTimer=new DispatcherTimer{Interval=TimeSpan.FromSeconds(1)};
            eyesTimer.Tick+=(s,e)=>{ if(eyesWatch!=null) eyesWatch.Look(Session.Running(exe),DateTime.UtcNow); };
            eyesTimer.Start();
        }
        void StopWatching() {
            if(eyesTimer!=null) eyesTimer.Stop();
            eyesTimer=null;
            eyesWatch=null;
        }
        // The engine's words about the views, while the game runs. Each is said when it becomes true, and may come back.
        internal void ShowViews(string phase) {
            var views=prefs.Views;
            // Two facts about the game, whoever asked for them.
            bool news=phase=="views:two" ? views.SeenTwo() : phase=="views:apart" && !views.Apart;
            if(phase=="views:apart") views.Apart=true;
            if(eyesAsked) switch(phase) {
                case "views:yes": if(EyesCall) eyesNotice=null; break;
                case "views:two":
                    eyesTwo=true;
                    if(eyesNotice!=EyesIniUnsafe && eyesNotice!=EyesBlurUnsafe && eyesNotice!=EyesAsync) eyesNotice=null;
                    break;
                case "views:apart": eyesSplit=null; break;
                case "views:blind": eyesNotice=EyesBlind; break;
                case "views:split": eyesSplit=EyesSplit; break;
                case "views:single":
                    news=!views.Alone;
                    views.Alone=true;
                    eyesNotice=ReliefRoute.Of(prefs)==ReliefRoute.Auto ? EyesAloneAuto : EyesAlone;
                    break;
                case "views:no":
                    // This start was not one in two eyes: nothing is held against the game.
                    news=views.Started;
                    views.Started=false;
                    StopWatching();
                    eyesNotice=eyesSteamless ? EyesSteam : EyesNotTold;
                    // The player has something to do outside the game.
                    if(!preview) View.WindowState=WindowState.Normal;
                    break;
            }
            if(news && !preview) Run(Save);
            Status(baseStatus,baseOk);
        }
        // The session is over: was it a start that failed?
        void EndEyes() {
            if(eyesWatch==null) return;
            eyesWatch.Look(Session.Running(prefs.Game),DateTime.UtcNow);
            if(prefs.Views.End(eyesWatch.Failed,eyesWatch.Lasted))
                eyesNotice=ReliefRoute.Of(prefs)==ReliefRoute.Auto && prefs.Views.Held ? EyesClosedAuto : EyesClosed;
            StopWatching();
            if(!preview) Run(Save);
        }
        // For the diagnostics, without a path.
        IEnumerable<string> EyesReport() {
            var views=prefs.Views;
            var screen=EyeSharpness.Screen();
            yield return "Relief "+ReliefRoute.Of(prefs)+", two eyes "+ReliefRoute.TwoEyes(prefs)+", sharpness "+EyeSharpness.Of(prefs)+
                " ("+EyeSharpness.InForce(prefs,screen)+"), screen "+screen.Width+"x"+screen.Height;
            yield return "Views of the program "+(views.Answer!=null && views.Answer.For(prefs.Game) ? views.Answer.Line : "-");
            yield return "Views seen: two "+views.Two+", apart "+views.Apart+", alone "+views.Alone+", failed starts "+views.Failed+
                ", Game.ini "+(views.GameIni??"-")+(views.IniWritten!=null?" (line added)":"")+
                ", Engine.ini blur "+(views.Blur.Word??"-")+", reflections "+(views.Reflections??"-")+", refractions "+(views.Refractions??"-")+
                (views.Blur.Written!=null?" (added: "+(views.Blur.Lines??GameIni.Blur.Name)+")":"")+
                (GameIni.AsyncCompute(prefs.Game)?", the game's Async compute on":"");
        }
        // Once a game, after a first good start in Light: the next level that its interface and the screen allow.
        string SharperWords() {
            if(!eyesAsked || !eyesTwo || EyesNotice!=null || prefs.Views.Proposed || eyesLevel!=EyeSharpness.Light) return "";
            var screen=EyeSharpness.Screen();
            if(!screen.Known) return "";
            prefs.Views.Proposed=true;
            return "\n"+String.Format(T("Both eyes are there. For a sharper picture, choose {0} in Relief."),
                T(prefs.Views.Apart && EyeSharpness.Offered(prefs,screen)?"Exact":"Maximum"));
        }
    }
}
