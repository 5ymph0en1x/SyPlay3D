using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SyPlay.Oled {
    static class OledChecks {
        static int count;
        static void Expect(bool ok,string name) {
            if (!ok) throw new Exception(name);
            ++count;
        }
        static void Near(double got,double want,string name) {
            Expect(Math.Abs(got-want)<0.005,name+": "+got.ToString(CultureInfo.InvariantCulture));
        }

        // The engine's own words, copied from captures/engine.log of 18 December 2026.
        const string Stamp="2026-12-18 10:40:19  ";
        const string On=@"sequential: on \\.\DISPLAY1, 2560x1440 at 360 Hz; the glasses' clock: \\.\DISPLAY2 at 60.000 Hz; offset +1.5 ms, 2.0 lit, scan 0.50, right eye first, 1 per picture";
        const string Turn="    sequential: relief, OLED 360.004 Hz, clock 60.002 Hz, slide -0.02 ms/s, slot 2.09 ms, hitches 1 of 723 pictures (kept 2 refreshes: 1, 3: 0, more: 0), 117 pairs, 0 let go | shown 2.0 s, 0 pictures without clocks, the screen's beat lost 0 times";
        const string OldTurn="    sequential: flat, OLED 360.008 Hz, clock 60.002 Hz, slide +0.00 ms/s, slot 1.92 ms, hitches 0 of 4 pictures, 1 pairs, 0 let go | shown 0.0 s, 0 pictures without clocks, the screen's beat lost 0 times";

        const string Reached="    sequential: reaches the screen: straight, on a plane of its own; the card finished 3 of 723 pictures after their refresh; 0 refreshes on the way; seen before the moment meant 1, at it 717, one refresh after 3, later 2";
        const string Untold="    sequential: reaches the screen: not told; the card finished 0 of 0 pictures after their refresh; -1 refreshes on the way; seen before the moment meant 0, at it 0, one refresh after 0, later 0";

        static Health After(params string[] lines) {
            var h=new Health();
            foreach(var line in lines) h.Apply(Stamp+line);
            return h;
        }
        static bool Says(List<Note> notes,Level level,string part) {
            return notes.Any(n=>n.Level==level && n.Text.Contains(part));
        }

        static void ScreensAreRead() {
            var list=Screens.Parse(
                "screen 1: 2560x1440 at 360 Hz, the main one; variable refresh: not active, the screen is in it; device \\\\.\\DISPLAY1\r\n"+
                "screen 2: 1920x1080 at 24 Hz; variable refresh: not possible; device \\\\.\\DISPLAY2\r\n"+
                "something else\r\n");
            Expect(list.Count==2,"two screens");
            Expect(list[0].Index==1 && list[0].Width==2560 && list[0].Height==1440 && list[0].Hz==360 && list[0].Main,"first screen");
            Expect(list[0].Refresh=="not active, the screen is in it" && list[0].Device==@"\\.\DISPLAY1","first screen's words");
            Expect(list[1].Index==2 && !list[1].Main && list[1].Hz==24 && list[1].Device==@"\\.\DISPLAY2","second screen");
            Expect(Screens.Picture(list)==list[0],"the picture goes to the main screen");
            Expect(Screens.Clocks(list).Count==1 && Screens.Clocks(list)[0]==list[1],"the other one is the clock");
            // An engine from before the device was printed.
            var old=Screens.Parse("screen 1: 2560x1440 at 360 Hz, the main one; variable refresh: not known\n");
            Expect(old.Count==1 && old[0].Device=="" && old[0].Refresh=="not known","older listing");
            Expect(Screens.Picture(new List<Screen>())==null,"no screen at all");
            Expect(Screens.PerBeat(360)==6 && Screens.PerBeat(240)==4 && Screens.PerBeat(144)==2,"refreshes per beat");
            Expect(Screens.Verdict(360)==Level.Good,"360 Hz was seen working");
            Expect(Screens.Verdict(240)==Level.Warn && Screens.Verdict(480)==Level.Warn,"other fast rates were not tried");
            Expect(Screens.Verdict(144)==Level.Bad && Screens.Verdict(60)==Level.Bad,"too slow");
            // Only what was seen is claimed.
            Expect(!Texts.PictureVerdict(144).Contains("Il faut") && Texts.PictureVerdict(144).Contains("360 Hz"),"no floor that was never tried");
        }

        static void JournalIsRead() {
            var h=After(On);
            Expect(h.Started && !h.Relief && h.Game==null,"started");
            Near(h.OffsetMs,1.5,"offset at start");
            Expect(h.RightFirst,"right eye first at start");

            h=After(On,"Cyberpunk2077.exe connected with its profile, signal sequential on a screen of its own",
                    "sequential: the game is in front, the output is shown","depth status: READY",
                    "sequential: the clocks hold together: relief",Turn,
                    "    sequential: variable refresh: not active, the screen is not in it",
                    "    sequential: the output's window is on top");
            Expect(h.Game=="Cyberpunk2077.exe" && h.Shown && h.Relief && h.Depth=="READY","a game in relief");
            Near(h.OledHz,360.004,"screen's rate"); Near(h.ClockHz,60.002,"glasses' rate");
            Near(h.PairsPerSecond,58.5,"pairs per second");
            Expect(h.Hitches==1 && h.Pictures==723 && h.Measured,"hitches");
            Expect(h.Refresh=="not active, the screen is not in it" && !h.RefreshActive,"fixed refresh");
            Expect(h.Above=="","window on top");

            h=After(On,Turn,"    sequential: variable refresh: active, the screen is in it",
                    "    sequential: the output's window is under W2ViewportClass of process 61708");
            Expect(h.RefreshActive,"variable refresh active");
            Expect(h.Above=="W2ViewportClass of process 61708","window under the game");

            h=After(On,OldTurn);
            Expect(!h.Relief && h.Measured && h.Pictures==4,"the line of an older engine");
            Near(h.PairsPerSecond,0,"no time shown, no rate");

            h=After(On,"sequential: the card is shown, game or not","sequential: the card is shown");
            Expect(h.Card && h.Shown,"the card");
            h.Apply(Stamp+"sequential: the card is put away");
            Expect(!h.Card,"the card put away");
            h.Apply(Stamp+"sequential: the output is hidden");
            Expect(!h.Shown,"hidden");
            h.Apply(Stamp+"sequential: offset +1.7 ms, left eye first");
            Near(h.OffsetMs,1.7,"offset moved"); Expect(!h.RightFirst,"left eye first");
            h.Apply(Stamp+"sequential: offset -0.3 ms, right eye first");
            Near(h.OffsetMs,-0.3,"negative offset"); Expect(h.RightFirst,"right eye first again");
            h.Apply(Stamp+"sequential: flat, the same picture in both eyes");
            Expect(!h.Relief,"flat");
            h.Apply(Stamp+"sequential: the glasses' screen is gone");
            Expect(h.ClockGone,"the glasses' screen gone");
            h.Apply(Stamp+"sequential: the glasses' screen is back");
            Expect(!h.ClockGone,"and back");
            h.Apply(Stamp+"sequential: stopped: sequential output: Present");
            Expect(h.Failure=="sequential output: Present","stopped");

            // What the review of the module found.
            h=After(On,Game,InFront,Turn,"    sequential: the output's window is under W2ViewportClass of process 61708",
                    "sequential: the output is hidden","    sequential: the output's window is under (hidden)");
            Expect(h.Above=="","a hidden window is under nothing");
            h=After(On,Game,InFront,"depth status: READY",Turn,"the game has closed");
            Expect(h.Game==null && h.Depth==null && !h.Measured && !h.Shown,"the game has closed");
            Expect(Says(Advice.For(h,true),Level.Info,Texts.NoGame),"and is asked for again");
            h=After(On,Game,InFront,"sequential: display lost or geometry changed");
            Expect(h.Failure=="display lost or geometry changed","the display lost");

            // Lines it does not know, a line without a date, an empty one: nothing happens.
            var before=After(On,Turn);
            before.Apply(Stamp+"GPU passes: full, 419 samples, mean ms setup 0.099");
            before.Apply("no date here");
            before.Apply("");
            before.Apply(null);
            before.Apply(Stamp+"    sequential: relief, OLED nonsense");
            Expect(before.Relief && before.Pictures==723,"unknown lines change nothing");
        }

        // The engine's own lines, one of each kind. Its tests make them and compare them with
        // this same file (tests/test_sequential.cpp): neither program can change alone.
        static void EnginesWordsAreRead() {
            var lines=new List<string>();
            using(var file=new StreamReader(Assembly.GetExecutingAssembly().GetManifestResourceStream("oled_journal.txt")))
                for(string line; (line=file.ReadLine())!=null;) lines.Add(line);
            var heard=new Func<Health,bool>[]{
                h=>h.Started && Math.Abs(h.OffsetMs-1.5)<.001 && h.RightFirst,
                h=>h.Game=="Cyberpunk2077.exe",
                h=>h.Shown,
                h=>h.Depth=="READY",
                h=>h.Relief,
                h=>!h.Relief,
                h=>h.Relief && h.Measured && Math.Abs(h.OledHz-360.004)<1e-6 && Math.Abs(h.ClockHz-60.002)<1e-6 &&
                   h.Hitches==1 && h.Pictures==723 && Math.Abs(h.PairsPerSecond-58.5)<1e-6,
                h=>h.Refresh=="not active, the screen is not in it" && !h.RefreshActive,
                h=>h.Above=="",
                h=>h.SeenInTime==717 && h.Seen==723,
                h=>h.RefreshActive,
                h=>h.Above=="W2ViewportClass of process 61708",
                h=>h.Above=="",
                h=>!h.Relief && h.Pictures==0,
                h=>h.SeenInTime==0 && h.Seen==0,
                h=>Math.Abs(h.OffsetMs+0.3)<.001 && !h.RightFirst,
                h=>h.Card,
                h=>!h.Card,
                h=>!h.Shown,
                h=>h.Card && h.Shown,
                h=>h.ClockGone,
                h=>!h.ClockGone,
                h=>h.Game==null && h.Depth==null && !h.Measured,
                h=>h.Failure=="display lost or geometry changed",
                h=>h.Failure=="sequential output: Present",
                h=>h.LeapWhy=="no Leap Motion is plugged in",
                h=>h.LeapWhy==null};
            Expect(lines.Count==heard.Length,"as many lines as the module expects: "+lines.Count);
            var health=new Health();
            for(int i=0;i<lines.Count;++i) {
                health.Apply(Stamp+lines[i]);
                Expect(heard[i](health),"line "+(i+1)+" of the engine's: "+lines[i].Trim());
            }
        }

        // Asking for the screens starts an engine of its own: it is never taken for another
        // one, and never left behind. This program stands in for it, under a name of its own.
        // The engine puts a full journal aside and begins another: what was said between two
        // looks is in both, and "the game has closed" may well be the last line of the old one.
        static void JournalIsFollowedAcrossFiles() {
            string folder=Path.Combine(Path.GetTempPath(),"syplay_tail_"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(folder);
            try {
                string log=Path.Combine(folder,"engine.log"), previous=Path.Combine(folder,"engine.previous.log");
                Func<Tail,string> read=t=>string.Join("|",t.Read());
                Expect(read(new Tail(log,previous))=="","no journal yet");
                var first=new Tail(log,previous);
                File.AppendAllText(log,"one\ntwo\nthr");
                Expect(read(first)=="one|two","whole lines only");
                File.AppendAllText(log,"ee\n");
                Expect(read(first)=="three","the rest of a line");

                var tail=new Tail(log,previous);
                Expect(read(tail)=="","what was there before is not told");
                File.AppendAllText(log,"four\n");
                Expect(read(tail)=="four","what was added is");
                File.AppendAllText(log,"five\nsix\n");
                File.Move(log,previous);
                Expect(read(tail)=="","between two journals");
                File.AppendAllText(log,"seven\n");
                Expect(read(tail)=="five|six|seven","the end of the old journal, then the new one");
                Expect(read(tail)=="","once only");
                File.AppendAllText(log,"eight\n");
                Expect(read(tail)=="eight","and on");

                // A second time, the one put aside before making way.
                File.AppendAllText(log,"nine\n"+new string('.',200)+"\n");
                read(tail);
                File.AppendAllText(log,"ten\n");
                File.Delete(previous);
                File.Move(log,previous);
                File.AppendAllText(log,"eleven\n");
                Expect(read(tail)=="ten|eleven","put aside again");

                // Someone threw the journal away: nothing to look for in the one put aside.
                File.AppendAllText(log,new string('.',900)+"\n");
                read(tail);
                File.Delete(log);
                File.AppendAllText(log,"twelve\n");
                Expect(read(tail)=="twelve","a journal thrown away");
            } finally { Directory.Delete(folder,true); }
        }

        // Windows refuses to stop a program that is already leaving: it only has to be waited for.
        static void End(Process p) {
            try { p.Kill(); } catch(InvalidOperationException) {} catch(System.ComponentModel.Win32Exception) {}
            Expect(p.WaitForExit(10000),"a program of the checks left");
        }

        static void AskedEnginesAreLetGo() {
            string name="syplay_asked_"+Process.GetCurrentProcess().Id;
            string program=Path.Combine(Path.GetTempPath(),name+".exe");
            File.Copy(Assembly.GetExecutingAssembly().Location,program,true);
            Func<int> there=()=>{
                var all=Process.GetProcessesByName(name);
                foreach(var p in all) p.Dispose();
                return all.Length;
            };
            try {
                var engine=new Engine();
                Expect(Screens.Parse(Engine.Ask(program,"--pretend-engine 0",15000)).Count==1,"an engine that answers is heard");
                // Two at once, the last to be asked being the first to leave.
                var slow=Task.Run(()=>Engine.Ask(program,"--pretend-engine 2500",15000));
                for(int i=0;i<200 && there()==0;++i) Thread.Sleep(10);
                Engine.Ask(program,"--pretend-engine 0",15000);
                Expect(!slow.IsCompleted && there()==1,"one of the two is still there");
                Expect(!engine.OtherRunning(name),"and is not taken for an engine started elsewhere");
                Expect(Screens.Parse(slow.Result).Count==1,"it is heard all the same");
                // One that never answers.
                Expect(Engine.Ask(program,"--pretend-engine 60000",400)=="","an engine that does not answer is given up");
                Expect(there()==0 && !engine.OtherRunning(name),"and not left behind");
                // One started by somebody else.
                using(var other=Process.Start(new ProcessStartInfo(program,"--pretend-engine 60000"){UseShellExecute=false,CreateNoWindow=true})) {
                    Expect(engine.OtherRunning(name),"an engine started elsewhere is seen");
                    End(other);
                }
            } finally {
                foreach(var p in Process.GetProcessesByName(name)) using(p) End(p);
                for(int i=0;i<20 && File.Exists(program);++i)
                    try { File.Delete(program); } catch(IOException) { Thread.Sleep(50); } catch(UnauthorizedAccessException) { Thread.Sleep(50); }
            }
        }

        static void AdviceIsGiven() {
            var none=Advice.For(new Health(),false);
            Expect(none.Count==0,"nothing said while stopped");
            Expect(Says(Advice.For(new Health(),true),Level.Info,Texts.Starting),"starting");
            Expect(Says(Advice.For(After(On),true),Level.Info,Texts.NoGame),"no game yet");

            var good=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                           Turn,"    sequential: variable refresh: not active, the screen is not in it",
                           "    sequential: the output's window is on top");
            var notes=Advice.For(good,true);
            Expect(notes.Count==1 && notes[0].Level==Level.Good,"all is well: one good word");

            var slow=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                Turn.Replace("117 pairs","90 pairs"));
            Expect(Says(Advice.For(slow,true),Level.Warn,"45"),"a game under 60 pictures a second");
            var at48=After(On,Game,InFront,Turn.Replace("60.002 Hz","48.000 Hz").Replace("117 pairs","96 pairs"));
            Expect(Advice.For(at48,true).All(n=>n.Level!=Level.Warn),"48 pairs per second keep up with a 48 Hz clock");

            var hitched=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                Turn.Replace("hitches 1 of 723","hitches 43 of 700"));
            Expect(Says(Advice.For(hitched,true),Level.Warn,"43"),"hitches");

            // When the engine tells when its pictures were seen, that is what counts.
            var seen=After(On,Game,InFront,Turn.Replace("hitches 1 of 723","hitches 43 of 700"),Reached);
            Expect(seen.SeenInTime==717 && seen.Seen==723,"pictures seen at their moment");
            notes=Advice.For(seen,true);
            Expect(notes.Count==1 && notes[0].Level==Level.Good,"seen at their moment: nothing else matters");
            var off=After(On,Game,InFront,Turn,Reached.Replace("at it 717, one refresh after 3","at it 600, one refresh after 120"));
            Expect(Says(Advice.For(off,true),Level.Warn,"123"),"pictures seen at the wrong moment, without one late");
            var untold=After(On,Game,InFront,Turn.Replace("hitches 1 of 723","hitches 43 of 700"),Untold);
            Expect(Says(Advice.For(untold,true),Level.Warn,"43"),"not told: the late pictures it is");
            Expect(Texts.Share(717,723)=="99,1\u00A0%" && Texts.Share(9999,10000)=="99,9\u00A0%" && Texts.Share(5,5)=="100,0\u00A0%" &&
                   Texts.Share(0,0)==Texts.Dash,"the share of pictures seen at their moment");

            var synced=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                Turn,"    sequential: variable refresh: active, the screen is in it");
            Expect(Says(Advice.For(synced,true),Level.Bad,"G-Sync"),"variable refresh");

            var under=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                Turn,"    sequential: the output's window is under W2ViewportClass of process 61708");
            Expect(Says(Advice.For(under,true),Level.Warn,"W2ViewportClass"),"window under the game");

            var flat=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                Turn.Replace("sequential: relief","sequential: flat"));
            Expect(Says(Advice.For(flat,true),Level.Warn,Texts.Flat),"flat");

            var away=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the output is hidden");
            Expect(Says(Advice.For(away,true),Level.Info,Texts.GameBehind),"the game is not in front");

            var card=After(On,"sequential: the card is shown, game or not","sequential: the card is shown");
            Expect(Says(Advice.For(card,true),Level.Info,Texts.CardShown),"the card");
            Expect(!Says(Advice.For(card,true),Level.Info,Texts.NoGame),"the card needs no game");

            var failed=After(On,"sequential: stopped: sequential output: Present");
            Expect(Says(Advice.For(failed,true),Level.Bad,"Present"),"the engine's failure in its own words");

            // The Leap that beats the glasses: gone, it is what is said, not that the picture is flat.
            var gone=After(On,Game,InFront,"sequential: the Leap does not beat the glasses: no Leap Motion is plugged in",
                Turn.Replace("sequential: relief","sequential: flat"));
            notes=Advice.For(gone,true);
            Expect(Says(notes,Level.Bad,Texts.LeapGone("no Leap Motion is plugged in")) && !Says(notes,Level.Warn,Texts.Flat),
                   "the Leap unplugged");
            Expect(Texts.LeapGone("no Leap Motion is plugged in").Contains("branché") &&
                   Texts.LeapGone("it runs its maker's firmware: prepare it first (docs/LEAP.md)").Contains("origine"),"in plain French");
            Expect(Texts.LeapGone("it refused its program").Contains("it refused its program"),"or in the engine's own words");
            var set=After(On,"sequential: the Leap does not beat the glasses: being set");
            Expect(Says(Advice.For(set,true),Level.Info,Texts.LeapSetting),"the Leap being set is no fault");

            var noDepth=After(On,"Cyberpunk2077.exe connected with its profile","sequential: the game is in front, the output is shown",
                "depth status: NO_SCENE",Turn);
            Expect(Says(Advice.For(noDepth,true),Level.Warn,"NO_SCENE"),"no depth, no relief");
        }

        // Why the engine left, when it was not asked to.
        static void LeavingIsExplained() {
            var fine=After(On,Game,InFront,Turn);
            Expect(Advice.Left(fine,null,0,false)==null,"left without a word and without a fault: nothing to say");
            Expect(Advice.Left(fine,"some words",0,false)==null,"words alone are no fault");
            Expect(Advice.Left(fine,"Present failed",1,false)==Texts.EngineSaid("Present failed"),"its own words after it started");
            Expect(Advice.Left(new Health(),"screen 2 has no 1280x1470 mode",2,false).Contains("screen 2 has no"),"and before");
            Expect(Advice.Left(fine,null,10,false)==Texts.LeftWith(10),"a fault without words");
            Expect(Advice.Left(After(On,"sequential: stopped: sequential output: Present"),"x",1,false).Contains("sequential output: Present"),
                   "the journal's reason first");
            Expect(Advice.Left(fine,"Present failed",1,true)==null,"asked to leave: its last words are not a fault");
            // The glasses' screen left in the session's mode: said whoever stopped the engine.
            Expect(Advice.Left(fine,null,9,true)==Texts.ModeNotRestored && Advice.Left(fine,null,9,false)==Texts.ModeNotRestored,
                   "the mode not given back is always said");
        }

        static void CommandLineIsBuilt() {
            Expect(Command.Line(new Plan{ClockScreen=2})=="--signal sequential --clock-screen 2 --stats --full-quality","real clock");
            Expect(Command.Line(new Plan{Simulated=true,Card=true})==
                   "--signal sequential --clock-simulated 60 --seq-card --stats --full-quality","simulated clock and card");
            Expect(Command.Line(new Plan{ClockScreen=3,CreateMode=true})==
                   "--signal sequential --clock-screen 3 --create-mode --stats --full-quality","mode to create");
            Expect(Command.Line(new Plan{Leap=true,Options=new ShutterOptions{At48=true,ShortLight=true,Boost=false}})==
                   "--signal sequential --clock-leap --stats --full-quality --seq-hz 48 --seq-lit 1.6 --no-seq-boost","the Leap");
            var folder=Path.Combine(Path.GetTempPath(),Guid.NewGuid().ToString("N"));
            try {
                Expect(ShutterOptions.Load(folder).Arguments(true)==" --seq-hz 60 --seq-lit 2","default comfort");
                new ShutterOptions{At48=true,ShortLight=true,Boost=false}.Save(folder);
                var options=ShutterOptions.Load(folder);
                Expect(options.Arguments(true)==" --seq-hz 48 --seq-lit 1.6 --no-seq-boost","shared settings");
                Expect(options.Arguments(false)==" --seq-lit 1.6 --no-seq-boost","projector sets the beat");
            } finally {
                if(Directory.Exists(folder)) Directory.Delete(folder,true);
            }
        }

        // What Windows calls the devices plugged in, and what the Leap among them runs.
        static void LeapIsFound() {
            const string mouse=@"USB\VID_046D&PID_C08B\5&1", camera=@"USB\VID_F182&PID_0003&MI_00\9&37CAFA2C&0&0000";
            Expect(Leap.State(new string[0])==LeapState.Absent && Leap.State(new[]{mouse})==LeapState.Absent,"no Leap");
            Expect(Leap.State(new[]{mouse,@"USB\VID_F182&PID_0003\8&384B90AF&0&3",camera})==LeapState.Makers,"as its maker made it");
            Expect(Leap.State(new[]{@"USB\VID_F182&PID_0B00\8&384B90AF&0&3",mouse})==LeapState.Ready,"waiting for its program");
            Expect(Leap.State(new[]{@"USB\vid_f182&pid_0b01\8&384b90af&0&3"})==LeapState.Beating,"running it");
            Expect(Native.UsbDevices().Length>0,"Windows names the USB devices there are");
        }

        static void CalibrationIsRead() {
            var c=Calibration.Read("offset_ms=1.500\nlit=2.000\nscan=0.500\nswapped=1\ncycles=1\n");
            Near(c.OffsetMs,1.5,"offset kept"); Expect(c.RightFirst,"right first kept");
            c=Calibration.Read("offset_ms=-0.400\r\nswapped=0\r\n");
            Near(c.OffsetMs,-0.4,"negative offset kept"); Expect(!c.RightFirst,"left first kept");
            // Nothing kept yet: the engine's own start.
            c=Calibration.Read("");
            Near(c.OffsetMs,1.5,"offset by default"); Expect(c.RightFirst,"right first by default");
            c=Calibration.Read(null);
            Near(c.OffsetMs,1.5,"no file");
            // The Leap starts from elsewhere (leap_offset in sequential.h), by the screen's rate.
            Expect(Math.Abs(Calibration.Read(null,true,360).OffsetMs-4.26)<.01 && Calibration.Read("",true,360).RightFirst,
                   "the Leap's own start");
            Near(Calibration.Read("offset_ms=-4.100\nswapped=0\n",true,360).OffsetMs,-4.1,"what was kept for the Leap");
        }

        static void TextsAreSaid() {
            Expect(Texts.Refresh("not active, the screen is not in it").StartsWith("inactif"),"fixed refresh in French");
            Expect(Texts.Refresh("active, the screen is in it").StartsWith("actif"),"variable refresh in French");
            Expect(Texts.Refresh("not possible").Contains("impossible"),"no variable refresh in French");
            Expect(Texts.Refresh("not known").Contains("inconnu") && Texts.Refresh("").Contains("inconnu"),"unknown in French");
            Expect(Texts.Offset(1.5)=="+1,5 ms" && Texts.Offset(-0.3)=="−0,3 ms" && Texts.Offset(0)=="0,0 ms","offset in French");
            Expect(Texts.Hz(360.004)=="360,00 Hz","rate in French");
        }

        // The page prepares with the launcher's own tool, and says how long it takes now.
        static void LeapToolIsShared() {
            Expect(!LeapTool.Real,"the checks never start SyPlayLeap");
            Expect(Files.LeapTool==AppFiles.LeapTool,"one tool for both windows");
            int started=LeapTool.Started;
            var none=Engine.AskLeap("state");
            Expect(none.Key==4 && none.Value=="absent" && LeapTool.Started==started,"asked from a check, the tool is not started");
            Expect(Texts.LeapPreparing.Contains("dix secondes") && Texts.LeapAskFirst.Contains("fenêtre principale") &&
                   Texts.LeapPrepare=="Préparer le Leap Motion" && Texts.LeapPrepareFailed("x").EndsWith(": x"),"the Leap's preparation in French");
            Texts.Language="en";
            try {
                Expect(Texts.LeapPreparing=="Writing to the Leap Motion, about ten seconds: do not unplug it." &&
                       Texts.LeapAskFirst=="Accept its preparation in the main window first." &&
                       Texts.LeapPrepare=="Prepare the Leap Motion","and in English");
            } finally { Texts.Language="fr"; }
        }

        static void SharedRuntime() {
            Expect(Files.Engine==AppFiles.Engine && Files.Bin==AppFiles.Bin && Files.Captures==AppFiles.Captures,
                "one renderer and one calibration folder for both windows");
            Expect(typeof(Module).Assembly==typeof(Launcher).Assembly,"OLED is part of SyPlay3D");
        }

        // Every word exists in French and in English, and the English has no French left in it.
        static void BothLanguagesAreSaid() {
            var said=new List<KeyValuePair<string,Func<string>>>();
            Action<string,Func<string>> add=(name,word)=>said.Add(new KeyValuePair<string,Func<string>>(name,word));
            var all=System.Reflection.BindingFlags.Public|System.Reflection.BindingFlags.Static;
            foreach(var each in typeof(Texts).GetProperties(all)) {
                var property=each;
                if(property.Name=="Language" || property.Name=="Dash") continue;
                add(property.Name,()=>{
                    object value=property.GetValue(null,null);
                    return value is string[] ? string.Join(" | ",(string[])value) : (string)value;
                });
            }
            Expect(said.Count>=100,"the texts are found: "+said.Count);
            var screen=Screens.Parse(TwoScreens)[0];
            add("ScreenLine",()=>Texts.ScreenLine(screen));
            foreach(int hz in new[]{360,240,144}) { int rate=hz; add("PictureVerdict "+rate,()=>Texts.PictureVerdict(rate)); }
            add("Failed",()=>Texts.Failed("x"));
            add("Slow",()=>Texts.Slow(45));
            add("Hitched",()=>Texts.Hitched(43,700));
            add("Under",()=>Texts.Under("W2ViewportClass of process 61708"));
            add("NoDepth",()=>Texts.NoDepth("NO_SCENE"));
            add("LeftWith",()=>Texts.LeftWith(10));
            foreach(string why in new[]{"busy","unprepared","device error","missing or invalid emitter.img","no Leap Motion is plugged in","it runs its maker's firmware: x","it refused its program"}) {
                string words=why;
                add("LeapGone "+words,()=>Texts.LeapGone(words));
            }
            add("LeapPrepareFailed",()=>Texts.LeapPrepareFailed("x"));
            add("EngineSaid",()=>Texts.EngineSaid("x"));
            add("OffTime",()=>Texts.OffTime(123,723));
            add("Share",()=>Texts.Share(717,723));
            add("Offset",()=>Texts.Offset(1.5));
            add("Hz",()=>Texts.Hz(360));
            foreach(string word in new[]{"not known","not possible","active, the screen is in it","not active, the screen is in it",
                                         "not active, the screen is not in it"}) {
                string engine=word;
                add("Refresh "+engine,()=>Texts.Refresh(engine));
            }
            var wrong=new List<string>();
            try {
                foreach(var each in said) {
                    Texts.Language="fr"; string french=each.Value();
                    Texts.Language="en"; string english=each.Value();
                    if(string.IsNullOrEmpty(french) || string.IsNullOrEmpty(english)) wrong.Add(each.Key+" is empty");
                    else if(french==english) wrong.Add(each.Key+" is the same in both");
                    else if(each.Key!="OtherLanguage" && english.IndexOfAny("éèêàâçœùûîô’«»".ToCharArray())>=0)
                        wrong.Add(each.Key+" has French left in its English");
                }
                Expect(wrong.Count==0,"both languages: "+string.Join("; ",wrong));
                Texts.Language="en";
                Expect(Texts.Offset(1.5)=="+1.5 ms" && Texts.Offset(-0.3)=="−0.3 ms" && Texts.Offset(0)=="0.0 ms","offset in English");
                Expect(Texts.Hz(360.004)=="360.00 Hz","rate in English");
                Expect(Texts.ScreenLine(screen)=="Screen 1 · 2560 × 1440 at 360 Hz · main","a screen in English");
                Expect(Texts.Refresh("active, the screen is in it")=="active" && Texts.Refresh("not possible").Contains("not possible"),
                       "variable refresh in English");
                Expect(Texts.OtherLanguage=="Français","in English, the button offers French");
                Texts.Language="fr";
                Expect(Texts.OtherLanguage=="English","in French, it offers English");
                // The advice follows the language, since it is asked for when shown.
                var h=After(On);
                Texts.Language="en";
                Expect(Says(Advice.For(h,true),Level.Info,Texts.NoGame) && !Texts.NoGame.Contains("jeu"),"the advice is in English");
            } finally { Texts.Language="fr"; }
        }

        public static int Main(string[] args) {
            // SyPlayLeap writes to a real device: no check starts it, whatever the code under test does.
            LeapTool.Real=false;
            // Started by AskedEnginesAreLetGo: an engine that answers after a while.
            if(args.Length==2 && args[0]=="--pretend-engine") {
                Thread.Sleep(int.Parse(args[1]));
                Console.WriteLine("screen 1: 2560x1440 at 360 Hz, the main one; variable refresh: not known");
                return 0;
            }
            try {
                SharedRuntime();
                BothLanguagesAreSaid();
                ScreensAreRead();
                JournalIsRead();
                EnginesWordsAreRead();
                JournalIsFollowedAcrossFiles();
                AskedEnginesAreLetGo();
                LeavingIsExplained();
                AdviceIsGiven();
                CommandLineIsBuilt();
                LeapIsFound();
                CalibrationIsRead();
                TextsAreSaid();
                LeapToolIsShared();
                More(args);
                Console.WriteLine(count+" checks, 0 failed");
                return 0;
            } catch(Exception e) {
                Console.WriteLine("FAIL "+(e.GetType()==typeof(Exception) && e.InnerException==null ? e.Message : e.ToString()));
                return 1;
            }
        }
        // The real engine, there and back: started with a simulated clock and the card,
        // moved by a key, stopped by its door. It shows the card on the main screen for a
        // few seconds, so it runs only when asked for: SyPlayOLEDTests.exe --engine
        static void EngineIsDriven() {
            Expect(File.Exists(Files.Engine),"the engine is beside the module");
            var engine=new Engine();
            Expect(!engine.OtherRunning(),"no other engine running");
            var screens=Screens.Parse(Engine.Ask("--screens",15000));
            Expect(screens.Count>=1 && Screens.Picture(screens)!=null,"the engine lists the screens");
            Expect(Screens.Picture(screens).Device.StartsWith(@"\\.\DISPLAY",StringComparison.Ordinal),"and names them");
            Expect(Native.HasMode(Screens.Picture(screens).Device,640,480,60)!=null,"a named screen can be asked for its modes");
            Expect(Native.HasMode(Screens.Picture(screens).Device,123,45,67)==false,"and has no such mode");
            Expect(Native.HasMode("",1280,1470,60)==null,"a screen without a name cannot");

            string ini=Path.Combine(Path.GetTempPath(),"syplay_oled_check.ini");
            File.Delete(ini);
            var health=new Health();
            var said=new List<string>();
            var exited=new System.Threading.ManualResetEvent(false);
            engine.Journal+=line=>{ lock(health) health.Apply(line); };
            engine.Said+=line=>{ lock(said) said.Add(line); };
            engine.Exited+=()=>exited.Set();
            engine.Start(Command.Line(new Plan{Simulated=true,Card=true})+" --seq-file \""+ini+"\"");
            try {
                Func<Func<bool>,int,bool> within=(done,ms)=>{
                    var clock=System.Diagnostics.Stopwatch.StartNew();
                    while(clock.ElapsedMilliseconds<ms) {
                        lock(health) if(done()) return true;
                        System.Threading.Thread.Sleep(100);
                    }
                    return false;
                };
                Expect(within(()=>health.Started,20000),"the engine starts: "+string.Join(" / ",said));
                Expect(within(()=>health.Card && health.Shown,15000),"the card is shown");
                double before=health.OffsetMs;
                Expect(engine.Send(Key.Later),"a key reaches the engine");
                Expect(within(()=>Math.Abs(health.OffsetMs-before-0.1)<0.01,5000),"the offset moves a tenth later");
                Expect(engine.Send(Key.Swap),"another key");
                bool right=health.RightFirst;
                Expect(within(()=>health.RightFirst!=right,5000),"the eyes are swapped");
                Expect(engine.Send(Key.Card),"the card's key");
                Expect(within(()=>!health.Card,5000),"the card is put away");
            } finally {
                Expect(engine.Stop(15000),"the engine leaves by its door");
            }
            Expect(exited.WaitOne(5000),"and its leaving is told");
            Expect(!engine.Running && !engine.OtherRunning(),"no engine left behind");
            var kept=Calibration.Read(File.ReadAllText(ini));
            Near(kept.OffsetMs,1.6,"the calibration is kept on leaving");
            Expect(!kept.RightFirst,"with the eyes as they were left");
            File.Delete(ini);
        }

        // Each page drawn as the window shows it, from states the journal really gave, and
        // kept as a picture to look at. Nothing may go beyond the room the page has.
        const string TwoScreens=
            "screen 1: 2560x1440 at 360 Hz, the main one; variable refresh: not active, the screen is in it; device \\\\.\\DISPLAY1\n"+
            "screen 2: 1920x1080 at 24 Hz; variable refresh: not possible; device \\\\.\\DISPLAY2\n";
        const string Game="Cyberpunk2077.exe connected with its profile, signal sequential on a screen of its own";
        const string InFront="sequential: the game is in front, the output is shown";

        static List<string> Words(DependencyObject from) {
            var words=new List<string>();
            var text=from as TextBlock;
            if(text!=null) words.Add(text.Text);
            var content=from as ContentControl;
            if(content!=null && content.Content is string) words.Add((string)content.Content);
            foreach(object child in LogicalTreeHelper.GetChildren(from)) {
                var inside=child as DependencyObject;
                if(inside!=null) words.AddRange(Words(inside));
            }
            return words;
        }

        static IEnumerable<Button> Buttons(DependencyObject from) {
            var button=from as Button;
            if(button!=null) yield return button;
            foreach(object child in LogicalTreeHelper.GetChildren(from)) {
                var inside=child as DependencyObject;
                if(inside!=null) foreach(var each in Buttons(inside)) yield return each;
            }
        }

        static void Draw(string folder,string language) {
            Texts.Language=language;
            string prefix=language=="fr" ? "" : language+"-";
            var module=new Module(true);
            var root=(FrameworkElement)module.View.Content;
            var frame=new Border{Background=module.View.Background,Width=924,Height=641,Resources=module.View.Resources};
            TextElement.SetForeground(frame,module.View.Foreground);
            TextElement.SetFontSize(frame,module.View.FontSize);
            TextElement.SetFontFamily(frame,module.View.FontFamily);
            module.View.Content=null;
            frame.Child=root;
            Action<string> keep=name=>{
                frame.Measure(new Size(924,641));
                frame.Arrange(new Rect(0,0,924,641));
                frame.UpdateLayout();
                Expect(module.Overflow()<=0,name+" goes "+module.Overflow()+" beyond its room");
                var bitmap=new RenderTargetBitmap(924,641,96,96,PixelFormats.Pbgra32);
                bitmap.Render(frame);
                var encoder=new PngBitmapEncoder();
                encoder.Frames.Add(BitmapFrame.Create(bitmap));
                using(var file=File.Create(Path.Combine(folder,prefix+name+".png"))) encoder.Save(file);
            };
            // The language changes on the window itself, at once, and what was chosen stays.
            module.SetScreens(Screens.Parse(TwoScreens));
            module.ChooseSimulated();
            module.Show(3);
            string title=module.View.Title, lead=Texts.CardLead, step=Texts.Steps[0];
            Expect(Words(frame).Contains(lead) && Words(frame).Contains(step) && Words(frame).Contains(Texts.OtherLanguage),
                   "the window speaks "+language);
            module.SwitchLanguage();
            Expect(Texts.Language==(language=="fr" ? "en" : "fr"),"the other language is taken");
            Expect(module.View.Title==Texts.Title && module.View.Title!=title,"the title follows");
            Expect(Words(frame).Contains(Texts.CardLead) && !Words(frame).Contains(lead),"the page shown stays, in the other language");
            Expect(Words(frame).Contains(Texts.Steps[0]) && !Words(frame).Contains(step),"the steps follow");
            Expect(Words(frame).Contains(Texts.EngineStopped),"and the engine's state");
            Expect(module.Clock=="simulated","the clock chosen stays");
            module.Show(1);
            Expect(Words(frame).Contains(Texts.Simulated) && Words(frame).Contains(Texts.ScreenLine(Screens.Parse(TwoScreens)[0])),
                   "the screens read are shown again");
            module.SwitchLanguage();
            Expect(Texts.Language==language && module.View.Title==title,"and back");
            module=null;
            frame.Child=null;
            module=new Module(true);
            root=(FrameworkElement)module.View.Content;
            module.View.Content=null;
            frame.Child=root;
            keep("0-before-the-screens-are-read");
            module.SetScreens(Screens.Parse(TwoScreens));
            module.Show(0); keep("1-principle");
            module.Show(1); keep("2-screens");
            module.Show(2); keep("3-glasses");
            module.Show(3); keep("4-card-stopped");
            module.Pretend(After(On,"sequential: the card is shown, game or not","sequential: the card is shown",
                                 "sequential: offset +1.7 ms, right eye first"),true);
            keep("4-card-shown");
            module.Pretend(After(On,Game,InFront,Turn,"    sequential: variable refresh: not active, the screen is not in it",Reached),true);
            module.Show(4); keep("5-game");
            module.Show(5); keep("6-play-relief");
            // The worst there is to say at once: every line of advice, on the page.
            module.Pretend(After(On,Game,InFront,"depth status: NO_SCENE",
                                 Turn.Replace("sequential: relief","sequential: flat").Replace("117 pairs","90 pairs")
                                     .Replace("hitches 1 of 723","hitches 43 of 700"),
                                 "    sequential: variable refresh: active, the screen is in it",
                                 "    sequential: the output's window is under W2ViewportClass of process 61708",
                                 Reached.Replace("at it 717, one refresh after 3","at it 600, one refresh after 120")),true);
            keep("6-play-everything-wrong");
            module.Show(4); keep("5-game-variable-refresh");
            module.Pretend(new Health(),false);
            module.Show(5); keep("6-play-stopped");
            // One screen only: the simulated clock is what remains.
            Expect(module.Clock=="screen 2","the other screen is the clock");
            module.SetScreens(Screens.Parse(TwoScreens.Split('\n')[0]));
            Expect(module.Clock=="simulated","no other screen: the simulated clock");
            module.Show(1); keep("2-screens-one-only");
            // The projector switched on afterwards and the screens read again: it is taken,
            // since the simulated clock was not the person's choice.
            module.SetScreens(Screens.Parse(TwoScreens));
            Expect(module.Clock=="screen 2","the glasses' screen is taken when it comes");
            module.ChooseSimulated();
            module.SetScreens(Screens.Parse(TwoScreens));
            Expect(module.Clock=="simulated","a simulated clock that was chosen stays");
            module.SetScreens(Screens.Parse(TwoScreens.Split('\n')[0]));
            module.Show(2); keep("3-glasses-simulated");
            // The Leap: taken by itself once it runs our program, unless something else was chosen.
            module=null;
            frame.Child=null;
            module=new Module(true);
            root=(FrameworkElement)module.View.Content;
            module.View.Content=null;
            frame.Child=root;
            module.SetScreens(Screens.Parse(TwoScreens));
            module.Show(1);
            Expect(module.Clock=="screen 2" && !Words(frame).Contains(Texts.LeapName),"no Leap: nothing about it");
            module.PretendLeap(LeapState.Makers);
            Expect(module.Clock=="screen 2","a Leap as its maker made it is not taken");
            module.PretendLeap(LeapState.Beating);
            Expect(module.Clock=="leap","one that runs our program is");
            keep("2-screens-leap");
            Expect(Words(frame).Contains(Texts.LeapName),"and it is in the list");
            module.Show(0); keep("1-principle-leap");
            Expect(Words(frame).Contains(Texts.RoleLeap) && !Words(frame).Contains(Texts.RoleClock),
                   "the principle speaks of it, not of the projector");
            module.Show(2); keep("3-glasses-leap");
            Expect(Words(frame).Contains(Texts.LeapReady) && !Words(frame).Contains(Texts.ModeThere),"the glasses' page too");
            module.Show(3); keep("4-card-leap");
            module.PretendLeap(LeapState.Absent);
            Expect(module.Clock=="screen 2","unplugged without having been chosen: the screen again");
            module.ChooseLeap();
            module.SetScreens(Screens.Parse(TwoScreens));
            module.Show(2); keep("3-glasses-leap-absent");
            Expect(module.Clock=="leap" && Words(frame).Contains(Texts.LeapAbsent),"chosen, it stays, and its absence is said");
            module.PretendLeap(LeapState.Makers); keep("3-glasses-leap-to-prepare");
            Expect(Words(frame).Contains(Texts.LeapToPrepare),"to be prepared: said");
            Expect(Words(frame).Contains(Texts.LeapNoTool) && !Words(frame).Contains(Texts.LeapPrepare),"no tool: said, and no button");
            // With the tool: a button. Here answers stand in for SyPlayLeap, which no check ever starts.
            int started=LeapTool.Started;
            var asks=new List<string>();
            string leapSays="stock new", during="";
            var ends=new KeyValuePair<int,string>(0,"ready");
            module.leapRun=arguments=>{
                asks.Add(arguments);
                if(arguments=="state") return new KeyValuePair<int,string>(0,leapSays);
                frame.UpdateLayout();
                during=string.Join(" | ",Words(frame));
                return ends;
            };
            module.PretendLeap(LeapState.Absent);
            module.PretendLeap(LeapState.Makers);
            keep("3-glasses-leap-prepare");
            Expect(Words(frame).Contains(Texts.LeapPrepare) && !Words(frame).Contains(Texts.LeapNoTool),"the tool is there: a button to prepare");
            Action press=()=>Buttons(frame).Single(b=>Object.Equals(b.Content,Texts.LeapPrepare)).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            press();
            Expect(asks.SequenceEqual(new[]{"state"}) && Words(frame).Contains(Texts.LeapAskFirst),
                   "never accepted: nothing is written, and the main window is where to accept");
            keep("3-glasses-leap-ask-first");
            leapSays="stock failed";
            press();
            Expect(asks.SequenceEqual(new[]{"state","state"}) && Words(frame).Contains(Texts.LeapAskFirst),"after a failure too");
            leapSays="stock blocked";
            press();
            Expect(asks.All(a=>a=="state") && Words(frame).Contains(Texts.LeapPrepareFailed("stock blocked")),"what else the tool says is told");
            asks.Clear();
            leapSays="stock accepted";
            ends=new KeyValuePair<int,string>(1,"failed: the Leap Motion is back on its maker's firmware");
            press();
            Expect(asks.SequenceEqual(new[]{"state","prepare"}),"accepted in the main window: prepared, without accepting anything here");
            Expect(during.Contains(Texts.LeapPreparing),"said while it writes");
            Expect(Words(frame).Contains(Texts.LeapPrepareFailed("failed: the Leap Motion is back on its maker's firmware")) &&
                   Words(frame).Contains(Texts.LeapPrepare),"a failure in the tool's own words, and the button again");
            asks.Clear();
            ends=new KeyValuePair<int,string>(0,"ready");
            press();
            Expect(asks.SequenceEqual(new[]{"state","prepare"}) && Words(frame).Contains(Texts.LeapReady),"prepared: said");
            Expect(LeapTool.Started==started,"and no program was started for any of it");
            module.leapRun=null;
            module.SwitchLanguage(); module.SwitchLanguage();
            Expect(module.Clock=="leap","the choice survives the language");
            module.ChooseSimulated();
            module.PretendLeap(LeapState.Beating);
            Expect(module.Clock=="simulated","another choice stays when the Leap comes");
            // A screen too slow, and none at all.
            module.SetScreens(Screens.Parse("screen 1: 1920x1080 at 60 Hz, the main one; variable refresh: not known\n"));
            module.Show(1); keep("2-screens-too-slow");
            module.SetScreens(new List<Screen>());
            module.Show(1); keep("2-screens-none");
            frame.Child=null;
        }

        static void PagesAreDrawn(string folder) {
            Directory.CreateDirectory(folder);
            Exception failure=null;
            var thread=new Thread(()=>{
                try { Draw(folder,"fr"); Draw(folder,"en"); } catch(Exception e) { failure=e; } finally { Texts.Language="fr"; }
            });
            thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
            thread.Join();
            if(failure!=null) throw new Exception("pages: "+failure.Message,failure);
        }

        static void More(string[] args) {
            int at=Array.IndexOf(args,"--render");
            PagesAreDrawn(at>=0 && at+1<args.Length ? args[at+1] : Path.Combine(Path.GetTempPath(),"syplay_oled_pages"));
            if(args.Contains("--engine")) EngineIsDriven();
        }
    }
}
